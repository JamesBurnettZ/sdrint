# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors
#
# The receive engine: storage, DSP, decoders, device handling, collectors,
# signals and sweeps, simulator, base map and the optional online services. No widgets.
set(_dirs . core aprs adsb dsp device collectors lora map sim radio decode services codec)
set(SDRINT_ENGINE_SOURCES)
foreach(_d ${_dirs})
    file(GLOB _s CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_d}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/${_d}/*.h)
    list(APPEND SDRINT_ENGINE_SOURCES ${_s})
endforeach()

# SCL, the language in which the AMBE+2 decoder is distributed as source, and
# the bridge dsd-fme calls (third_party/dsd-fme-glue/ambe2_bridge.c). No Qt.
add_library(sdrint_scl STATIC scl/scl.cpp scl/scl.h scl/ambe2.cpp scl/ambe2.h)
target_include_directories(sdrint_scl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/scl PRIVATE ${PROJECT_SOURCE_DIR}/third_party/mbelib)
set_target_properties(sdrint_scl PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sdrint_scl PRIVATE -Wall -Wextra)
endif()
target_link_libraries(sdrint_dsd PRIVATE sdrint_scl)

add_library(sdrint_core STATIC ${SDRINT_ENGINE_SOURCES})
target_include_directories(sdrint_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sdrint_core PUBLIC Qt6::Core Qt6::Gui Qt6::Sql Qt6::Network sdrint_rtlsdr OpenSSL::Crypto)
target_link_libraries(sdrint_core PUBLIC sdrint_scl PRIVATE ZLIB::ZLIB sdrint_dsd sdrint_rtl433)
target_compile_definitions(sdrint_core PUBLIC SDRINT_VERSION="${SDRINT_VERSION_FULL}" _USE_MATH_DEFINES)
# where Settings > Voice codecs downloads the AMBE+2 source from (ambe2.scl of the cmbe repository)
set(SDRINT_CODEC_URL "https://raw.githubusercontent.com/JamesBurnettZ/cmbe/0.10.0/ambe2.scl" CACHE STRING "Web address of ambe2.scl in the cmbe repository, which sdrint offers to download")
target_compile_definitions(sdrint_core PRIVATE SDRINT_CODEC_URL="${SDRINT_CODEC_URL}")
if(WIN32)
    target_compile_definitions(sdrint_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

qt_add_resources(sdrint_core "sdrint_basemap" PREFIX "/map" BASE ${PROJECT_SOURCE_DIR}/resources/map
                 FILES ${PROJECT_SOURCE_DIR}/resources/map/basemap.bin)
qt_add_resources(sdrint_core "sdrint_aircraftdb" PREFIX "/aircraft" BASE ${PROJECT_SOURCE_DIR}/resources/aircraft
                 FILES ${PROJECT_SOURCE_DIR}/resources/aircraft/faa_aircraft.bin)
# Airports and military airfields (OurAirports, public domain), so the map
# layers work offline.
qt_add_resources(sdrint_core "sdrint_airports" PREFIX "/airports" BASE ${PROJECT_SOURCE_DIR}/resources/airports
                 FILES ${PROJECT_SOURCE_DIR}/resources/airports/airports.json)

if(MSVC)
    target_compile_options(sdrint_core PRIVATE /W3 /utf-8 /bigobj)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sdrint_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# The AMBE+2 source lives in its own repository (cmbe). If a copy is
# found, every build that can run what it builds checks that it compiles with
# SCL as sdrint has it.
set(SDRINT_CODECS_DIR "${PROJECT_SOURCE_DIR}/../cmbe" CACHE PATH "A copy of the cmbe repository, to check against")
add_executable(scl-check ${PROJECT_SOURCE_DIR}/tools/scl_check.cpp)
target_link_libraries(scl-check PRIVATE sdrint_scl)
set_target_properties(scl-check PROPERTIES AUTOMOC OFF)
if(NOT CMAKE_CROSSCOMPILING AND EXISTS ${SDRINT_CODECS_DIR}/ambe2.scl)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ambe2.checked
        COMMAND scl-check ${SDRINT_CODECS_DIR}/ambe2.scl
        COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_CURRENT_BINARY_DIR}/ambe2.checked
        DEPENDS scl-check ${SDRINT_CODECS_DIR}/ambe2.scl
        COMMENT "Compiling cmbe/ambe2.scl with SCL")
    add_custom_target(sdrint_codec_check ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/ambe2.checked)
endif()
