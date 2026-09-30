#include "HostApi.h"
#include "HostSession.h"
#include "../../Source/Edition.h"
#include <cstring>
#include <list>

using namespace Host;

struct LvhSession
{
    Session session;
    bool fresh = true;
    juce::String songPath; // Kept so lvh_project_song can return a stable pointer.
};

namespace
{
void copyOut(const juce::String& text, char* out, int capacity)
{
    if (out == nullptr || capacity <= 0) return;
    std::strncpy(out, text.toRawUTF8(), (size_t)capacity - 1);
    out[capacity - 1] = 0;
}

// Sessions handed out by lvh_cache_acquire, most recent first.
struct CacheEntry { juce::String key; std::unique_ptr<LvhSession> session; };
std::mutex cacheMutex;
std::list<CacheEntry>& cache() { static std::list<CacheEntry> entries; return entries; }
constexpr size_t cacheCapacity = 6;
}

extern "C"
{
LVH_API int lvh_edition(void) { return Edition::audioLab ? 1 : 0; }
LVH_API const char* lvh_product_name(void) { return Edition::productName; }
LVH_API const char* lvh_project_extension(void) { return Edition::audioLab ? ".audiolab" : ".lyricvst"; }

LVH_API const char* lvh_preset_menu(void)
{
    static const std::string menu = []
    {
        ensureRuntime();
        return Session::presetNames().joinIntoString("|").toStdString();
    }();
    return menu.c_str();
}

LVH_API int lvh_preset_count(void)
{
    ensureRuntime();
    return Session::presetNames().size();
}

LVH_API LvhSession* lvh_create(void) { return new LvhSession(); }
LVH_API void lvh_destroy(LvhSession* s) { delete s; }

LVH_API LvhSession* lvh_cache_acquire(const char* key)
{
    const std::lock_guard<std::mutex> guard(cacheMutex);
    auto& entries = cache();
    for (auto it = entries.begin(); it != entries.end(); ++it)
        if (it->key == key)
        {
            entries.splice(entries.begin(), entries, it);
            return entries.front().session.get();
        }
    entries.push_front({ key, std::make_unique<LvhSession>() });
    // Drop the oldest: a host that stopped rendering with it has let it go.
    if (entries.size() > cacheCapacity) entries.pop_back();
    return entries.front().session.get();
}

LVH_API void lvh_use_preset(LvhSession* s, int index) { s->session.usePreset(index); }
LVH_API int lvh_set_control(LvhSession* s, const char* id, float value) { return s->session.setControl(id, value) ? 1 : 0; }
LVH_API int lvh_scale_control(LvhSession* s, const char* id, float factor) { return s->session.scaleControl(id, factor) ? 1 : 0; }
LVH_API void lvh_clear_overrides(LvhSession* s) { s->session.clearOverrides(); }

LVH_API int lvh_set_script(LvhSession* s, const char* utf8, double plainSecondsPerLine)
{
    juce::String error;
    return s->session.setScript(juce::String::fromUTF8(utf8 != nullptr ? utf8 : ""), plainSecondsPerLine, error) ? 1 : 0;
}

LVH_API long lvh_script_blob_from_file(const char* path, char* blob, long capacity, char* error, int errorCapacity)
{
    ensureRuntime();
    juce::String message;
    const auto text = Session::scriptBlobFromFile(juce::File(juce::String::fromUTF8(path)), message);
    if (text.isEmpty())
    {
        copyOut(message, error, errorCapacity);
        return -1;
    }
    const auto size = (long)text.getNumBytesAsUTF8();
    if (blob != nullptr && capacity > 0) copyOut(text, blob, (int)capacity);
    return size;
}

LVH_API int lvh_has_project(LvhSession* s) { return s->session.hasProject() ? 1 : 0; }
LVH_API int lvh_take_fresh(LvhSession* s) { const bool was = s->fresh; s->fresh = false; return was ? 1 : 0; }

LVH_API const char* lvh_project_song(LvhSession* s)
{
    s->songPath = s->session.projectSong();
    return s->songPath.toRawUTF8();
}

LVH_API int lvh_set_audio_file(LvhSession* s, const char* path, char* error, int errorCapacity)
{
    juce::String message;
    const bool ok = s->session.setAudioFile(juce::File(juce::String::fromUTF8(path)), message);
    if (!ok) copyOut(message, error, errorCapacity);
    return ok ? 1 : 0;
}

LVH_API int lvh_set_audio_pcm(LvhSession* s, const float* interleaved, long frames, int channels, double sampleRate)
{
    if (interleaved == nullptr || frames <= 0 || channels < 1 || sampleRate <= 0.0) return 0;
    const int outChannels = channels > 1 ? 2 : 1;
    juce::AudioBuffer<float> pcm(outChannels, (int)frames);
    for (int c = 0; c < outChannels; ++c)
    {
        auto* out = pcm.getWritePointer(c);
        for (long i = 0; i < frames; ++i) out[i] = interleaved[i * channels + c];
    }
    s->session.setAudio(std::move(pcm), sampleRate);
    return 1;
}

LVH_API int lvh_has_audio(LvhSession* s) { return s->session.hasAudio() ? 1 : 0; }
LVH_API double lvh_audio_seconds(LvhSession* s) { return s->session.audioSeconds(); }
LVH_API int lvh_save_audio_wav(LvhSession* s, const char* path) { return s->session.saveWav(juce::File(juce::String::fromUTF8(path))) ? 1 : 0; }

LVH_API const char* lvh_cache_dir(void)
{
    static const std::string dir = []
    {
        ensureRuntime();
        const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                .getChildFile("Hainstorm").getChildFile(Edition::libraryFolder).getChildFile("HostCache");
        folder.createDirectory();
        return folder.getFullPathName().toStdString();
    }();
    return dir.c_str();
}

LVH_API void lvh_render_defaults(LvhRender* r)
{
    std::memset(r, 0, sizeof(*r));
    r->layout = LVH_RGBA8;
    r->matte = LVH_MATTE_LIGHT;
    r->matteThreshold = 0.03f;
    r->matteSoftness = 0.25f;
    r->matteGain = 1.0f;
    r->quality = 1.0f;
}

LVH_API int lvh_render(LvhSession* s, const LvhRender* r) { return s->session.render(*r) ? 1 : 0; }

LVH_API int lvh_choose_file(const char* title, const char* patterns, char* path, int capacity)
{
    ensureRuntime();
    juce::FileChooser chooser(juce::String::fromUTF8(title), juce::File(), juce::String::fromUTF8(patterns), true);
    if (!chooser.browseForFileToOpen()) return 0;
    copyOut(chooser.getResult().getFullPathName(), path, capacity);
    return 1;
}
}
