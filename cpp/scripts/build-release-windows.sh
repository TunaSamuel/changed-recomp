#!/usr/bin/env bash
# Build the Windows x64 release zip for Whiteout from a Linux host.
#
# Usage: cpp/scripts/build-release-windows.sh OUTPUT_DIR
#
# Cross-compiles with a pinned LLVM MinGW and the official SDL2 MinGW
# development package. It writes OUTPUT_DIR/changed-native-windows-x64.zip.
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
WORK=${WHITEOUT_WORK_DIR:-$TMP_BASE/whiteout-build-windows}
DEPS=${WHITEOUT_DEPS_DIR:-$TMP_BASE/whiteout-deps}
mkdir -p "$WORK" "$DEPS"
JOBS=$(nproc 2>/dev/null || echo 2)

LLVM_VERSION=20261215
LLVM_ARCHIVE="llvm-mingw-${LLVM_VERSION}-ucrt-ubuntu-22.04-x86_64.tar.xz"
LLVM_URL="https://github.com/mstorsjo/llvm-mingw/releases/download/${LLVM_VERSION}/${LLVM_ARCHIVE}"
LLVM_SHA=7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be
SDL_VERSION=2.30.10
SDL_ARCHIVE="SDL2-devel-${SDL_VERSION}-mingw.zip"
SDL_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/${SDL_ARCHIVE}"
SDL_SHA=6e850e56fb9b82ece160ac7c804a7def5848eb1d2d37e75a75f70cb77b04952a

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

fetch "$LLVM_URL" "$LLVM_SHA" "$LLVM_ARCHIVE"
fetch "$SDL_URL" "$SDL_SHA" "$SDL_ARCHIVE"

rm -rf "${WORK:?}/llvm-mingw" "${WORK:?}/sdl2-mingw" "${WORK:?}/build" "${WORK:?}/package" "${WORK:?}/bin"
mkdir -p "$WORK/llvm-mingw" "$WORK/sdl2-mingw" "$WORK/bin"
tar -xJf "$DEPS/$LLVM_ARCHIVE" --strip-components=1 -C "$WORK/llvm-mingw"
unzip -q "$DEPS/$SDL_ARCHIVE" -d "$WORK/sdl2-mingw"

LLVM="$WORK/llvm-mingw"
SDL2="$WORK/sdl2-mingw/SDL2-${SDL_VERSION}/x86_64-w64-mingw32"
if [ ! -f "$SDL2/bin/SDL2.dll" ] || [ ! -f "$SDL2/lib/libSDL2.a" ]; then
    echo "error: SDL2 MinGW package layout is not as expected" >&2
    exit 1
fi

cat > "$WORK/bin/sdl2-config" <<EOF
#!/bin/sh
case "\$1" in
  --cflags) echo "-I$SDL2/include/SDL2" ;;
  --libs) echo "-L$SDL2/lib -lmingw32 -lSDL2main -lSDL2" ;;
  --version) echo "$SDL_VERSION" ;;
  *) exit 1 ;;
esac
EOF
chmod +x "$WORK/bin/sdl2-config"

echo "Building Whiteout for Windows x64"
if ! make -C "$CPP" -j"$JOBS" BUILD="$WORK/build" \
    CXX="$LLVM/bin/x86_64-w64-mingw32-clang++" \
    CC="$LLVM/bin/x86_64-w64-mingw32-clang" \
    CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-private-field -static-libstdc++ -static-libgcc -Wno-unused-command-line-argument" \
    SDL2_CONFIG="$WORK/bin/sdl2-config" \
    "$WORK/build/changed" "$WORK/build/rmvx" "$WORK/build/parity" \
    > "$WORK/whiteout-build.log" 2>&1; then
    tail -n 40 "$WORK/whiteout-build.log" >&2
    exit 1
fi

file "$WORK/build/changed.exe" > "$WORK/changed-file.txt"
if ! grep -q 'PE32+' "$WORK/changed-file.txt"; then
    cat "$WORK/changed-file.txt" >&2
    echo "error: changed.exe is not a 64-bit Windows executable" >&2
    exit 1
fi
DLLS=$("$LLVM/bin/llvm-objdump" -p "$WORK/build/changed.exe" | awk '/DLL Name:/{print $3}' | tr '\n' ' ')
echo "Windows client DLL imports: $DLLS"
case " $DLLS " in
    *libstdc++*|*libgcc*)
        echo "error: the Windows client needs compiler runtime DLLs" >&2
        exit 1
        ;;
esac

STAGE="$WORK/package/changed-native-windows-x64"
mkdir -p "$STAGE"
install -m 755 "$WORK/build/changed.exe" "$WORK/build/rmvx.exe" "$WORK/build/parity.exe" "$STAGE/"
install -m 644 "$CPP/packaging/windows/README.txt" "$CPP/packaging/SDL2-LICENSE.txt" \
    "$ROOT/LICENSE" "$SDL2/bin/SDL2.dll" "$STAGE/"
OUT_ZIP="$OUT_DIR/changed-native-windows-x64.zip"
rm -f "$OUT_ZIP"
(cd "$STAGE" && zip -9 -X -q "$OUT_ZIP" \
    LICENSE README.txt SDL2-LICENSE.txt SDL2.dll changed.exe parity.exe rmvx.exe)
unzip -tq "$OUT_ZIP" >/dev/null
echo "Built $OUT_ZIP"
