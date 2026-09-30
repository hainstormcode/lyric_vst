#!/bin/bash
# Builds lyricVST and audioLAB for macOS, universal (Apple Silicon + Intel,
# macOS 11 and later): the VST3 and AU plug-ins and the apps, with FFmpeg
# built in, so they run on any Mac (no Homebrew needed where they are installed).
#
# Needs, once: Xcode or its Command Line Tools, CMake and pkg-config
# (for example `brew install cmake pkg-config`: used only while building).
#
#   ./build-mac.sh              build everything into dist/mac
#   ./build-mac.sh --install    also install: plug-ins into ~/Library/Audio/Plug-Ins,
#                               apps into ~/Applications
#   ./build-mac.sh --lgpl       FFmpeg without x264 (LGPL; H.264 encoded by Apple's
#                               VideoToolbox). See HANDOFF, "Before the apps ship".
#
# The first run downloads and builds nasm, x264 and a minimal FFmpeg for both
# architectures (a few minutes, into build-mac/); later runs reuse them.
# Results:
#   dist/mac/lyricVST.app, dist/mac/audioLAB.app
#   dist/mac/VST3/*.vst3, dist/mac/Components/*.component
# Each bundle carries its own `ffmpeg` (Contents/Helpers), which joins the
# audio to the video on export.
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"
WORK="$ROOT/build-mac"
SRC="$WORK/src"
MIN_MACOS=11.0
ARCHS=(arm64 x86_64)
JOBS=$(sysctl -n hw.ncpu)

INSTALL=0
LGPL=0
for argument in "$@"; do
    case "$argument" in
        --install) INSTALL=1 ;;
        --lgpl) LGPL=1 ;;
        *) echo "Unknown option: $argument" >&2; exit 1 ;;
    esac
done

for tool in cmake pkg-config clang make curl lipo; do
    command -v "$tool" > /dev/null || { echo "$tool not found: see the top of this script" >&2; exit 1; }
done

NASM_VERSION=2.16.03
NASM_SHA=1412a1c760bbd05db026b6c0d1657affd6631cd0a63cddb6f73cc6d4aa616148
X264_COMMIT=b35605ace3ddf7c1a5d67a2eb553f034aef41d55 # x264 build 165
X264_SHA=6eeb82934e69fd51e043bd8c5b0d152839638d1ce7aa4eea65a3fedcf83ff224
FFMPEG_VERSION=7.1.2
FFMPEG_SHA=089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304

fetch() # url file sha256
{
    mkdir -p "$SRC"
    if [ ! -f "$SRC/$2" ]; then
        echo "Downloading $2"
        curl -fL --retry 3 -o "$SRC/$2.part" "$1"
        mv "$SRC/$2.part" "$SRC/$2"
    fi
    echo "$3  $SRC/$2" | shasum -a 256 -c - > /dev/null || { echo "Checksum mismatch: $SRC/$2 (delete it to download again)" >&2; exit 1; }
}

fetch "https://www.nasm.us/pub/nasm/releasebuilds/$NASM_VERSION/nasm-$NASM_VERSION.tar.xz" "nasm-$NASM_VERSION.tar.xz" "$NASM_SHA"
fetch "https://code.videolan.org/videolan/x264/-/archive/$X264_COMMIT/x264-$X264_COMMIT.tar.bz2" "x264-$X264_COMMIT.tar.bz2" "$X264_SHA"
fetch "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz" "ffmpeg-$FFMPEG_VERSION.tar.xz" "$FFMPEG_SHA"

# nasm assembles x264's and FFmpeg's Intel code (a build tool only).
NASM="$WORK/tools/bin/nasm"
if [ ! -x "$NASM" ]; then
    rm -rf "$WORK/nasm-build" && mkdir -p "$WORK/nasm-build"
    tar xJf "$SRC/nasm-$NASM_VERSION.tar.xz" -C "$WORK/nasm-build" --strip-components 1
    (cd "$WORK/nasm-build" && ./configure --prefix="$WORK/tools" > /dev/null && make -j"$JOBS" > /dev/null && make install > /dev/null)
fi

VARIANT=$([ "$LGPL" = 1 ] && echo lgpl || echo gpl)
FFMPEG_ROOT="$WORK/ffmpeg-$FFMPEG_VERSION-$VARIANT-3" # -2: arm64 x264 assembly with the minimum macOS; -3: prores_ks (transparent exports)
UNIVERSAL="$FFMPEG_ROOT/universal"
HOST_ARCH=$(uname -m)

