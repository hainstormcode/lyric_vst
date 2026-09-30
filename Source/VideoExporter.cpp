#include "VideoExporter.h"
#include "FrameRenderer.h"
#include "PresetBlend.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <future>
#include <optional>
#include <limits>

extern "C" {
#include <libavutil/opt.h>
}

VideoExporter::VideoExporter() = default;

VideoExporter::~VideoExporter()
{
    cancelExport();
}

bool VideoExporter::armExport(const ExportSettings& settings,
                              const LyricManager& lyricManager,
                              const LookParams& initialParams,
                              double sampleRate)
{
    if (active.load() || settings.outputPath.trim().isEmpty())
        return false;

    if (exportThread.joinable())
        exportThread.join();

    armedSettings = settings;
    armedEvents = lyricManager.getEvents();
    armedDrops = lyricManager.getDrops();
    eventsByStart.clear();
    for (int i = 0; i < (int)armedEvents.size(); ++i)
        if (armedEvents[(size_t)i].startTime >= 0.0)
            eventsByStart.push_back(i);
    std::stable_sort(eventsByStart.begin(), eventsByStart.end(), [this](int a, int b)
    {
        return armedEvents[(size_t)a].startTime < armedEvents[(size_t)b].startTime;
    });
    visualFeed.prepare(armedSampleRate);
    eventCursor = 0;
    eligibleMaximum = -1;
    lastActiveQueryTime = -std::numeric_limits<double>::infinity();
    contextIndex = -2;
    armedInitialParams = initialParams;
    armedSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;

    clearQueue();
    cancelRequested.store(false);
    inputEnded.store(false);
    progressValue.store(-1.0f);
    renderedSeconds.store(0.0);
    renderedFrameCount.store(0);
    encoderFrameCount = 0;
    headerWritten = false;

    {
        std::lock_guard<std::mutex> lock(statusMutex);
        errorMessage.clear();
        currentOutputPath = settings.outputPath;
    }

    {
        std::lock_guard<std::mutex> lock(statusMutex);
        encoderInUse.clear();
    }
    active.store(true);
    setStatus(State::armed, settings.fromApp ? "Starting the render" : "Armed - start an offline export or bounce in your DAW");
    exportThread = std::thread([this] { exportThreadEntry(); });
    return true;
}

void VideoExporter::processAudioBlock(const juce::AudioBuffer<float>& buffer,
                                      double timelineStartSeconds,
                                      bool isOfflineRender,
                                      float bass, float mid, float treble,
                                      const LookParams& params,
                                      double ppqStart, double bpm)
{
    if (!active.load())
        return;

    if (!isOfflineRender)
    {
        if (state.load() == State::capturing)
        {
            inputEnded.store(true);
            queueReady.notify_all();
        }
        return;
    }

    auto currentState = state.load();
    if (currentState != State::armed && currentState != State::capturing)
        return;

    AudioChunk chunk;
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        if (!spareSampleBuffers.empty())
        {
            chunk.stereoSamples = std::move(spareSampleBuffers.back());
            spareSampleBuffers.pop_back();
        }
    }
    chunk.numSamples = buffer.getNumSamples();
    chunk.sampleRate = (int)std::lround(armedSampleRate);
    chunk.timelineStart = timelineStartSeconds;
    chunk.bass = bass;
    chunk.mid = mid;
    chunk.treble = treble;
    chunk.params = params;
    chunk.hasBeat = std::isfinite(ppqStart) && bpm > 0.0;
    chunk.ppqStart = chunk.hasBeat ? ppqStart : 0.0;
    chunk.bpm = bpm;
    chunk.stereoSamples.resize((size_t)chunk.numSamples * 2);

    const int channels = buffer.getNumChannels();
    const float* leftChannel = channels > 0 ? buffer.getReadPointer(0) : nullptr;
    const float* rightChannel = channels > 1 ? buffer.getReadPointer(1) : leftChannel;
    auto* interleaved = chunk.stereoSamples.data();
    for (int i = 0; i < chunk.numSamples; ++i)
    {
        const float left = leftChannel != nullptr ? leftChannel[i] : 0.0f;
        interleaved[i * 2] = left;
        interleaved[i * 2 + 1] = rightChannel != nullptr ? rightChannel[i] : left;
    }

    // Only the first captured block changes the state and status text.
    auto expected = State::armed;
    if (currentState == State::armed && state.compare_exchange_strong(expected, State::capturing))
        setStatus(State::capturing, armedSettings.fromApp ? "Rendering video" : "DAW bounce detected - rendering video from live audio");

    std::unique_lock<std::mutex> lock(queueMutex);
    queueSpaceAvailable.wait(lock, [this]
    {
        return audioQueue.size() < maxQueuedChunks || !active.load() || cancelRequested.load();
    });

    if (!active.load() || cancelRequested.load())
        return;

    audioQueue.push_back(std::move(chunk));
    lock.unlock();
    queueReady.notify_one();
}

