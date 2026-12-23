# Shared SDL2 MinGW development package settings.
#
# Source this file from a POSIX shell. It defines the package version, URL
# and checksum, plus helpers shared by the Windows CI test job and the
# release build script so both use the same SDL2 package.

SDL2_VERSION=2.30.10
SDL2_ARCHIVE="SDL2-devel-${SDL2_VERSION}-mingw.zip"
SDL2_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_VERSION}/${SDL2_ARCHIVE}"
SDL2_SHA256=6e850e56fb9b82ece160ac7c804a7def5848eb1d2d37e75a75f70cb77b04952a

# Print the path of the x86_64 MinGW development tree in an extracted zip.
sdl2_tree() {
    printf '%s\n' "$1/SDL2-${SDL2_VERSION}/x86_64-w64-mingw32"
}

# Write a small sdl2-config script for a development tree. Under MSYS2 the
# path is converted to a native Windows path, which make tools need.
write_sdl2_config() {
    local tree=$1 out=$2 dir
    dir=$(cd -- "$tree" && { pwd -W 2>/dev/null || pwd; })
    cat > "$out" <<EOF
#!/bin/sh
case "\$1" in
  --cflags) echo "-I$dir/include/SDL2" ;;
  --libs) echo "-L$dir/lib -lmingw32 -lSDL2main -lSDL2" ;;
  --version) echo "$SDL2_VERSION" ;;
  *) exit 1 ;;
esac
EOF
    chmod +x "$out"
}
