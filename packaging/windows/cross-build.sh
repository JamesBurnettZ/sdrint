#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds sdrint for Windows x64 on Linux (Debian 13) with MinGW-w64: one
# sdrint.exe that contains everything, Qt included, and remote-sdr.exe for the
# computers that only lend their dongles.
#
# Needs, once:
#   sudo apt install g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix libz-mingw-w64-dev \
#       cmake ninja-build curl xz-utils
#   Qt 6.8 for Linux (its build tools), e.g. with aqtinstall:
#     aqt install-qt linux desktop 6.8.3 linux_gcc_64 -m qtmultimedia qtshadertools -O ~/Qt
#   Static Qt for Windows: packaging/windows/build-static-qt.sh
#   OpenSSL built static for MinGW into $DEPS (only libcrypto is used):
#     ./Configure mingw64 --cross-compile-prefix=x86_64-w64-mingw32- CC=gcc-posix CXX=g++-posix \
#       no-shared no-tests no-docs no-apps --prefix=$DEPS --libdir=lib && make build_libs && make install_dev
#
# Usage: packaging/windows/cross-build.sh [build-dir]   -> <build-dir>/sdrint-<version>-windows-x64.zip
set -euo pipefail

SRC=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=${1:-$SRC/build-win}
mkdir -p "$BUILD" && BUILD=$(cd "$BUILD" && pwd)   # absolute: the zip is made from inside it
QT_HOST=${QT_HOST:-$HOME/Qt/6.8.3/gcc_64}
QT_STATIC=${QT_STATIC:-$HOME/Qt/6.8.3/mingw_64_static}
DEPS=${DEPS:-$HOME/.local/mingw64-deps}
TRIPLE=x86_64-w64-mingw32

cmake -S "$SRC" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$SRC/packaging/windows/mingw-w64-x86_64.cmake" \
    "-DSDRINT_WINDOWS_PREFIXES=$QT_STATIC;$DEPS" \
    -DCMAKE_PREFIX_PATH="$QT_STATIC" -DQT_HOST_PATH="$QT_HOST" \
    -DOPENSSL_ROOT_DIR="$DEPS" -DOPENSSL_USE_STATIC_LIBS=TRUE \
    -DZLIB_LIBRARY=/usr/$TRIPLE/lib/libz.a -DCMAKE_EXE_LINKER_FLAGS=-static \
    ${SDRINT_VERSION:+-DSDRINT_VERSION=$SDRINT_VERSION}
cmake --build "$BUILD"

# One file means one file: only DLLs that are part of Windows may be needed.
for exe in sdrint remote-sdr; do
    if $TRIPLE-objdump -p "$BUILD/$exe.exe" | grep -iE 'DLL Name: (Qt6|lib|zlib)'; then
        echo "$exe.exe needs DLLs that Windows does not have" >&2
        exit 1
    fi
done

VERSION=$(cd "$SRC" && cmake ${SDRINT_VERSION:+-DSDRINT_VERSION=$SDRINT_VERSION} -P cmake/SdrintVersion.cmake)
PKG=$BUILD/pkg/sdrint
mkdir -p "$PKG"
for exe in sdrint remote-sdr; do
    $TRIPLE-strip -o "$PKG/$exe.exe" "$BUILD/$exe.exe"
done
cp "$SRC"/{README.md,LICENSE,THIRD_PARTY_NOTICES,THIRD_PARTY_SOURCES} "$PKG/"

ZIP=$BUILD/sdrint-$VERSION-windows-x64.zip
(cd "$BUILD/pkg" && python3 -c 'import shutil,sys; shutil.make_archive(sys.argv[1][:-4], "zip", ".", "sdrint")' "$ZIP")
echo "$ZIP"