void VideoExporter::finishInput()
{
    inputEnded.store(true);
    queueReady.notify_all();
}

void VideoExporter::requestCancel()
{
    cancelRequested.store(true);
    inputEnded.store(true);
    queueReady.notify_all();
    queueSpaceAvailable.notify_all();
}

void VideoExporter::cancelExport()
{
    requestCancel();
    if (exportThread.joinable())
        exportThread.join();
}

VideoExporter::ExportProgress VideoExporter::getProgress() const
{
    ExportProgress result;
    result.progress = progressValue.load();
    result.state = state.load();
    result.isComplete = result.state == State::complete;
    result.hasError = result.state == State::error;
    result.renderedSeconds = renderedSeconds.load();
    result.renderedFrames = renderedFrameCount.load();

    std::lock_guard<std::mutex> lock(statusMutex);
    result.statusText = statusMessage;
    result.errorText = errorMessage;
    result.outputPath = currentOutputPath;
    result.encoder = encoderInUse.isNotEmpty() ? describeEncoder(encoderInUse) : juce::String();
    return result;
}

void VideoExporter::exportThreadEntry()
{
    bool started = false;
    bool succeeded = true;
    int64_t capturedAudioFrames = 0;
    int captureSampleRate = (int)std::lround(armedSampleRate);
    double captureTimelineStart = 0.0;
    juce::File tempVideo;
    juce::File tempWav;
    std::unique_ptr<juce::FileOutputStream> wavStream;
    std::vector<uint8_t> frameBuffer;

    for (;;)
    {
        AudioChunk chunk;
        {
            std::unique_lock<std::mutex> lock(queueMutex);

            if (!started)
            {
                queueReady.wait(lock, [this]
                {
                    return !audioQueue.empty() || cancelRequested.load();
                });
            }
            else if (audioQueue.empty() && !inputEnded.load() && !cancelRequested.load())
            {
                const bool receivedMore = queueReady.wait_for(
                    lock, std::chrono::milliseconds(endOfBounceTimeoutMs), [this]
                    {
                        return !audioQueue.empty() || inputEnded.load() || cancelRequested.load();
                    });
                if (!receivedMore)
                    inputEnded.store(true);
            }

            if (cancelRequested.load())
                break;

            if (audioQueue.empty())
            {
                if (started && inputEnded.load())
                    break;
                continue;
            }

            chunk = std::move(audioQueue.front());
            audioQueue.pop_front();
        }
        queueSpaceAvailable.notify_all();

        if (!started)
        {
            captureSampleRate = chunk.sampleRate > 0 ? chunk.sampleRate : captureSampleRate;
            captureTimelineStart = std::isfinite(chunk.timelineStart) ? chunk.timelineStart : 0.0;
            if (!beginLiveExport(chunk, tempVideo, tempWav, wavStream))
            {
                succeeded = false;
                break;
            }
            frameBuffer.resize((size_t)armedSettings.width * (size_t)armedSettings.height * 4);
            started = true;
        }

        if (!processChunk(chunk, *wavStream, capturedAudioFrames, captureSampleRate,
                          captureTimelineStart, frameBuffer))
        {
            succeeded = false;
            break;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (spareSampleBuffers.size() < maxQueuedChunks + 2)
                spareSampleBuffers.push_back(std::move(chunk.stereoSamples));
        }
    }

    if (cancelRequested.load())
    {
        if (wavStream != nullptr)
            wavStream.reset();
        closeEncoder();
        tempVideo.deleteFile();
        tempWav.deleteFile();
        clearQueue();
        active.store(false);
        progressValue.store(0.0f);
        setStatus(State::idle, "Export disarmed");
        return;
    }

    if (started && succeeded)
    {
        setStatus(State::finalizing, armedSettings.fromApp ? "Finishing video and attaching the audio..."
                                                           : "Finishing video and attaching the bounced audio...");
        progressValue.store(0.92f);

        wavStream->flush();
        wavStream->setPosition(0);
        writeWavHeader(*wavStream, captureSampleRate, 2, capturedAudioFrames);
        wavStream->flush();
        wavStream.reset();

        succeeded = finishLiveExport(capturedAudioFrames, captureSampleRate, tempVideo, tempWav);
    }

    if (!started && succeeded)
        setStatus(State::idle, "Export disarmed");

    if (!succeeded)
    {
        wavStream.reset();
        closeEncoder();
    }

    tempVideo.deleteFile();
    tempWav.deleteFile();
    clearQueue();
    active.store(false);

    if (succeeded && started)
    {
        progressValue.store(1.0f);
        setStatus(State::complete, "Video export complete");
    }
}