build_ffmpeg_for() # arch
{
    local arch=$1
    local prefix="$FFMPEG_ROOT/$arch"
    [ -f "$prefix/.done" ] && return
    rm -rf "$prefix" "$WORK/x264-$arch" "$WORK/ffmpeg-$arch"
    local host=$([ "$arch" = arm64 ] && echo aarch64-apple-darwin || echo x86_64-apple-darwin)
    local flags="-arch $arch -mmacosx-version-min=$MIN_MACOS"

    if [ "$LGPL" = 0 ]; then
        echo "Building x264 ($arch)"
        # Arm assembly is built by clang: it gets the minimum macOS too, or the
        # linker warns that its objects were "built for newer macOS".
        local asm_flags=()
        if [ "$arch" = arm64 ]; then asm_flags=(--extra-asflags="-mmacosx-version-min=$MIN_MACOS"); fi
        mkdir -p "$WORK/x264-$arch"
        tar xjf "$SRC/x264-$X264_COMMIT.tar.bz2" -C "$WORK/x264-$arch" --strip-components 1
        (cd "$WORK/x264-$arch" \
            && AS="$([ "$arch" = x86_64 ] && echo "$NASM" || echo clang)" \
               ./configure --prefix="$prefix" --host="$host" --enable-static --enable-pic --disable-cli \
                           --disable-opencl --extra-cflags="$flags" --extra-ldflags="$flags" \
                           ${asm_flags[@]+"${asm_flags[@]}"} > /dev/null \
            && make -j"$JOBS" > /dev/null && make install-lib-static > /dev/null)
    fi

    echo "Building FFmpeg $FFMPEG_VERSION ($arch, $VARIANT)"
    mkdir -p "$WORK/ffmpeg-$arch"
    tar xJf "$SRC/ffmpeg-$FFMPEG_VERSION.tar.xz" -C "$WORK/ffmpeg-$arch" --strip-components 1
    # Only what lyricVST uses: H.264 (x264, VideoToolbox) into MP4 / MOV, ProRes 4444
    # (prores_ks: transparent exports),
    # the ffmpeg tool that joins the bounced WAV as AAC, and scaling. Nothing
    # found on this Mac by chance (no autodetect), so no Homebrew libraries.
    local gpl_options=()
    local encoders="h264_videotoolbox,aac,prores_ks"
    if [ "$LGPL" = 0 ]; then
        gpl_options=(--enable-gpl --enable-libx264)
        encoders="libx264,$encoders"
    fi
    local cross=()
    [ "$arch" != "$HOST_ARCH" ] && cross=(--enable-cross-compile)
    (cd "$WORK/ffmpeg-$arch" \
        && PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" PKG_CONFIG_PATH="$prefix/lib/pkgconfig" \
           ./configure --prefix="$prefix" --arch="$arch" --target-os=darwin ${cross[@]+"${cross[@]}"} \
                       --cc="clang" --extra-cflags="$flags -I$prefix/include" --extra-ldflags="$flags -L$prefix/lib" \
                       --x86asmexe="$NASM" --pkg-config-flags=--static \
                       --enable-static --disable-shared --enable-pic --disable-doc --disable-debug \
                       --disable-autodetect --disable-network --disable-ffplay --disable-ffprobe \
                       --enable-videotoolbox --enable-audiotoolbox \
                       ${gpl_options[@]+"${gpl_options[@]}"} \
                       --disable-everything \
                       --enable-encoder="$encoders" \
                       --enable-decoder=h264,aac,prores,pcm_s16le,pcm_f32le \
                       --enable-parser=h264,aac \
                       --enable-muxer=mp4,mov \
                       --enable-demuxer=mov,wav \
                       --enable-bsf=aac_adtstoasc,h264_mp4toannexb,extract_extradata \
                       --enable-protocol=file,pipe \
                       --enable-filter=abuffer,abuffersink,buffer,buffersink,aresample,aformat,anull,null,format,scale,atrim,trim \
                       > "$WORK/ffmpeg-$arch-configure.log" \
        && make -j"$JOBS" > /dev/null 2>&1 && make install > /dev/null)
    touch "$prefix/.done"
}

for arch in "${ARCHS[@]}"; do build_ffmpeg_for "$arch"; done

# One universal FFmpeg: libraries, headers, pkg-config files and the tool.
if [ ! -f "$UNIVERSAL/.done" ]; then
    rm -rf "$UNIVERSAL" && mkdir -p "$UNIVERSAL/lib/pkgconfig" "$UNIVERSAL/bin"
    cp -R "$FFMPEG_ROOT/arm64/include" "$UNIVERSAL/include"
    for library in "$FFMPEG_ROOT/arm64/lib/"*.a; do
        name=$(basename "$library")
        lipo -create "$FFMPEG_ROOT/arm64/lib/$name" "$FFMPEG_ROOT/x86_64/lib/$name" -output "$UNIVERSAL/lib/$name"
    done
    for pc in "$FFMPEG_ROOT/arm64/lib/pkgconfig/"*.pc; do
        sed "s|$FFMPEG_ROOT/arm64|$UNIVERSAL|g" "$pc" > "$UNIVERSAL/lib/pkgconfig/$(basename "$pc")"
    done
    lipo -create "$FFMPEG_ROOT/arm64/bin/ffmpeg" "$FFMPEG_ROOT/x86_64/bin/ffmpeg" -output "$UNIVERSAL/bin/ffmpeg"
    touch "$UNIVERSAL/.done"
fi

# The plug-ins and the apps, universal, linked to that FFmpeg.
BUILD="$WORK/build-$VARIANT"
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET="$MIN_MACOS" \
      -DLYRICVST_FFMPEG_PREFIX="$UNIVERSAL" -DLYRICVST_COPY_PLUGIN_AFTER_BUILD=OFF > /dev/null
cmake --build "$BUILD" --config Release -j"$JOBS" \
      --target LyricVST_VST3 LyricVST_AU LyricVST_Standalone AudioLab_VST3 AudioLab_AU AudioLab_Standalone

DIST="$ROOT/dist/mac"
rm -rf "$DIST" && mkdir -p "$DIST/VST3" "$DIST/Components"
for product in LyricVST AudioLab; do
    artefacts="$BUILD/${product}_artefacts/Release"
    cp -R "$artefacts/Standalone/"*.app "$DIST/"
    cp -R "$artefacts/VST3/"*.vst3 "$DIST/VST3/"
    cp -R "$artefacts/AU/"*.component "$DIST/Components/"
done

# Nothing may point outside the system: every bundle must run on a clean Mac.
for binary in "$DIST"/*.app/Contents/MacOS/* "$DIST"/*.app/Contents/Helpers/ffmpeg \
              "$DIST"/VST3/*.vst3/Contents/MacOS/* "$DIST"/VST3/*.vst3/Contents/Helpers/ffmpeg \
              "$DIST"/Components/*.component/Contents/MacOS/* "$DIST"/Components/*.component/Contents/Helpers/ffmpeg; do
    [ -f "$binary" ] || { echo "Missing: $binary" >&2; exit 1; }
    # (Indented lines are the libraries; the others name the file and architecture.)
    if otool -L "$binary" | grep -E '^[[:space:]]' | grep -v -E '^[[:space:]]+(/System/Library/|/usr/lib/)' | grep -q .; then
        echo "$binary links libraries outside macOS:" >&2
        otool -L "$binary" >&2
        exit 1
    fi
    lipo -info "$binary" | grep -q "arm64" && lipo -info "$binary" | grep -q "x86_64" \
        || { echo "$binary is not universal" >&2; exit 1; }
done
echo "Built ($VARIANT FFmpeg, universal, self-contained): $DIST"

if [ "$INSTALL" = 1 ]; then
    mkdir -p ~/Library/Audio/Plug-Ins/VST3 ~/Library/Audio/Plug-Ins/Components ~/Applications
    for bundle in "$DIST"/VST3/*.vst3; do rm -rf ~/Library/Audio/Plug-Ins/VST3/"$(basename "$bundle")"; cp -R "$bundle" ~/Library/Audio/Plug-Ins/VST3/; done
    for bundle in "$DIST"/Components/*.component; do rm -rf ~/Library/Audio/Plug-Ins/Components/"$(basename "$bundle")"; cp -R "$bundle" ~/Library/Audio/Plug-Ins/Components/; done
    for app in "$DIST"/*.app; do rm -rf ~/Applications/"$(basename "$app")"; cp -R "$app" ~/Applications/; done
    killall -q AudioComponentRegistrar 2> /dev/null || true # AU hosts see the new build.
    echo "Installed the plug-ins into ~/Library/Audio/Plug-Ins and the apps into ~/Applications"
fi
