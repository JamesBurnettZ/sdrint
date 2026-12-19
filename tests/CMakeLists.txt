# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SDRInt contributors

# SDRINT_DATA_DIR keeps every test away from the user's real data folder
set(SDRINT_TEST_ENV "QT_QPA_PLATFORM=offscreen;SDRINT_DATA_DIR=${CMAKE_BINARY_DIR}/test-data")

function(sdrint_add_test name)
    qt_add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE sdrint_core Qt6::Test)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests-bin
                          WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${SDRINT_TEST_ENV}" TIMEOUT 300
                         WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/tests-bin)
endfunction()

file(GLOB _test_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp)
foreach(_src ${_test_sources})
    get_filename_component(_name ${_src} NAME_WE)
    sdrint_add_test(${_name})
endforeach()
target_link_libraries(test_aircraftdb PRIVATE ZLIB::ZLIB)   # gzips its test data

# the spectrum widget, without the rest of the application
target_sources(test_waterfall PRIVATE ${PROJECT_SOURCE_DIR}/app/widgets/spectrum_view.cpp ${PROJECT_SOURCE_DIR}/app/widgets/spectrum_view.h
               ${PROJECT_SOURCE_DIR}/app/theme.cpp ${PROJECT_SOURCE_DIR}/app/theme.h ${PROJECT_SOURCE_DIR}/app/helpers.cpp)
target_include_directories(test_waterfall PRIVATE ${PROJECT_SOURCE_DIR}/app)
target_link_libraries(test_waterfall PRIVATE Qt6::Widgets)

# the AMBE+2 source, and mbelib's own functions for its parameters
target_compile_definitions(test_scl PRIVATE SDRINT_CODECS_DIR="${SDRINT_CODECS_DIR}")   # the cmbe repository, if there
target_include_directories(test_scl PRIVATE ${PROJECT_SOURCE_DIR}/third_party/mbelib ${PROJECT_SOURCE_DIR}/engine)
target_link_libraries(test_scl PRIVATE sdrint_dsd)
