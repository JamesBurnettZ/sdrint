# vcpkg triplet for the macOS release build: static OpenSSL built for
# macOS 12, the oldest macOS sdrint supports (Homebrew's OpenSSL is built
# for the runner's macOS and would not load on older systems).
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Darwin)
set(VCPKG_OSX_ARCHITECTURES arm64)
set(VCPKG_OSX_DEPLOYMENT_TARGET 12.0)
set(VCPKG_BUILD_TYPE release)
