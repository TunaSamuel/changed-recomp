#!/usr/bin/env bash
# Build the Linux x64 release zip for Whiteout.
#
# Usage: cpp/scripts/build-release-linux.sh OUTPUT_DIR
#
# Run after "sudo apt-get update" on Ubuntu 24.04. The script downloads
# pinned tools into WHITEOUT_DEPS_DIR, unpacks the SDL2 build headers into a
# temporary sysroot, builds static SDL2 with Zig for glibc 2.28, and writes
# OUTPUT_DIR/changed-native-linux-x64.zip.
set -euo pipefail
unset CDPATH

if [ "$#" -ne 1 ]; then
    echo "usage: $0 OUTPUT_DIR" >&2
    exit 2
fi

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
CPP="$ROOT/cpp"
OUT_DIR=$1
mkdir -p "$OUT_DIR"
OUT_DIR=$(cd -- "$OUT_DIR" && pwd)

TMP_BASE=${TMPDIR:-/tmp}
WORK=${WHITEOUT_WORK_DIR:-$TMP_BASE/whiteout-build-linux}
DEPS=${WHITEOUT_DEPS_DIR:-$TMP_BASE/whiteout-deps}
mkdir -p "$WORK" "$DEPS"
JOBS=$(nproc 2>/dev/null || echo 2)

ZIG_VERSION=0.13.0
ZIG_ARCHIVE="zig-linux-x86_64-${ZIG_VERSION}.tar.xz"
ZIG_URL="https://ziglang.org/download/${ZIG_VERSION}/${ZIG_ARCHIVE}"
ZIG_SHA=d45312e61ebcc48032b77bc4cf7fd6915c11fa16e4aad116b66c9468211230ea
SDL_VERSION=2.30.10
SDL_ARCHIVE="SDL2-${SDL_VERSION}.tar.gz"
SDL_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/${SDL_ARCHIVE}"
SDL_SHA=f59adf36a0fcf4c94198e7d3d776c1b3824211ab7aeebeb31fe19836661196aa

fetch() {
    local url=$1 sha=$2 name=$3 dest="$DEPS/$3"
    if [ -f "$dest" ] && printf '%s  %s\n' "$sha" "$dest" | sha256sum -c - >/dev/null 2>&1; then
        return
    fi
    echo "Downloading $name"
    curl -fL --retry 3 --retry-delay 2 -o "$dest.tmp" "$url"
    printf '%s  %s\n' "$sha" "$dest.tmp" | sha256sum -c -
    mv "$dest.tmp" "$dest"
}

fetch "$ZIG_URL" "$ZIG_SHA" "$ZIG_ARCHIVE"
fetch "$SDL_URL" "$SDL_SHA" "$SDL_ARCHIVE"

# SDL2 headers for X11, Wayland, ALSA, PulseAudio and EGL. These packages
# come from Ubuntu 24.04 and are unpacked into a temporary sysroot; nothing
# is installed on the host. Keep the list in step with the configure checks
# below.
PACKAGES=(
    libasound2-dev libasound2t64 libasyncns-dev libdecor-0-0 libdecor-0-dev
    libegl-dev libegl1 libffi-dev libgl-dev libgl1 libgles-dev libgles2
    libglvnd0 libglx-dev libglx0 libopengl-dev libpulse-dev libpulse0
    libwayland-bin libwayland-client0 libwayland-cursor0 libwayland-dev
    libwayland-egl1 libx11-6 libx11-dev libxau-dev libxcb1-dev
    libxcursor-dev libxcursor1 libxdmcp-dev libxext-dev libxext6
    libxfixes-dev libxfixes3 libxi-dev libxi6 libxinerama-dev
    libxkbcommon-dev libxkbcommon0 libxrandr-dev libxrandr2 libxrender-dev
    libxrender1 libxss-dev libxss1 x11proto-dev xtrans-dev
)

DEBS="$WORK/debs"
SYSROOT="$WORK/sysroot"
rm -rf "$DEBS" "$SYSROOT"
mkdir -p "$DEBS" "$SYSROOT"
echo "Downloading SDL2 build headers"
APT_ARGS=(download)
if [ -n "${WHITEOUT_APT_LISTS:-}" ]; then
    APT_ARGS+=(-o "Dir::State::lists=$WHITEOUT_APT_LISTS")
fi
if ! (cd "$DEBS" && apt-get "${APT_ARGS[@]}" "${PACKAGES[@]}") > "$WORK/apt-download.log" 2>&1; then
    cat "$WORK/apt-download.log" >&2
    exit 1
