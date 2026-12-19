# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# sdrint: finds, identifies and decodes radio signals with RTL-SDR dongles.
# Linux, Windows and macOS.

cmake_minimum_required(VERSION 3.21)

# Version: from the git tag (v1.2.3) or -DSDRINT_VERSION=..., see cmake/SdrintVersion.cmake
set(SDRINT_VERSION "" CACHE STRING "Version to build (default: from the latest git tag v1.2.3)")
include(${CMAKE_CURRENT_LIST_DIR}/cmake/SdrintVersion.cmake)
message(STATUS "sdrint version ${SDRINT_VERSION_FULL}")

project(sdrint
    VERSION ${SDRINT_VERSION_NUMERIC}
    DESCRIPTION "sdrint - APRS, ADS-B, Meshtastic and MeshCore receiver for RTL-SDR dongles"
    HOMEPAGE_URL "https://github.com/"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(SDRINT_BUILD_TESTS "Build the Qt Test based unit tests" ON)
option(SDRINT_REMOTE_ONLY "Build only remote-sdr, for a computer without a desktop (needs only Qt Core)" OFF)

# Releases are built with Qt 6.8 LTS. The code also builds with Qt 6.4
# (Ubuntu 24.04, Debian 12); there the "System" theme is guessed from the
# palette instead of asked from the OS.
if(SDRINT_REMOTE_ONLY)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
    qt_standard_project_setup()
    add_subdirectory(third_party)
    add_subdirectory(remote)
    return()
endif()
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network Sql Multimedia)
if(SDRINT_BUILD_TESTS)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
endif()
find_package(OpenSSL 1.1 REQUIRED COMPONENTS Crypto)   # AES (Meshtastic, stored secrets)
find_package(ZLIB REQUIRED)                            # gzip input of the worldwide aircraft database
qt_standard_project_setup()

# Sources are UTF-8 (°, ·, … in strings); MSVC would read them in the
# system code page otherwise. C and C++ only: rc.exe rejects the option.
if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
endif()

# packages: directories 755 whatever the umask of the build machine
set(CMAKE_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
    OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

add_subdirectory(third_party)
add_subdirectory(engine)
add_subdirectory(app)
add_subdirectory(remote)

if(SDRINT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(tools)
endif()

# ------------------------------------------------------------ Linux packages
# cpack -G DEB / -G RPM in a build configured with -DCMAKE_INSTALL_PREFIX=/usr.
# Built against the distribution's own Qt, so the dependencies are the
# distribution's packages (found automatically from the linked libraries).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_PACKAGE_NAME sdrint)
    set(CPACK_PACKAGE_VERSION ${SDRINT_VERSION_PACKAGE})   # 1.3.0~rc1 sorts before 1.3.0
    set(CPACK_PACKAGE_VENDOR "sdrint contributors")
    set(CPACK_PACKAGE_CONTACT "sdrint contributors <noreply@users.noreply.github.com>")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Finds, identifies and decodes radio signals with RTL-SDR dongles")
    set(CPACK_PACKAGE_DESCRIPTION "Sweeps the radio spectrum with one or more RTL-SDR dongles, identifies the signals it finds and decodes them (P25, DMR, NXDN, pagers, APRS, ADS-B, Meshtastic, MeshCore, sensors, ...), with an offline map. Receive only; works offline.")
    set(CPACK_RESOURCE_FILE_LICENSE ${PROJECT_SOURCE_DIR}/LICENSE)
    set(CPACK_STRIP_FILES ON)
    set(_scripts ${PROJECT_SOURCE_DIR}/packaging/linux)

    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION hamradio)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "udev, libqt6sql6-sqlite, qt6-qpa-plugins, qt6-wayland")
    set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${_scripts}/postinst;${_scripts}/postrm")
    set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)

    set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
    set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-or-later")
    set(CPACK_RPM_PACKAGE_GROUP "Applications/Communications")
    set(CPACK_RPM_PACKAGE_AUTOREQ ON)
    set(CPACK_RPM_PACKAGE_REQUIRES "systemd-udev")
    set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE ${_scripts}/postinst)
    set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE ${_scripts}/postrm)
    # directories owned by the system packages
    set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
        /usr/lib/systemd /usr/lib/systemd/system /usr/lib/udev /usr/lib/udev/rules.d /usr/lib/modprobe.d /usr/share/applications /usr/share/icons
        /usr/share/icons/hicolor /usr/share/icons/hicolor/32x32 /usr/share/icons/hicolor/32x32/apps
        /usr/share/icons/hicolor/128x128 /usr/share/icons/hicolor/128x128/apps
        /usr/share/icons/hicolor/256x256 /usr/share/icons/hicolor/256x256/apps)
    include(CPack)
endif()
