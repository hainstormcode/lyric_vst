#include "HostSession.h"
#include "../../Source/AppEngine.h"
#include "../../Source/AppProject.h"
#include "../../Source/Edition.h"
#include "../../Source/FrameRenderer.h"
#include "../../Source/LookControls.h"
#include "../../Source/PluginProcessor.h"
#include "../../Source/PresetBlend.h"
#include "../../Source/PresetManager.h"
#include <cmath>

namespace Host
{
namespace
{
std::mutex renderMutex; // One frame at a time: the renderer shares caches and its row pool.
const juce::String projectMarker = "#lyricvst-host:project\n";

const std::vector<VisualPreset>& factoryPresets()
{
    static const auto presets = PresetManager::getBuiltInPresets();
    return presets;
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float smooth(float e0, float e1, float x)
{
    if (e1 <= e0) return x >= e1 ? 1.0f : 0.0f;
    const float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
}

void ensureRuntime()
{
    static std::once_flag once;
    std::call_once(once, []
    {
        AppMode::setStandalone(false);
        // Kept for the life of the host process and never destroyed: tearing
        // JUCE down from a static destructor while the host exits is how a
        // plug-in crashes its host on quit.
        new juce::ScopedJuceInitialiser_GUI();
    });
}

// --- AudioTrack --------------------------------------------------------------

void AudioTrack::set(juce::AudioBuffer<float>&& audio, double sampleRateHz)
{
    pcm = std::move(audio);
    rate = sampleRateHz;
    envelope.clear();
    feedReady = false;
    if (pcm.getNumSamples() == 0 || rate <= 0.0) { pcm.setSize(0, 0); rate = 0.0; return; }
    if (pcm.getNumChannels() == 1) // The analyser and meters expect stereo.
    {
        pcm.setSize(2, pcm.getNumSamples(), true);
        pcm.copyFrom(1, 0, pcm, 0, 0, pcm.getNumSamples());
    }

    AudioAnalyzer analyzer;
    juce::dsp::ProcessSpec spec { rate, (juce::uint32)blockSize, 2 };
    analyzer.prepare(spec);
    const int total = pcm.getNumSamples();
    envelope.reserve((size_t)(total / blockSize + 1));
    juce::AudioBuffer<float> block(2, blockSize);
    for (int start = 0; start < total; start += blockSize)
    {
        const int count = juce::jmin(blockSize, total - start);
        block.clear();
        for (int channel = 0; channel < 2; ++channel)
            block.copyFrom(channel, 0, pcm, channel, start, count);
        analyzer.process(block);
        envelope.push_back({ analyzer.getBassLevel(), analyzer.getMidLevel(), analyzer.getTrebleLevel() });
    }
    feed.prepare(rate);
    feedPosition = 0;
    feedReady = true;
}

Bands AudioTrack::bandsAt(double time) const
{
    if (envelope.empty() || time < 0.0) return {};
    const auto index = (size_t)(time * rate / blockSize);
    if (index >= envelope.size()) return {};
    return envelope[index];
}

std::shared_ptr<const AudioVisualFrame> AudioTrack::visualsAt(double time)
{
    if (!feedReady) return nullptr;
    const int64_t total = pcm.getNumSamples();
    const int64_t target = juce::jlimit<int64_t>(0, total, (int64_t)std::llround(juce::jmax(0.0, time) * rate));
    const bool forward = target >= feedPosition && target - feedPosition <= (int64_t)rate;
    if (!forward)
    {
        // A seek: start the scope, meters and waveform columns afresh from the
        // ten seconds before this moment.
        feed.reset();
        feed.prepare(rate);
        feedPosition = juce::jmax<int64_t>(0, target - (int64_t)(10.0 * rate));
    }
    const auto* left = pcm.getReadPointer(0);
    const auto* right = pcm.getReadPointer(1);
    while (feedPosition < target)
    {
        const int count = (int)juce::jmin<int64_t>(4096, target - feedPosition);
        feed.process(left + feedPosition, right + feedPosition, count);
        feedPosition += count;
    }
    return feed.snapshot();
}

// --- Session -----------------------------------------------------------------

Session::Session()
{
    ensureRuntime();
    usePreset(0);
}

Session::~Session() = default;

juce::StringArray Session::presetNames()
{
    juce::StringArray names;
    for (const auto& preset : factoryPresets()) names.add(preset.name);
    return names;
}

void Session::usePreset(int index)
{
    const std::lock_guard<std::mutex> guard(lock);
    const auto& presets = factoryPresets();
    if (presets.empty()) return;
    presetLook = presets[(size_t)juce::jlimit(0, (int)presets.size() - 1, index)].look;
    fromProject = false;
    bank.reset();
    blendLane.clear();
}

bool Session::setControl(const juce::String& id, float value)
{
    for (const auto& control : lookControls)
        if (id == control.id)
        {
            const std::lock_guard<std::mutex> guard(lock);
            overrides[id] = juce::jlimit(control.minimum, control.maximum, value);
            return true;
        }
    return false;
}

bool Session::scaleControl(const juce::String& id, float factor)
{
    for (const auto& control : lookControls)
        if (id == control.id)
        {
            const std::lock_guard<std::mutex> guard(lock);
            if (std::abs(factor - 1.0f) < 1.0e-4f) scales.erase(id); else scales[id] = factor;
            return true;
        }
    return false;
}

void Session::clearOverrides()
{
    const std::lock_guard<std::mutex> guard(lock);
    overrides.clear();
    scales.clear();
}

void Session::setCues(const std::vector<ScriptCue>& cues)
{
    events.clear();
    for (size_t i = 0; i < cues.size(); ++i)
    {
        LyricEvent event;
        event.text = cues[i].text;
        event.startTime = cues[i].start;
        event.duration = i + 1 < cues.size() ? cues[i + 1].start - cues[i].start : 4.0;
        event.index = (int)i;
        events.push_back(event);
    }
    drops.clear();
}

bool Session::loadProjectXml(const juce::String& xml, juce::String& error)
{
    const auto root = juce::XmlDocument::parse(xml);
    if (root == nullptr || !root->hasTagName("HainstormProject"))
    {
        error = juce::String("That is not a ") + Edition::productName + " project.";
        return false;
    }
    const auto product = root->getStringAttribute("product");
    if (product != Edition::productName)
    {
        error = "That is a " + product + " project. Use the " + product + " plug-in for it.";
        return false;
    }
    juce::MemoryBlock state;
    if (const auto* stateXml = root->getChildByName("PluginState");
        stateXml == nullptr || !state.fromBase64Encoding(stateXml->getAllSubText().trim()))
    {
        error = "The project is damaged: its data could not be read.";
        return false;
    }

    // The project's own engine, used once to read what the project holds.
    LyricVSTAudioProcessor processor;
    processor.setStateInformation(state.getData(), (int)state.getSize());
    processor.applyPendingContentEdit();

    projectLook = processor.getRawLook();
    bank = processor.getBlendBank();
    if (bank != nullptr && bank->slots.size() < 2) bank.reset();
    blendLane = processor.getLyricManager().getBlendLane();
    if (auto* blend = processor.getAPVTS().getRawParameterValue("preset_blend")) blendParameter = blend->load();
    events = processor.getLyricManager().getEvents();
    drops = processor.getLyricManager().getDrops();
    fromProject = true;

    songPath = {};
    if (const auto* session = root->getChildByName("Session"))
    {
        const auto song = AppEngine::findSong(juce::ValueTree::fromXml(*session), juce::File());
        if (song != juce::File()) songPath = song.getFullPathName();
    }
    return true;
}

bool Session::setScript(const juce::String& text, double plainSecondsPerLine, juce::String& error)
{
    const std::lock_guard<std::mutex> guard(lock);
    if (text.startsWith(projectMarker))
        return loadProjectXml(text.substring(projectMarker.length()), error);
    setCues(ScriptParser::parse(text, plainSecondsPerLine));
    // A plain script is not a project: its look, snapshots and song go.
    fromProject = false;
    bank.reset();
    blendLane.clear();
    songPath = {};
    return true;
}

juce::String Session::scriptBlobFromFile(const juce::File& file, juce::String& error)
{
    if (!file.existsAsFile()) { error = "Could not find " + file.getFullPathName(); return {}; }
    const auto text = file.loadFileAsString();
    if (file.hasFileExtension(AppProject::fileExtension()) || text.trimStart().startsWith("<?xml") || text.trimStart().startsWith("<HainstormProject"))
    {
        const auto root = juce::XmlDocument::parse(text);
        if (root == nullptr || !root->hasTagName("HainstormProject"))
        {
            error = file.getFileName() + " is not a " + Edition::productName + " project.";
            return {};
        }
        if (root->getStringAttribute("product") != Edition::productName)
        {
            error = file.getFileName() + " is a " + root->getStringAttribute("product") + " project. Use the "
                  + root->getStringAttribute("product") + " plug-in for it.";
            return {};
        }
        // Song paths in a project are relative to it; resolve now so the blob
        // travels with a host project.
        auto copy = *root;
        if (auto* session = copy.getChildByName("Session"))
        {
            const auto song = AppEngine::findSong(juce::ValueTree::fromXml(*session), file);
            if (song != juce::File())
                session->setAttribute("audio", song.getFullPathName());
        }
        return projectMarker + copy.toString();
    }
    if (text.trim().isEmpty()) { error = file.getFileName() + " is empty."; return {}; }
    return text;
}

bool Session::setAudioFile(const juce::File& file, juce::String& error)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        error = "Could not read " + file.getFileName() + " as audio.";
        return false;
    }
    juce::AudioBuffer<float> pcm((int)juce::jmin<unsigned int>(reader->numChannels, 2u), (int)reader->lengthInSamples);
    reader->read(&pcm, 0, (int)reader->lengthInSamples, 0, true, pcm.getNumChannels() > 1);
    setAudio(std::move(pcm), reader->sampleRate);
    return true;
}

void Session::setAudio(juce::AudioBuffer<float>&& pcm, double rate)
{
    const std::lock_guard<std::mutex> guard(lock);
    track.set(std::move(pcm), rate);
}

bool Session::saveWav(const juce::File& file) const
{
    if (track.empty()) return false;
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wav.createWriterFor(new juce::FileOutputStream(file), track.sampleRate(), 2, 16, {}, 0));
    if (writer == nullptr) return false;
    return writer->writeFromAudioSampleBuffer(track.audio(), 0, track.audio().getNumSamples());
}

