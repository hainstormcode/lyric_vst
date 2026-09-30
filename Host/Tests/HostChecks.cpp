// Checks for the host core (After Effects / DaVinci Resolve plug-ins): scripts,
// the alpha matte, audio reactivity, seeking, pixel layouts and project
// import, through the same C API the host plug-ins use. Built for both
// editions (LyricVSTHostChecks, AudioLabHostChecks).
//   HostChecks [output-folder]   also writes PNGs of a few frames there.
#include "../Core/HostApi.h"
#include "../Core/ScriptParser.h"
#include "../../Source/AppEngine.h"
#include "../../Source/AppProject.h"
#include "../../Source/PluginProcessor.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
void require(bool condition, const juce::String& description)
{
    if (!condition) throw std::runtime_error(description.toStdString());
}

struct Frame
{
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    uint8_t alpha(int x, int y) const { return rgba[((size_t)y * (size_t)w + (size_t)x) * 4 + 3]; }
    int coveredPixels(int minimumAlpha = 16) const
    {
        int n = 0;
        for (size_t i = 3; i < rgba.size(); i += 4) n += rgba[i] >= minimumAlpha;
        return n;
    }
    double meanAlpha() const
    {
        double sum = 0;
        for (size_t i = 3; i < rgba.size(); i += 4) sum += rgba[i];
        return sum / (double)(rgba.size() / 4);
    }
    bool premultiplied() const
    {
        for (size_t i = 0; i < rgba.size(); i += 4)
            if (rgba[i] > rgba[i + 3] + 1 || rgba[i + 1] > rgba[i + 3] + 1 || rgba[i + 2] > rgba[i + 3] + 1) return false;
        return true;
    }
};

Frame render(LvhSession* session, double time, int matte, int w = 480, int h = 270, bool manual = false,
             float bass = 0, float mid = 0, float treble = 0, float audioOffset = 0)
{
    Frame frame;
    frame.w = w; frame.h = h;
    frame.rgba.assign((size_t)w * (size_t)h * 4, 0);
    LvhRender r;
    lvh_render_defaults(&r);
    r.time = time; r.width = w; r.height = h; r.layout = LVH_RGBA8;
    r.pixels = frame.rgba.data(); r.rowBytes = (ptrdiff_t)w * 4;
    r.matte = matte;
    r.manualBands = manual ? 1 : 0; r.bass = bass; r.mid = mid; r.treble = treble;
    r.audioOffset = audioOffset;
    require(lvh_render(session, &r) == 1, "lvh_render failed");
    return frame;
}

void savePng(const Frame& frame, const juce::File& file)
{
    juce::Image image(juce::Image::ARGB, frame.w, frame.h, true);
    for (int y = 0; y < frame.h; ++y)
        for (int x = 0; x < frame.w; ++x)
        {
            const auto* p = &frame.rgba[((size_t)y * (size_t)frame.w + (size_t)x) * 4];
            image.setPixelAt(x, y, juce::Colour(juce::PixelARGB(p[3], p[0], p[1], p[2])));
        }
    file.deleteFile();
    juce::PNGImageFormat png;
    juce::FileOutputStream out(file);
    png.writeImageToStream(image, out);
}

// A song with a kick every half second and a bright chord between.
juce::File writeSong(const juce::File& file, double seconds)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(new juce::FileOutputStream(file), 44100.0, 2, 16, {}, 0));
    require(writer != nullptr, "could not write the test song");
    const int length = (int)(seconds * 44100.0);
    juce::AudioBuffer<float> audio(2, length);
    for (int i = 0; i < length; ++i)
    {
        const double t = i / 44100.0;
        const double inBeat = std::fmod(t, 1.0);
        // Silence from 2 s to 3 s: the visuals must fall quiet.
        const bool quiet = t >= 2.0 && t < 3.0;
        const float kick = (!quiet && inBeat < 0.12) ? 0.8f * (float)std::sin(juce::MathConstants<double>::twoPi * 55.0 * t) : 0.0f;
        const float hats = (!quiet && inBeat > 0.5 && inBeat < 0.56) ? 0.4f * (float)std::sin(juce::MathConstants<double>::twoPi * 9000.0 * t) : 0.0f;
        audio.setSample(0, i, kick + hats);
        audio.setSample(1, i, kick + hats);
    }
    writer->writeFromAudioSampleBuffer(audio, 0, length);
    return file;
}

