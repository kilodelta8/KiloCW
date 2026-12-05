# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)

cmake_minimum_required(VERSION 3.20)
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS deployment target")
endif()
project(KiloCW VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KILOCW_BUILD_TESTS "Build core C++20 unit and integration tests" ON)
option(KILOCW_BUILD_LINUX "Build Linux native target (ALSA/PulseAudio + POSIX serial)" OFF)

if(KILOCW_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(core)

if(UNIX AND NOT APPLE AND KILOCW_BUILD_LINUX)
    add_subdirectory(platform/linux)
endif()
