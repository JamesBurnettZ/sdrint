#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# Builds the parts of Qt that sdrint uses as static libraries for Windows, on
# Linux with MinGW-w64, so that sdrint.exe is one file. Once; takes a while:
#   packaging/windows/build-static-qt.sh
# Needs Qt of the same version for Linux in $QT_HOST, with qtmultimedia and
# qtshadertools (see cross-build.sh).
set -euo pipefail

VERSION=${QT_VERSION:-6.8.3}
HOST=${QT_HOST:-$HOME/Qt/$VERSION/gcc_64}
OUT=${QT_STATIC:-$HOME/Qt/$VERSION/mingw_64_static}
WORK=${WORK:-$HOME/.local/src/qt-static}
TOOLCHAIN=$(cd "$(dirname "$0")" && pwd)/mingw-w64-x86_64.cmake

mkdir -p "$WORK" && cd "$WORK"
for m in qtbase qtshadertools qtmultimedia; do
    s=$m-everywhere-src-$VERSION
    [ -f "$s.tar.xz" ] || curl -fsSLO "https://download.qt.io/archive/qt/${VERSION%.*}/$VERSION/submodules/$s.tar.xz"
    [ -d "$s" ] || tar xf "$s.tar.xz"
done

common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF "-DCMAKE_TOOLCHAIN_FILE=$TOOLCHAIN"
        "-DSDRINT_WINDOWS_PREFIXES=$OUT" "-DQT_HOST_PATH=$HOST" -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF)
cmake -S "qtbase-everywhere-src-$VERSION" -B build-qtbase "${common[@]}" "-DCMAKE_INSTALL_PREFIX=$OUT" \
    -DQT_QMAKE_TARGET_MKSPEC=win32-g++ -DFEATURE_static_runtime=ON -DFEATURE_dbus=OFF -DINPUT_opengl=no -DINPUT_openssl=no \
    -DFEATURE_schannel=ON -DFEATURE_sql_odbc=OFF -DFEATURE_sql_psql=OFF -DFEATURE_sql_mysql=OFF -DFEATURE_testlib=ON \
    -DFEATURE_system_zlib=OFF -DFEATURE_system_png=OFF -DFEATURE_system_jpeg=OFF -DFEATURE_system_freetype=OFF \
    -DFEATURE_system_harfbuzz=OFF -DFEATURE_system_pcre2=OFF -DFEATURE_system_sqlite=OFF -DFEATURE_zstd=OFF -DFEATURE_brotli=OFF
cmake --build build-qtbase
cmake --install build-qtbase >/dev/null
for m in qtshadertools qtmultimedia; do
    cmake -S "$m-everywhere-src-$VERSION" -B "build-$m" "${common[@]}" "-DCMAKE_PREFIX_PATH=$OUT" "-DCMAKE_INSTALL_PREFIX=$OUT" \
        -DFEATURE_ffmpeg=OFF -DFEATURE_spatialaudio=OFF
    cmake --build "build-$m"
    cmake --install "build-$m" >/dev/null
done
echo "$OUT"
