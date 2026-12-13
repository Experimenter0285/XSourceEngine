#!/bin/sh
# Build the MinGW-w64 Windows 7 x64 dependencies used by docs/BUILD_WINDOWS.md.
#
#   tools/build_windows_deps.sh [prefix]
#
# Produces SDL2 (shared, so SDL2.dll ships beside xs_demo.exe) and FreeType
# (static). OpenAL/mpg123/Vulkan are optional; the CMake configure simply leaves
# them out when their pkg-config files are absent.
#
# Requires: x86_64-w64-mingw32-gcc/g++, cmake, ninja, curl, pkg-config.
set -eu
PREFIX=${1:-/tmp/opencode/win64-prefix}
SRC=${XS_WIN_SRC:-/tmp/opencode/win64-src}
SDL_VER=${SDL_VER:-2.30.9}
FT_VER=${FT_VER:-2.13.3}
mkdir -p "$SRC" "$PREFIX"
cd "$SRC"

test -f "SDL2-$SDL_VER.tar.gz" || \
  curl -L --fail -o "SDL2-$SDL_VER.tar.gz" \
    "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL2-$SDL_VER.tar.gz"
test -f "freetype-$FT_VER.tar.gz" || \
  curl -L --fail -o "freetype-$FT_VER.tar.gz" \
    "https://download.savannah.gnu.org/releases/freetype/freetype-$FT_VER.tar.gz"
tar xf "SDL2-$SDL_VER.tar.gz"
tar xf "freetype-$FT_VER.tar.gz"

COMMON="-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_VERSION=6.1 -DCMAKE_INSTALL_PREFIX=$PREFIX -DCMAKE_BUILD_TYPE=Release"
CC="-DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres"

cmake -S "SDL2-$SDL_VER" -B "SDL2-$SDL_VER/build-win64" -G Ninja $COMMON $CC \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF
cmake --build "SDL2-$SDL_VER/build-win64" -j12
cmake --install "SDL2-$SDL_VER/build-win64"

cmake -S "freetype-$FT_VER" -B "freetype-$FT_VER/build-win64" -G Ninja $COMMON $CC \
  -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON \
  -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
cmake --build "freetype-$FT_VER/build-win64" -j12
cmake --install "freetype-$FT_VER/build-win64"

cat > "$PREFIX/bin/x86_64-w64-mingw32-pkg-config" <<EOF
#!/bin/sh
export PKG_CONFIG_LIBDIR=$PREFIX/lib/pkgconfig
export PKG_CONFIG_PATH=$PREFIX/lib/pkgconfig
export PKG_CONFIG_SYSROOT_DIR=/
exec /usr/bin/pkg-config "\$@"
EOF
chmod +x "$PREFIX/bin/x86_64-w64-mingw32-pkg-config"
echo "Windows dependencies installed in $PREFIX"
