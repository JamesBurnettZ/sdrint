#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# Builds sdrint_<version>_debian13_amd64.deb in the top folder, with
# everything Debian has as dependencies, in a clean Debian 13 container (needs docker):
#   packaging/linux/build-deb.sh
set -e
src=$(cd "$(dirname "$0")/../.." && pwd)
cd "$src"
[ -n "$VERSION" ] || VERSION=$(cmake -P cmake/SdrintVersion.cmake)
mkdir -p dist
docker build -t sdrint-debian13 - <<'DOCKER'
FROM debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates git build-essential cmake ninja-build \
    pkg-config dpkg-dev file qt6-base-dev qt6-multimedia-dev qt6-qpa-plugins libqt6sql6-sqlite libssl-dev zlib1g-dev \
    librtlsdr-dev libusb-1.0-0-dev
DOCKER
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e VERSION="$VERSION" -v "$src:/src:ro" -v "$src/dist:/dist" sdrint-debian13 sh -ec '
    cmake -S /src -B /tmp/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
        -DSDRINT_VERSION="$VERSION" -DSDRINT_SYSTEM_RTLSDR=ON
    cmake --build /tmp/b
    QT_QPA_PLATFORM=offscreen ctest --test-dir /tmp/b --output-on-failure
    cd /tmp/b && cpack -G DEB
    f=$(ls sdrint_*.deb)
    a=$(dpkg --print-architecture)
    cp "$f" "/dist/${f%_$a.deb}_debian13_$a.deb"'
mv dist/sdrint_*_debian13_*.deb .
ls -l sdrint_*.deb
