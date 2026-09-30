# lyricVST and audioLAB inside After Effects and DaVinci Resolve

Both products also run as plug-ins that draw **straight into the host's own
viewer**, with an **alpha channel**, so the result is just another layer in an
edit. They react to audio, not through a preview window.

```
Host/
  Core/         headless renderer (the plug-in's own renderer) behind a C API: HostApi.h
  OpenFX/       DaVinci Resolve (and any OpenFX host)       -> lyricVST.ofx.bundle, audioLAB.ofx.bundle
  AfterEffects/ After Effects effect (needs Adobe's SDK)    -> lyricVST.aex / audioLAB.aex (.plugin on macOS)
  Tests/        HostChecks.cpp (both editions)
```

## What the user gets

* **Transparent Background** is the first control (After Effects: "Transparent
  Background (Alpha)", OpenFX: "Transparent Background"). On, only the light is
  drawn on a transparent background. *Matte* chooses how alpha is made:
  **Light** (glow on black becomes alpha by brightness, like a screen blend:
  CRT, neon, visualizers) or **Key** (removes the background colour: paper and
  material looks). *Background Level* sets what counts as background; *Matte
  Gain* makes the alpha denser. Output is premultiplied.
* **Look**: the factory looks, or the look of a project made in the app
  (`.lyricvst` / `.audiolab`: its look, timing, snapshots, drops, Blend lane
  and song). **Size**, **Glow** and **Audio Reaction** scale the look's own values.
* **Lyrics** (lyricVST): an `.lrc`, `.srt` or `.txt` file, or an app project.
  OpenFX also has a lyrics text box (LRC times, or one line per cue).
* **Audio** (see below).

## After Effects

Install the `.aex` (Windows) or `.plugin` (macOS) into
`Adobe After Effects <version>/Plug-ins/`. The effect is under **Effect >
Hainstorm**. Apply it to a solid (comp-length, at the comp start) for a lyric /
visualizer layer; the layer's own pixels are replaced. Tick **Draw Over Layer**
to apply it to footage or an adjustment layer and composite over it.

Audio is the comp's own:

* **Analyze Comp Audio** renders the comp's mixed audio (the audio in the
  timeline) and stores it; the look then follows it exactly, including the
  scope, spectrum and meters. Click it again after the audio changes.
  (The layer's start time in the comp is remembered at that moment: analyse
  after placing the layer, or use *Audio Offset*.)
* **Audio file** uses a song file instead.
* **Manual levels** uses the Bass / Mid / Treble sliders, which you can pick-whip
  to *Convert Audio to Keyframes* (or expressions) to follow any layer live.

Saved in the project: the lyrics / project (hidden State parameter) and the song
path. The analysed comp audio is cached as a WAV in
`~/Library/Hainstorm/<product>/HostCache` (macOS) /
`%APPDATA%\Hainstorm\<product>\HostCache` (Windows); analyse again on another machine.

8- and 16-bit-per-channel projects render natively; 32-bit projects are
converted by After Effects.

## DaVinci Resolve

Copy `lyricVST.ofx.bundle` / `audioLAB.ofx.bundle` into `/Library/OFX/Plugins`
(macOS) or `C:\Program Files\Common Files\OFX\Plugins` (Windows). They appear
under **OpenFX > Hainstorm**, as a filter (draws over the clip) and as a
generator (a transparent layer: use it on an upper track).

**Resolve's OpenFX plug-ins cannot read the timeline's audio** (OpenFX has no
audio access), so the audio is chosen explicitly: set **Audio File** to the same
song that is on the timeline, and **Audio Offset** to where it starts. Or
choose **Manual levels** and keyframe Bass / Mid / Treble. A project's own song
is used when Audio File is empty.

## Building

```
cmake -B build -DLYRICVST_BUILD_HOST_PLUGINS=ON -DLYRICVST_BUILD_TESTS=ON \
      [-DAE_SDK_DIR=<AfterEffectsSDK>/Examples] [-DOFX_DIR=<openfx checkout>]
cmake --build build --target lyricVSTOfx audioLABOfx      # Resolve
cmake --build build --target lyricVSTAE audioLABAE        # After Effects
ctest --test-dir build -R HostChecks
```

OpenFX headers and support library are fetched from
AcademySoftwareFoundation/openfx unless `OFX_DIR` is given. The After Effects
SDK is Adobe's (free download, not redistributable), hence `AE_SDK_DIR`.

## Status

Verified on Linux: the core (`HostChecks`, both editions: scripts, alpha mattes,
audio reactivity, scope/spectrum from real samples, seeking, all pixel layouts,
project import), and the OpenFX plug-ins loaded, described, instantiated and
rendered (generator and filter contexts, both products) inside the OpenFX
project's own reference host. **Not yet built or run:** the Windows/macOS
builds, Resolve itself, and the After Effects plug-in, which needs Adobe's SDK
and After Effects. It is written against the SDK from its documented API; the one
place most likely to need a touch-up for a given SDK release is the AEGP audio
call in `AfterEffects/AeAudioBake.cpp` (suite versions), which is isolated there.