bool VideoExporter::beginLiveExport(const AudioChunk& firstChunk,
                                    juce::File& tempVideo,
                                    juce::File& tempWav,
                                    std::unique_ptr<juce::FileOutputStream>& wavStream)
{
    juce::File finalFile(armedSettings.outputPath);
    auto parent = finalFile.getParentDirectory();
    if (!parent.isDirectory() && !parent.createDirectory())
    {
        fail("Could not create the export folder: " + parent.getFullPathName());
        return false;
    }

    const auto stem = finalFile.getFileNameWithoutExtension() + "_lyricvst_tmp";
    tempVideo = parent.getNonexistentChildFile(stem, armedSettings.alpha != ExportSettings::Alpha::none ? ".mov" : ".mp4", false);
    tempWav = parent.getNonexistentChildFile(stem, ".wav", false);

    ExportSettings encoderSettings = armedSettings;
    encoderSettings.outputPath = tempVideo.getFullPathName();
    if (!openEncoder(encoderSettings) || !writeHeader())
    {
        fail(armedSettings.alpha != ExportSettings::Alpha::none ? "Could not start the ProRes 4444 encoder" : "Could not start the H.264 video encoder");
        closeEncoder();
        return false;
    }

    wavStream = std::make_unique<juce::FileOutputStream>(tempWav);
    if (wavStream->failedToOpen())
    {
        fail("Could not create the temporary audio stream");
        wavStream.reset();
        closeEncoder();
        return false;
    }

    writeWavHeader(*wavStream, firstChunk.sampleRate, 2, 0);
    setStatus(State::capturing, armedSettings.fromApp ? "Rendering video" : "DAW bounce detected - rendering video from live audio");
    return true;
}

bool VideoExporter::processChunk(const AudioChunk& chunk,
                                 juce::FileOutputStream& wavStream,
                                 int64_t& capturedAudioFrames,
                                 int& captureSampleRate,
                                 double captureTimelineStart,
                                 std::vector<uint8_t>& frameBuffer)
{
    if (!writeAudioChunk(wavStream, chunk, pcmScratch))
    {
        fail("Could not write the bounced audio stream");
        return false;
    }

    capturedAudioFrames += chunk.numSamples;
    scratchLeft.resize((size_t)chunk.numSamples);
    scratchRight.resize((size_t)chunk.numSamples);
    for (int i = 0; i < chunk.numSamples; ++i)
    {
        scratchLeft[(size_t)i] = chunk.stereoSamples[(size_t)i * 2];
        scratchRight[(size_t)i] = chunk.stereoSamples[(size_t)i * 2 + 1];
    }
    // Audio analysis for visualizers only while one is shown (not bypassed).
    if (PresetBlend::showsVisualizers(chunk.params))
        visualFeed.process(scratchLeft.data(), scratchRight.data(), chunk.numSamples);
    const double capturedDuration = (double)capturedAudioFrames / (double)captureSampleRate;

    while (!cancelRequested.load()
           && (double)renderedFrameCount.load() / (double)armedSettings.fps < capturedDuration)
    {
        const int64_t frameIndex = renderedFrameCount.load();
        const double localTime = (double)frameIndex / (double)armedSettings.fps;
        const double timelineTime = captureTimelineStart + localTime;

        renderFrameToBuffer(frameBuffer.data(), armedSettings.width, armedSettings.height,
                            timelineTime, armedEvents, chunk.params,
                            chunk.bass, chunk.mid, chunk.treble,
                            armedSettings.renderThreads, chunk);

        if (!encodeAndWriteFrame(frameBuffer.data(), armedSettings.width, armedSettings.height))
        {
            fail("The H.264 encoder stopped while writing a frame");
            return false;
        }

        renderedFrameCount.store(frameIndex + 1);
        renderedSeconds.store(localTime);
    }

    const auto clock = [](double seconds)
    {
        const int whole = (int)seconds;
        return juce::String(whole / 60) + ":" + juce::String(whole % 60).paddedLeft('0', 2);
    };
    if (armedSettings.fromApp && armedSettings.expectedSeconds > 0.0)
    {
        // The song's length is known: real progress up to the finishing stage.
        progressValue.store((float)juce::jlimit(0.0, 0.92, 0.92 * capturedDuration / armedSettings.expectedSeconds));
        setStatus(State::capturing, "Rendering " + clock(renderedSeconds.load()) + " of " + clock(armedSettings.expectedSeconds)
                                    + "  |  " + juce::String(renderedFrameCount.load()) + " frames");
    }
    else
        setStatus(State::capturing, "Rendering with DAW - " + clock(renderedSeconds.load()) + "  |  "
                                    + juce::String(renderedFrameCount.load()) + " frames");
    return !cancelRequested.load();
}

