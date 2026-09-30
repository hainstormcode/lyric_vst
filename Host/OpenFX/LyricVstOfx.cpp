// lyricVST / audioLAB as an OpenFX plug-in (DaVinci Resolve and any other OFX
// host). It draws into the clip's own viewer with an alpha channel: apply it to
// a clip (the look draws over the picture) or use it as a generator (a
// transparent layer for the timeline above).
//
// OpenFX gives a plug-in no access to the timeline's audio, so the music the
// look reacts to is an audio file chosen here (the same song that is on the
// timeline), or the Bass / Mid / Treble knobs, which a host can keyframe.
#include "../Core/HostApi.h"

#include "ofxsImageEffect.h"
#include "ofxsMultiThread.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sys/stat.h>
#include <mutex>
#include <string>
#include <vector>

namespace
{
const char* const kParamTransparent = "transparentBackground";
const char* const kParamMatteMode = "matteMode";
const char* const kParamMatteLevel = "matteLevel";
const char* const kParamMatteSoftness = "matteSoftness";
const char* const kParamMatteGain = "matteGain";
const char* const kParamOverSource = "overSource";
const char* const kParamPreset = "look";
const char* const kParamSize = "sizeScale";
const char* const kParamGlow = "glowScale";
const char* const kParamReaction = "reactionScale";
const char* const kParamLyrics = "lyricsText";
const char* const kParamScriptFile = "scriptFile";
const char* const kParamPlainSeconds = "plainSeconds";
const char* const kParamScriptOffset = "scriptOffset";
const char* const kParamAudioSource = "audioSource";
const char* const kParamAudioFile = "audioFile";
const char* const kParamAudioOffset = "audioOffset";
const char* const kParamBass = "bass";
const char* const kParamMid = "mid";
const char* const kParamTreble = "treble";
const char* const kParamDraft = "draft";

bool isLyrics() { return lvh_edition() == 0; }

int choiceAt(OFX::ChoiceParam* param, double time)
{
    int value = 0;
    param->getValueAtTime(time, value);
    return value;
}

std::string modifiedStamp(const std::string& path)
{
    if (path.empty()) return {};
#ifdef _WIN32
    struct _stat64 info;
    if (_stat64(path.c_str(), &info) != 0) return "missing";
#else
    struct stat info;
    if (stat(path.c_str(), &info) != 0) return "missing";
#endif
    return std::to_string((long long)info.st_mtime) + "/" + std::to_string((long long)info.st_size);
}

// One effect instance: its session, and what was last given to it so that a
// file is read again only when it changes.
class LyricVstEffect : public OFX::ImageEffect
{
public:
    explicit LyricVstEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
        dstClip = fetchClip(kOfxImageEffectOutputClipName);
        srcClip = getContext() == OFX::eContextGenerator ? nullptr : fetchClip(kOfxImageEffectSimpleSourceClipName);
        transparent = fetchBooleanParam(kParamTransparent);
        matteMode = fetchChoiceParam(kParamMatteMode);
        matteLevel = fetchDoubleParam(kParamMatteLevel);
        matteSoftness = fetchDoubleParam(kParamMatteSoftness);
        matteGain = fetchDoubleParam(kParamMatteGain);
        overSource = srcClip != nullptr ? fetchBooleanParam(kParamOverSource) : nullptr;
        preset = fetchChoiceParam(kParamPreset);
        if (isLyrics()) { sizeScale = fetchDoubleParam(kParamSize); lyrics = fetchStringParam(kParamLyrics); }
        glowScale = fetchDoubleParam(kParamGlow);
        reactionScale = fetchDoubleParam(kParamReaction);
        scriptFile = fetchStringParam(kParamScriptFile);
        if (isLyrics()) { plainSeconds = fetchDoubleParam(kParamPlainSeconds); scriptOffset = fetchDoubleParam(kParamScriptOffset); }
        audioSource = fetchChoiceParam(kParamAudioSource);
        audioFile = fetchStringParam(kParamAudioFile);
        audioOffset = fetchDoubleParam(kParamAudioOffset);
        bass = fetchDoubleParam(kParamBass);
        mid = fetchDoubleParam(kParamMid);
        treble = fetchDoubleParam(kParamTreble);
        draft = fetchBooleanParam(kParamDraft);
        session = lvh_create();
    }

