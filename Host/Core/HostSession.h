#pragma once

#include "HostApi.h"
#include "ScriptParser.h"
#include "../../Source/AudioVisual.h"
#include "../../Source/LookParams.h"
#include "../../Source/LyricManager.h"
#include <map>
#include <memory>
#include <mutex>

namespace Host
{
struct Bands { float bass = 0.0f, mid = 0.0f, treble = 0.0f; };

// A song held in memory, with what the visuals need from it at any time: the
// analyser's band levels (one set per block, found once) and the recent audio
// for the scope, spectrum and meters (fed in order; seeking re-primes it).
class AudioTrack
{
public:
    void set(juce::AudioBuffer<float>&& pcm, double rate);
    bool empty() const { return pcm.getNumSamples() == 0; }
    double seconds() const { return rate > 0.0 ? pcm.getNumSamples() / rate : 0.0; }
    double sampleRate() const { return rate; }
    const juce::AudioBuffer<float>& audio() const { return pcm; }
    Bands bandsAt(double time) const;
    std::shared_ptr<const AudioVisualFrame> visualsAt(double time);

    static constexpr int blockSize = 512;

private:
    juce::AudioBuffer<float> pcm;
    double rate = 0.0;
    std::vector<Bands> envelope;   // After each block.
    AudioVisualFeed feed;
    int64_t feedPosition = 0;
    bool feedReady = false;
};

class Session
{
public:
    Session();
    ~Session();

    static juce::StringArray presetNames();

    // Look
    void usePreset(int index);
    bool setControl(const juce::String& id, float value);
    bool scaleControl(const juce::String& id, float factor);
    void clearOverrides();

    // Script: a blob (see scriptBlobFromFile), or LRC / SRT / plain text.
    bool setScript(const juce::String& text, double plainSecondsPerLine, juce::String& error);
    static juce::String scriptBlobFromFile(const juce::File& file, juce::String& error);
    juce::String projectSong() const { return songPath; }
    bool hasProject() const { return fromProject; }

    // Audio
    bool setAudioFile(const juce::File& file, juce::String& error);
    void setAudio(juce::AudioBuffer<float>&& pcm, double rate);
    bool hasAudio() const { return !track.empty(); }
    double audioSeconds() const { return track.seconds(); }
    bool saveWav(const juce::File& file) const;

    bool render(const LvhRender& request);

private:
    std::mutex lock;
    LookParams presetLook;
    std::map<juce::String, float> overrides, scales;

    // A project's own look, snapshots and arrangement (empty otherwise).
    bool fromProject = false;
    LookParams projectLook;
    std::shared_ptr<const PresetBlendBank> bank;
    std::vector<BlendKey> blendLane;
    float blendParameter = 0.0f;

    std::vector<LyricEvent> events;
    std::vector<DropMarker> drops;
    juce::String songPath;

    AudioTrack track;
    juce::Image frame;

    bool loadProjectXml(const juce::String& xml, juce::String& error);
    void setCues(const std::vector<ScriptCue>& cues);
    LookParams lookAt(double time) const;
    int activeEvent(double time) const;
};

// Runs once per process: JUCE's message manager (a plug-in loaded into a host
// has none), the pool's threads start lazily.
void ensureRuntime();
}
