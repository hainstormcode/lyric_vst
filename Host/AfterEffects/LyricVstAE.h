#pragma once

// lyricVST / audioLAB as an After Effects effect. Written against the Adobe
// After Effects SDK (https://developer.adobe.com/after-effects/); build with
// -DAE_SDK_DIR=<the SDK's folder> (see Host/README.md).
#include "AEConfig.h"
#include "entry.h"
#include "AE_Effect.h"
#include "AE_EffectCB.h"
#include "AE_Macros.h"
#include "Param_Utils.h"
#include "AE_EffectCBSuites.h"
#include "String_Utils.h"
#include "AE_GeneralPlug.h"
#include "AEGP_SuiteHandler.h"

#include <string>
#include <vector>

// The effect's version as After Effects stores it (1.0.0, release, build 1).
// The same number is in the PiPL (LyricVstAE_PiPL.r).
#define LVAE_VERSION 525825

// Global out flags; the PiPL must carry exactly the same value.
//   PF_OutFlag_DEEP_COLOR_AWARE (16-bit) | PF_OutFlag_NON_PARAM_VARY (the picture follows time)
#define LVAE_OUT_FLAGS 0x02000004
#define LVAE_OUT_FLAGS2 0x00000000

// Parameter order (what the Effect Controls panel shows). Keep these stable:
// changing the order changes how saved projects read their parameters.
enum
{
    P_INPUT = 0,
    P_TRANSPARENT,      // Transparent Background: the alpha box, first
    P_MATTE,
    P_LEVEL,
    P_SOFTNESS,
    P_GAIN,
    P_OVER_LAYER,
    P_LOOK,
    P_SIZE,
    P_GLOW,
    P_REACTION,
    P_DRAFT,
    P_SCRIPT_TOPIC,
    P_SCRIPT_BUTTON,
    P_PLAIN_SECONDS,
    P_SCRIPT_OFFSET,
    P_SCRIPT_TOPIC_END,
    P_AUDIO_TOPIC,
    P_AUDIO_SOURCE,
    P_ANALYZE,
    P_CHOOSE_AUDIO,
    P_AUDIO_OFFSET,
    P_BASS,
    P_MID,
    P_TREBLE,
    P_AUDIO_TOPIC_END,
    P_STATE,            // Hidden: the song file's path and the script (project or lyrics), in the AE project
    P_CACHE_ID,         // Hidden: which analysis of the comp's audio is in the cache
    P_LAYER_OFFSET,     // Hidden: where the layer starts in the comp (seconds), kept by Analyze
    P_COUNT
};

// Disk IDs: permanent, unique, never reused.
enum
{
    ID_TRANSPARENT = 1, ID_MATTE, ID_LEVEL, ID_SOFTNESS, ID_GAIN, ID_OVER_LAYER, ID_LOOK, ID_SIZE, ID_GLOW, ID_REACTION,
    ID_DRAFT, ID_SCRIPT_TOPIC, ID_SCRIPT_BUTTON, ID_PLAIN_SECONDS, ID_SCRIPT_OFFSET, ID_SCRIPT_TOPIC_END,
    ID_AUDIO_TOPIC, ID_AUDIO_SOURCE, ID_ANALYZE, ID_CHOOSE_AUDIO, ID_AUDIO_OFFSET, ID_BASS, ID_MID, ID_TREBLE,
    ID_AUDIO_TOPIC_END, ID_STATE, ID_CACHE_ID, ID_LAYER_OFFSET
};

enum { SOURCE_COMP = 1, SOURCE_FILE = 2, SOURCE_MANUAL = 3 }; // Popup values (1-based).

// AeAudioBake.cpp: the audio the comp plays, as interleaved stereo floats.
// Returns false and fills `error` when it cannot be read.
bool bakeCompAudio(PF_InData* in_data, std::vector<float>& interleaved, double& sampleRate,
                   double& layerOffsetSeconds, std::string& error);
