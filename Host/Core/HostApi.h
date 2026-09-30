#pragma once

// The boundary between the lyricVST / audioLAB renderer and a host's plug-in
// (After Effects, DaVinci Resolve's OpenFX). Plain C types only, so a plug-in
// translation unit never sees JUCE (and JUCE never sees a host SDK's macros).
//
// One LvhSession holds one look, script and song and renders frames of it at
// any time, in any order. Calls on one session are serialised internally, and
// all sessions share one renderer, so a host may render from several threads.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
 #define LVH_API __declspec(dllexport)
#else
 #define LVH_API __attribute__((visibility("default")))
#endif

typedef struct LvhSession LvhSession;

// --- Product -----------------------------------------------------------------
// 0 = lyricVST, 1 = audioLAB (fixed by which library the plug-in links).
LVH_API int lvh_edition(void);
LVH_API const char* lvh_product_name(void);
// The factory looks as a menu: names separated by '|'. Stable for the build.
LVH_API const char* lvh_preset_menu(void);
LVH_API int lvh_preset_count(void);
// Extension of the product's project files (".lyricvst" / ".audiolab").
LVH_API const char* lvh_project_extension(void);

// --- Sessions ----------------------------------------------------------------
LVH_API LvhSession* lvh_create(void);
LVH_API void lvh_destroy(LvhSession*);
// A session shared by every caller asking with the same key (a plug-in that
// renders without per-instance state). At most a few are kept.
LVH_API LvhSession* lvh_cache_acquire(const char* key);

// --- Look --------------------------------------------------------------------
// Preset index into lvh_preset_menu (0-based). Drops the project's look.
LVH_API void lvh_use_preset(LvhSession*, int index);
// Overrides one look control by its id (see LookControls.h) on top of the
// preset or project; values are the control's own units, clamped to its range.
// Returns 0 when the id is unknown.
LVH_API int lvh_set_control(LvhSession*, const char* id, float value);
// Multiplies one control's value (as the preset or project has it, before any
// override) by `factor`: a host "Size 100%" knob that keeps every look's own
// size. 1 leaves the control alone. Returns 0 when the id is unknown.
LVH_API int lvh_scale_control(LvhSession*, const char* id, float factor);
LVH_API void lvh_clear_overrides(LvhSession*);

// --- Script ------------------------------------------------------------------
// A script as text: LRC, SRT, plain lines (one cue every `plainSecondsPerLine`)
// or a blob made by lvh_script_blob_from_file. Returns 1 on success. Text is
// ignored by audioLAB.
LVH_API int lvh_set_script(LvhSession*, const char* utf8, double plainSecondsPerLine);
// Reads a project (.lyricvst / .audiolab: look, script, snapshots, drops, blend
// lane) or a script file (.lrc .srt .txt) and returns a blob that
// lvh_set_script accepts and a host can store in its own project. Copies up to
// `capacity` bytes (NUL-terminated) and returns the blob's size without the
// NUL; returns -1 and fills `error` on failure. Call with capacity 0 to size.
LVH_API long lvh_script_blob_from_file(const char* path, char* blob, long capacity, char* error, int errorCapacity);
// 1 when the last script given was a project (its look and snapshots in use
// until a preset is chosen).
LVH_API int lvh_has_project(LvhSession*);
// 1 the first time it is asked of a session from lvh_cache_acquire that has not
// been configured yet (then 0): tells a plug-in to give it its script and song.
LVH_API int lvh_take_fresh(LvhSession*);
// The song a project was made with ("" when none), after lvh_set_script of a project blob.
LVH_API const char* lvh_project_song(LvhSession*);

// --- Audio -------------------------------------------------------------------
// The song the visuals react to. Replaces the previous one; analysis (band
// levels) runs here, so it can take a moment for a long song.
LVH_API int lvh_set_audio_file(LvhSession*, const char* path, char* error, int errorCapacity);
LVH_API int lvh_set_audio_pcm(LvhSession*, const float* interleaved, long frames, int channels, double sampleRate);
LVH_API int lvh_has_audio(LvhSession*);
LVH_API double lvh_audio_seconds(LvhSession*);
// Writes the session's audio as a 16-bit WAV (a host's analysis cache);
// returns 1 on success.
LVH_API int lvh_save_audio_wav(LvhSession*, const char* path);
// A folder for caches shared by the plug-ins, created on demand.
LVH_API const char* lvh_cache_dir(void);

// --- Rendering ---------------------------------------------------------------
enum { LVH_RGBA8 = 0, LVH_ARGB8 = 1, LVH_ARGB16_AE = 2, LVH_RGBA_F32 = 3, LVH_ARGB_F32 = 4 };
enum { LVH_MATTE_OPAQUE = 0, LVH_MATTE_LIGHT = 1, LVH_MATTE_KEY = 2 };

typedef struct LvhRender
{
    double time;          // Seconds on the script's timeline.
    int width, height;
    int layout;           // LVH_RGBA8 ... (premultiplied: what hosts composite).
    void* pixels;         // width x height pixels, rows `rowBytes` apart.
    ptrdiff_t rowBytes;
    // Alpha channel
    int matte;            // LVH_MATTE_*: opaque, light (glow on black), key (background colour)
    float matteThreshold; // 0-1, what counts as background (0.03 typical)
    float matteSoftness;  // 0-1, key mode's edge ramp
    float matteGain;      // 1 = as found; more makes the matte denser
    // Audio
    float audioOffset;    // Seconds the song starts after time 0.
    int manualBands;      // 1 = use bass/mid/treble below instead of the analysed song
    float bass, mid, treble; // 0-1
    float scriptOffset;   // Seconds added to time for the script (lyrics).
    float quality;        // 1 = full, 0.5 = draft
} LvhRender;

LVH_API void lvh_render_defaults(LvhRender*);
// Returns 1 on success.
LVH_API int lvh_render(LvhSession*, const LvhRender*);

// --- Dialogs (a plug-in has no message loop of its own) ------------------------
// Native open dialog. `patterns` like "*.lrc;*.srt;*.txt". Returns 1 when a
// file was chosen, copied into `path` (UTF-8).
LVH_API int lvh_choose_file(const char* title, const char* patterns, char* path, int capacity);

#ifdef __cplusplus
}
#endif
