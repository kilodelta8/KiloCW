#---------------------------------------------
# @file: CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Root CMake build configuration for KiloCW core library, unit tests, and Linux native target.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

# Require CMake 3.20+ for modern C++20 target features and macOS Universal support
cmake_minimum_required(VERSION 3.20)

# Default to macOS 13.0 (Ventura) on Apple hosts unless the caller explicitly
# overrides CMAKE_OSX_DEPLOYMENT_TARGET; must be set before project().
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS deployment target")
endif()

# Declare the top-level KiloCW project, version, and enabled C/C++ toolchains
project(KiloCW VERSION 0.1.7 LANGUAGES C CXX)

# Enforce strict ISO C++20 across all targets without compiler-specific extensions
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# @option KILOCW_BUILD_TESTS
#   Enable compilation and CTest registration of the core C++20 test suite (default: ON).
option(KILOCW_BUILD_TESTS "Build core C++20 unit and integration tests" ON)

# @option KILOCW_BUILD_LINUX
#   Enable building the native Linux host executable with ALSA/PulseAudio and POSIX serial HAL (default: OFF).
option(KILOCW_BUILD_LINUX "Build Linux native target (ALSA/PulseAudio + POSIX serial)" OFF)

# @option KILOCW_BUILD_WINDOWS
#   Enable building the native Windows 10/11 Win32 + Direct2D/Direct3D11 + WASAPI application (default: ON on WIN32).
option(KILOCW_BUILD_WINDOWS "Build native Windows Win32/Direct2D/WASAPI desktop application" ${WIN32})

# Register CTest harness when core unit/integration tests are enabled
if(KILOCW_BUILD_TESTS)
    enable_testing()
endif()

# Always build the platform-independent C++20 DSP, keyer, and ADIF core library
add_subdirectory(core)

# Conditionally expose the macOS bundle resource staging helper on Apple hosts
if(APPLE)
    add_subdirectory(platform/macos)
endif()

# Conditionally build the Linux native CLI/HAL executable on non-Apple Unix hosts
if(UNIX AND NOT APPLE AND KILOCW_BUILD_LINUX)
    add_subdirectory(platform/linux)
endif()

# Conditionally build the native Windows 10/11 Win32 + Direct2D + WASAPI desktop application
if(WIN32 AND KILOCW_BUILD_WINDOWS)
    add_subdirectory(platform/windows)
endif()