bool VideoExporter::finishLiveExport(int64_t capturedAudioFrames,
                                     int captureSampleRate,
                                     const juce::File& tempVideo,
                                     const juce::File& tempWav)
{
    if (!encodeAndWriteFrame(nullptr, 0, 0))
    {
        fail("Could not flush the final video frames");
        closeEncoder();
        return false;
    }
    closeEncoder();

    const double duration = captureSampleRate > 0
        ? (double)capturedAudioFrames / (double)captureSampleRate : 0.0;

    if (!bindAudioWithFfmpeg(tempVideo.getFullPathName(), tempWav.getFullPathName(),
                             armedSettings.outputPath, duration))
    {
        fail(armedSettings.fromApp ? "Video rendered, but FFmpeg could not attach the audio"
                                   : "Video rendered, but FFmpeg could not attach the bounced audio");
        return false;
    }

    return true;
}

namespace
{
std::mutex& hardwareCandidatesMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::optional<juce::StringArray>& hardwareCandidatesOverride()
{
    static std::optional<juce::StringArray> names;
    return names;
}

// Options for each encoder: the CPU encoder favours speed; the GPU encoders
// use their balanced quality presets at the chosen bitrate.
void configureEncoder(AVCodecContext* context, const juce::String& name)
{
    if (name == "libx264")
    {
        av_opt_set(context->priv_data, "preset", "fast", 0);
        av_opt_set(context->priv_data, "tune", "zerolatency", 0);
    }
    else if (name == "prores_ks")
    {
        av_opt_set(context->priv_data, "profile", "4444", 0);
        av_opt_set(context->priv_data, "vendor", "apl0", 0);
        av_opt_set(context->priv_data, "alpha_bits", "16", 0);
    }
    else if (name == "h264_nvenc")
    {
        av_opt_set(context->priv_data, "preset", "p4", 0);
        av_opt_set(context->priv_data, "tune", "hq", 0);
        av_opt_set(context->priv_data, "rc", "vbr", 0);
    }
    else if (name == "h264_amf")
    {
        av_opt_set(context->priv_data, "usage", "transcoding", 0);
        av_opt_set(context->priv_data, "quality", "balanced", 0);
    }
}

// Whether this machine can open the encoder (a GPU encoder fails without its
// hardware or driver).
bool encoderOpens(const juce::String& name)
{
    const AVCodec* codec = avcodec_find_encoder_by_name(name.toRawUTF8());
    if (codec == nullptr) return false;
    AVCodecContext* context = avcodec_alloc_context3(codec);
    if (context == nullptr) return false;
    context->width = 640;
    context->height = 360;
    context->pix_fmt = AV_PIX_FMT_YUV420P;
    context->time_base = { 1, 30 };
    context->framerate = { 30, 1 };
    context->bit_rate = 2000000;
    configureEncoder(context, name);
    const bool opened = avcodec_open2(context, codec, nullptr) >= 0;
    avcodec_free_context(&context);
    return opened;
}

std::shared_future<juce::String>& hardwareProbe()
{
    static std::shared_future<juce::String> probe = std::async(std::launch::async, []
    {
        for (const auto& name : VideoExporter::hardwareEncoderCandidates())
            if (encoderOpens(name)) return name;
        return juce::String();
    }).share();
    return probe;
}
}