    ~LyricVstEffect() override { lvh_destroy(session); }

    void render(const OFX::RenderArguments& args) override;
    void getClipPreferences(OFX::ClipPreferencesSetter& preferences) override
    {
        preferences.setOutputPremultiplication(OFX::eImagePreMultiplied);
        preferences.setOutputFrameVarying(true); // The picture follows time and audio even with no keyframes.
    }
    bool getRegionOfDefinition(const OFX::RegionOfDefinitionArguments&, OfxRectD&) override { return false; }
    void changedParam(const OFX::InstanceChangedArgs& args, const std::string& name) override;

private:
    OFX::Clip *dstClip = nullptr, *srcClip = nullptr;
    OFX::BooleanParam *transparent = nullptr, *overSource = nullptr, *draft = nullptr;
    OFX::ChoiceParam *matteMode = nullptr, *preset = nullptr, *audioSource = nullptr;
    OFX::DoubleParam *matteLevel = nullptr, *matteSoftness = nullptr, *matteGain = nullptr, *sizeScale = nullptr,
                     *glowScale = nullptr, *reactionScale = nullptr, *plainSeconds = nullptr, *scriptOffset = nullptr,
                     *audioOffset = nullptr, *bass = nullptr, *mid = nullptr, *treble = nullptr;
    OFX::StringParam *lyrics = nullptr, *scriptFile = nullptr, *audioFile = nullptr;

    std::mutex mutex;
    LvhSession* session = nullptr;
    std::string scriptKey, audioKey, lastError;
    int appliedPreset = -1;

    // Brings the session in line with the parameters at `time`; true when
    // everything needed is ready. Messages about unreadable files collect in
    // lastError.
    void sync(double time);
    void reportProblems();
    template <typename Pixel, int layout> void renderTyped(const OFX::RenderArguments& args, double seconds, Pixel maximum);
};

void LyricVstEffect::sync(double time)
{
    // Script: a project (look, script, snapshots), or lyrics text / a file.
    std::string file;
    scriptFile->getValueAtTime(time, file);
    std::string text;
    if (lyrics != nullptr) lyrics->getValueAtTime(time, text);
    const double plain = plainSeconds != nullptr ? plainSeconds->getValueAtTime(time) : 3.0;
    const std::string newScriptKey = file + "|" + modifiedStamp(file) + "|" + text + "|" + std::to_string(plain);

    const int presetIndex = choiceAt(preset, time);
    bool scriptChanged = newScriptKey != scriptKey;
    if (scriptChanged)
    {
        scriptKey = newScriptKey;
        appliedPreset = -1; // A new script resets the look choice below.
        if (!file.empty())
        {
            const long size = lvh_script_blob_from_file(file.c_str(), nullptr, 0, nullptr, 0);
            char error[512] = {};
            if (size < 0)
            {
                lvh_script_blob_from_file(file.c_str(), nullptr, 0, error, sizeof error);
                lastError = error;
            }
            else
            {
                std::vector<char> blob((size_t)size + 1);
                lvh_script_blob_from_file(file.c_str(), blob.data(), size + 1, error, sizeof error);
                lvh_set_script(session, blob.data(), plain);
            }
        }
        else
            lvh_set_script(session, text.c_str(), plain);
    }
    // Look: choice 0 keeps a project's own look (the first factory look when
    // no project is loaded); the others are the factory looks.
    if (presetIndex != appliedPreset)
    {
        appliedPreset = presetIndex;
        if (presetIndex > 0) lvh_use_preset(session, presetIndex - 1);
        else if (file.empty() || !lvh_project_song(session)[0]) lvh_use_preset(session, 0);
    }

    if (sizeScale != nullptr) lvh_scale_control(session, "text_size", (float)sizeScale->getValueAtTime(time));
    lvh_scale_control(session, "glow", (float)glowScale->getValueAtTime(time));
    lvh_scale_control(session, "sensitivity", (float)reactionScale->getValueAtTime(time));

    // Audio: the chosen file, else the project's song.
    if (choiceAt(audioSource, time) == 0)
    {
        std::string path;
        audioFile->getValueAtTime(time, path);
        if (path.empty()) path = lvh_project_song(session);
        const std::string key = path + "|" + modifiedStamp(path);
        if (key != audioKey)
        {
            audioKey = key;
            if (!path.empty())
            {
                char error[512] = {};
                if (!lvh_set_audio_file(session, path.c_str(), error, sizeof error)) lastError = error;
            }
        }
    }
}

