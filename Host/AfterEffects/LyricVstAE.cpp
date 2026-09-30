// lyricVST / audioLAB as an After Effects effect: draws into the comp's own
// preview with an alpha channel. Apply it to a solid (or any layer): the layer
// becomes the lyric / visualizer layer, with "Transparent Background" as its
// first control. The music is the comp's own audio (Analyze Comp Audio), a
// song file, or the Bass / Mid / Treble sliders (link them to Convert Audio
// to Keyframes with the pick whip to follow any layer live).
//
// The effect has no sequence data: everything it needs is in its parameters
// (the song's path and the script travel in one hidden arbitrary-data
// parameter, so they are saved in the After Effects project). Rendering
// goes through the shared core (Core/HostApi.h).
#include "LyricVstAE.h"
#include "../Core/HostApi.h"

#include <cstdio>
#include <cstring>
#include <functional>
#include <random>

#ifndef LVAE_NAME
 #define LVAE_NAME "lyricVST"
#endif
#ifndef LVAE_MATCH_NAME
 #define LVAE_MATCH_NAME "HAINSTORM lyricVST"
#endif

namespace
{
bool isLyrics() { return lvh_edition() == 0; }

// --- The hidden state: "<song path>\0<script>\0" --------------------------------------
struct State
{
    std::string audioPath, script;
};

State readState(PF_InData* in_data, PF_ParamDef* param)
{
    State state;
    PF_Handle handle = param->u.arb_d.value;
    if (handle == nullptr) return state;
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    const size_t size = suites.HandleSuite1()->host_get_handle_size(handle);
    const char* data = static_cast<const char*>(suites.HandleSuite1()->host_lock_handle(handle));
    if (data != nullptr && size > 0)
    {
        const char* end = data + size;
        const char* audioEnd = static_cast<const char*>(std::memchr(data, 0, size));
        if (audioEnd != nullptr)
        {
            state.audioPath.assign(data, audioEnd);
            const char* scriptStart = audioEnd + 1;
            const char* scriptEnd = scriptStart < end ? static_cast<const char*>(std::memchr(scriptStart, 0, (size_t)(end - scriptStart))) : nullptr;
            if (scriptStart < end) state.script.assign(scriptStart, scriptEnd != nullptr ? scriptEnd : end);
        }
    }
    suites.HandleSuite1()->host_unlock_handle(handle);
    return state;
}

// Replaces the arbitrary-data parameter's content.
PF_Err writeState(PF_InData* in_data, PF_ParamDef* param, const State& state)
{
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    const size_t size = state.audioPath.size() + 1 + state.script.size() + 1;
    PF_Handle handle = param->u.arb_d.value;
    if (handle == nullptr) return PF_Err_INTERNAL_STRUCT_DAMAGED;
    if (suites.HandleSuite1()->host_resize_handle(size, &handle) != PF_Err_NONE) return PF_Err_OUT_OF_MEMORY;
    param->u.arb_d.value = handle;
    char* data = static_cast<char*>(suites.HandleSuite1()->host_lock_handle(handle));
    if (data == nullptr) return PF_Err_OUT_OF_MEMORY;
    std::memcpy(data, state.audioPath.c_str(), state.audioPath.size() + 1);
    std::memcpy(data + state.audioPath.size() + 1, state.script.c_str(), state.script.size() + 1);
    suites.HandleSuite1()->host_unlock_handle(handle);
    param->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
    return PF_Err_NONE;
}

std::string cachePath(int id)
{
    char name[64];
    std::snprintf(name, sizeof name, "/ae-audio-%d.wav", id);
    return std::string(lvh_cache_dir()) + name;
}

// --- Commands ----------------------------------------------------------------------------

PF_Err About(PF_InData*, PF_OutData* out_data, PF_ParamDef*[], PF_LayerDef*)
{
    std::snprintf(out_data->return_msg, sizeof out_data->return_msg,
                  "%s\r\rAudio-reactive %s that draws in the comp's own preview, with an alpha channel.\r\rHainstorm",
                  lvh_product_name(), isLyrics() ? "lyrics" : "visuals");
    return PF_Err_NONE;
}

PF_Err GlobalSetup(PF_InData*, PF_OutData* out_data, PF_ParamDef*[], PF_LayerDef*)
{
    out_data->my_version = LVAE_VERSION;
    out_data->out_flags = LVAE_OUT_FLAGS;
    out_data->out_flags2 = LVAE_OUT_FLAGS2;
    return PF_Err_NONE;
}

// Arbitrary-data defaults: no song, no script.
PF_Err makeDefaultState(PF_InData* in_data, PF_Handle* out)
{
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    PF_Handle handle = suites.HandleSuite1()->host_new_handle(2);
    if (handle == nullptr) return PF_Err_OUT_OF_MEMORY;
    char* data = static_cast<char*>(suites.HandleSuite1()->host_lock_handle(handle));
    data[0] = data[1] = 0;
    suites.HandleSuite1()->host_unlock_handle(handle);
    *out = handle;
    return PF_Err_NONE;
}

PF_Err ParamsSetup(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef*[], PF_LayerDef*)
{
    PF_Err err = PF_Err_NONE;
    PF_ParamDef def;

    // The alpha box first: one click from the Effect Controls panel's top.
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOX("Transparent Background (Alpha)", "On", TRUE, 0, ID_TRANSPARENT);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Matte", 2, 1, "Light (glow on black)|Key background colour", ID_MATTE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Background Level (%)", 0, 100, 0, 30, 3, PF_Precision_TENTHS, 0, 0, ID_LEVEL);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Key Softness (%)", 0, 100, 0, 100, 25, PF_Precision_TENTHS, 0, 0, ID_SOFTNESS);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Matte Gain (%)", 0, 400, 0, 200, 100, PF_Precision_TENTHS, 0, 0, ID_GAIN);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOX("Draw Over Layer", "Composite over the layer's own picture", FALSE, 0, ID_OVER_LAYER);

    // Look: "Project look" first, then the factory looks.
    {
        const std::string looks = std::string("Project look (first look if none)|") + lvh_preset_menu();
        int count = 1;
        for (char c : looks) count += (c == '|');
        AEFX_CLR_STRUCT(def);
        PF_ADD_POPUP("Look", count, 2, looks.c_str(), ID_LOOK);
    }
    // Always present (saved projects keep one parameter order); audioLAB hides it.
    AEFX_CLR_STRUCT(def);
    if (!isLyrics()) def.ui_flags = PF_PUI_NO_ECW_UI | PF_PUI_INVISIBLE;
    PF_ADD_FLOAT_SLIDERX("Size (%)", 10, 600, 25, 300, 100, PF_Precision_TENTHS, 0, 0, ID_SIZE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Glow (%)", 0, 600, 0, 300, 100, PF_Precision_TENTHS, 0, 0, ID_GLOW);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Audio Reaction (%)", 0, 600, 0, 300, 100, PF_Precision_TENTHS, 0, 0, ID_REACTION);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOX("Draft Quality", "Faster, lower quality", FALSE, 0, ID_DRAFT);

    // Script
    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC(isLyrics() ? "Lyrics" : "Project", ID_SCRIPT_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_BUTTON(isLyrics() ? "Lyrics or Project File" : "Project File", "Choose...", PF_PUI_NONE, PF_ParamFlag_SUPERVISE, ID_SCRIPT_BUTTON);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Seconds Per Line", 0.2, 60, 0.5, 10, 3, PF_Precision_TENTHS, 0, 0, ID_PLAIN_SECONDS);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Timing Offset (s)", -3600, 3600, -5, 5, 0, PF_Precision_HUNDREDTHS, 0, 0, ID_SCRIPT_OFFSET);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_SCRIPT_TOPIC_END);

    // Audio
    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("Audio", ID_AUDIO_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Audio Source", 3, SOURCE_COMP, "Comp audio (analyzed)|Audio file|Manual levels", ID_AUDIO_SOURCE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_BUTTON("Comp Audio", "Analyze Comp Audio", PF_PUI_NONE, PF_ParamFlag_SUPERVISE, ID_ANALYZE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_BUTTON("Audio File", "Choose...", PF_PUI_NONE, PF_ParamFlag_SUPERVISE, ID_CHOOSE_AUDIO);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Audio Offset (s)", -3600, 3600, -5, 5, 0, PF_Precision_HUNDREDTHS, 0, 0, ID_AUDIO_OFFSET);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Bass (manual, %)", 0, 100, 0, 100, 0, PF_Precision_TENTHS, 0, 0, ID_BASS);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Mid (manual, %)", 0, 100, 0, 100, 0, PF_Precision_TENTHS, 0, 0, ID_MID);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Treble (manual, %)", 0, 100, 0, 100, 0, PF_Precision_TENTHS, 0, 0, ID_TREBLE);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_AUDIO_TOPIC_END);

    // Hidden state.
    AEFX_CLR_STRUCT(def);
    if (!err) err = makeDefaultState(in_data, &def.u.arb_d.dephault);
    PF_ADD_ARBITRARY2("State", 1, 1, PF_ParamFlag_CANNOT_TIME_VARY, PF_PUI_NO_ECW_UI | PF_PUI_INVISIBLE, def.u.arb_d.dephault, ID_STATE, 0);
    AEFX_CLR_STRUCT(def);
    def.ui_flags = PF_PUI_NO_ECW_UI | PF_PUI_INVISIBLE;
    PF_ADD_SLIDER("Audio Cache ID", 0, 2000000000, 0, 2000000000, 0, ID_CACHE_ID);
    AEFX_CLR_STRUCT(def);
    def.ui_flags = PF_PUI_NO_ECW_UI | PF_PUI_INVISIBLE;
    PF_ADD_FLOAT_SLIDERX("Layer Offset", -100000, 100000, -100000, 100000, 0, PF_Precision_THOUSANDTHS, 0, PF_ParamFlag_CANNOT_TIME_VARY, ID_LAYER_OFFSET);

    out_data->num_params = P_COUNT;
    return err;
}