fi
for deb in "$DEBS"/*.deb; do
    dpkg-deb -x "$deb" "$SYSROOT"
done

rm -rf "${WORK:?}/zig" "${WORK:?}/sdl2-src" "${WORK:?}/sdl2-prefix" "${WORK:?}/build" "${WORK:?}/package" "${WORK:?}/bin"
mkdir -p "$WORK/zig" "$WORK/sdl2-src" "$WORK/bin"
tar -xJf "$DEPS/$ZIG_ARCHIVE" --strip-components=1 -C "$WORK/zig"
tar -xzf "$DEPS/$SDL_ARCHIVE" --strip-components=1 -C "$WORK/sdl2-src"

ZIG="$WORK/zig/zig"
SDL2_PREFIX="$WORK/sdl2-prefix"
BIN="$WORK/bin"
cat > "$BIN/zigcc" <<EOF
#!/bin/sh
exec "$ZIG" cc -target x86_64-linux-gnu.2.28 "\$@"
EOF
cat > "$BIN/zigcxx" <<EOF
#!/bin/sh
exec "$ZIG" c++ -target x86_64-linux-gnu.2.28 "\$@"
EOF
cat > "$BIN/sdl2-config" <<EOF
#!/bin/sh
case "\$1" in
  --libs) exec "$SDL2_PREFIX/bin/sdl2-config" --static-libs ;;
  *) exec "$SDL2_PREFIX/bin/sdl2-config" "\$@" ;;
esac
EOF
chmod +x "$BIN/zigcc" "$BIN/zigcxx" "$BIN/sdl2-config"

echo "Building static SDL2 ${SDL_VERSION} for glibc 2.28"
cd "$WORK/sdl2-src"
if ! PATH="$SYSROOT/usr/bin:$BIN:$PATH" \
    CC="$BIN/zigcc" CXX="$BIN/zigcxx" \
    CPPFLAGS="-I$SYSROOT/usr/include -I$SYSROOT/usr/include/x86_64-linux-gnu" \
    LDFLAGS="-L$SYSROOT/usr/lib/x86_64-linux-gnu" \
    PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/x86_64-linux-gnu/pkgconfig:$SYSROOT/usr/share/pkgconfig" \
    PKG_CONFIG_SYSROOT_DIR="$SYSROOT" \
    ./configure --prefix="$SDL2_PREFIX" --disable-shared --enable-static \
      --x-includes="$SYSROOT/usr/include" \
      --x-libraries="$SYSROOT/usr/lib/x86_64-linux-gnu" \
      > "$WORK/sdl2-configure.log" 2>&1; then
    tail -n 40 "$WORK/sdl2-configure.log" >&2
    exit 1
fi
for feature in 'x11(dynamic)' 'wayland(dynamic)' 'alsa(dynamic)' 'pulse(dynamic)'; do
    if ! grep -qF "$feature" "$WORK/sdl2-configure.log"; then
        echo "error: SDL2 configure did not enable $feature" >&2
        tail -n 40 "$WORK/sdl2-configure.log" >&2
        exit 1
    fi
done
if ! PATH="$SYSROOT/usr/bin:$BIN:$PATH" make -j"$JOBS" > "$WORK/sdl2-make.log" 2>&1; then
    tail -n 40 "$WORK/sdl2-make.log" >&2
    exit 1
fi
if ! PATH="$SYSROOT/usr/bin:$BIN:$PATH" make install > "$WORK/sdl2-install.log" 2>&1; then
    tail -n 40 "$WORK/sdl2-install.log" >&2
    exit 1
fi

echo "Building Whiteout"
if ! make -C "$CPP" -j"$JOBS" BUILD="$WORK/build" \
    CXX="$BIN/zigcxx" CC="$BIN/zigcc" \
    CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-private-field" \
    SDL2_CONFIG="$BIN/sdl2-config" all > "$WORK/whiteout-build.log" 2>&1; then
    tail -n 40 "$WORK/whiteout-build.log" >&2
    exit 1
fi
strip "$WORK/build/changed" "$WORK/build/rmvx" "$WORK/build/parity"

NEEDED=$(objdump -p "$WORK/build/changed" | awk '/NEEDED/{print $2}' | tr '\n' ' ')
echo "Linux package libraries: $NEEDED"
case " $NEEDED " in
    *libSDL2*)
        echo "error: changed must link SDL2 statically" >&2
        exit 1
        ;;
esac

echo "Testing the packaged client with the synthetic fixture"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    "$WORK/build/changed" --data "$CPP/tests/fixture" --map 9 --x 4 --y 10 \
    --keys dd --frames 20 --config "$WORK/smoke.ini" --no-save-config \
    > "$WORK/smoke.log" 2>&1
if ! grep -q "player: map 9 (6,10)" "$WORK/smoke.log"; then
    cat "$WORK/smoke.log" >&2
    echo "error: Linux client smoke test failed" >&2
    exit 1
fi

STAGE="$WORK/package/changed-native-linux-x64"
mkdir -p "$STAGE"
install -m 755 "$WORK/build/changed" "$WORK/build/rmvx" "$WORK/build/parity" "$STAGE/"
install -m 644 "$CPP/packaging/linux/README.txt" "$CPP/packaging/SDL2-LICENSE.txt" \
    "$ROOT/LICENSE" "$STAGE/"
OUT_ZIP="$OUT_DIR/changed-native-linux-x64.zip"
rm -f "$OUT_ZIP"
(cd "$STAGE" && zip -9 -X -q "$OUT_ZIP" \
    LICENSE README.txt SDL2-LICENSE.txt changed rmvx parity)
unzip -tq "$OUT_ZIP" >/dev/null
echo "Built $OUT_ZIP"
