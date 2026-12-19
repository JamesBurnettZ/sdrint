# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# Build rules for the vendored third-party sources. All of them are compiled
# from source and linked statically into sdrint, which runs no other program:
#  - dsd-fme with mbelib and codec2: digital voice
#  - rtl_433's device decoders: sensors and remotes
#  - librtlsdr and libusb: the dongles, on Linux (usbfs), Windows (WinUSB /
#    UsbDk) and macOS (IOKit)

# ---------------------------------------------------------------- codec2 (M17 voice)
# Only the speech codec; the codebook*.c files are made by codec2's own
# generate_codebook (see codec2/UPSTREAM.txt).
file(GLOB _codec2 CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/codec2/src/*.c)
add_library(sdrint_codec2 STATIC ${_codec2})
target_include_directories(sdrint_codec2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/codec2/include PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/codec2/src)

# ---------------------------------------------------------------- dsd-fme and mbelib
# dsd-fme-glue turns the program into a function that several threads can call.
set(DSD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/dsd-fme)
set(DSD_GLUE ${CMAKE_CURRENT_SOURCE_DIR}/dsd-fme-glue)
set(MBE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mbelib)
file(GLOB _dsd CONFIGURE_DEPENDS ${DSD_DIR}/src/*.c ${DSD_DIR}/src/*.cpp ${DSD_GLUE}/*.c ${MBE_DIR}/*.c)
add_library(sdrint_dsd STATIC ${_dsd})
target_include_directories(sdrint_dsd
    PRIVATE ${DSD_GLUE}/shim ${DSD_DIR}/include ${DSD_DIR}/src ${MBE_DIR}
    PUBLIC  ${DSD_GLUE})
target_compile_definitions(sdrint_dsd PRIVATE USE_CODEC2 PRETTY_COLORS)
target_link_libraries(sdrint_dsd PRIVATE sdrint_codec2)
if(MSVC)
    message(FATAL_ERROR "dsd-fme needs GCC or Clang: build with MinGW-w64 on Windows (packaging/windows/cross-build.sh).")
endif()
target_compile_options(sdrint_dsd PRIVATE -include ${DSD_GLUE}/compat.h)
if(MINGW)
    target_compile_definitions(sdrint_dsd PRIVATE __USE_MINGW_ANSI_STDIO=1)   # %lld, %zu
endif()

# ---------------------------------------------------------------- rtl_433
# The device decoders and their support code. sdrint's own C++ code
# (engine/decode/rtl433.cpp) is a port of rtl_433's signal core: baseband
# demodulation, pulse detection and dispatch.
set(RTL433_DIR ${CMAKE_CURRENT_SOURCE_DIR}/rtl_433)
file(GLOB _rtl433 CONFIGURE_DEPENDS ${RTL433_DIR}/src/*.c ${RTL433_DIR}/src/devices/*.c)
add_library(sdrint_rtl433 STATIC ${_rtl433} ${CMAKE_CURRENT_SOURCE_DIR}/rtl_433-glue/rtl433_registry.c)
target_include_directories(sdrint_rtl433 PUBLIC ${RTL433_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/rtl_433-glue)
if(WIN32)
    target_link_libraries(sdrint_rtl433 PUBLIC ws2_32 netapi32)
endif()

foreach(_t sdrint_codec2 sdrint_dsd sdrint_rtl433)
    set_target_properties(${_t} PROPERTIES C_STANDARD 11 C_EXTENSIONS ON CXX_EXTENSIONS ON POSITION_INDEPENDENT_CODE ON
                          C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_compile_options(${_t} PRIVATE -w)
    if(NOT WIN32)
        target_link_libraries(${_t} PUBLIC m)
    endif()
endforeach()

# ---------------------------------------------------------------- the dongles

# The Debian package uses the distribution's own copies instead.
option(SDRINT_SYSTEM_RTLSDR "Use the system's librtlsdr and libusb" OFF)
if(SDRINT_SYSTEM_RTLSDR)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDRINT_USB REQUIRED IMPORTED_TARGET GLOBAL libusb-1.0)
    pkg_check_modules(SDRINT_RTL REQUIRED IMPORTED_TARGET GLOBAL librtlsdr)
    add_library(sdrint_libusb INTERFACE)
    target_link_libraries(sdrint_libusb INTERFACE PkgConfig::SDRINT_USB)
    add_library(sdrint_rtlsdr INTERFACE)
    target_link_libraries(sdrint_rtlsdr INTERFACE PkgConfig::SDRINT_RTL sdrint_libusb)
    return()
endif()

# ---------------------------------------------------------------- libusb-1.0
set(LIBUSB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libusb/libusb)
set(LIBUSB_SOURCES
    ${LIBUSB_DIR}/core.c
    ${LIBUSB_DIR}/descriptor.c
    ${LIBUSB_DIR}/hotplug.c
    ${LIBUSB_DIR}/io.c
    ${LIBUSB_DIR}/strerror.c
    ${LIBUSB_DIR}/sync.c)

if(WIN32)
    list(APPEND LIBUSB_SOURCES
        ${LIBUSB_DIR}/os/events_windows.c
        ${LIBUSB_DIR}/os/threads_windows.c
        ${LIBUSB_DIR}/os/windows_common.c
        ${LIBUSB_DIR}/os/windows_usbdk.c
        ${LIBUSB_DIR}/os/windows_winusb.c)
elseif(APPLE)
    list(APPEND LIBUSB_SOURCES
        ${LIBUSB_DIR}/os/events_posix.c
        ${LIBUSB_DIR}/os/threads_posix.c
        ${LIBUSB_DIR}/os/darwin_usb.c)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # usbfs backend with netlink hotplug
    list(APPEND LIBUSB_SOURCES
        ${LIBUSB_DIR}/os/events_posix.c
        ${LIBUSB_DIR}/os/threads_posix.c
        ${LIBUSB_DIR}/os/linux_usbfs.c
        ${LIBUSB_DIR}/os/linux_netlink.c)
else()
    message(FATAL_ERROR "sdrint builds on Linux, Windows and macOS (no libusb backend for ${CMAKE_SYSTEM_NAME}).")
endif()

add_library(sdrint_libusb STATIC ${LIBUSB_SOURCES})
target_include_directories(sdrint_libusb
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/libusb-config ${LIBUSB_DIR}/os
    PUBLIC  ${LIBUSB_DIR})
set_target_properties(sdrint_libusb PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
if(MSVC)
    target_compile_options(sdrint_libusb PRIVATE /W0)
    target_compile_definitions(sdrint_libusb PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sdrint_libusb PRIVATE -w)
endif()
if(APPLE)
    target_link_libraries(sdrint_libusb PUBLIC "-framework IOKit" "-framework CoreFoundation" "-framework Security")
elseif(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(sdrint_libusb PUBLIC Threads::Threads)
endif()

# ---------------------------------------------------------------- librtlsdr
set(RTLSDR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/librtlsdr)
add_library(sdrint_rtlsdr STATIC
    ${RTLSDR_DIR}/src/librtlsdr.c
    ${RTLSDR_DIR}/src/tuner_e4k.c
    ${RTLSDR_DIR}/src/tuner_fc0012.c
    ${RTLSDR_DIR}/src/tuner_fc0013.c
    ${RTLSDR_DIR}/src/tuner_fc2580.c
    ${RTLSDR_DIR}/src/tuner_r82xx.c)
target_include_directories(sdrint_rtlsdr PUBLIC ${RTLSDR_DIR}/include)
target_compile_definitions(sdrint_rtlsdr PUBLIC rtlsdr_STATIC)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Take the dongle from the kernel's DVB-T driver (dvb_usb_rtl28xxu) when
    # it holds it, and hand it back on close, so no modprobe blacklist is needed.
    target_compile_definitions(sdrint_rtlsdr PRIVATE DETACH_KERNEL_DRIVER)
endif()
target_link_libraries(sdrint_rtlsdr PUBLIC sdrint_libusb)
set_target_properties(sdrint_rtlsdr PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
if(MSVC)
    target_compile_options(sdrint_rtlsdr PRIVATE /W0)
    target_compile_definitions(sdrint_rtlsdr PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sdrint_rtlsdr PRIVATE -w)
endif()