// Buttons ----------------------------------------------------------------------------------------

void showMessage(PF_OutData* out_data, const std::string& text)
{
    std::snprintf(out_data->return_msg, sizeof out_data->return_msg, "%s", text.c_str());
    out_data->out_flags |= PF_OutFlag_DISPLAY_ERROR_MESSAGE;
}

PF_Err UserChangedParam(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef*, PF_UserChangedParamExtra* extra)
{
    PF_Err err = PF_Err_NONE;
    const int which = extra->param_index;
    char error[512] = {};

    if (which == P_SCRIPT_BUTTON)
    {
        char path[2048] = {};
        const char* patterns = isLyrics() ? "*.lyricvst;*.lrc;*.srt;*.txt" : "*.audiolab";
        if (lvh_choose_file(isLyrics() ? "Choose a lyrics file or a lyricVST project" : "Choose an audioLAB project", patterns, path, sizeof path))
        {
            const long size = lvh_script_blob_from_file(path, nullptr, 0, error, sizeof error);
            if (size < 0) { showMessage(out_data, error); return PF_Err_NONE; }
            std::vector<char> blob((size_t)size + 1);
            lvh_script_blob_from_file(path, blob.data(), size + 1, error, sizeof error);
            State state = readState(in_data, params[P_STATE]);
            state.script.assign(blob.data(), (size_t)size);
            err = writeState(in_data, params[P_STATE], state);
            out_data->out_flags |= PF_OutFlag_FORCE_RERENDER;
        }
    }
    else if (which == P_CHOOSE_AUDIO)
    {
        char path[2048] = {};
        if (lvh_choose_file("Choose the song", "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a", path, sizeof path))
        {
            State state = readState(in_data, params[P_STATE]);
            state.audioPath = path;
            err = writeState(in_data, params[P_STATE], state);
            params[P_AUDIO_SOURCE]->u.pd.value = SOURCE_FILE;
            params[P_AUDIO_SOURCE]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
            out_data->out_flags |= PF_OutFlag_FORCE_RERENDER;
        }
    }
    else if (which == P_ANALYZE)
    {
        std::vector<float> samples;
        double rate = 44100.0, layerOffset = 0.0;
        std::string message;
        if (!bakeCompAudio(in_data, samples, rate, layerOffset, message))
        {
            showMessage(out_data, message);
            return PF_Err_NONE;
        }
        // A fresh cache id per analysis: the parameter changes, so After Effects
        // re-renders every cached frame, and old analyses stay readable by undo.
        std::random_device device;
        const int id = 1 + (int)(device() % 2000000000u);
        LvhSession* session = lvh_create();
        const bool ok = lvh_set_audio_pcm(session, samples.data(), (long)(samples.size() / 2), 2, rate)
                     && lvh_save_audio_wav(session, cachePath(id).c_str());
        lvh_destroy(session);
        if (!ok) { showMessage(out_data, "Could not store the analysed audio in the cache folder."); return PF_Err_NONE; }
        params[P_CACHE_ID]->u.sd.value = id;
        params[P_CACHE_ID]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
        params[P_LAYER_OFFSET]->u.fs_d.value = layerOffset;
        params[P_LAYER_OFFSET]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
        params[P_AUDIO_SOURCE]->u.pd.value = SOURCE_COMP;
        params[P_AUDIO_SOURCE]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
        out_data->out_flags |= PF_OutFlag_FORCE_RERENDER;
    }
    return err;
}

