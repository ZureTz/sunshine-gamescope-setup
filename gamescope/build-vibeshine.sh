#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SRC=${VIBESHINE_SRC:-"$ROOT/src/vibeshine"}
BUILD=${VIBESHINE_BUILD:-"$SRC/build"}
PREFIX=${VIBESHINE_PREFIX:-"$ROOT/vibeshine"}
VERSION=${BUILD_VERSION:-2026.1204.0}
JOBS=${BUILD_JOBS:-$(nproc)}

if [ ! -d "$SRC" ]; then
    echo "Vibeshine source directory not found: $SRC" >&2
    exit 1
fi

BUILD_VERSION="$VERSION" cmake -S "$SRC" -B "$BUILD" -G Ninja \
    -U '*Boost*' -U '*BOOST*' \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DBOOST_USE_STATIC=ON \
    -DBUILD_DOCS=OFF \
    -DBUILD_TESTS=ON \
    -DBUILD_WERROR=OFF \
    -DSUNSHINE_ENABLE_CUDA=OFF \
    -DCUDA_FAIL_ON_MISSING=OFF \
    -DSUNSHINE_ENABLE_NV_TRUEHDR=OFF \
    -DSUNSHINE_ENABLE_PYROWAVE=ON \
    -DSUNSHINE_ENABLE_TRAY=OFF \
    -DSUNSHINE_ENABLE_WEBRTC=OFF \
    -DSUNSHINE_SYSTEM_VULKAN_HEADERS=ON \
    -DSUNSHINE_SYSTEM_WAYLAND_PROTOCOLS=ON \
    -DVIBESHINE_ARCH_KWIN_BRIDGE_REFRESH=OFF \
    -DSUNSHINE_ASSETS_DIR=share/vibeshine \
    -DSUNSHINE_EXECUTABLE_PATH="$PREFIX/bin/vibeshine"

cmake --build "$BUILD" --target sunshine -j"$JOBS"

mkdir -p "$PREFIX/bin"
BIN="$BUILD/vibeshine-$VERSION"
if [ ! -x "$BIN" ]; then
    BIN="$BUILD/vibeshine"
fi
cp -f "$BIN" "$PREFIX/bin/vibeshine.new"
chmod 755 "$PREFIX/bin/vibeshine.new"
mv -f "$PREFIX/bin/vibeshine.new" "$PREFIX/bin/vibeshine"

if ldd "$PREFIX/bin/vibeshine" | grep -q 'not found'; then
    echo "Missing shared libraries in rebuilt vibeshine:" >&2
    ldd "$PREFIX/bin/vibeshine" | grep 'not found' >&2
    exit 1
fi

"$PREFIX/bin/vibeshine" --version