void scriptChecks()
{
    using namespace Host;
    const auto lrc = ScriptParser::parse("[ar:x]\n[offset:+500]\n[00:01.00]First line\n[00:03.50]<00:03.60>Second line\n[00:05.00]\n");
    require(lrc.size() == 3, "LRC cue count");
    require(std::abs(lrc[0].start - 0.5) < 1e-6 && lrc[0].text == "First line", "LRC offset and text");
    require(lrc[1].text == "Second line", "LRC enhanced tags stripped");
    require(lrc[2].text.isEmpty(), "LRC empty line clears");

    const auto srt = ScriptParser::parse("1\n00:00:01,000 --> 00:00:02,500\nHello <i>there</i>\nfriend\n\n2\n00:00:02,500 --> 00:00:04,000\nNext\n");
    require(srt.size() == 3, "SRT: two cues and a clear at the end");
    require(srt[0].text == "Hello there friend" && std::abs(srt[0].start - 1.0) < 1e-6, "SRT cue 1");
    require(srt[1].text == "Next" && std::abs(srt[1].start - 2.5) < 1e-6, "SRT back-to-back cue is not cleared between");
    require(srt[2].text.isEmpty() && std::abs(srt[2].start - 4.0) < 1e-6, "SRT clears at the end");

    const auto plain = ScriptParser::parse("one\ntwo\n\nthree", 2.0);
    require(plain.size() == 3 && std::abs(plain[2].start - 6.0) < 1e-6, "plain lines, blank line is a pause");
}
}

