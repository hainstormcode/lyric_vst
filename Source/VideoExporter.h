#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "LyricManager.h"
#include "LookParams.h"
#include "LyricRenderContext.h"
#include "AudioVisual.h"
#include "AlphaMatte.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

class VideoExporter
{
public:
    struct ExportSettings
    {
        int width = 1920;
        int height = 1080;
        int fps = 30;
        int bitrate = 20000000;
        int renderThreads = 0; // 0 = use all available cores
        juce::String outputPath;
        // Encode on the GPU (NVIDIA NVENC, AMD AMF) when the machine has a
        // supported encoder; otherwise, or if it fails to start, x264 on the CPU.
        bool hardwareEncoding = false;
        // A transparent background: ProRes 4444 with an alpha channel in a .mov
        // (the only alpha H.264 containers lack; editors and compositors all
        // read it). See AlphaMatte.h for the two ways alpha is made.
        enum class Alpha { none, light, key };
        Alpha alpha = Alpha::none;
        // Rendered by the lyricVST / audioLAB app from its audio file instead
        // of a DAW bounce: the song's length is known, so progress is real.
        bool fromApp = false;
        double expectedSeconds = 0.0;
    };

    enum class State
    {
        idle,
        armed,
        capturing,
        finalizing,
        complete,
        error
    };

    struct ExportProgress
    {
        float progress = 0.0f; // negative means indeterminate
        juce::String statusText;
        State state = State::idle;
        bool isComplete = false;
        bool hasError = false;
        juce::String errorText;
        juce::String outputPath;
        double renderedSeconds = 0.0;
        int64_t renderedFrames = 0;
        juce::String encoder; // The H.264 encoder in use, e.g. "NVIDIA NVENC (GPU)".
    };

    VideoExporter();
    ~VideoExporter();

    // Arms one export. The first offline process block supplied by the host
    // starts the video; the worker finishes it after the offline bounce ends.
    bool armExport(const ExportSettings& settings,
                   const LyricManager& lyricManager,
                   const LookParams& initialParams,
                   double sampleRate);

    // Called by AudioProcessor::processBlock. During an offline bounce the
    // bounded queue deliberately applies back-pressure, allowing the DAW's
    // render to take as long as the video renderer needs without caching a
    // separate real-time playback first.
    void processAudioBlock(const juce::AudioBuffer<float>& buffer,
                           double timelineStartSeconds,
                           bool isOfflineRender,
                           float bass, float mid, float treble,
                           const LookParams& params,
                           double ppqStart = std::numeric_limits<double>::quiet_NaN(),
                           double bpm = 0.0);

    // The app's render has sent its last block: finish now instead of
    // waiting to see whether a DAW bounce continues.
    void finishInput();
    void cancelExport();
    void requestCancel();

    // GPU H.264 encoders this build can try, in order of preference (NVIDIA
    // NVENC, then AMD AMF, on Windows; none elsewhere).
    static juce::StringArray hardwareEncoderCandidates();
    // The first candidate this machine can open ("" if none). The first call
    // starts a background probe; hardwareProbeFinished says when it is known.
    static juce::String findHardwareEncoder();
    static bool hardwareProbeFinished();
    static juce::String describeEncoder(const juce::String& codecName);
    // Tests: probe these encoders instead (call before any probe).
    static void setHardwareEncoderCandidatesForTesting(const juce::StringArray& names);
    bool isActive() const { return active.load(); }
    bool isExporting() const { return active.load(); }
    ExportProgress getProgress() const;

private:
    struct AudioChunk
    {
        std::vector<float> stereoSamples;
        int numSamples = 0;
        int sampleRate = 44100;
        double timelineStart = 0.0;
        float bass = 0.0f;
        float mid = 0.0f;
        float treble = 0.0f;
        LookParams params;
        double ppqStart = 0.0, bpm = 0.0; // Musical time at timelineStart (if known).
        bool hasBeat = false;
    };

    static constexpr size_t maxQueuedChunks = 6;
    static constexpr int endOfBounceTimeoutMs = 1500;

