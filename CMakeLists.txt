# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
# -----------------------------------------------------------------------------
# oklabps - an Oklab perceptual error metric engine for ASTC compression flows.
#
# The build encodes the one boundary that matters. oklab_core is the metric: no
# I/O, no CLI, no third party code, and it links against nothing. oklab_io adds
# decoding on top of it and is the only target that sees stb. The two command
# line tools are thin shells over those libraries.
#
# If a change makes oklab_core need a link library, the change is wrong.
# -----------------------------------------------------------------------------

cmake_minimum_required(VERSION 3.17)

project(oklabps CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# -----------------------------------------------------------------------------
# oklab_core - the metric
# -----------------------------------------------------------------------------

add_library(oklab_core STATIC
    src/image_types.cpp
    src/oklab_metrics.cpp)

target_include_directories(oklab_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# -----------------------------------------------------------------------------
# oklab_io - decoding, declared exactly as astcenc declares it
# -----------------------------------------------------------------------------

add_library(oklab_io STATIC
    src/external.cpp
    src/image_loader.cpp)

target_include_directories(oklab_io PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/extern)
target_link_libraries(oklab_io PUBLIC oklab_core)

# -----------------------------------------------------------------------------
# Command line tools
# -----------------------------------------------------------------------------

add_executable(oklab-score src/main.cpp)
target_link_libraries(oklab-score PRIVATE oklab_io)

add_executable(oklab-export src/ldr_export_main.cpp)
target_link_libraries(oklab-export PRIVATE oklab_io)

foreach(target oklab-score oklab-export)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/extern)
endforeach()

# -----------------------------------------------------------------------------
# Unit tests - oklab_core held to its own terms
# -----------------------------------------------------------------------------

option(OKLABPS_BUILD_TESTS "Build the oklab_core unit tests" ON)

set(OKLABPS_WARNED_TARGETS oklab_core oklab_io oklab-score oklab-export)

if(OKLABPS_BUILD_TESTS)
    enable_testing()

    add_executable(oklab-test
        Test/UnitTest/test_harness.cpp
        Test/UnitTest/test_oklab.cpp
        Test/UnitTest/test_image_types.cpp
        Test/UnitTest/test_metrics.cpp)

    target_link_libraries(oklab-test PRIVATE oklab_core)

    add_test(NAME unit COMMAND oklab-test)

    list(APPEND OKLABPS_WARNED_TARGETS oklab-test)
endif()

# -----------------------------------------------------------------------------
# Warnings - the build must stay clean
# -----------------------------------------------------------------------------

foreach(target ${OKLABPS_WARNED_TARGETS})
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()