// Arbitrary data: a byte string, copied, compared and saved as it is. ------------------------------

PF_Err HandleArbitrary(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef*[], PF_LayerDef*, PF_ArbParamsExtra* extra)
{
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    auto size = [&](PF_Handle h) { return h ? (size_t)suites.HandleSuite1()->host_get_handle_size(h) : (size_t)0; };
    auto clone = [&](PF_Handle from, PF_Handle* to) -> PF_Err
    {
        const size_t n = size(from);
        PF_Handle copy = suites.HandleSuite1()->host_new_handle(n > 0 ? n : 2);
        if (copy == nullptr) return PF_Err_OUT_OF_MEMORY;
        void* in = from ? suites.HandleSuite1()->host_lock_handle(from) : nullptr;
        char* out = static_cast<char*>(suites.HandleSuite1()->host_lock_handle(copy));
        if (n > 0 && in != nullptr) std::memcpy(out, in, n); else out[0] = out[1] = 0;
        if (from) suites.HandleSuite1()->host_unlock_handle(from);
        suites.HandleSuite1()->host_unlock_handle(copy);
        *to = copy;
        return PF_Err_NONE;
    };

    switch (extra->which_function)
    {
        case PF_Arbitrary_NEW_FUNC: return makeDefaultState(in_data, extra->u.new_func_params.arbPH);
        case PF_Arbitrary_DISPOSE_FUNC:
            if (extra->u.dispose_func_params.arbH) suites.HandleSuite1()->host_dispose_handle(extra->u.dispose_func_params.arbH);
            return PF_Err_NONE;
        case PF_Arbitrary_COPY_FUNC: return clone(extra->u.copy_func_params.src_arbH, extra->u.copy_func_params.dst_arbPH);
        case PF_Arbitrary_FLAT_SIZE_FUNC:
            *extra->u.flat_size_func_params.flat_data_sizePLu = (A_u_long)size(extra->u.flat_size_func_params.arbH);
            return PF_Err_NONE;
        case PF_Arbitrary_FLATTEN_FUNC:
        {
            const size_t n = size(extra->u.flatten_func_params.arbH);
            if (n > extra->u.flatten_func_params.buf_sizeLu) return PF_Err_INTERNAL_STRUCT_DAMAGED;
            void* in = suites.HandleSuite1()->host_lock_handle(extra->u.flatten_func_params.arbH);
            std::memcpy(extra->u.flatten_func_params.flat_dataPV, in, n);
            suites.HandleSuite1()->host_unlock_handle(extra->u.flatten_func_params.arbH);
            return PF_Err_NONE;
        }
        case PF_Arbitrary_UNFLATTEN_FUNC:
        {
            const size_t n = extra->u.unflatten_func_params.buf_sizeLu;
            PF_Handle handle = suites.HandleSuite1()->host_new_handle(n > 0 ? n : 2);
            if (handle == nullptr) return PF_Err_OUT_OF_MEMORY;
            char* out = static_cast<char*>(suites.HandleSuite1()->host_lock_handle(handle));
            if (n > 0) std::memcpy(out, extra->u.unflatten_func_params.flat_dataPV, n); else out[0] = out[1] = 0;
            suites.HandleSuite1()->host_unlock_handle(handle);
            *extra->u.unflatten_func_params.arbPH = handle;
            return PF_Err_NONE;
        }
        case PF_Arbitrary_INTERP_FUNC: // Never interpolated: the left value holds.
            return clone(extra->u.interp_func_params.left_arbH, extra->u.interp_func_params.interpPH);
        case PF_Arbitrary_COMPARE_FUNC:
        {
            const PF_Handle a = extra->u.compare_func_params.a_arbH, b = extra->u.compare_func_params.b_arbH;
            const size_t na = size(a), nb = size(b);
            bool same = na == nb;
            if (same && na > 0)
            {
                const void* pa = suites.HandleSuite1()->host_lock_handle(a);
                const void* pb = suites.HandleSuite1()->host_lock_handle(b);
                same = std::memcmp(pa, pb, na) == 0;
                suites.HandleSuite1()->host_unlock_handle(a);
                suites.HandleSuite1()->host_unlock_handle(b);
            }
            *extra->u.compare_func_params.compareP = same ? PF_ArbCompare_EQUAL : PF_ArbCompare_NOT_EQUAL;
            return PF_Err_NONE;
        }
        case PF_Arbitrary_PRINT_SIZE_FUNC:
            *extra->u.print_size_func_params.print_sizePLu = 1;
            return PF_Err_NONE;
        case PF_Arbitrary_PRINT_FUNC:
            if (extra->u.print_func_params.print_bufferPC && extra->u.print_func_params.print_sizeLu > 0)
                extra->u.print_func_params.print_bufferPC[0] = 0;
            return PF_Err_NONE;
        default: return PF_Err_NONE;
    }
}