    std::atomic<bool> active{false};
    std::atomic<bool> cancelRequested{false};
    std::atomic<bool> inputEnded{false};
    std::atomic<State> state{State::idle};
    std::atomic<float> progressValue{0.0f};
    std::atomic<double> renderedSeconds{0.0};
    std::atomic<int64_t> renderedFrameCount{0};

    mutable std::mutex statusMutex;
    juce::String statusMessage;
    juce::String errorMessage;
    juce::String currentOutputPath;

    std::thread exportThread;
    std::mutex queueMutex;
    std::condition_variable queueReady;
    std::condition_variable queueSpaceAvailable;
    std::deque<AudioChunk> audioQueue;

    ExportSettings armedSettings;
    AVPixelFormat encoderPixelFormat = AV_PIX_FMT_YUV420P;
    std::vector<LyricEvent> armedEvents;
    std::vector<DropMarker> armedDrops;
    LookParams armedInitialParams;
    double armedSampleRate = 44100.0;

    AVFormatContext* formatContext = nullptr;
    AVCodecContext* codecContext = nullptr;
    AVStream* videoStream = nullptr;
    SwsContext* swsContext = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    int64_t encoderFrameCount = 0;
    bool headerWritten = false;

    void exportThreadEntry();
    bool beginLiveExport(const AudioChunk& firstChunk,
                         juce::File& tempVideo,
                         juce::File& tempWav,
                         std::unique_ptr<juce::FileOutputStream>& wavStream);
    bool processChunk(const AudioChunk& chunk,
                      juce::FileOutputStream& wavStream,
                      int64_t& capturedAudioFrames,
                      int& captureSampleRate,
                      double captureTimelineStart,
                      std::vector<uint8_t>& frameBuffer);
    bool finishLiveExport(int64_t capturedAudioFrames,
                          int captureSampleRate,
                          const juce::File& tempVideo,
                          const juce::File& tempWav);

    bool openEncoder(const ExportSettings& settings);
    bool openEncoderWith(const AVCodec* codec, const ExportSettings& settings);
    juce::String encoderInUse;
    bool writeHeader();
    bool encodeAndWriteFrame(const uint8_t* pixels, int width, int height);
    void closeEncoder();

    static void writeWavHeader(juce::OutputStream& out, int sampleRate,
                               int channels, int64_t sampleFrames);
    static bool writeAudioChunk(juce::OutputStream& out, const AudioChunk& chunk,
                                std::vector<int16_t>& pcm);
    bool bindAudioWithFfmpeg(const juce::String& videoPath,
                             const juce::String& wavPath,
                             const juce::String& outputPath,
                             double durationSeconds);

    void renderFrameToBuffer(uint8_t* buffer, int width, int height,
                             double timelineSeconds,
                             const std::vector<LyricEvent>& events,
                             const LookParams& crtParams,
                             float bass, float mid, float treble,
                             int maxThreads, const AudioChunk& chunk);

    // Visualization audio, fed from the bounced blocks in order.
    AudioVisualFeed visualFeed;
    std::vector<float> scratchLeft, scratchRight;
    // Worker-thread scratch, reused for every chunk/frame of an export.
    std::vector<int16_t> pcmScratch;
    juce::Image frameImage;
    // Sample buffers handed back by the worker for the audio thread to reuse
    // (guarded by queueMutex), so offline blocks do not allocate.
    std::vector<std::vector<float>> spareSampleBuffers;

    // Export time only moves forward: the active cue (last eligible event in
    // script order) is found incrementally over events sorted by start time,
    // and the cue's render context is rebuilt only when the cue changes.
    std::vector<int> eventsByStart;
    size_t eventCursor = 0;
    int eligibleMaximum = -1;
    double lastActiveQueryTime = 0.0;
    int contextIndex = -2;
    LyricRenderContext contextForIndex;
    int activeEventAt(double timelineSeconds);

    void setStatus(State newState, const juce::String& message);
    void fail(const juce::String& message);
    void clearQueue();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VideoExporter)
};
