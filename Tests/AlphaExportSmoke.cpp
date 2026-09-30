// Transparent export: a DAW-style offline bounce exported as ProRes 4444 with
// an alpha channel (.mov), in both matte styles. Checks the file's codec and
// pixel format, that the audio is attached, and that decoded frames really
// carry alpha: transparent where the picture is empty, opaque on the lyric.
#include "../Source/PluginProcessor.h"
#include <cmath>
#include <iostream>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
}

namespace
{
struct Probe { bool video = false, audio = false; juce::String codec, pixelFormat; };

Probe probe(const juce::File& file)
{
    Probe info;
    AVFormatContext* context = nullptr;
    if (avformat_open_input(&context, file.getFullPathName().toRawUTF8(), nullptr, nullptr) < 0) return info;
    if (avformat_find_stream_info(context, nullptr) >= 0)
        for (unsigned i = 0; i < context->nb_streams; ++i)
        {
            const auto* parameters = context->streams[i]->codecpar;
            if (parameters->codec_type == AVMEDIA_TYPE_VIDEO)
            {
                info.video = true;
                info.codec = avcodec_get_name(parameters->codec_id);
                info.pixelFormat = av_get_pix_fmt_name((AVPixelFormat)parameters->format);
            }
            if (parameters->codec_type == AVMEDIA_TYPE_AUDIO) info.audio = true;
        }
    avformat_close_input(&context);
    return info;
}

juce::File ffmpegTool()
{
    for (const auto* candidate : { "/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg", "/usr/bin/ffmpeg" })
        if (juce::File(candidate).existsAsFile()) return juce::File(candidate);
    return juce::File("ffmpeg");
}

// Frame `n` decoded to RGBA, through ffmpeg.
juce::Image decodeFrame(const juce::File& file, int n)
{
    juce::ChildProcess decoder;
    if (!decoder.start(juce::StringArray { ffmpegTool().getFullPathName(), "-v", "error", "-i", file.getFullPathName(),
                                           "-vf", "select=eq(n\\," + juce::String(n) + ")", "-frames:v", "1",
                                           "-pix_fmt", "rgba", "-f", "image2pipe", "-vcodec", "png", "pipe:1" },
                       juce::ChildProcess::wantStdOut))
        return {};
    juce::MemoryOutputStream data;
    char chunk[4096];
    for (int bytes; (bytes = decoder.readProcessOutput(chunk, sizeof(chunk))) > 0;) data.write(chunk, (size_t)bytes);
    decoder.waitForProcessToFinish(10000);
    return juce::ImageFileFormat::loadFrom(data.getData(), data.getDataSize());
}

int runOnce(VideoExporter::ExportSettings::Alpha alpha, const char* label)
{
    LyricVSTAudioProcessor processor;
    constexpr double sampleRate = 44100.0;
    constexpr int blockSize = 512;
    processor.prepareToPlay(sampleRate, blockSize);
    auto& lyrics = processor.getLyricManager();
    lyrics.addEvent(-1, "ALPHA");
    lyrics.updateTiming(0, 0.0);
    if (auto* size = processor.getAPVTS().getParameter("text_size"))
        size->setValueNotifyingHost(size->convertTo0to1(150.0f));

    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("lyricvst-alpha-smoke");
    folder.createDirectory();
    auto output = folder.getNonexistentChildFile(juce::String("alpha_") + label, ".mov", false);

    VideoExporter::ExportSettings settings;
    settings.width = 320;
    settings.height = 180;
    settings.fps = 10;
    settings.renderThreads = 2;
    settings.alpha = alpha;
    settings.outputPath = output.getFullPathName();
    if (!processor.armDawExport(settings, processor.getCurrentLook())) { std::cerr << label << ": could not arm the exporter\n"; return 1; }

    juce::AudioBuffer<float> audio(2, blockSize);
    juce::MidiBuffer midi;
    processor.setNonRealtime(true);
    double phase = 0.0;
    for (int block = 0; block < 44; ++block)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float v = (float)(std::sin(phase) * 0.15);
            phase += juce::MathConstants<double>::twoPi * 110.0 / sampleRate;
            audio.setSample(0, i, v);
            audio.setSample(1, i, v);
        }
        processor.processBlock(audio, midi);
    }
    processor.setNonRealtime(false);
    processor.processBlock(audio, midi);
    for (int attempt = 0; attempt < 600 && processor.isExporting(); ++attempt) juce::Thread::sleep(50);

    const auto progress = processor.getExportProgress();
    if (progress.state != VideoExporter::State::complete || !output.existsAsFile())
    {
        std::cerr << label << ": export failed: " << progress.errorText << "\n";
        return 2;
    }

    const auto info = probe(output);
    std::cout << label << ": " << info.codec << " " << info.pixelFormat << " audio=" << info.audio << " size=" << output.getSize() << "\n";
    if (!info.video || info.codec != "prores" || !info.pixelFormat.startsWith("yuva")) { std::cerr << label << ": not ProRes with alpha\n"; return 3; }
    if (!info.audio) { std::cerr << label << ": the audio was not attached\n"; return 4; }

    const auto frame = decodeFrame(output, 4);
    if (!frame.isValid() || !frame.hasAlphaChannel()) { std::cerr << label << ": decoded frame has no alpha\n"; return 5; }
    int transparent = 0, opaque = 0, maxAlpha = 0;
    for (int y = 0; y < frame.getHeight(); ++y)
        for (int x = 0; x < frame.getWidth(); ++x)
        {
            const auto a = frame.getPixelAt(x, y).getAlpha();
            transparent += a < 8;
            opaque += a > 100;
            maxAlpha = juce::jmax(maxAlpha, (int)a);
        }
    std::cout << label << ": transparent pixels " << transparent << ", solid pixels " << opaque << ", max alpha " << maxAlpha << "\n";
    if (transparent < frame.getWidth() * frame.getHeight() / 2) { std::cerr << label << ": the background is not transparent\n"; return 6; }
    if (opaque < 30) { std::cerr << label << ": the lyric is not opaque\n"; return 7; }
    const auto corner = frame.getPixelAt(2, 2);
    if (corner.getAlpha() > 8) { std::cerr << label << ": the corner is not transparent\n"; return 8; }
    if (auto png = folder.getChildFile(juce::String("frame_") + label + ".png"); true)
    {
        png.deleteFile();
        juce::FileOutputStream stream(png);
        juce::PNGImageFormat().writeImageToStream(frame, stream);
    }
    output.deleteFile();
    return 0;
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    if (const int code = runOnce(VideoExporter::ExportSettings::Alpha::light, "light")) return code;
    if (const int code = runOnce(VideoExporter::ExportSettings::Alpha::key, "key")) return 10 + code;
    std::cout << "Transparent export verified\n";
    return 0;
}