// Render --------------------------------------------------------------------------------------------

double value(PF_ParamDef* p) { return p->u.fs_d.value; }

// Lays the effect layer's own picture (premultiplied) under the render.
template <typename Pixel, int Maximum>
void compositeOver(const PF_LayerDef* input, PF_LayerDef* output)
{
    for (A_long y = 0; y < output->height && y < input->height; ++y)
    {
        Pixel* out = reinterpret_cast<Pixel*>(reinterpret_cast<char*>(output->data) + (size_t)y * (size_t)output->rowbytes);
        const Pixel* in = reinterpret_cast<const Pixel*>(reinterpret_cast<const char*>(input->data) + (size_t)y * (size_t)input->rowbytes);
        for (A_long x = 0; x < output->width && x < input->width; ++x)
        {
            const float keep = 1.0f - (float)out[x].alpha / (float)Maximum;
            out[x].red = (decltype(out[x].red))std::min<float>((float)Maximum, out[x].red + in[x].red * keep + 0.5f);
            out[x].green = (decltype(out[x].green))std::min<float>((float)Maximum, out[x].green + in[x].green * keep + 0.5f);
            out[x].blue = (decltype(out[x].blue))std::min<float>((float)Maximum, out[x].blue + in[x].blue * keep + 0.5f);
            out[x].alpha = (decltype(out[x].alpha))std::min<float>((float)Maximum, out[x].alpha + in[x].alpha * keep + 0.5f);
        }
    }
}