juce::StringArray VideoExporter::hardwareEncoderCandidates()
{
    {
        const std::lock_guard<std::mutex> lock(hardwareCandidatesMutex());
        if (hardwareCandidatesOverride()) return *hardwareCandidatesOverride();
    }
   #if JUCE_WINDOWS
    return { "h264_nvenc", "h264_amf" };
   #else
    return {};
   #endif
}

void VideoExporter::setHardwareEncoderCandidatesForTesting(const juce::StringArray& names)
{
    const std::lock_guard<std::mutex> lock(hardwareCandidatesMutex());
    hardwareCandidatesOverride() = names;
}

juce::String VideoExporter::findHardwareEncoder()
{
    return hardwareProbe().get();
}

bool VideoExporter::hardwareProbeFinished()
{
    return hardwareProbe().wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

juce::String VideoExporter::describeEncoder(const juce::String& codecName)
{
    if (codecName == "h264_nvenc") return "NVIDIA NVENC (GPU)";
    if (codecName == "h264_amf") return "AMD AMF (GPU)";
    if (codecName == "h264_videotoolbox") return "Apple VideoToolbox (GPU)";
    if (codecName == "libx264") return "x264 (CPU)";
    return codecName;
}

bool VideoExporter::openEncoder(const ExportSettings& settings)
{
    // Transparent exports are ProRes 4444 (YUVA 4:4:4:4, 10-bit): H.264 has no alpha.
    if (settings.alpha != ExportSettings::Alpha::none)
        return openEncoderWith(avcodec_find_encoder_by_name("prores_ks"), settings);

    // The GPU encoder when asked for and present; x264 when it is not, or
    // when it fails to start (a busy GPU, an unsupported size).
    if (settings.hardwareEncoding)
        if (const auto name = findHardwareEncoder(); name.isNotEmpty())
        {
            if (openEncoderWith(avcodec_find_encoder_by_name(name.toRawUTF8()), settings))
                return true;
            closeEncoder();
        }
    return openEncoderWith(avcodec_find_encoder(AV_CODEC_ID_H264), settings);
}

bool VideoExporter::openEncoderWith(const AVCodec* codec, const ExportSettings& settings)
{
    encoderFrameCount = 0;
    headerWritten = false;
    if (codec == nullptr)
        return false;

    avformat_alloc_output_context2(&formatContext, nullptr, nullptr,
                                   settings.outputPath.toRawUTF8());
    if (formatContext == nullptr)
        return false;

    videoStream = avformat_new_stream(formatContext, codec);
    if (videoStream == nullptr)
        return false;

    codecContext = avcodec_alloc_context3(codec);
    if (codecContext == nullptr)
        return false;

    const bool transparent = settings.alpha != ExportSettings::Alpha::none;
    encoderPixelFormat = transparent ? AV_PIX_FMT_YUVA444P10LE : AV_PIX_FMT_YUV420P;
    codecContext->codec_id = codec->id;
    codecContext->codec_type = AVMEDIA_TYPE_VIDEO;
    codecContext->pix_fmt = encoderPixelFormat;
    codecContext->width = settings.width;
    codecContext->height = settings.height;
    codecContext->bit_rate = settings.bitrate;
    codecContext->time_base = { 1, settings.fps };
    codecContext->framerate = { settings.fps, 1 };
    codecContext->gop_size = settings.fps;
    codecContext->max_b_frames = 0;
    codecContext->thread_count = 0;
    codecContext->thread_type = FF_THREAD_SLICE;

    configureEncoder(codecContext, codec->name);

    if (formatContext->oformat->flags & AVFMT_GLOBALHEADER)
        codecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (avcodec_open2(codecContext, codec, nullptr) < 0)
        return false;

    if (avcodec_parameters_from_context(videoStream->codecpar, codecContext) < 0)
        return false;
    videoStream->time_base = codecContext->time_base;

    swsContext = sws_getContext(settings.width, settings.height, AV_PIX_FMT_BGRA,
                                settings.width, settings.height, encoderPixelFormat,
                                transparent ? SWS_BICUBIC | SWS_ACCURATE_RND : SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (swsContext == nullptr)
        return false;

    frame = av_frame_alloc();
    if (frame == nullptr)
        return false;
    frame->format = encoderPixelFormat;
    frame->width = settings.width;
    frame->height = settings.height;
    if (av_frame_get_buffer(frame, 0) < 0)
        return false;

    packet = av_packet_alloc();
    if (packet == nullptr)
        return false;
    const std::lock_guard<std::mutex> lock(statusMutex);
    encoderInUse = codec->name;
    return true;
}

bool VideoExporter::writeHeader()
{
    if (formatContext == nullptr)
        return false;

    if (!(formatContext->oformat->flags & AVFMT_NOFILE)
        && avio_open(&formatContext->pb, formatContext->url, AVIO_FLAG_WRITE) < 0)
        return false;

    headerWritten = avformat_write_header(formatContext, nullptr) >= 0;
    return headerWritten;
}

bool VideoExporter::encodeAndWriteFrame(const uint8_t* pixels, int width, int height)
{
    if (codecContext == nullptr || formatContext == nullptr)
        return false;

    if (pixels == nullptr)
    {
        if (avcodec_send_frame(codecContext, nullptr) < 0)
            return false;
        while (avcodec_receive_packet(codecContext, packet) >= 0)
        {
            av_packet_rescale_ts(packet, codecContext->time_base, videoStream->time_base);
            packet->stream_index = videoStream->index;
            if (av_interleaved_write_frame(formatContext, packet) < 0)
                return false;
            av_packet_unref(packet);
        }
        return true;
    }

    if (av_frame_make_writable(frame) < 0)
        return false;

    const uint8_t* srcSlice[1] = { pixels };
    int srcStride[1] = { width * 4 };
    sws_scale(swsContext, srcSlice, srcStride, 0, height, frame->data, frame->linesize);
    frame->pts = encoderFrameCount++;

    if (avcodec_send_frame(codecContext, frame) < 0)
        return false;

    while (avcodec_receive_packet(codecContext, packet) >= 0)
    {
        av_packet_rescale_ts(packet, codecContext->time_base, videoStream->time_base);
        packet->stream_index = videoStream->index;
        if (av_interleaved_write_frame(formatContext, packet) < 0)
            return false;
        av_packet_unref(packet);
    }
    return true;
}

void VideoExporter::closeEncoder()
{
    if (formatContext != nullptr)
    {
        if (headerWritten)
            av_write_trailer(formatContext);
        if (!(formatContext->oformat->flags & AVFMT_NOFILE) && formatContext->pb != nullptr)
            avio_closep(&formatContext->pb);
        avformat_free_context(formatContext);
        formatContext = nullptr;
    }

    if (codecContext != nullptr)
        avcodec_free_context(&codecContext);
    if (swsContext != nullptr)
    {
        sws_freeContext(swsContext);
        swsContext = nullptr;
    }
    if (frame != nullptr)
        av_frame_free(&frame);
    if (packet != nullptr)
        av_packet_free(&packet);

    videoStream = nullptr;
    headerWritten = false;
}

void VideoExporter::writeWavHeader(juce::OutputStream& out, int sampleRate,
                                   int channels, int64_t sampleFrames)
{
    const int bitsPerSample = 16;
    const int64_t dataSize64 = sampleFrames * channels * (bitsPerSample / 8);
    const uint32_t dataSize = (uint32_t)juce::jlimit<int64_t>(0, 0xffffffffLL, dataSize64);

    auto writeLE16 = [&out](uint16_t value)
    {
        out.writeByte((char)(value & 0xff));
        out.writeByte((char)((value >> 8) & 0xff));
    };
    auto writeLE32 = [&out](uint32_t value)
    {
        out.writeByte((char)(value & 0xff));
        out.writeByte((char)((value >> 8) & 0xff));
        out.writeByte((char)((value >> 16) & 0xff));
        out.writeByte((char)((value >> 24) & 0xff));
    };

    out.write("RIFF", 4);
    writeLE32(36u + dataSize);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    writeLE32(16);
    writeLE16(1);
    writeLE16((uint16_t)channels);
    writeLE32((uint32_t)sampleRate);
    writeLE32((uint32_t)(sampleRate * channels * bitsPerSample / 8));
    writeLE16((uint16_t)(channels * bitsPerSample / 8));
    writeLE16(bitsPerSample);
    out.write("data", 4);
    writeLE32(dataSize);
}

bool VideoExporter::writeAudioChunk(juce::OutputStream& out, const AudioChunk& chunk,
                                    std::vector<int16_t>& pcm)
{
    pcm.resize(chunk.stereoSamples.size());
    for (size_t i = 0; i < chunk.stereoSamples.size(); ++i)
    {
        const float sample = juce::jlimit(-1.0f, 1.0f, chunk.stereoSamples[i]);
        pcm[i] = (int16_t)std::lround(sample * 32767.0f);
    }
    return out.write(pcm.data(), pcm.size() * sizeof(int16_t));
}

bool VideoExporter::bindAudioWithFfmpeg(const juce::String& videoPath,
                                        const juce::String& wavPath,
                                        const juce::String& outputPath,
                                        double durationSeconds)
{
    // The ffmpeg shipped with the plug-in or app (both builds bundle one),
    // then the usual install locations, then whatever the PATH finds.
   #if JUCE_WINDOWS
    const juce::String executableName = "ffmpeg.exe";
   #else
    const juce::String executableName = "ffmpeg";
   #endif
    juce::String ffmpegPath = executableName;
    const auto pluginFolder = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    // Beside the binary (Windows), or in the bundle's Contents/Helpers (Mac).
    const juce::StringArray candidates = { pluginFolder.getChildFile(executableName).getFullPathName(),
                                           pluginFolder.getSiblingFile("Helpers").getChildFile(executableName).getFullPathName(),
                                           "/opt/homebrew/bin/ffmpeg",
                                           "/usr/local/bin/ffmpeg",
                                           "/usr/bin/ffmpeg" };
    for (const auto& candidate : candidates)
    {
        if (juce::File(candidate).existsAsFile())
        {
            ffmpegPath = candidate;
            break;
        }
    }

    juce::StringArray args = {
        ffmpegPath, "-y",
        "-i", videoPath,
        "-i", wavPath,
        "-map", "0:v:0",
        "-map", "1:a:0",
        "-c:v", "copy",
        "-c:a", "aac",
        "-b:a", "192k",
        "-shortest",
        "-progress", "pipe:1",
        "-nostats",
        outputPath
    };

    juce::ChildProcess process;
    if (!process.start(args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
        return false;

    const double totalUs = durationSeconds * 1000000.0;
    juce::String accumulated;
    auto parseOutput = [&]
    {
        char buffer[2048];
        for (;;)
        {
            const int count = process.readProcessOutput(buffer, (int)sizeof(buffer) - 1);
            if (count <= 0)
                break;
            buffer[count] = 0;
            accumulated += juce::String(buffer);
        }

        for (;;)
        {
            const int newline = accumulated.indexOfChar('\n');
            if (newline < 0)
                break;
            const auto line = accumulated.substring(0, newline).trim();
            accumulated = accumulated.substring(newline + 1);
            if (line.startsWith("out_time_us=") && totalUs > 0.0)
            {
                const double fraction = line.substring(12).getDoubleValue() / totalUs;
                progressValue.store((float)juce::jlimit(0.92, 0.99, 0.92 + fraction * 0.07));
            }
        }
    };

    while (!process.waitForProcessToFinish(50))
    {
        parseOutput();
        if (cancelRequested.load())
        {
            process.kill();
            return false;
        }
    }
    parseOutput();

    return process.getExitCode() == 0 && juce::File(outputPath).existsAsFile();
}

void VideoExporter::renderFrameToBuffer(uint8_t* buffer, int width, int height,
                                        double timelineSeconds,
                                        const std::vector<LyricEvent>& events,
                                        const LookParams& crtParams,
                                        float bass, float mid, float treble,
                                        int maxThreads, const AudioChunk& chunk)
{
    const int activeIndex = activeEventAt(timelineSeconds);

    juce::String text; // audioLAB never draws words.
    if (Edition::lyrics && activeIndex >= 0 && activeIndex < (int)events.size())
        text = events[(size_t)activeIndex].text;

    // Previous/next cue details depend only on the active cue.
    if (activeIndex != contextIndex)
    {
        contextIndex = activeIndex;
        contextForIndex = LyricRenderContext::atTime(events, timelineSeconds, activeIndex);
    }
    auto context = contextForIndex;
    if (context.timed)
    {
        context.elapsed = timelineSeconds - events[(size_t)activeIndex].startTime;
        context.timelineTime = timelineSeconds;
    }
    context.timelineTime = timelineSeconds;
    context.applyDrops(armedDrops, timelineSeconds);
    {
        context.audio = PresetBlend::showsVisualizers(crtParams) ? visualFeed.snapshot() : nullptr;
    }
    if (chunk.hasBeat)
    {
        // The frame's beat, from the block that completes it.
        context.beat = chunk.ppqStart + (timelineSeconds - chunk.timelineStart) * chunk.bpm / 60.0;
        context.beatValid = true;
    }

    if (frameImage.getWidth() != width || frameImage.getHeight() != height)
        frameImage = juce::Image(juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
    else
        frameImage.clear(frameImage.getBounds());
    {
        juce::Graphics graphics(frameImage);
        FrameRenderer::render(graphics, width, height, timelineSeconds,
                                         text, crtParams, bass, mid, treble,
                                         1.0f, maxThreads, true, context);
    }

    juce::Image::BitmapData bitmap(frameImage, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < height; ++y)
        std::memcpy(buffer + (size_t)y * (size_t)width * 4,
                    bitmap.getLinePointer(y), (size_t)width * 4);

    if (armedSettings.alpha != ExportSettings::Alpha::none)
    {
        // The frame is BGRA, opaque. Make its alpha and store it straight (not
        // premultiplied), the way ProRes 4444 carries it.
        AlphaMatte::Settings matte;
        matte.mode = armedSettings.alpha == ExportSettings::Alpha::key ? AlphaMatte::Mode::key : AlphaMatte::Mode::light;
        AlphaMatte::Background background;
        if (matte.mode == AlphaMatte::Mode::key)
            background = AlphaMatte::estimateBackground(width, height, [&](int x, int y, float& r, float& g, float& b)
            {
                const uint8_t* p = buffer + ((size_t)y * (size_t)width + (size_t)x) * 4;
                b = p[0] / 255.0f; g = p[1] / 255.0f; r = p[2] / 255.0f;
            });
        for (size_t i = 0, count = (size_t)width * (size_t)height; i < count; ++i)
        {
            uint8_t* p = buffer + i * 4;
            const auto straight = AlphaMatte::unpremultiply(AlphaMatte::apply(matte, background, p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f));
            p[0] = (uint8_t)std::lround(straight.b * 255.0f);
            p[1] = (uint8_t)std::lround(straight.g * 255.0f);
            p[2] = (uint8_t)std::lround(straight.r * 255.0f);
            p[3] = (uint8_t)std::lround(straight.a * 255.0f);
        }
    }
}

int VideoExporter::activeEventAt(double timelineSeconds)
{
    if (timelineSeconds < lastActiveQueryTime)
    {
        eventCursor = 0; // Time went backwards: rescan from the start.
        eligibleMaximum = -1;
    }
    lastActiveQueryTime = timelineSeconds;
    while (eventCursor < eventsByStart.size()
           && timelineSeconds >= armedEvents[(size_t)eventsByStart[eventCursor]].startTime)
        eligibleMaximum = juce::jmax(eligibleMaximum, eventsByStart[eventCursor++]);
    return eligibleMaximum;
}

void VideoExporter::setStatus(State newState, const juce::String& message)
{
    state.store(newState);
    std::lock_guard<std::mutex> lock(statusMutex);
    statusMessage = message;
}

void VideoExporter::fail(const juce::String& message)
{
    {
        std::lock_guard<std::mutex> lock(statusMutex);
        errorMessage = message;
        statusMessage = message;
    }
    state.store(State::error);
    progressValue.store(0.0f);
    active.store(false);
    queueReady.notify_all();
    queueSpaceAvailable.notify_all();
}

void VideoExporter::clearQueue()
{
    std::lock_guard<std::mutex> lock(queueMutex);
    audioQueue.clear();
    queueSpaceAvailable.notify_all();
}