void LyricVstEffect::reportProblems()
{
    if (lastError.empty()) return;
    sendMessage(OFX::Message::eMessageError, "lyricvst-file", lastError);
    lastError.clear();
}

void LyricVstEffect::changedParam(const OFX::InstanceChangedArgs& args, const std::string& name)
{
    if (name == kParamScriptFile || name == kParamAudioFile || name == kParamAudioSource)
    {
        std::lock_guard<std::mutex> guard(mutex);
        sync(args.time);
        reportProblems();
    }
}

// The render is premultiplied RGBA in the host's own layout; the image's
// bottom row is first in memory, the renderer's top row first, so rows are
// written from the top of the image downwards.
template <typename Pixel, int layout>
void LyricVstEffect::renderTyped(const OFX::RenderArguments& args, double seconds, Pixel maximum)
{
    std::unique_ptr<OFX::Image> dst(dstClip->fetchImage(args.time));
    if (!dst.get()) OFX::throwSuiteStatusException(kOfxStatFailed);
    const OfxRectI bounds = dst->getBounds();
    const int width = bounds.x2 - bounds.x1, height = bounds.y2 - bounds.y1;
    if (width <= 0 || height <= 0) return;

    LvhRender r;
    lvh_render_defaults(&r);
    r.time = seconds;
    r.width = width;
    r.height = height;
    r.layout = layout;
    r.pixels = dst->getPixelAddress(bounds.x1, bounds.y2 - 1);
    r.rowBytes = -(ptrdiff_t)dst->getRowBytes();
    r.matte = transparent->getValueAtTime(args.time) ? (choiceAt(matteMode, args.time) == 0 ? LVH_MATTE_LIGHT : LVH_MATTE_KEY)
                                                      : LVH_MATTE_OPAQUE;
    r.matteThreshold = (float)matteLevel->getValueAtTime(args.time);
    r.matteSoftness = (float)matteSoftness->getValueAtTime(args.time);
    r.matteGain = (float)matteGain->getValueAtTime(args.time);
    r.audioOffset = (float)audioOffset->getValueAtTime(args.time);
    r.scriptOffset = scriptOffset != nullptr ? (float)scriptOffset->getValueAtTime(args.time) : 0.0f;
    r.manualBands = choiceAt(audioSource, args.time) == 1 ? 1 : 0;
    r.bass = (float)bass->getValueAtTime(args.time);
    r.mid = (float)mid->getValueAtTime(args.time);
    r.treble = (float)treble->getValueAtTime(args.time);
    r.quality = draft->getValueAtTime(args.time) ? 0.5f : 1.0f;
    if (!lvh_render(session, &r)) OFX::throwSuiteStatusException(kOfxStatFailed);

    // Over the clip's own picture (filter use): the layer's alpha decides.
    if (srcClip != nullptr && overSource != nullptr && overSource->getValueAtTime(args.time) && srcClip->isConnected())
    {
        std::unique_ptr<OFX::Image> src(srcClip->fetchImage(args.time));
        if (src.get() && src->getPixelDepth() == dst->getPixelDepth() && src->getPixelComponents() == OFX::ePixelComponentRGBA)
        {
            const OfxRectI sb = src->getBounds();
            for (int y = bounds.y1; y < bounds.y2; ++y)
            {
                auto* out = static_cast<Pixel*>(dst->getPixelAddress(bounds.x1, y));
                for (int x = bounds.x1; x < bounds.x2; ++x, out += 4)
                {
                    const bool inside = x >= sb.x1 && x < sb.x2 && y >= sb.y1 && y < sb.y2;
                    const auto* in = inside ? static_cast<const Pixel*>(src->getPixelAddress(x, y)) : nullptr;
                    const double keep = 1.0 - (double)out[3] / (double)maximum;
                    for (int c = 0; c < 4; ++c)
                    {
                        const double under = in != nullptr ? (double)in[c] : 0.0;
                        double v = (double)out[c] + under * keep;
                        if (v > (double)maximum) v = (double)maximum;
                        out[c] = static_cast<Pixel>(maximum == (Pixel)1 ? v : std::lround(v));
                    }
                }
            }
        }
    }
}