int main(int argc, char** argv)
{
    try
    {
        juce::ScopedJuceInitialiser_GUI juceInit;
        const bool lyrics = lvh_edition() == 0;
        const juce::File out = argc > 1 ? juce::File(argv[1]) : juce::File();
        if (out != juce::File()) out.createDirectory();
        const auto scratch = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("lyricvst-host-checks");
        scratch.deleteRecursively();
        scratch.createDirectory();

        scriptChecks();

        require(lvh_preset_count() >= 3, "factory presets present");
        require(juce::String(lvh_preset_menu()).contains("|"), "preset menu");
        std::cout << lvh_product_name() << ": " << lvh_preset_count() << " presets\n";

        auto* s = lvh_create();
        // A script: two lines (for lyricVST; audioLAB keeps the frame text-free).
        require(lvh_set_script(s, "[00:00.50]HELLO WORLD\n[00:02.00]SECOND LINE\n", 3.0) == 1, "script accepted");

        // --- Alpha -------------------------------------------------------------
        // Find a preset that is light on a dark background: any of the first few.
        for (int preset : { 0, 1, 2 })
        {
            lvh_use_preset(s, preset);
            lvh_set_control(s, "text_size", 120.0f);
            const auto opaque = render(s, 1.0, LVH_MATTE_OPAQUE);
            require(opaque.meanAlpha() > 254.9, "opaque matte is opaque everywhere");
            const auto light = render(s, 1.0, LVH_MATTE_LIGHT);
            require(light.premultiplied(), "light matte output is premultiplied");
            const auto key = render(s, 1.0, LVH_MATTE_KEY);
            require(key.premultiplied(), "key matte output is premultiplied");
            std::cout << "  preset " << preset << " coverage: light " << light.coveredPixels() * 100 / (light.w * light.h)
                      << "%, key " << key.coveredPixels() * 100 / (key.w * key.h) << "%\n";
            require(light.coveredPixels() < light.w * light.h, "light matte leaves some of the frame transparent");
            if (out != juce::File())
            {
                savePng(light, out.getChildFile("preset" + juce::String(preset) + "-light.png"));
                savePng(key, out.getChildFile("preset" + juce::String(preset) + "-key.png"));
                savePng(opaque, out.getChildFile("preset" + juce::String(preset) + "-opaque.png"));
            }
        }
        lvh_use_preset(s, 0);
        lvh_clear_overrides(s);
        require(lvh_set_control(s, "no_such_control", 1.0f) == 0, "unknown control id reported");
        require(lvh_set_control(s, "glow", 0.5f) == 1, "known control id accepted");

        // --- Determinism and seeking (a host renders frames in any order) ----------
        const auto a = render(s, 1.25, LVH_MATTE_LIGHT);
        render(s, 4.0, LVH_MATTE_LIGHT);
        const auto b = render(s, 1.25, LVH_MATTE_LIGHT);
        require(a.rgba == b.rgba, "a frame renders the same after visiting another time");

        // --- Text appears and changes with the script (lyricVST) -------------------
        if (lyrics)
        {
            lvh_clear_overrides(s);
            lvh_set_control(s, "text_size", 100.0f);
            const auto before = render(s, 0.2, LVH_MATTE_LIGHT, 480, 270, true);
            const auto first = render(s, 1.0, LVH_MATTE_LIGHT, 480, 270, true);
            const auto second = render(s, 2.6, LVH_MATTE_LIGHT, 480, 270, true);
            require(first.coveredPixels() > before.coveredPixels() + 50, "the first line appears at its cue");
            require(first.rgba != second.rgba, "the second line replaces the first");
            // The script offset moves the cues.
            LvhRender r; lvh_render_defaults(&r);
            Frame shifted; shifted.w = 480; shifted.h = 270; shifted.rgba.assign(480 * 270 * 4, 0);
            r.time = 0.2; r.scriptOffset = 0.8f; r.width = 480; r.height = 270; r.pixels = shifted.rgba.data(); r.rowBytes = 480 * 4;
            r.manualBands = 1;
            require(lvh_render(s, &r) == 1, "render with script offset");
            require(shifted.coveredPixels() > before.coveredPixels() + 50, "a script offset brings the cue forward");
        }

        // --- Audio reactivity --------------------------------------------------------
        const auto song = writeSong(scratch.getChildFile("song.wav"), 6.0);
        char errorBuffer[512] = {};
        require(lvh_set_audio_file(s, song.getFullPathName().toRawUTF8(), errorBuffer, sizeof(errorBuffer)) == 1, "song loads");
        require(lvh_has_audio(s) == 1 && std::abs(lvh_audio_seconds(s) - 6.0) < 0.05, "song length");
        require(lvh_set_audio_file(s, scratch.getChildFile("missing.wav").getFullPathName().toRawUTF8(), errorBuffer, sizeof(errorBuffer)) == 0
                && juce::String(errorBuffer).isNotEmpty(), "a missing song is reported");
        lvh_set_audio_file(s, song.getFullPathName().toRawUTF8(), errorBuffer, sizeof(errorBuffer));

        lvh_clear_overrides(s);
        lvh_set_control(s, "glow", 1.0f);
        lvh_set_control(s, "text_size", 100.0f);
        lvh_set_control(s, "sensitivity", 3.0f);
        lvh_set_control(s, "bass_sens", 3.0f);
        lvh_set_control(s, "sp_amount", 1.0f); // audioLAB draws nothing else.
        const auto onKick = render(s, 1.03, LVH_MATTE_OPAQUE);      // a kick is sounding
        const auto quiet = render(s, 2.5, LVH_MATTE_OPAQUE);        // silence
        const auto manualLoud = render(s, 2.5, LVH_MATTE_OPAQUE, 480, 270, true, 1.0f, 0.5f, 0.5f);
        const auto manualQuiet = render(s, 2.5, LVH_MATTE_OPAQUE, 480, 270, true, 0.0f, 0.0f, 0.0f);
        require(onKick.rgba != quiet.rgba, "the picture follows the song (kick vs silence)");
        require(manualLoud.rgba != manualQuiet.rgba, "manual band levels drive the picture when there is no song");
        const auto late = render(s, 1.03, LVH_MATTE_OPAQUE, 480, 270, false, 0, 0, 0, 0.5f);
        require(late.rgba != onKick.rgba, "the audio offset moves the song against the picture");
        if (out != juce::File())
        {
            savePng(onKick, out.getChildFile("audio-kick.png"));
            savePng(quiet, out.getChildFile("audio-quiet.png"));
        }

        // The visualizers draw from the song's real samples, not the band levels:
        // the spectrum must differ between a kick and silence with no band help.
        {
            lvh_clear_overrides(s);
            lvh_set_control(s, "sp_amount", 1.0f);
            lvh_set_control(s, "text_size", 30.0f);
            const auto loud = render(s, 1.03, LVH_MATTE_LIGHT);
            const auto silent = render(s, 2.5, LVH_MATTE_LIGHT);
            require(loud.coveredPixels() > silent.coveredPixels() + 100, "the spectrum draws the song (kick) and falls quiet in silence");
            if (out != juce::File()) { savePng(loud, out.getChildFile("spectrum-kick.png")); savePng(silent, out.getChildFile("spectrum-quiet.png")); }
            // Seeking back and forth gives the same spectrum each time.
            const auto again = render(s, 1.03, LVH_MATTE_LIGHT);
            require(again.rgba == loud.rgba, "the spectrum is repeatable across seeks");
        }

        // --- Pixel layouts -------------------------------------------------------------
        {
            LvhRender r; lvh_render_defaults(&r);
            const int w = 64, h = 36;
            r.time = 1.0; r.width = w; r.height = h; r.matte = LVH_MATTE_LIGHT;
            std::vector<uint8_t> rgba((size_t)w * h * 4), argb((size_t)w * h * 4);
            std::vector<uint16_t> deep((size_t)w * h * 4);
            std::vector<float> flt((size_t)w * h * 4), fltArgb((size_t)w * h * 4);
            r.layout = LVH_RGBA8; r.pixels = rgba.data(); r.rowBytes = w * 4; require(lvh_render(s, &r) == 1, "rgba8");
            r.layout = LVH_ARGB8; r.pixels = argb.data(); require(lvh_render(s, &r) == 1, "argb8");
            r.layout = LVH_ARGB16_AE; r.pixels = deep.data(); r.rowBytes = w * 8; require(lvh_render(s, &r) == 1, "argb16");
            r.layout = LVH_RGBA_F32; r.pixels = flt.data(); r.rowBytes = w * 16; require(lvh_render(s, &r) == 1, "rgba f32");
            r.layout = LVH_ARGB_F32; r.pixels = fltArgb.data(); require(lvh_render(s, &r) == 1, "argb f32");
            for (size_t i = 0; i < (size_t)w * h; ++i)
            {
                require(argb[i * 4] == rgba[i * 4 + 3] && argb[i * 4 + 1] == rgba[i * 4], "ARGB8 is RGBA8 reordered");
                require(deep[i * 4] <= 32768, "16-bit alpha is at most 32768");
                require(std::abs(deep[i * 4] / 32768.0 - rgba[i * 4 + 3] / 255.0) < 0.01, "16-bit alpha agrees with 8-bit");
                require(std::abs(flt[i * 4 + 3] - rgba[i * 4 + 3] / 255.0f) < 0.005f, "float alpha agrees with 8-bit");
                require(fltArgb[i * 4] == flt[i * 4 + 3], "float ARGB is float RGBA reordered");
            }
        }

        // --- Audio from the host (no file) and a WAV cache ---------------------------------
        {
            auto* t = lvh_create();
            std::vector<float> samples(44100 * 2);
            for (size_t i = 0; i < samples.size() / 2; ++i)
                samples[i * 2] = samples[i * 2 + 1] = 0.5f * std::sin(6.2831853f * 80.0f * (float)i / 44100.0f);
            require(lvh_set_audio_pcm(t, samples.data(), 44100, 2, 44100.0) == 1 && lvh_has_audio(t) == 1, "PCM from the host");
            const auto cache = scratch.getChildFile("cache.wav");
            require(lvh_save_audio_wav(t, cache.getFullPathName().toRawUTF8()) == 1 && cache.getSize() > 100000, "WAV cache written");
            auto* u = lvh_create();
            require(lvh_set_audio_file(u, cache.getFullPathName().toRawUTF8(), errorBuffer, sizeof(errorBuffer)) == 1
                    && std::abs(lvh_audio_seconds(u) - 1.0) < 0.01, "WAV cache reads back");
            lvh_destroy(t); lvh_destroy(u);
        }

        // --- A project from the app -----------------------------------------------------
        {
            LyricVSTAudioProcessor processor;
            AppEngine engine(processor);
            processor.prepareToPlay(44100.0, 512);
            if (lyrics)
            {
                processor.getLyricManager().setLyrics("PROJECT LINE");
                processor.getLyricManager().setTimings({ 0.0 });
            }
            const auto project = scratch.getChildFile("song" + AppProject::fileExtension());
            require(AppProject::save(project, processor, engine).wasOk(), "project saved");

            char blob[1];
            const long size = lvh_script_blob_from_file(project.getFullPathName().toRawUTF8(), nullptr, 0, errorBuffer, sizeof(errorBuffer));
            (void)blob;
            require(size > 0, "project blob");
            std::vector<char> text((size_t)size + 1);
            require(lvh_script_blob_from_file(project.getFullPathName().toRawUTF8(), text.data(), size + 1, errorBuffer, sizeof(errorBuffer)) == size, "blob copies");
            auto* p = lvh_create();
            require(lvh_set_script(p, text.data(), 3.0) == 1, "project blob accepted");
            const auto frame = render(p, 0.5, LVH_MATTE_LIGHT, 480, 270, true);
            require(frame.premultiplied(), "project renders");
            if (lyrics) require(frame.coveredPixels() > 50, "the project's line shows");
            lvh_destroy(p);

            // The other product's project is refused with an explanation.
            auto other = juce::XmlDocument::parse(project);
            other->setAttribute("product", lyrics ? "audioLAB" : "lyricVST");
            const auto wrong = scratch.getChildFile("other" + AppProject::fileExtension());
            other->writeTo(wrong);
            require(lvh_script_blob_from_file(wrong.getFullPathName().toRawUTF8(), nullptr, 0, errorBuffer, sizeof(errorBuffer)) < 0
                    && juce::String(errorBuffer).contains("plug-in"), "another product's project is refused");
            engine.cancelExport();
        }

        // --- The shared-session cache --------------------------------------------------------
        require(lvh_cache_acquire("a") == lvh_cache_acquire("a"), "cache returns the same session");
        require(lvh_cache_acquire("a") != lvh_cache_acquire("b"), "cache keys differ");

        lvh_destroy(s);
        std::cout << "Host checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