PF_Err Render(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef* output)
{
    const State state = readState(in_data, params[P_STATE]);
    const int source = params[P_AUDIO_SOURCE]->u.pd.value;
    const int cacheId = params[P_CACHE_ID]->u.sd.value;
    const double plain = value(params[P_PLAIN_SECONDS]);

    // One session per script and song, shared by every render of it.
    std::string audioPath;
    if (source == SOURCE_COMP && cacheId != 0) audioPath = cachePath(cacheId);
    else if (source == SOURCE_FILE) audioPath = state.audioPath;
    const std::string key = std::string(lvh_product_name()) + "|" + std::to_string(std::hash<std::string>()(state.script))
                          + "|" + std::to_string((int)(plain * 100.0)) + "|" + audioPath;
    LvhSession* session = lvh_cache_acquire(key.c_str());
    if (lvh_take_fresh(session))
    {
        if (!state.script.empty()) lvh_set_script(session, state.script.c_str(), plain);
        if (!audioPath.empty()) lvh_set_audio_file(session, audioPath.c_str(), nullptr, 0);
        else if (source == SOURCE_FILE && lvh_has_project(session)) lvh_set_audio_file(session, lvh_project_song(session), nullptr, 0);
        if (!lvh_has_project(session)) lvh_use_preset(session, 0);
    }
    const int look = params[P_LOOK]->u.pd.value; // 1 = project look.
    if (look > 1) lvh_use_preset(session, look - 2);
    if (isLyrics()) lvh_scale_control(session, "text_size", (float)(value(params[P_SIZE]) / 100.0));
    lvh_scale_control(session, "glow", (float)(value(params[P_GLOW]) / 100.0));
    lvh_scale_control(session, "sensitivity", (float)(value(params[P_REACTION]) / 100.0));

    const bool deep = PF_WORLD_IS_DEEP(output);
    LvhRender r;
    lvh_render_defaults(&r);
    r.time = (double)in_data->current_time / (double)in_data->time_scale + value(params[P_LAYER_OFFSET]);
    r.width = output->width;
    r.height = output->height;
    r.layout = deep ? LVH_ARGB16_AE : LVH_ARGB8;
    r.pixels = output->data;
    r.rowBytes = output->rowbytes;
    r.matte = params[P_TRANSPARENT]->u.bd.value ? (params[P_MATTE]->u.pd.value == 1 ? LVH_MATTE_LIGHT : LVH_MATTE_KEY) : LVH_MATTE_OPAQUE;
    r.matteThreshold = (float)(value(params[P_LEVEL]) / 100.0);
    r.matteSoftness = (float)(value(params[P_SOFTNESS]) / 100.0);
    r.matteGain = (float)(value(params[P_GAIN]) / 100.0);
    r.audioOffset = (float)value(params[P_AUDIO_OFFSET]);
    r.scriptOffset = (float)value(params[P_SCRIPT_OFFSET]);
    r.manualBands = source == SOURCE_MANUAL || !lvh_has_audio(session);
    r.bass = (float)(value(params[P_BASS]) / 100.0);
    r.mid = (float)(value(params[P_MID]) / 100.0);
    r.treble = (float)(value(params[P_TREBLE]) / 100.0);
    r.quality = (in_data->quality == PF_Quality_LO) ? 0.5f : 1.0f;
    if (!lvh_render(session, &r)) return PF_Err_INTERNAL_STRUCT_DAMAGED;

    if (params[P_OVER_LAYER]->u.bd.value)
    {
        const PF_LayerDef* input = &params[P_INPUT]->u.ld;
        if (deep) compositeOver<PF_Pixel16, 32768>(input, output);
        else compositeOver<PF_Pixel8, 255>(input, output);
    }
    return PF_Err_NONE;
}
}