void LyricVstEffect::render(const OFX::RenderArguments& args)
{
    if (dstClip->getPixelComponents() != OFX::ePixelComponentRGBA) OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
    double fps = dstClip->getFrameRate();
    if (fps <= 0.0) fps = 24.0;
    const double seconds = args.time / fps;

    std::lock_guard<std::mutex> guard(mutex);
    sync(args.time);
    switch (dstClip->getPixelDepth())
    {
        case OFX::eBitDepthFloat: renderTyped<float, LVH_RGBA_F32>(args, seconds, 1.0f); break;
        case OFX::eBitDepthUByte: renderTyped<unsigned char, LVH_RGBA8>(args, seconds, (unsigned char)255); break;
        default: OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
    }
    reportProblems();
}

mDeclarePluginFactory(LyricVstFactory, {}, {});

OFX::ImageEffect* LyricVstFactory::createInstance(OfxImageEffectHandle handle, OFX::ContextEnum)
{
    return new LyricVstEffect(handle);
}

void LyricVstFactory::describe(OFX::ImageEffectDescriptor& desc)
{
    const std::string name = lvh_product_name();
    desc.setLabels(name, name, name);
    desc.setPluginGrouping("Hainstorm");
    desc.setPluginDescription(isLyrics()
        ? "Audio-reactive lyrics in the viewer, with an alpha channel. Give it lyrics (type them, or load an LRC / SRT / lyricVST project) and a song."
        : "Audio-reactive visuals in the viewer, with an alpha channel. Give it the song (or animate Bass / Mid / Treble).");
    desc.addSupportedContext(OFX::eContextGenerator);
    desc.addSupportedContext(OFX::eContextFilter);
    desc.addSupportedContext(OFX::eContextGeneral);
    desc.addSupportedBitDepth(OFX::eBitDepthFloat);
    desc.addSupportedBitDepth(OFX::eBitDepthUByte);
    desc.setSingleInstance(false);
    desc.setHostFrameThreading(false);
    desc.setSupportsMultiResolution(true);
    desc.setSupportsTiles(false);
    desc.setTemporalClipAccess(false);
    desc.setRenderTwiceAlways(false);
    desc.setSupportsMultipleClipPARs(false);
    desc.setRenderThreadSafety(OFX::eRenderInstanceSafe);
}

OFX::DoubleParamDescriptor* addDouble(OFX::ImageEffectDescriptor& desc, OFX::PageParamDescriptor* page, OFX::GroupParamDescriptor* group,
                                      const char* name, const char* label, const char* hint, double def, double min, double max,
                                      double displayMin, double displayMax, bool animates = true, double increment = 0.01)
{
    auto* param = desc.defineDoubleParam(name);
    param->setLabels(label, label, label);
    param->setScriptName(name);
    param->setHint(hint);
    param->setDefault(def);
    param->setRange(min, max);
    param->setDisplayRange(displayMin, displayMax);
    param->setIncrement(increment);
    param->setAnimates(animates);
    if (group != nullptr) param->setParent(*group);
    page->addChild(*param);
    return param;
}