int Session::activeEvent(double time) const
{
    // The last cue in script order that has started (LyricManager's rule).
    int active = -1;
    for (int i = 0; i < (int)events.size(); ++i)
        if (events[(size_t)i].startTime >= 0.0 && time >= events[(size_t)i].startTime)
            active = i;
    return active;
}

LookParams Session::lookAt(double time) const
{
    LookParams look = fromProject ? projectLook : presetLook;
    for (const auto& control : lookControls)
    {
        if (const auto scaled = scales.find(control.id); scaled != scales.end())
            control.ref(look) = juce::jlimit(control.minimum, control.maximum, control.get(look) * scaled->second);
        if (const auto found = overrides.find(control.id); found != overrides.end())
            control.ref(look) = found->second;
    }
    if (fromProject && bank != nullptr)
    {
        look.blendBank = bank;
        look.blendPosition = blendLane.empty() ? blendParameter
                                               : juce::jlimit(0.0f, 1.0f, blendLaneValueAt(blendLane, time));
    }
    return look;
}

bool Session::render(const LvhRender& r)
{
    if (r.width <= 0 || r.height <= 0 || r.pixels == nullptr) return false;
    const std::lock_guard<std::mutex> sessionGuard(lock);
    const std::lock_guard<std::mutex> renderGuard(renderMutex);

    const double scriptTime = r.time + r.scriptOffset;
    const double audioTime = r.time - r.audioOffset;
    const auto look = lookAt(scriptTime);

    Bands bands;
    if (r.manualBands) bands = { r.bass, r.mid, r.treble };
    else bands = track.bandsAt(audioTime);

    const int active = activeEvent(scriptTime);
    juce::String text;
    if (Edition::lyrics && active >= 0) text = events[(size_t)active].text;

    auto context = LyricRenderContext::atTime(events, scriptTime, active);
    context.timelineTime = scriptTime;
    context.applyDrops(drops, scriptTime);
    if (PresetBlend::showsVisualizers(look))
        context.audio = track.empty() ? nullptr : track.visualsAt(audioTime);

    if (frame.getWidth() != r.width || frame.getHeight() != r.height)
        frame = juce::Image(juce::Image::ARGB, r.width, r.height, true, juce::SoftwareImageType());
    else
        frame.clear(frame.getBounds());
    {
        juce::Graphics graphics(frame);
        FrameRenderer::render(graphics, r.width, r.height, scriptTime, text, look,
                              bands.bass, bands.mid, bands.treble,
                              juce::jlimit(0.05f, 1.0f, r.quality), 0, true, context);
    }

    // The matte and the host's pixel layout.
    juce::Image::BitmapData bitmap(frame, juce::Image::BitmapData::readOnly);
    const auto colourAt = [&](int x, int y, float& cr, float& cg, float& cb)
    {
        const auto* p = reinterpret_cast<const juce::PixelARGB*>(bitmap.getLinePointer(y) + (size_t)x * (size_t)bitmap.pixelStride);
        cr = p->getRed() / 255.0f; cg = p->getGreen() / 255.0f; cb = p->getBlue() / 255.0f;
    };

    float bgR = 0, bgG = 0, bgB = 0;
    if (r.matte == LVH_MATTE_KEY)
    {
        // The background is what the four corners show.
        const int patch = juce::jmax(1, juce::jmin(8, juce::jmin(r.width, r.height) / 4));
        int count = 0;
        for (int corner = 0; corner < 4; ++corner)
            for (int j = 0; j < patch; ++j)
                for (int i = 0; i < patch; ++i)
                {
                    const int x = (corner & 1) ? r.width - 1 - i : i;
                    const int y = (corner & 2) ? r.height - 1 - j : j;
                    float cr, cg, cb; colourAt(x, y, cr, cg, cb);
                    bgR += cr; bgG += cg; bgB += cb; ++count;
                }
        bgR /= (float)count; bgG /= (float)count; bgB /= (float)count;
    }

    const float threshold = clamp01(r.matteThreshold);
    const float softness = clamp01(r.matteSoftness);
    const float gain = juce::jmax(0.0f, r.matteGain);

    for (int y = 0; y < r.height; ++y)
    {
        auto* row = static_cast<uint8_t*>(r.pixels) + (ptrdiff_t)y * r.rowBytes;
        for (int x = 0; x < r.width; ++x)
        {
            float cr, cg, cb; colourAt(x, y, cr, cg, cb);
            float alpha = 1.0f, pr = cr, pg = cg, pb = cb; // Premultiplied result.
            if (r.matte == LVH_MATTE_LIGHT)
            {
                const float peak = juce::jmax(cr, cg, cb);
                alpha = clamp01((peak - threshold) / juce::jmax(1.0e-4f, 1.0f - threshold) * gain);
                const float scale = peak > 1.0e-5f ? alpha / peak : 0.0f;
                pr = cr * scale; pg = cg * scale; pb = cb * scale;
            }
            else if (r.matte == LVH_MATTE_KEY)
            {
                const float distance = juce::jmax(std::abs(cr - bgR), std::abs(cg - bgG), std::abs(cb - bgB));
                alpha = clamp01(smooth(threshold, threshold + softness + 1.0e-4f, distance) * gain);
                pr = cr * alpha; pg = cg * alpha; pb = cb * alpha;
            }

            switch (r.layout)
            {
                case LVH_RGBA8:
                case LVH_ARGB8:
                {
                    auto* p = row + (size_t)x * 4;
                    const auto q = [](float v) { return (uint8_t)std::lround(clamp01(v) * 255.0f); };
                    if (r.layout == LVH_RGBA8) { p[0] = q(pr); p[1] = q(pg); p[2] = q(pb); p[3] = q(alpha); }
                    else { p[0] = q(alpha); p[1] = q(pr); p[2] = q(pg); p[3] = q(pb); }
                    break;
                }
                case LVH_ARGB16_AE:
                {
                    auto* p = reinterpret_cast<uint16_t*>(row) + (size_t)x * 4;
                    const auto q = [](float v) { return (uint16_t)std::lround(clamp01(v) * 32768.0f); };
                    p[0] = q(alpha); p[1] = q(pr); p[2] = q(pg); p[3] = q(pb);
                    break;
                }
                case LVH_RGBA_F32:
                {
                    auto* p = reinterpret_cast<float*>(row) + (size_t)x * 4;
                    p[0] = pr; p[1] = pg; p[2] = pb; p[3] = alpha;
                    break;
                }
                case LVH_ARGB_F32:
                {
                    auto* p = reinterpret_cast<float*>(row) + (size_t)x * 4;
                    p[0] = alpha; p[1] = pr; p[2] = pg; p[3] = pb;
                    break;
                }
                default: return false;
            }
        }
    }
    return true;
}
}
