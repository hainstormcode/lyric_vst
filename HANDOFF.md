# lyricVST — Full Handoff Document

## Project Overview
A JUCE-based VST3/AU plugin that displays lyric text on a CRT-styled preview with audio-reactive visuals, allows recording timing via down arrow during playback, and renders a matching video during the DAW's own offline audio bounce. Built with C++20, JUCE 8.0.6, and FFmpeg on macOS.

### Two products: lyricVST and audioLAB
**audioLAB** is the cheaper audio visualizer edition, built from this same code by a second plugin target (`AudioLab`, CMake option `LYRICVST_BUILD_AUDIOLAB`, default ON) with `LYRICVST_AUDIOLAB=1`. It has its own identity (`com.hainstorm.audioLAB`, plugin code `AUDL`, name `audioLAB`), its own library folder (`~/Library/Hainstorm/audioLAB`: presets, templates) and its own factory looks (`audioLabBuiltInPresets` in PresetManager.cpp) and startup look (`audioLabStartupDefaults`: clean and bright, no visualizer shown; the spectrum gets a glowing colour when turned up).
- **The switch:** `Source/Edition.h` (`Edition::audioLab`, `Edition::lyrics`, `productName`, `libraryFolder`). `LookControls.h` keeps every control in `allLookControls`/`allLookPages`/`allLookStages`; `lookControls`, `lookPages` and `lookStages` are compile-time filtered copies for the edition (identical for lyricVST), so parameters, Design, presets, snapshots, search, randomise and beat targets follow. audioLAB drops the Quick macros, Type, Melisma, Decode, Ransom, Living Letters, Watercolor, Cut-Paper and Repetition pages plus Keep readable, text shadow, Echo and Drop hits, and rewords controls that mention the lyric (`EditionDetail::audioLabWording`, page and stage wording). A dropped control's section heading passes to the next kept one.
- **Editor:** no script rail, timeline, timing buttons, status line, welcome, quick start, tour or Newcomer Demo; `makeEditorRegions` gives the preview and Design side by side. The preview and the exporter never draw text in audioLAB. The export checklist checks that a visualizer is on instead of the lyric checks. There is no typeface parameter (readers of `font_choice` must allow for its absence).
- **Tests:** `AudioLabChecks` (ctest; no lyric parameters, pages or wording, own library and looks, editor without lyric UI, rendering; `AUDIOLAB_DUMP=<dir>` writes each factory look's still) and `AudioLabEditorSnapshot` (EditorSnapshot built against audioLAB).
- The Looks library's stills render with `AudioVisual::demoFrame()` (a fixed moment of music), so visualizers show there in both products.

### The apps (Standalone): lyricVST and audioLAB without a DAW
Both products also build as applications (JUCE's `Standalone` format, `LyricVST_Standalone` / `AudioLab_Standalone`, with `JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1`, so the window, menus and transport are ours, not JUCE's default holder). The app stands in for a DAW: it plays the project's song through the plug-in, keeps undo, saves projects and renders exports itself. They are products, built to be installed on other machines (see "Before the apps ship" below).
- **`AppMode.h`**: `AppMode::isStandalone()`, set once at startup; `AppMode::pick(plugin, app)` gives DAW-free wording (timing hints, the export page, tooltips, the tour, the checklist). In the app, `LyricManager::isFollowingBlendLane()` is always true (no automation, so Blend follows the lane).
- **`AppHost.h`**: what the editor asks of the app (the song, the transport, the tempo, `startExport`). The processor holds it (`setAppHost`, nullptr in a DAW); the editor's app features appear only when it is set.
- **`AppEngine`** (implements AppHost): the song is an `AudioTransportSource` over the file (resampled to the device), played by the device callback through `processBlock`; its position is the plug-in's play head (time, playing, and bpm/ppq/4-4 when a tempo is set), so preview, timeline, timing taps and beat effects follow it as they follow a DAW. Seeking works without a device. **Export** (`startExport`): the device leaves the plug-in alone (`exporting`), the plug-in is put non-realtime at the file's own sample rate, `armDawExport` gets `fromApp` + `expectedSeconds`, and a worker reads the whole file in 1024-sample blocks through `processBlock`, exactly like a DAW's offline bounce (the exporter's bounded queue paces it), then `VideoExporter::finishInput()` ends it at once (a DAW bounce ends on a timeout). Afterwards the plug-in is re-prepared at the device's rate. The session state (song path, absolute and relative to the project; tempo; position) is saved with the project.
- **`AppUndo.h`**: the app's undo host. It listens to the processor like a DAW (parameter changes and gestures; the content revision parameters bring script and snapshot edits back through `applyPendingContentEdit`): changes inside one gesture, or together in one message-loop pass, are one step. `render_scale` (preview quality) is not recorded. Undo while a text field has focus undoes the text instead. `onChange` marks the project edited (playing never does).
- **`AppProject`**: `.lyricvst` / `.audiolab` files, XML `<HainstormProject product version savedBy>` with `<Session>` (song, tempo) and `<PluginState>` (base64 `getStateInformation`: exactly what a DAW saves). Saving writes a sibling `.saving` file and moves it over (no half-written projects). Loading refuses other products, newer format versions and damaged files, and reports a missing song so the app asks where it went (relative path first, so a moved folder keeps its song).
- **`StandaloneApp.cpp`**: `StandaloneApp` (JUCEApplication, `START_JUCE_APPLICATION` under `JucePlugin_Build_Standalone`), one `AppSession` (processor + engine + undo) per project; New/Open build a fresh session and swap it in (the editor is deleted before its processor). `FileBasedDocument` handles save / save as / "save changes?" on New, Open and Quit; a new project's first save goes to `<Desktop>/lyricVST Saves` (`audioLAB Saves`), created then (`ProjectDocument::getSuggestedSaveAsFile`); Open starts in the folder of the last project opened or saved (the Saves folder until then); recent projects, window position and the audio device live in `~/Library/Application Support/Hainstorm/<product>/<product>.settings` (Windows: `%APPDATA%\Hainstorm\...`). Menus: File (New, Open, Open Recent, Save, Save As, Add/Replace Song, Remove Song, Export Video), Edit (Undo, Redo), Transport (Play/Pause, Go to Start), Help (About); Audio Settings (output device, output only: no microphone permission) is in the app menu on the Mac and the File menu on Windows. Space plays and pauses and Home returns to the start unless a text field takes the key. One instance: a double-clicked project opens in the running app (`anotherInstanceStarted`); `DOCUMENT_EXTENSIONS` registers the file types. Dropping a project on the window opens it; dropping a song uses it. Quitting during an export asks first and stops it.
- **Blend in the apps:** Blend follows the timeline's Blend lane once it has points. `PresetBlendBar::updateCommanded` then greys out the Blend slider (it shows where the lane puts Blend at the playhead), hides the snapshot circles, and shows the note "Blend Automation Active" under it, until the lane is cleared (right-click the lane > Clear the lane). With no lane points the slider moves Blend by hand.
- **Editor in the app:** the timeline card holds the transport (Play/Pause, time / length, BPM) after its title; the timeline gets an **audio track** under its lanes (`TimelineComponent::setAppHost`): the song's waveform (`AudioThumbnail`) with its name, a dashed drop zone when empty ("Drop a song here, or click to choose one"), highlighted while a file is dragged over the window; click or drag it (or the ruler) to move the playhead; right-click to replace, remove or reveal the song. A new song fits the timeline to its length. audioLAB's app gets a timeline too (Blend lane over the whole track, no cues: `setShowsCues(false)`), since Blend has no DAW automation to follow. The export page renders straight away ("Export"), with real progress (the song's length is known) and the encoder in use in the status line; **Cancel export** shows while rendering or finishing (the same button as Export; it stops the render, deletes the unfinished video and returns to ready); in a DAW there is only Disarm before the bounce.
- **GPU encoding:** `ExportSettings::hardwareEncoding` tries the first GPU H.264 encoder this machine can open (`VideoExporter::hardwareEncoderCandidates`: `h264_nvenc` then `h264_amf` on Windows, none elsewhere; probed once in the background, `findHardwareEncoder`), falling back to x264 when there is none or it fails to open. The export page shows a "Hardware acceleration" checkbox wherever the build has candidates (Windows), enabled and on when the probe finds one ("Encodes with NVIDIA NVENC (GPU)"), otherwise disabled with the reason. This applies to the Windows plug-ins as well as the apps. The encoders load the NVIDIA / AMD driver at run time, so one build serves every PC. Tests exercise the path with Apple VideoToolbox (`setHardwareEncoderCandidatesForTesting`).
- **Songs:** WAV, AIFF, FLAC, Ogg and MP3 everywhere (`JUCE_USE_MP3AUDIOFORMAT`); M4A/AAC through Core Audio on the Mac and Windows Media Foundation on Windows (`JUCE_USE_WINDOWS_MEDIA_FORMAT`).
- **Tests:** `LyricVSTAppChecks` and `AudioLabAppChecks` (the same `Tests/AppChecks.cpp` for each edition): loading and refusing files, playback through the plug-in and its play head, seeking and tempo, whole-song exports on the CPU and the GPU checked with libavformat (length, audio and video streams), refusing to export without a song, undo (gestures, grouped looks, script edits, playback is not an edit), project save / reopen / moved folder / missing song / other product / junk, templates with the song and playhead (in the app and in a DAW), saved projects loaded as templates (looks, song, tempo, playhead, not the script; a missing song), and the editor's app features (timeline and transport shown, drops, Play, the export page). `APP_DUMP=<dir>` writes each app's window.

#### Before the apps ship
- **Installers: done** (`installer/`, see `installer/README.md`). Mac: `installer/mac/build-installers.sh` makes one .pkg per product from `dist/mac` (choices: app in /Applications, VST3 and AU in /Library/Audio/Plug-Ins; `BundleIsRelocatable` off; an AU postinstall restarts `AudioComponentRegistrar`), `--sign` / `--notarize` sign inside out, build with `productbuild --sign`, notarize and staple. Windows: `installer/windows/installer.nsi` (NSIS 3.08+, free with a zlib licence, one script for both products: `/DPRODUCT=`; chosen over Inno Setup 6.5+, which asks commercial users to buy a licence) via `build-installers.ps1` (components app + VST3 + optional desktop shortcut, Program Files + Common Files\VST3, Start menu, `.lyricvst` / `.audiolab` association, per-product uninstall key `Hainstorm <product>` that must never change; an update reuses the installed folder and parts and replaces the whole VST3 bundle), `-Sign` signs every .exe / .vst3 with `WINDOWS_SIGN_COMMAND` and NSIS signs the uninstaller and setup through `!uninstfinalize` / `!finalize` lines the script writes to `sign.nsh`. The .nsi was compiled with makensis 3.09 and installed / updated / uninstalled silently under Wine (files, shortcuts, registry, stale files removed on update, the other product untouched); the PowerShell script itself has not been run.
- **Signing: documented in `SIGNING.md`** (certificates, commands, and what skipping each part costs).
- **No activation or licence checks.** Buyers get the installer from the itch.io sale (first install and updates); there is no activation system, demo mode, watermark or export restriction. An earlier design (a one-time online activation with signed licence files, plus a watermarked demo) was built and removed; it is in git history (commits `2d07e4a` and `aaa5d27`).
- **Mac FFmpeg: done by `build-mac.sh`** (see Build System). Only builds configured without `LYRICVST_FFMPEG_PREFIX` (quick development builds) still use Homebrew's FFmpeg and must not be shipped.
- **Licensing.** x264 (and FFmpeg built with `gpl`) is GPL: shipping it inside a closed-source product needs a commercial x264 licence (x264 LLC) or a build without x264: `build-mac.sh --lgpl` already makes the Mac one (H.264 by VideoToolbox, which `avcodec_find_encoder(AV_CODEC_ID_H264)` then picks); Windows would need an LGPL FFmpeg with the GPU encoders or OpenH264. FFmpeg's LGPL/GPL notices and JUCE's licence terms belong in the About box and installer.
- **Icons and identity.** No app icon yet (`ICON_BIG` / `ICON_SMALL` in `juce_add_plugin`); the apps share their plug-in's bundle ID (`com.hainstorm.LyricVSTv2`, `com.hainstorm.audioLAB`) and version (`project(... VERSION)`).

---

## Project Structure

```
lyric_vst_opus/
├── CMakeLists.txt, HANDOFF.md, plan.md, UX_PLAN.md
├── Source/
│   ├── PluginProcessor / PluginEditor     host state, snapshots, editor layout
│   ├── LyricManager, LyricRenderContext   script (sections, word marks), cue timing,
│   │                                      drops, Blend lane; per-frame cue facts
│   ├── AudioAnalyzer, AudioVisual         band levels, scope/waveform/loudness feed
│   │
│   │   The look
│   ├── LookParams.h        every visual setting of one look
│   ├── CreativeEffects.h   the effect values inside a look (data only)
│   ├── LookControls.h      THE registry: every control once, in look stack order
│   │                       (ID, name, page, section, range, unit, field). Parameters,
│   │                       presets, snapshots, search, randomise, beat targets and
│   │                       the colour picker all read it.
│   ├── LookAdvice.h        why a control does nothing (+ fix), interaction badges,
│   │                       first-use tips, contrast, solo / before-after, randomise ranges
│   ├── LookModifiers.h     per-frame changes: macros, Repetition, Beat choreography, drops
│   ├── PaletteTools.h      palette from an image (kept readable)
│   ├── ColourPicker        colour swatches and the picker overlay (hue + saturation/value or mix)
│   ├── ColourLut.h         .cube LUT loading (3D and 1D) and trilinear lookup
│   ├── FrameFormats.h      16:9 / 9:16 / 1:1 / 4:5: preview shape, safe areas, export sizes
│   │
│   │   Rendering (see "Rendering engine" below)
│   ├── FrameRenderer       one output frame: a look, or two snapshots + transition
│   ├── Transitions         dissolve, weighted swipe, CRT channel, tape tear
│   ├── LookRenderer        one look to an image, in named stages (LookFrame)
│   ├── RenderCost.h        per-stage timing of preview frames (the LOAD meter)
│   ├── LyricText           fonts, plain / letter-effect / posed layout, auto wrap
│   ├── RenderKit.h         float layers, blurs, noise, CRT warp, row thread pool
│   ├── LyricPreview        the preview component and its render thread
│   ├── LetterStyle         Melisma, Decode, Ransom, Living Letters vines, word marks
│   ├── PosedLayout         the Cut-Paper stage: word poses, stop-motion arrival
│   ├── Watercolor, CutPaperStage   the two materials
│   ├── MaterialPalette, MaterialLight, MaterialGlyphField, MaterialMath
│   │
│   │   Editor
│   ├── DesignPanel         the look stack (stages > pages > controls)
│   ├── QuickStart.h        the six-step guided first run
│   ├── AudioRoutes.h       Audio response > "Moved by audio" list
│   ├── PresetBlendBar.h    Blend slider, snapshot strip + snapshot tools, transition nodes
│   ├── TimelineComponent   cues, section band, drops, Blend lane (apps only)
│   ├── LyricLineEditor     script rows, sections, word marks, reading-speed warnings
│   ├── ExportPanel, NewcomerTour, PreviewWelcome, HoverHelp, ...
│   ├── PresetManager, TemplateManager, PresetBlend.h, StartupDefaults.h
│   └── VideoExporter       offline export during the DAW bounce
└── Tests/                  checks (ctest) plus review tools:
    EffectGallery (contact sheets of every effect pair) and
    CompatMatrix (pairwise parameter compatibility report)
```

### Rendering engine
`FrameRenderer::render` is the entry point for preview and export. Without a
snapshot bank it renders one look with `LookRenderer::render`; with one it
renders the two snapshots either side of Blend and combines them with the
node's transition (`Transitions`). `LookRenderer` runs a `LookFrame` through:

1. `resolveLook`: quick macros (`LookModifiers::applyMacros`), bypass, type
   sized to the frame's shorter side (vertical frames), auto wrap, then
   Repetition / Beat / drop modifiers and the automatic effect combination
   (Cut-Paper poses the CRT lyric; CRT texture reaches the materials).
2. `buildLyricLayers`: shadow, lyric light, visualizations, unlit artwork
   (vines, Ransom scraps), with a per-thread cache for export.
3. `buildLightLayers`: glow, bloom, the vines' own glow.
4. `buildMaterials`: `WatercolorFrame`, `CutPaperStageFrame` and the
   artwork they lay in their own medium.
   Watercolor seeps: `MaterialGlyphField::seep()` (built once per field,
   on first use) seeds every piece of ink at a random, stable deep point and
   measures travel from it through the letter (Dijkstra; 2.4x slower into a
   28 px ring of paper). Letters start staggered along the ink direction
   plus a little randomness; the front spreads like capillary flow (sqrt of
   time), feathered by paper fibres, with water running ahead of the
   pigment and a darker rim just behind the moving edge.
5. `prepareShading`: per-frame constants.
6. `shade`: per pixel, `shadeCrt` (coverage) -> palette -> `materialAt` ->
   `applyTubeSignal` -> `applySceneToMaterials` -> `finish` (vignette, grade).
   Materials are seen through the tube's curvature but continue past it
   (`signal`); the tube's scanlines/noise/static over them (`signalTexture`)
   are scaled by the materials' share of the frame, since the CRT share
   carries its own, so Blend out of a paper look has no end jump;
   (no pull to the background beyond the tube), so Blending from a paper
   look to a curved one shows no tube outline.
   RGB split on the materials is a per-row horizontal shift of the material
   term after they are sampled once (full quality, no extra material samples).
   On the CRT surface, when the lyric is darker than the background
   (`splitSign` < 1), the split's colour is mirrored around its brightness so
   the fringes stay red/blue instead of turning cyan/yellow.

Each stage is wrapped in a `RenderCost::Scope`; the preview's render thread
points `RenderCost::sink()` at a local cost so the LOAD meter and the export
estimate see real stage timings. Nothing else pays for it.

Everything depends only on cue time, song time, audio and seeds, so seeking,
preview and export agree. Refactors should keep renders byte-identical:
render the EffectGallery sheets before and after and compare them.

---

## Build System (CMakeLists.txt)

- **CMake 3.22+**, policy CMP0177 NEW, `LANGUAGES C CXX`, C++20
- **JUCE 8.0.6** via `FetchContent` (JUCE 7 did not compile on macOS 26)
- **Plugin formats:** VST3 + AU on macOS; VST3 on Windows; plus the Standalone app on both (see "The apps")
- **Mac release builds:** `build-mac.sh` (`--install` also installs; `--lgpl` leaves out x264). It downloads pinned, checksummed sources into `build-mac/src` (nasm 2.16.03 as a build tool, x264 build 165, FFmpeg 7.1.2), builds x264 and a minimal static FFmpeg for arm64 and x86_64 (`--disable-autodetect --disable-everything` plus only what lyricVST uses: libx264 / h264_videotoolbox / aac encoders, h264 / aac / pcm decoders, mp4 / mov muxers, mov / wav demuxers, file / pipe, the filters the ffmpeg tool needs; VideoToolbox and AudioToolbox), lipos them into `build-mac/ffmpeg-7.1.2-<gpl|lgpl>/universal`, then builds all six targets universal (macOS 11+) with `-DLYRICVST_FFMPEG_PREFIX=<that>`. CMake then links the static libraries (flags from that prefix's own pkg-config files) and copies its `ffmpeg` tool into each bundle's `Contents/Helpers`, where `bindAudioWithFfmpeg` looks after the binary's own folder. The script collects `dist/mac` (`*.app`, `VST3/`, `Components/`) and fails if any binary links something outside `/System/Library` and `/usr/lib` or is not universal. Without `LYRICVST_FFMPEG_PREFIX`, CMake keeps using Homebrew's FFmpeg through pkg-config (fine for development, not for shipping).
- **Windows:** built natively with MSVC by `build-windows.ps1` (Visual Studio 2022 or Build Tools with "Desktop development with C++", plus Git). It bootstraps vcpkg in `build-windows\vcpkg`, builds a static FFmpeg with x264 and the `ffmpeg.exe` tool (`x64-windows-static`, static MSVC runtime), builds both VST3s and both apps (`LyricVST_VST3`, `AudioLab_VST3`, `LyricVST_Standalone`, `AudioLab_Standalone`), copies `ffmpeg.exe` next to each plug-in binary and each app (`LYRICVST_FFMPEG_EXE`, which `bindAudioWithFfmpeg` finds there first) and collects them in `dist\windows` (`VST3\*.vst3`, `lyricVST\`, `audioLAB\`; `-Install` also copies the VST3s to `C:\Program Files\Common Files\VST3`). FFmpeg is built with the `nvcodec` and `amf` features for NVENC / AMF when vcpkg can (falling back without them; the script prints which GPU encoders the build has). JUCE 8 refuses MinGW (`#error` in juce_TargetPlatform.h), so cross-compiling from macOS would need clang-cl with Microsoft's SDK. On MSVC, CMake takes FFmpeg from vcpkg's `find_package(FFMPEG)` instead of pkg-config. The Windows build has not been compiled or run from here yet.
- **Shipping product:** `lyricVST` by Hainstorm. The original V1 plugin is retired; both its VST3 and AU bundles were moved to Trash at the user's request.
- **Visible branding:** `PLUGIN_NAME`, `PRODUCT_NAME`, description, wordmark, and generated `lyricVST_...` export filenames all use `lyricVST`. Internal bundle ID `com.hainstorm.LyricVSTv2`, plugin code `LYV2`, serialized state tags, source/build target names, and the existing `Hainstorm/LyricVST/Presets` directory deliberately remain stable for compatibility. Do not change them to the retired V1 identity.
- **Plugin identity:** Company "Hainstorm" (HAIN), Plugin "LYV2"
- `EDITOR_WANTS_KEYBOARD_FOCUS TRUE`, `NEEDS_MIDI_INPUT TRUE`, `COPY_PLUGIN_AFTER_BUILD TRUE`
- `LYRICVST_COPY_PLUGIN_AFTER_BUILD` can be set OFF for sandboxed/CI builds; it defaults ON for normal local installation
- **FFmpeg linking:** `pkg-config` for libavcodec, libavformat, libswscale, libavutil. `find_library` resolves full paths. Linked to all format targets via foreach loop.
- **JUCE modules:** `juce_audio_utils`, `juce_audio_processors`, `juce_gui_extra`, `juce_dsp` (no OpenGL: the preview is software-rendered and presented as an image)
- **Compile defs:** `JUCE_WEB_BROWSER=0`, `JUCE_USE_CURL=0`, `JUCE_VST3_CAN_REPLACE_VST2=0`
- Installed to: `~/Library/Audio/Plug-Ins/VST3/lyricVST.vst3` and `~/Library/Audio/Plug-Ins/Components/lyricVST.component`. Retire any previously installed `LyricVSTv2.vst3` when installing the renamed bundle to avoid duplicate plugin identities. Old V1 sessions are not automatically migrated to V2.

---

## Renderer notes

### Renderer performance notes
- `RowThreadPool` (RenderKit.h) is a persistent worker pool shared by all renders; `runRowsParallel` hands it row chunks and the caller works too. Glow is a separable 7+7-tap pass, mathematically equal to the old 7×7 bilinear grid.
- **Custom fonts are per processor:** `refreshCustomFont` loads `CustomFontState` (file, key, typeface) whenever `custom_font_path` changes (selection, undo, any state restore via `restoreContentHistory`). `getRawLookParams` puts it in `LookParams::customFont`; `PresetBlend::resolve`/`interpolate` pass it to stored looks. The editor never sets fonts on the renderer. Thread-local caches compare the look without its font pointer plus the font key, so no typeface outlives its processor. The preview uses the per-thread text/shadow cache (`useTextCache = true`).
- The preview component is plain software (no OpenGL): the worker renders, sets `frameReady`, and the 15 Hz timer repaints only then. Scenes render through `LookRenderer::render`; `FrameRenderer::render` composites transitions from those images.
- `LookControls.h` (`lookControls`) is the single list of look controls. Parameters, preset XML (`PresetManager::toXml/fromXml`, which also reads older camelCase attributes), snapshot state and interpolation (`PresetBlend`), templates, the look layer, randomise, beat targets, search and history loop over it. Add a new control there (in its page's place) and it appears everywhere.
- `processBlock` must not read `LyricManager` (the message thread edits it).
- **Menus on Windows** (`LyricLookAndFeel`): opaque background and no drop-shadow windows (`getMenuWindowFlags() == 0`). A translucent JUCE popup menu on Windows is a layered window with four blurred shadow windows built on every open (about half a second for the snapshot and transition menus). Item text widths are cached (`popupTextWidths`).
- **Loudness art (sun / moon):** `lu_glow` (Glow) sets the sun disc's light (0% a dim crisp disc, 50% the usual soft sun, 100% twice the light: the sun never disappears) and the moon's shine (body, earthshine, craters); `lu_edge` (Edge glow) sets the sun's ring and the moon's halo. The moon's halo is annular (nothing at the centre, strongest at the rim): a centre-peaked halo shone through the moon's shadow as a bloom.
- **Off-screen images are software images** (`juce::Image(..., juce::SoftwareImageType())`) everywhere in the render pipeline. JUCE 8 on Windows makes a plain `juce::Image` a Direct2D (GPU) image, and drawing the audio visualizers (paths, strokes, gradients) into those and reading the pixels back left them invisible in audioLAB on Windows, while everything computed in floats still showed. Software images draw and read back the same on every platform.

### Templates, preset banks and the newcomer demo
- **Library folder:** `PresetManager::getLibraryDirectory()` = `~/Library/Hainstorm/LyricVST` (presets in `Presets/*.xml`, templates in `Templates/*.lyrictemplate`). Tests call `PresetManager::setLibraryDirectoryForTesting(scratch)` and must never touch the real library. `PresetManager::toXml/fromXml` is the preset format shared with banks.
- **Templates** (`TemplateManager`): an XML `LyricVSTTemplate` (name, version, blend, custom_font_path) containing a `PresetBlend` state with every snapshot, transition and the entered index; the entered snapshot is taken from the look layer. Lyrics are not included. A snapshot whose look (fields, effects, font choice) exactly equals an existing preset is stored as a reference (`preset`, `preset_factory`) instead of full values, preferring factory presets. On load, references resolve by name; a missing preset gives a default look named "… (missing)" and the status message lists it. `LyricVSTAudioProcessor::applyTemplateBank` applies it as one undoable content edit, loads the look layer, sets Blend (one gesture) and keeps the template's entered snapshot until Blend moves.
- **Templates in the app** also keep the song: a `Session` child (`audio` = the song's absolute path, `tempo`, `position` = the playhead), written by `capture` whenever the processor has an `AppHost` with a song. `applyTemplate` in the app loads that song (unless it is already loaded), sets the tempo and moves the playhead; a missing song is named in the status message and the look still loads. In a DAW (no `AppHost`) templates carry no `Session`, and a template's `Session` is ignored. Templates without one leave the app's song alone.
- **App projects as templates:** `AppProject::readAsTemplate(file, error)` turns a `.lyricvst` / `.audiolab` project into a template tree: the `PresetBlend` bank from its plug-in state (which already holds the edited look in the entered snapshot), Blend and the custom font from its `PARAMETERS`, and a `Session` with its song (found as `AppProject::load` finds it: `AppEngine::findSong`, beside the project first), tempo and playhead. Not the script. **Project > Load template** lists the app's recent projects (`AppHost::getRecentProjects`, the app's Open Recent list, so the project saved when quitting is there next time) under "Your projects", plus **From a project file...** (also in the plug-in, where only the looks load). Loading one clears `template_name` (it is not one of your templates).
- **Preset banks** (`.lyricbank`): a 12-byte `LYRICVSTBANK` header, an int version (1), then gzip XML `LyricVSTBank` with `Presets` (user presets) and `Templates` (user templates). Import skips identical presets, renames clashes ("name (2)"), rewrites user-preset references in imported templates to match, and renames template clashes.
- **Newcomer demo:** a factory template referencing three factory presets: **Tuff** (a copy of the user's "tuff"), **Minimalist CRT** and **Night Signal**, with transitions CRT channel then Blend. Loading it adds `newcomerDemoLyrics()` to an empty script and starts `NewcomerTour` (11 steps: welcome, script, timing, preview, the look stack, Words, Colour, Looks, snapshots and Blend, export, "make it yours"). The tour dims the editor except the highlighted area, which stays clickable; Esc/arrows/Back/Next/"Skip to quick start". When the tour ends (or is skipped) the Newcomer Demo continues with `QuickStartPanel` in the right rail: six steps that each do their step (add lyrics and tag the chorus, arm timing, browse looks, Size/Colour/Energy sliders, one look per section, export) and tick off when done. The demo is reachable only as a whole: **Project > Newcomer Demo** and the empty-project welcome's primary button; there is no separate tour or quick start entry. *One look per section* tags sections from repeated lines, or, when nothing repeats and nothing is tagged, alternates Verse/Chorus every four lines; it makes the snapshots even before the lines are timed (the Blend lane needs timing).
- **Toolbar Project menu:** in the app first **Load recent saves** (the app's Open Recent list, newest first: opens the project itself through `AppHost::openProject`, asking to save changes first), then Load template (your templates, then your projects: see above), Save template (overwrites the template last loaded or saved, tracked in the `template_name` state property; prompts when there is none), Save as template (themed AlertWindow name prompt), delete, export/import preset bank (native file choosers), show library folder, Newcomer Demo. Results appear as accent notices in the help strip (`HoverHelp::showNotice`).
- **Looks** (toolbar) opens the Looks library (`openLooksLibrary`, restored from the pre-gallery preset library): a window over most of the editor with every look (Hainstorm collection, then yours) in a scrolling list and a 16:9 still preview rendered with the project's lyric. Apply look (or double-click / Return) applies it to the edited snapshot (`loadPreset` -> `applyLook`, one host gesture per changed control, snapshot renamed). Your looks also have Show in Finder and Delete; Save current look... reopens the window in save mode (name field, picking a name overwrites after confirmation). There are no recipes, stage looks or mood tags.

### The look stack (Design)
- `DesignPanel` home (page id 100, `DesignPanel::stackPageId`) lists the stages of `lookStages` in render order: Quick (the four macro knobs, right on the stack), Words, Colour, Medium, Artwork, Light, Lens, Scene & frame, Movement. Stage headers show only a title and purpose (no per-stage dice or locks); Randomise and Vary sit at the bottom of the stack. Each page row (`StackRow`) has a bypass dot (lit = on, Alt-click = solo in the preview) and an interaction badge from `LookAdvice::interactionBadge`. The control search field is in the toolbar (right of Project and Looks) and forwards to `DesignPanel::setSearchText` (Cmd-Backspace clears it; Escape only leaves the field); the stack then lists matching pages and controls, and a result reveals its control with a pulsing outline.
- Pages: `DesignPanel::pageId(LookPage)` = enum index + 1. Each page has a back link and its blurb (no "Try" lines, no Before/after). Control names repeat across pages (Glow, Size, Height), so each slider's component ID is its control id; tests find sliders by that. The Colour page adds "Colours from an image" (`PaletteTools`).
- Bypass dots: clicking the dot of an effect whose controls are all at their defaults switches it on (its main amount) so it can be tried at once; clicking again before anything changes puts every control of that page back to its default (`DesignPanel::triedPages`). Otherwise the dot bypasses as before. There are no inactive-control hint lines.
- Colours: every hue control is a swatch (`ColourSwatchButton`) that opens `ColourPickerOverlay`, drawn over the editor in the Save look dialog's style with the preview left clear. The lyric and background colours pick hue, saturation and value; visualizations, vines and split toning pick hue and their "Colour mix"; the rest pick a hue. Done keeps the colour, Cancel or Escape restores it.
- Right-click any control (slider or name): Reset, Pulse on the beat (bar...eighth), Follow the level of bass/mids/treble (fills a free Beat choreography slot), Stop pulsing, Show in Moved by audio, Different per section (snapshot per section).
- Preview overrides (`PreviewOverride`: solo page, hidden page) are applied by the editor to the look and a cached copy of the bank; they are never saved or sent to the host.
- **Registry units:** `count`, `toggle` (checkbox), `choice` (menu; labels in `choices`, `"@targets"` = modulation targets grouped by page), `hertz`, `lufs`. Stepped units are published with interval 1. Snapshot blends switch stepped values at the midpoint.
- **Look modifiers** (`LookModifiers.h`): macros first (Energy: glow/bloom/sensitivity/brightness/beat amount; Grit: noise/static/grain/paper tooth/grain/roughness/bleed; Chaos: ransom/scatter/tumble/decode symbols/curl). Camera shake is no longer a control; `LookParams::shake` is only set internally (repetition tremor, drop punch), then per frame Repetition, Beat choreography and drops. They never write host parameters. `targets()` lists every continuous control (index 0 = None).
- **Repetition:** `LyricRenderContext::repeatIndex`/`wordCount` come from `atTime` (earlier script lines with the same normalised words). One-word lines are ignored unless *Single words* is on.
- **Beat choreography:** four slots: target, *Follows* (on the beat, or the bass/mids/treble level), depth (fraction of the target's range), rate, triplet, attack, curve, offset. `context.beat` (PPQ) comes from the playhead (preview) and per export block, with a 120 BPM fallback. *Drop hits* scales drop markers.
- **Word marks** (script right-click): `e` emphasise (Emphasis size/light on Type & layout), `h` hold (Melisma's held word), `x` hide. `LetterStyle::active/reshapes` take the context, so marked lines use the letter engine.
- **Letter engine** (`LetterStyle`): Melisma, Decode, Ransom, Living Letters (see the page tooltips); the text cache is bypassed while they are active. `lettersOf` gives one entry per character: glyph positions when glyphs match the characters one to one, otherwise (ligatures such as "fl", "fi") prefix-width measuring, so no letter is lost. Living Letters: tendrils tremble sideways with the bass (Bass tremble; the growth path stays put) and, on main tendrils that have finished growing, tiny flowers open at the tips, seen from the side and facing along the tendril (green calyx, a fan of petals in a rough semicircle, orange centre; any colour but green) (Flowers = share of tips, Flower size scales them; they close again as the vines wilt; blending towards a look without Living Letters sets `CreativeEffects::livFade`, a non-control that `PresetBlend::interpolate` sets to the remaining share, and the petals fall off one by one in a random order per flower, tumbling down and fading, centre and calyx last, while the vines shrink).
- **Audio visualization** (`AudioVisual.h/.cpp`): the Visualizers stage (enum `LookStage::artwork`) has five pages, each with its own bypass dot. *Scope & waveform* (Circle bends the scope into a ring; its last 64 of 512 points are pulled, with Circle, towards the samples just before the first, so at 100% the ring closes as one continuous loop instead of jumping at the top) and the *Loudness art* sun / moon (BS.1770 LUFS; Style fades the sun, its target ring and rays, into a crescent moon with earthshine, craters and a halo that brightens past the Target; Edge glow, default 50%, sets the brightness of the sun's short-term ring and dashed target ring and the soft light around the ring (the light at the centre keeps its size; Glow, default 50%, sets how brightly it shines, 0% off, 100% twice as bright), and the moon's halo, falling off quadratically below 50%: a faint ring and no halo at 0%, bright and wide at 100%) draw into the tube layer (curved, vignetted, feeding glow). *Level meters* (stereo peak meters at the sides: colour bars with yellow at -18 dB and red at 0 dB, a two-colour gradient, or Background: neutral light that moves the background toward the words' colour, so it brightens a dark background and darkens a light one, optionally as a hologram), the rest of *Loudness art* (a skyline of the last 10-60 s of loudness, one building per half second, scrolling smoothly, with windows that flicker on with the moment's loudness (Window colour diversity: a Yellow share of buildings, default 85%, light yellow with the bass band only, the rest orange with the mids only, from `bandLevels`: the last 50 ms of band RMS, -40..-6 dBFS, weighted ^1.6); an aurora curtain whose height follows short-term and shimmer momentary loudness, glowing brighter on hits with Reactive glow (bass/mid band levels and the moment, plus a soft band along its lower edge); both are weighted towards loud audio by `loudnessLevel` (0 at Target-20 LU, ((lufs-(T-20))/28)^2.2, full only at Target+8), so a -12 LUFS song sits mid-height; skyline and aurora can blend from a quiet to a loud colour by integrated loudness; all share the page's Target), *Spectrum* (log 20 Hz-20 kHz, 1024/2048/4096-point FFT, smoothing = weighted average of earlier windows, tilt in dB/oct; Height defaults to 50%; the baseline is always on the bottom edge, with no Position control) and *Stereometer* (polar or Lissajous, optional L / R labels, size up to 1.88x the frame's short side) draw into an overlay layer added after the tube's edge vignette and sampled flat, so meters at the frame edges stay bright. Materials paint every visualization into the paper. `AudioVisualFeed` keeps 16384 recent samples, 100 columns/s with per-channel peak and RMS, and loudness; `AudioVisual::levels` and `spectrum` are deterministic functions of a frame. The RGB split (and Prism) applies to both visualization layers as to the lyric (`LookFrame::sampleSplit`).
- **Colour grade:** exposure, contrast, saturation, warmth, tint, vibrance; tone (shadows, midtones, highlights, fade); split toning (shadow and highlight colours with tint amounts and a balance); then the project's .cube LUT at *LUT strength*. The LUT is a project file like the custom font (`lut_path` state property, `LyricVSTAudioProcessor::setLutPath/getLut`), attached to every look and snapshot as `LookParams::lut`; each look keeps its own strength.

### Automatic combination (formerly the Style mix page)
The Style mix page and its parameters are gone. `layoutPose` and `signalOverMaterials` remain internal `CreativeEffects` members set in `resolveLook`: Cut-Paper poses the CRT lyric in proportion to its own amount, and the CRT texture always reaches the materials. The shared Layout & Motion stage is `PosedLayout::stage`.

### LookParams
`LookParams` holds the base look fields (glow, bloom, scanlines, warp, noise, chromatic, text size/brightness/opacity, shake, sensitivity, static, text hue/saturation, background transform, tracking, camera, band sensitivities, tint, shadow, grain, light leak, line spacing), `fontChoice` (0-5 built in, 6 custom), `CreativeEffects effects` (every effect value, the palette, macros, emphasis, beat slots, drop amount, contrast guard), and for rendering the immutable `blendBank`, `blendPosition` and `customFont`. Which member each control uses is in `LookControls.h`.

### LyricPreview
- Plain software component (no OpenGL): a dedicated render thread snapshots the look, text, context and audio, renders at `renderScale` (0.2-1.0, lowered by Auto quality while editing) and hands the finished image to the 15 Hz timer, which repaints only when a frame is ready. Animation-only re-renders are rate limited.
- Each frame is timed per stage (`RenderCost`), read by the LOAD meter and the export estimate.
- Text: font size is `textSize * height / 700` (after the look's text size is scaled to the frame's shorter side), fonts 0-5 are built in and 6 is the project's custom font (`CustomFontState`, per processor); line height is `fontSize * lineSpacing`.

---

## VideoExporter — DAW-Coupled Offline Export

### ExportSettings
Width (1920), height (1080), fps (30), bitrate (20Mbps), renderThreads, outputPath.

### Workflow and threading
- The user chooses settings and presses **Arm for DAW Export**; there is no manual cache pass.
- `PluginProcessor::processBlock()` checks JUCE's `isNonRealtime()` flag. The first offline block starts the export.
- Every offline block sends stereo PCM, DAW timeline time, FFT band levels, and the current automated visual parameters to a bounded six-chunk queue.
- A dedicated worker renders/encodes frames and streams 16-bit stereo PCM directly to a temporary WAV.
- The bounded queue applies back-pressure when video rendering is slower than the DAW, intentionally slowing the DAW bounce instead of accumulating the song in memory.
- A non-realtime-to-realtime transition or 1.5 seconds with an empty queue marks the end of the bounce. The worker then finalizes automatically.
- The state machine is `idle -> armed -> capturing -> finalizing -> complete/error`; cancellation is safe from the editor or processor destructor.

### FFmpeg Pipeline
1. `openEncoder()` — H.264, preset=fast, tune=zerolatency, max_b_frames=0, GOP=fps
2. `writeHeader()` — opens a unique temporary MP4 and writes its format header
3. `encodeAndWriteFrame()` — converts JUCE BGRA to YUV420P and writes sequential frame PTS values
4. PCM is written incrementally to a stereo WAV whose length header is patched at the end
5. FFmpeg stream-copies the H.264 video and attaches the captured audio as AAC into the selected MP4/MOV destination
6. Temporary files are deleted on completion, cancellation, or error

### Frame Rendering — renderFrameToBuffer()
- Creates a JUCE image and calls `FrameRenderer::render()` with the actual FFT values from the corresponding DAW audio block
- Lyric lookups use absolute DAW project time while output frame PTS starts at zero for the selected bounce range
- Visual parameter automation is captured per block rather than frozen when the export is armed

---

## LyricManager — Event Model

```cpp
struct LyricEvent {
    juce::String text;
    double startTime = 0.0;  // seconds (-1.0 = unrecorded)
    double duration = 0.0;
    int index = 0;
};
```

### State persistence
- `juce::ValueTree state` with identifier "LyricManager"
- Each event = child "LyricEvent" with properties: text, startTime, duration, index
- `syncToState()` / `syncFromState()` convert between vector and ValueTree
- `std::atomic<int> stateVersion{0}` incremented on sync for change detection
- Saved as child of APVTS state via **wrapper XML format** `<LyricVSTWrapper>` to prevent `replaceState()` from stripping lyric data

### Wrapper XML Format
```xml
<LyricVSTWrapper>
  <PARAMETERS>...</PARAMETERS>    <!-- APVTS state -->
  <LyricManager>...</LyricManager>  <!-- Lyric data -->
</LyricVSTWrapper>
```

### State Detection in Editor
- `timerCallback()` polls `lyricManager.getStateVersion()` vs `lastKnownStateVersion`
- When changed, calls `lyricManager.syncFromState()` and `lyricEditor.rebuild()`

### Key methods
- `addEvent(afterIndex, text)` — inserts after given index, re-indexes all
- `removeEvent(index)` — removes and re-indexes
- `updateEventText(index, text)` — updates text only (preserves timing!)
- `updateTiming(index, startTime)` — sets start time, calculates previous event's duration
- `getActiveLyricIndex(currentTime)` — linear scan, returns last event with startTime <= currentTime

---

## PluginProcessor — State and Parameters

### APVTS Parameters
In host order: `preset_blend` (**Blend**) first, then every `lookControls` entry in look stack order with `font_choice` just before `text_size`, then `render_scale`, `content_revision`, `script_revision`. Host names carry the page for effect controls ("Watercolor Edge bleed", "Beat 2 Depth"). The layout changed on purpose (pre-release; see UX_PLAN.md); do not add compatibility shims unless asked.

Fresh plugin instances use the user's `defaultIdea` look, captured in `StartupDefaults.h`. These are also the host/slider reset defaults. Existing project state overrides them; controls missing from an older project load at their defaults.

### Preset blending

- `PresetBlendBar.h` adds a 48px **snapshot** strip below the command bar (UI name: snapshots; the transition dots are **snapshot nodes**). Two snapshots by default, expandable up to 32 with horizontal scrolling. The + button sits right after the rightmost snapshot inside the scrolling strip.
- **Look layer (no host writes from snapshots):** the processor keeps an internal copy of every visual parameter (`layerFields`/`layerEffects`/`layerFontChoice`). It is what renders (`getRawLookParams`, `getCurrentLookParams`) and what Design shows. Real host parameter changes (slider drags, DAW automation, presets, host undo) are copied into it by `parameterChanged`, so they edit the entered snapshot. Entering a snapshot (click, Blend moving to a new home, removal, preset/reset on the entered snapshot) reloads it with `loadLayer` and bumps `layerVersion`: **no parameter values, gestures or undo steps reach the DAW**. The editor timer calls `DesignPanel::showValues` on a version change (sliders set with `dontSendNotification`). Host parameter values can therefore differ from what is shown until the next real edit. Because a host write equal to the host's current value never reaches `parameterChanged`, every editor edit (Design sliders, toggles, menus, `setControl`, the colour picker, Quick start) also goes straight to the layer through `setLayerValue` (`DesignPanel::onEdit`, `ColourPickerOverlay::onWrite`, `QuickStartPanel::onEdit`). `readHostLook()` reads the host values. Projects save the layer into the entered snapshot (`PresetBlend` state property `layer`); older projects load the layer from the host parameters. `loadPreset` also writes the preset into the layer, because a host value may already equal the preset's.
- **Playback:** while the DAW plays the preview always shows the blend (`getCurrentLook`), and playback starting enters the home snapshot if another was entered.
- **Preview while entered off-home:** `getPreviewLook` shows the entered snapshot alone only while it is not home *and* Blend has not moved since entering (`blendAtEnter`); once Blend moves it shows the blend, so the tick before `followBlendHome` enters the new home never flashes the old snapshot.
- **Entering snapshots:** every snapshot owns a complete look; new/default snapshots start with the plugin's default look (`defaultLook`, snapshotted from parameter defaults in the processor constructor). Exactly one snapshot is *entered* (`PresetBlendBank::activeSlot`). It renders from the live parameters, so Design controls, the main preset picker and ordinary automation edit it. Left-clicking another snapshot (`enterBlendSlot`) writes the live parameters into the snapshot being left and loads the clicked one's look into the look layer (`loadLayer`, silent). It **never changes Blend** (that would overwrite Blend automation). A left `Default` snapshot that was changed is renamed `Custom look`.
- **Home** is the snapshot nearest Blend (`getHomeSnapshot`: `round(blend * (count - 1))`; snapshot 1 at the default Blend of 0). Entering any other snapshot is a temporary edit: its button blinks and the preview shows it alone (`getPreviewLookParams` drops the bank; export and `getCurrentLookParams` still resolve the full bank). The processor timer (`followBlendHome`, 30 Hz, runs with the editor closed) enters the nearest snapshot whenever Blend differs from its last seen value (`blendAtEnter`, reset whenever a bank is restored), storing the left snapshot's parameters. So while Blend automation plays, the parameters swap to each snapshot as Blend passes the midpoint between snapshots.
- Right-click (or Ctrl-click) a snapshot for Factory presets, Your presets, Reset to default look, or Remove snapshot… (native OK/Cancel confirmation; minimum one snapshot, `processor.removeSnapshot`). Assigning a preset/reset to the entered snapshot also applies it to the parameters; removing the entered snapshot enters the new home snapshot. Menu callbacks re-read the current bank (it may be republished while a menu is open) rather than ignoring the click. A one-snapshot bank renders the live look and round-trips through project state.
- **Bypass:** `applyBypass` scales each bypassed page's amounts to zero at the start of every frame (`LookFrame::resolveLook`) and again, fully bypassed only, after the per-frame modifiers, so beat pulses, repetition and drops cannot revive one. Every effect is gated on its amount, so a bypassed one is not computed (no material frames, letter engine, CRT passes or visualizer drawing). `PresetBlend::interpolate` folds each end's bypasses into its amounts before blending (the switches are on/off and used to flip at the midpoint, ghosting a bypassed effect for half the blend). `AudioVisual::active` ignores bypassed pages; `PresetBlend::showsVisualizers` (look or any bank slot) gates the visualizer audio analysis: the processor's `visualsShown` flag (timer) for `visualFeed.process` on the audio thread, the exporter per chunk, and the editor's preview audio copy.
- **Undo scope:** `setBlendBank(bank, undoable)`. Adding/removing snapshots and preset/reset assignments create content revisions (host undo). Snapshot node transitions and entering/leaving use `undoable = false`: saved with the project and flagged via `updateHostDisplay`, but no content revision, so no undo step and no `content_revision` automation write. Restoring a content revision keeps the current transitions (per index) and entered snapshot.
- Script rows: `rebuildRows` moves keyboard focus to the script component before destroying rows, and `NavTextEditor::focusGained` ignores focus during rebuilds. Otherwise JUCE hands focus from a deleted row to row 1, selecting it and scrolling the list to the top.
- Legacy banks (no `active` property) migrate on restore: `Live look` slots snapshot the restored parameters (renamed `Custom look`) and the first of them becomes the entered slot. Restore placeholders (`legacyLive`, `pendingDefault`) are resolved in `restoreBlendBank` before a bank is published.
- Popup menus in the strip call `menu.setLookAndFeel(&getLookAndFeel())`; without it JUCE draws desktop menu windows with its stock grey look. `LyricLookAndFeel` draws themed popup backgrounds, rows, ticks, chevrons and separators.
- Slot positions are evenly spaced: `i / (slotCount - 1)`. Configure the bank before writing automation; adding/removing slots repositions existing automation. Active neighbours are highlighted. Transition dots select **Blend**, **Weighted swipe**, or **CRT channel**.
- Blend uses continuous floating-point interpolation across every numeric visual field, shortest-path circular hue/angle interpolation, and quintic easing near slot anchors. Different fonts dissolve while numeric settings interpolate. No timer-based smoothing, so scrubbing/seeking is deterministic.
- Weighted swipe pushes both fully rendered looks horizontally using a weighted ease-in/out. CRT channel crossfades the two looks underneath a detuned channel: faint snow over the whole frame and fully opaque static only in glitched horizontal bars (uneven bands, some partial width), all fading to zero at the endpoints and seeded from timeline time. Transition effects still run between identical looks.
- `LookParams` carries an immutable bank and position. Preview and offline export share the same resolver/compositor; the processor captures automation every offline audio block even without an editor. Only active neighbours are rendered (one scene for ordinary Blend, two for swipe/CRT/font dissolve), never every slot.
- **Content history storage:** `contentHistory` maps revision → `ContentSnapshot { lyrics, blend, customFontPath }`, holding references to immutable trees (`LyricManager::state` is always replaced, never mutated in place; `blendBankState` is the serialised published bank). `getStateInformation` writes `ContentHistory/Pool` (each distinct tree once, tagged `pool_id`) and `Content` entries with `revision`, `custom_font_path`, `lyrics_ref`, `blend_ref`. Legacy entries with inline `LyricManager`/`PresetBlend` children still load.
- `PresetBlend` state is embedded in the project and content journal, independent of files on disk. Slot edits report content gestures; undo/redo recalls bank configuration without changing numeric parameter undo or script grouping. Blend itself uses a standard SliderAttachment. A new project starts with two snapshots (`PresetBlendBank` default). Legacy state restores its Live look slots and Blend=0.
- Six or more snapshots show a red CPU/lag warning in the below-preview help area, with an initial eight-second priority display. Normal hover hints resume afterward; the warning remains the fallback until fewer than six slots are present. Heavy active effects and two-scene transitions, rather than dormant slot count alone, dominate rendering cost.

**Render scale (1):** render_scale (0.2-1.0, default 0.5)

### State Save/Restore
Uses wrapper XML format `<LyricVSTWrapper>` with `<PARAMETERS>` and `<LyricManager>` children. This prevents APVTS `replaceState()` from stripping lyric data during restore.

---

## PluginEditor — UI Layout and Flow

- Hover descriptions use `HoverHelp`, a small fixed text area beneath the preview instead of floating tooltip windows. Child controls inherit their nearest tooltip; unrelated windows are excluded. Preset dialogs have their own help area below the still preview, and export uses its settings hint area.
- Value-entry/reset boilerplate is removed from hover hints and inspector footers. The controls still support typing values and double-click reset.
- Preview visibility is centralized and excludes the entire lifetime of a preset overlay, including deferred dismissal, timer refreshes, and resizing. This prevents the native preview surface from covering Library or Save as; closing the dialog restores the preview.
- Preview quality scales shadow offsets along with the preview raster and preserves shadow softness. Glow/bloom use the same normalized radii at every quality; the extra blur downsample is capped so small previews do not collapse into a few pixels. Export still uses full quality.
- The script toolbar's **Split words** preserves word order/punctuation and existing one-word cues. Newly split multi-word cues become untimed. The whole split is one host undo gesture; undo restores original text and exact timing.

### Host undo and content revisions

- Ordinary controls use JUCE parameter attachments (begin/change/end gestures). Preset loading now brackets every changed parameter with host gestures too.
- A discrete `content_revision` parameter named **Content edit** is appended after all 50 visual/preview parameters. Never reorder or renumber existing IDs. The integer points to a content snapshot (lyrics/timing/custom-font path), letting the host restore non-numeric content through its normal parameter undo mechanism.
- Textual script commits alternate between `content_revision` (index 50) and the appended `script_revision` (index 51), preventing hosts that coalesce consecutive edits of one parameter from collapsing separate saved script changes. The maximum of the two live revisions selects the snapshot; undo/redo restores one channel's previous value. This also works after branching and project reload. Old projects default the new channel to zero. Visual parameter gestures, timing-only edits, and non-script font-path notifications retain their existing behaviour.
- Fresh IDs increase monotonically, including after undo, so branched redo states are never overwritten. `ContentHistory` is saved in the project wrapper. Old projects without the journal start from their restored content. Missing revision IDs are ignored, not interpreted as blank scripts; this parameter is an edit-history selector, not a musical modulation control.
- Live single-line typing stays local until Return/navigation/focus loss/editor close. Each saved change is one gesture; multiline paste, additions, word split, and timeline drag batch their changes. No-op edits create no gesture. While actively typing, normal text-editor undo still handles keystrokes.
- Host callbacks only queue a revision atomically. A processor-owned message-thread timer applies it even with the editor closed; the editor also drains pending changes before refreshing. Restoring content never sends an edit gesture back to the host. Host undo-history policy/shortcuts remain under the DAW's control; tests simulate standard parameter callbacks rather than claiming validation in every host.

### Layout
- Default size: 1280x820, resizable from 760x620 to 3280x2340; editor size is restored from project state
- Toolbar: branding, **Project**, **Looks** and **Export video** (undo is the DAW's)
- The snapshot strip (Blend slider, snapshots with their lane colours, transition nodes) sits below the toolbar. Right-click a snapshot for Duplicate, Vary a little, factory/your looks, remove. Cmd-click toggles snapshots into a selection (seeded with the entered one), Shift-click selects a run; right-clicking a selected snapshot opens the selection menu: vary each, conform all to a look, remove them (`removeSnapshots`, one undo step, the last snapshot stays). A plain click clears the selection. `PresetBlendBar::snapshotClicked` handles every click. Hovering a node loops that transition in the preview
- At widths of 1100px and above: script rail, central preview in the project's frame shape, right rail; narrower windows combine Script/Design into one tabbed rail. The right rail shows the look stack or the Quick start
- Preview header: LOAD (share of wall time the preview spent rendering, from `LyricPreview::getBusyMs`, over >= 250 ms windows, smoothed; unchanged frames are skipped so a paused idle preview reads near zero; click opens the heaviest part), the frame menu (16:9, 9:16, 1:1, 4:5, safe areas; stored as `frame_format`/`safe_areas` state properties), Preview quality with **Auto** (off by default, `auto_quality` state property; drafts at 30% while the look changes or the playhead scrubs), Focus. The title names previews ("trying a look", "1 | 3", "transition 2 > 3")
- Timeline: section band, cues (right-click opens the line menu; drag the middle to move a cue: later keeps its length, earlier keeps its end on the next line's start; drag an edge to change its start or end), drop markers on the ruler (right-click to add/change/delete, drag to move), and, **in the apps only**, the Blend lane (one row per snapshot; click to add points that snap to snapshots, Alt for any value, drag, double-click to delete; diamonds mark snapshot changes: hover previews, click picks the transition). A plugin in a DAW has no Blend lane: Blend is the DAW's automation (`TimelineComponent::showsBlendLane` needs `AppMode::isStandalone()`; `LyricManager::isFollowingBlendLane()` is the same test; old projects' stored lane points are ignored there). "Make a snapshot for each section" builds snapshots from section kinds (Verse 1/2 share "Verse") and, in the apps, writes the lane
- Empty projects show a first-use preview (Newcomer Demo, Add lyrics). This UI is never rendered into video. Nothing opens by itself
- **Export panel:** Arm/Bounce/Deliver steps, settings (sizes follow the frame), and "Before you bounce" (timed and readable lines, frame, lyric end, render estimate from the preview's stage timings, Blend source). A finished video can be played or shown in Finder
- First-use tips (`LookAdvice::firstUseTips`) appear once per project in the help strip when a combination first happens (e.g. Cut-Paper + glow)
- UI separator text is ASCII (slashes/hyphens). Deliberate symbols use explicit UTF-8 conversion or Unicode code points to avoid JUCE narrow-string mojibake

### Timer Callback (15 Hz)
1. Pushes audio analysis to CRT renderer
2. Queries playhead -> updates timeline
3. During playback: finds active lyric index, sends text to renderer
4. When paused: shows last lyric, or first lyric, or "LYRIC VST" placeholder
5. Updates export button state
6. Calls `getCurrentLookParams()` to sync all visual params to renderer
7. Checks `lyricManager.getStateVersion()` for state changes from setStateInformation

### Parameter Wiring
- The processor's look layer holds one atomic per look control; host parameter changes are copied into it, entering a snapshot reloads it silently (`loadLayer`). `getRawLook` reads it; `getCurrentLook` adds the bank and the effective Blend (the Blend lane when followed).
- The editor's timer calls `updateLook()`, which applies preview-only overrides (transition loop, solo) before `LyricPreview::setParams`.

### Recording Mode
- Start timing arms Down Arrow (there is no Tap button, metronome or count-in). Delete/Backspace clears the selected line's timing
- **Clear timing** (timeline header) removes every line's timing after a confirmation (host undo restores it). There are no other timing tools.
- Armed timing has a subtle red breathing outline around the timeline card; it disarms on the first observed playback stop

---

## LyricLineEditor — Per-Line Editor

- `juce::Viewport` containing a `listContent` component; each 38px row has a number selector, timed-state dot, editable text, a status icon and a delete control. Wider rails show timestamps
- Sections: a heading above the first line of each section and a coloured bar on its rows (`LyricTheme::sectionColour`). Row positions come from `rowTops` (headings add space)
- Right-click a line (text or number): Section starts here (Intro, Verse n, Pre-chorus, Chorus, Bridge, Outro, custom, none; suggest from repeats via `suggestSections`; clear all), Mark a word (emphasise / hold / hide), Split line (evenly via `balancedSplit`, or after any word), Clear this line's timing
- Lines that are too long or too fast to read (`isHardToRead`: over 20 characters a second or 48 characters) show a "!" that splits the line in one click; a marked line shows an accent dot. Tooltips list the section, reading speed and marks
- Keys: Down/Up/Return move between rows; the "+" row accepts a line or a pasted verse; `commitPendingText()` flushes edits on focus loss
- Shared `LyricTextEditor` supports macOS Cmd-Backspace

---

## AudioAnalyzer — FFT Analysis

- Legacy reactive outputs retain their existing FFT order 10 (1024 samples), Hann window and left-channel behavior, so saved video looks do not change
- Bands: Bass 20-250Hz, Mid 250-4000Hz, Treble 4000-20000Hz
- Exponential smoothing: attack 10ms, release 150ms
- Output: 4 `std::atomic<float>` — bass, mid, treble, rms
- Separate display meters use a 2048-point Hann transform with summed band energy, window-power normalization, and stereo power averaging (no phase cancellation). All bands share a -60..0 dBFS logarithmic scale, calibrated so a full-scale sine reads 0 dBFS
- Meter attack/release is 30/180 ms and independent of host block size. The meter getters return 0..1 display positions: -45 dB = 0.25; -39 dB = 0.35. These display values are not fed back into the video renderer

---

## DesignPanel — Visual Parameters

See "The look stack (Design)" above. Values use percentages, degrees, x, EV, seconds, px, Hz or LUFS (`formatControlValue` in LookControls.h, also used for history labels); hue sliders show a spectrum; double-click restores defaults. `NonScrollSlider` forwards wheel gestures to the viewport. The typeface row (`font_choice`, 0-6) never opens a chooser on restore; Choose font file loads a custom font (`custom_font_path`).

---

## PresetManager

- Built-in presets: Classic CRT, Dreamy Glow, Retro Terminal, Glitch Wave, Soft Minimal, Afterhours, Neon Pulse, Silver Screen, Golden Hour, Watercolor, Tuff, Minimalist CRT, Night Signal and Cut-Paper Stage
- User presets are stored in `~/Library/Hainstorm/LyricVST/Presets/` as XML with one attribute per look control; templates in `Templates/`

---

## JUCE 8 API Quirks

1. `juce::FontOptions` replaces old Font constructors: `Font(FontOptions(size))`, `Font(FontOptions(name, size, style))`
2. `ScrollBar::Listener::scrollBarMoved` takes `ScrollBar*` (not reference)
3. `OpenGLContext` is a member, not static. Must `detach()` before destruction.
4. `using namespace juce::gl;` required for raw GL calls
5. `Typeface::createSystemTypefaceFor(data, size)` for custom font loading
6. `FileChooser::launchAsync` for async file dialogs
7. `Viewport::ScrollOnDragMode::all` (not `vertical`)
8. No `Viewport::scrollToVisible()` — use `setViewPosition()` with manual bounds checking
9. `fillRoundedRectangle` (not `fillRoundedRect`)
10. No `jlerp` in juce namespace (use manual lerp: `a + t * (b - a)`)
11. `Colour::getRed()` / `getGreen()` / `getBlue()` return float 0-1 (not `getR()`)

---

## Known Issues

1. **Host offline flag dependency:** Automatic start depends on the DAW reporting its bounce as non-realtime through VST3/AU. Supported hosts should do this, but a compatibility fallback may be needed for a host that does not.

2. **Static font globals (resolved):** custom fonts are now per processor (`CustomFontState` in `LookParams::customFont`); no font state is shared between plugin instances.

---

## UI Verification Targets

Configure with `LYRICVST_BUILD_TESTS=ON` and `LYRICVST_COPY_PLUGIN_AFTER_BUILD=OFF` for local checks without installing a plugin.

- `LyricVSTEditorSnapshot <output.png> [width] [height] [scenario]` renders the actual JUCE editor with seeded lyric cues. Scenarios include `editor`, `empty`, `stack` (look stack), any page name (`design`, `palette`, `light`, `crt`, `beat`, ...), `looks` (the library window), `script-tools`, `arrangement`, `blend`, `blend-transition`, `vertical`, `vertical-export`, `focus`, `export`, `export-custom`, `export-armed`, `timing-armed`, `tour-N`, and look names (`minimal`, `neon`, `ink`, `paper`, ...)
- `LyricVSTEditorInteractions` (also registered with CTest) checks non-animated progress painting and direct value updates, clean UI text/branding, export navigation, saved preview quality, legacy font automation mapping and silent restoration, multiline lyric paste, linked selection, responsive timeline fitting, Command-Backspace, outside-click commits and native focus release, timing glow/transport-stop disarming, and safe teardown with preset overlays. Native focus checks require a macOS desktop session and window-services access; the command-line test registers itself as a UI process
- `LyricVSTExporterSmoke` feeds synthetic stereo audio through an offline processor pass and verifies decoded video frames. Default checks grading/gradient/letterboxing; `--ink`, `--paper` and `--paper-dark` compare actual encoded cue frames with the shared renderer. `--blend`, `--blend-swipe`, and `--blend-crt` automate Blend per offline block and compare the later encoded frame with its captured recipe (not the arm-time or final value). Each removes its temporary output. All seven modes are registered with CTest
- `LyricVSTAudioAnalyzerChecks` checks calibrated band levels across 44.1/48/96 kHz, different block sizes, input levels, mono/stereo/antiphase audio, silence, and reset
- `LyricVSTCreativeEffectsChecks` covers registry/defaults, automation ordering, new/legacy state, visible effects, caches/threads, palette inversion, material blend colour consistency, watercolor spread over time, cut-paper pose hold/arrivals/audio, and low-quality geometry stability. Optional directory argument writes visual review PNGs
- `LyricVSTHostUndoChecks` simulates host parameter callbacks and checks saved text vs live typing, single-gesture word split, punctuation/whitespace handling, exact timing restore, redo branches, project/legacy persistence, immediate edit-after-undo, custom font selection, slider gestures, preset callbacks and visible row refresh. It does not require or claim validation in a particular DAW.
- `LyricVSTPresetBlendChecks` covers continuous host gestures/automation, stable index 77, default slots, interpolation/hue wrap, immutable export snapshots, bank undo/redo, project and legacy restore, deterministic transitions/exact endpoints, identical-look CRT static, additional slot dots, the sixth-slot warning, safety limit, and compact layout. Optional directory argument writes transition review PNGs. The complete CTest suite now has 13 tests (`LyricVSTTemplateChecks` covers templates, preset references, banks, the demo and the tour).
- Additional snapshot scenarios: `grade`, `prism`, `atmosphere`, `afterhours`, `neon`, `silver`, `golden`, `ink`, `palette`, `paper`, `blend`, `blend-warning`, `blend-entered`. Interaction tests check all eleven narrow inspector layouts and value-unit round trips


---

## Host plug-ins (After Effects, DaVinci Resolve)

`Host/` (see `Host/README.md`): lyricVST / audioLAB as After Effects effects and OpenFX plug-ins that render into the host's viewer with an alpha channel. `Host/Core` is a headless session (`HostSession`, C API `HostApi.h`) that reuses the plug-in renderer: look from a factory preset or a loaded project (`LyricVSTAudioProcessor` reads the project once), cues from LRC/SRT/text or the project, audio analysed up front (`AudioAnalyzer` band envelope per 512-sample block; `AudioVisualFeed` re-primed on seeks so frames render in any order), and an alpha matte (light / key / opaque) applied to the opaque render. Enabled with `-DLYRICVST_BUILD_HOST_PLUGINS=ON`; `Host/Tests/HostChecks.cpp` covers it. The After Effects effect is not compiled in CI: it needs Adobe's SDK (`AE_SDK_DIR`).

## Transparent export (alpha)

`ExportSettings::alpha` (none / light / key) exports **ProRes 4444 with an alpha channel** in a `.mov` (H.264, so MP4, has no alpha). The export page offers it as two formats ("MOV - ProRes 4444, transparent (glow)" and "(keyed)"), for the VST3/AU plug-ins and the apps alike, since they share `VideoExporter`. `AlphaMatte.h` makes the alpha (the same code the After Effects / Resolve plug-ins use): *light* takes alpha from brightness (glow on black, right for dark looks), *key* removes the corner-estimated background colour (paper / material looks). Frames are stored straight (not premultiplied) as YUVA 4:4:4:4 10-bit by `prores_ks`; the audio is attached as AAC as before. `build-mac.sh` enables `prores_ks`; the Windows vcpkg FFmpeg already has it. `Tests/AlphaExportSmoke.cpp` exports both styles and decodes a frame to check the alpha.