void LyricVstFactory::describeInContext(OFX::ImageEffectDescriptor& desc, OFX::ContextEnum context)
{
    // Filter use: the clip to draw over. A generator ignores it.
    auto* src = desc.defineClip(kOfxImageEffectSimpleSourceClipName);
    src->addSupportedComponent(OFX::ePixelComponentRGBA);
    src->setTemporalClipAccess(false);
    src->setSupportsTiles(false);
    src->setIsMask(false);
    src->setOptional(context == OFX::eContextGenerator || context == OFX::eContextGeneral);

    auto* dst = desc.defineClip(kOfxImageEffectOutputClipName);
    dst->addSupportedComponent(OFX::ePixelComponentRGBA);
    dst->setSupportsTiles(false);

    auto* page = desc.definePageParam("Controls");
    const bool lyrics = isLyrics();

    // --- Alpha: first, where it is found at once -----------------------------------
    auto* alpha = desc.defineGroupParam("alphaGroup");
    alpha->setLabels("Alpha", "Alpha", "Alpha");
    alpha->setOpen(true);
    page->addChild(*alpha);

    auto* transparent = desc.defineBooleanParam(kParamTransparent);
    transparent->setLabels("Transparent Background", "Transparent Background", "Transparent Background");
    transparent->setHint("On: only the light is drawn, on a transparent background (alpha channel), ready to lay over footage. Off: the full picture with its own background.");
    transparent->setDefault(true);
    transparent->setAnimates(false);
    transparent->setParent(*alpha);
    page->addChild(*transparent);

    auto* mode = desc.defineChoiceParam(kParamMatteMode);
    mode->setLabels("Matte", "Matte", "Matte");
    mode->setHint("Light: glow on black becomes alpha by brightness, like a screen blend (best for CRT, neon and visualizers). Key: removes the background colour (for paper and material looks).");
    mode->appendOption("Light (glow on black)");
    mode->appendOption("Key background colour");
    mode->setDefault(0);
    mode->setAnimates(false);
    mode->setParent(*alpha);
    page->addChild(*mode);

    addDouble(desc, page, alpha, kParamMatteLevel, "Background Level", "Brightness (or distance from the background colour) below which the picture is fully transparent.", 0.03, 0.0, 1.0, 0.0, 0.3);
    addDouble(desc, page, alpha, kParamMatteSoftness, "Key Softness", "Edge softness of the Key matte.", 0.25, 0.0, 1.0, 0.0, 1.0);
    addDouble(desc, page, alpha, kParamMatteGain, "Matte Gain", "Makes the alpha denser (above 1) or fainter (below 1).", 1.0, 0.0, 4.0, 0.0, 2.0);

    if (context != OFX::eContextGenerator)
    {
        auto* over = desc.defineBooleanParam(kParamOverSource);
        over->setLabels("Draw Over Clip", "Draw Over Clip", "Draw Over Clip");
        over->setHint("On: the clip stays and the picture is laid over it. Off: the output is the picture alone (with alpha).");
        over->setDefault(true);
        over->setAnimates(false);
        over->setParent(*alpha);
        page->addChild(*over);
    }

    // --- Look ---------------------------------------------------------------------------
    auto* look = desc.defineGroupParam("lookGroup");
    look->setLabels("Look", "Look", "Look");
    look->setOpen(true);
    page->addChild(*look);

    auto* presets = desc.defineChoiceParam(kParamPreset);
    presets->setLabels("Look", "Look", "Look");
    presets->setHint("A factory look. \"Project look\" keeps the look of a loaded lyricVST / audioLAB project.");
    presets->appendOption("Project look (first look if none)");
    const std::string menu = lvh_preset_menu();
    for (size_t start = 0; start <= menu.size();)
    {
        const size_t end = menu.find('|', start);
        presets->appendOption(menu.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    presets->setDefault(1);
    presets->setAnimates(false);
    presets->setParent(*look);
    page->addChild(*presets);

    if (lyrics) addDouble(desc, page, look, kParamSize, "Size", "Lyric size, relative to the look's own.", 1.0, 0.1, 6.0, 0.25, 3.0);
    addDouble(desc, page, look, kParamGlow, "Glow", "Glow, relative to the look's own.", 1.0, 0.0, 6.0, 0.0, 3.0);
    addDouble(desc, page, look, kParamReaction, "Audio Reaction", "How strongly the look moves with the music, relative to the look's own.", 1.0, 0.0, 6.0, 0.0, 3.0);
    {
        auto* quality = desc.defineBooleanParam(kParamDraft);
        quality->setLabels("Draft Quality", "Draft Quality", "Draft Quality");
        quality->setHint("Renders faster at lower quality while editing.");
        quality->setDefault(false);
        quality->setAnimates(false);
        quality->setParent(*look);
        page->addChild(*quality);
    }

    // --- Script ---------------------------------------------------------------------------
    auto* script = desc.defineGroupParam("scriptGroup");
    script->setLabels(lyrics ? "Lyrics" : "Project", lyrics ? "Lyrics" : "Project", lyrics ? "Lyrics" : "Project");
    script->setOpen(true);
    page->addChild(*script);

    if (lyrics)
    {
        auto* text = desc.defineStringParam(kParamLyrics);
        text->setLabels("Lyrics", "Lyrics", "Lyrics");
        text->setHint("Type lyrics with LRC times ([01:23.45] line), or paste an SRT, or one line per cue (then spaced by Seconds Per Line).");
        text->setStringType(OFX::eStringTypeMultiLine);
        text->setAnimates(false);
        text->setParent(*script);
        page->addChild(*text);
    }
    auto* file = desc.defineStringParam(kParamScriptFile);
    file->setLabels(lyrics ? "Lyrics or Project File" : "Project File", lyrics ? "Lyrics or Project File" : "Project File",
                    lyrics ? "Lyrics or Project File" : "Project File");
    file->setHint(lyrics ? "An .lrc, .srt or .txt lyrics file, or a .lyricvst project from the app (its look, timing, snapshots and song). Used instead of the typed lyrics."
                         : "An .audiolab project from the app (its look, snapshots and song).");
    file->setStringType(OFX::eStringTypeFilePath);
    file->setFilePathExists(true);
    file->setAnimates(false);
    file->setParent(*script);
    page->addChild(*file);
    if (lyrics)
    {
        addDouble(desc, page, script, kParamPlainSeconds, "Seconds Per Line", "For lyrics with no times: how long each line stays.", 3.0, 0.2, 60.0, 0.5, 10.0, false, 0.1);
        addDouble(desc, page, script, kParamScriptOffset, "Lyric Timing Offset (s)", "Shifts the lyrics in time. Positive brings them earlier.", 0.0, -3600.0, 3600.0, -5.0, 5.0, true, 0.05);
    }

    // --- Audio ------------------------------------------------------------------------------
    auto* audio = desc.defineGroupParam("audioGroup");
    audio->setLabels("Audio", "Audio", "Audio");
    audio->setOpen(true);
    page->addChild(*audio);

    auto* audioSource = desc.defineChoiceParam(kParamAudioSource);
    audioSource->setLabels("Audio Source", "Audio Source", "Audio Source");
    audioSource->setHint("DaVinci Resolve's OpenFX plug-ins cannot hear the timeline. Choose the same song as an audio file, or set Manual and animate Bass / Mid / Treble.");
    audioSource->appendOption("Audio file");
    audioSource->appendOption("Manual levels");
    audioSource->setDefault(0);
    audioSource->setAnimates(false);
    audioSource->setParent(*audio);
    page->addChild(*audioSource);

    auto* audioFile = desc.defineStringParam(kParamAudioFile);
    audioFile->setLabels("Audio File", "Audio File", "Audio File");
    audioFile->setHint("The song on the timeline (WAV, AIFF, FLAC, MP3, OGG). A project's own song is used when this is empty.");
    audioFile->setStringType(OFX::eStringTypeFilePath);
    audioFile->setFilePathExists(true);
    audioFile->setAnimates(false);
    audioFile->setParent(*audio);
    page->addChild(*audioFile);

    addDouble(desc, page, audio, kParamAudioOffset, "Audio Offset (s)", "Where the song starts on the timeline, in seconds (positive = later).", 0.0, -3600.0, 3600.0, -5.0, 5.0, true, 0.05);
    addDouble(desc, page, audio, kParamBass, "Bass", "Manual bass level.", 0.0, 0.0, 1.0, 0.0, 1.0);
    addDouble(desc, page, audio, kParamMid, "Mid", "Manual mid level.", 0.0, 0.0, 1.0, 0.0, 1.0);
    addDouble(desc, page, audio, kParamTreble, "Treble", "Manual treble level.", 0.0, 0.0, 1.0, 0.0, 1.0);
}
}

namespace OFX
{
namespace Plugin
{
void getPluginIDs(OFX::PluginFactoryArray& ids)
{
    static LyricVstFactory factory(lvh_edition() == 0 ? "com.hainstorm.lyricVST.ofx" : "com.hainstorm.audioLAB.ofx", 1, 0);
    ids.push_back(&factory);
}
}
}