extern "C" DllExport PF_Err PluginDataEntryFunction2(PF_PluginDataPtr inPtr, PF_PluginDataCB2 inPluginDataCallBackPtr,
                                                     SPBasicSuite*, const char*, const char*)
{
    return PF_REGISTER_EFFECT_EXT2(inPtr, inPluginDataCallBackPtr, LVAE_NAME, LVAE_MATCH_NAME, "Hainstorm",
                                   AE_RESERVED_INFO, "EffectMain", "https://github.com/hainstormcode/lyric_vst");
}

extern "C" DllExport PF_Err EffectMain(PF_Cmd cmd, PF_InData* in_data, PF_OutData* out_data,
                                       PF_ParamDef* params[], PF_LayerDef* output, void* extra)
{
    try
    {
        switch (cmd)
        {
            case PF_Cmd_ABOUT: return About(in_data, out_data, params, output);
            case PF_Cmd_GLOBAL_SETUP: return GlobalSetup(in_data, out_data, params, output);
            case PF_Cmd_PARAMS_SETUP: return ParamsSetup(in_data, out_data, params, output);
            case PF_Cmd_USER_CHANGED_PARAM:
                return UserChangedParam(in_data, out_data, params, output, reinterpret_cast<PF_UserChangedParamExtra*>(extra));
            case PF_Cmd_ARBITRARY_CALLBACK:
                return HandleArbitrary(in_data, out_data, params, output, reinterpret_cast<PF_ArbParamsExtra*>(extra));
            case PF_Cmd_RENDER: return Render(in_data, out_data, params, output);
            default: break;
        }
    }
    catch (PF_Err thrown) { return thrown; }
    catch (...) { return PF_Err_INTERNAL_STRUCT_DAMAGED; }
    return PF_Err_NONE;
}
