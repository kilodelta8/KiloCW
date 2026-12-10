#---------------------------------------------
# @file: CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Root CMake build configuration for KiloCW core library, unit tests, and Linux native target.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

# CMake 3.20+ is needed for C++20 targets and macOS Universal builds.
cmake_minimum_required(VERSION 3.20)

# Must be set before project() so CMake configures Apple toolchains for macOS 13.0+.
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS deployment target")
endif()

project(KiloCW VERSION 0.1.7 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KILOCW_BUILD_TESTS "Build core C++20 unit and integration tests" ON)
option(KILOCW_BUILD_LINUX "Build Linux native target (ALSA/PulseAudio + POSIX serial)" OFF)
option(KILOCW_BUILD_WINDOWS "Build native Windows Win32/Direct2D/WASAPI desktop application" ${WIN32})

if(KILOCW_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(core)

if(APPLE)
    add_subdirectory(platform/macos)
endif()

if(UNIX AND NOT APPLE AND KILOCW_BUILD_LINUX)
    add_subdirectory(platform/linux)
endif()

if(WIN32 AND KILOCW_BUILD_WINDOWS)
    add_subdirectory(platform/windows)
endif()
