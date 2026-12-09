#---------------------------------------------
# @file: platform/linux/CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: CMake build configuration for the Linux native KiloCW executable with ALSA, PulseAudio, and POSIX serial HAL.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

# Require POSIX threads for real-time audio I/O worker threads; probe pkg-config optionally
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

# @target kilocw
#   Native Linux host executable combining the ALSA and PulseAudio/PipeWire audio HALs,
#   POSIX USB serial port scanner, and CLI entrypoint wired to libkilocw_core.
add_executable(kilocw
    src/audio_alsa.cpp
    src/audio_pulse.cpp
    src/serial_linux.cpp
    src/main_linux.cpp
)

# Expose Linux HAL private headers (kilocw_linux/*.hpp) to the executable sources
target_include_directories(kilocw
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Link against the C++20 core static library and platform threading runtime
target_link_libraries(kilocw
    PRIVATE
        kilocw_core
        Threads::Threads
)

# Probe optional GTK4, Epoxy, and X11 libraries for the native Linux desktop GUI + Shift/Alt CLI modifier
if(PkgConfig_FOUND)
    # Probe libasound2 (ALSA) headers and shared library
    pkg_check_modules(ALSA QUIET alsa)
    if(ALSA_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_ALSA=1)
        target_include_directories(kilocw PRIVATE ${ALSA_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${ALSA_LIBRARIES})
    endif()

    # Probe libpulse-simple (PulseAudio / PipeWire-Pulse compatibility layer)
    pkg_check_modules(PULSE_SIMPLE QUIET libpulse-simple)
    if(PULSE_SIMPLE_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_PULSE=1)
        target_include_directories(kilocw PRIVATE ${PULSE_SIMPLE_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${PULSE_SIMPLE_LIBRARIES})
    endif()

    # Probe GTK4 (libgtk-4-dev) for the full native Linux desktop GUI
    pkg_check_modules(GTK4 QUIET gtk4)
    if(GTK4_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_GTK4=1)
        target_include_directories(kilocw PRIVATE ${GTK4_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${GTK4_LIBRARIES})
    endif()

    # Probe libepoxy (libepoxy-dev) for OpenGL/GTK4 rendering support
    pkg_check_modules(EPOXY QUIET epoxy)
    if(EPOXY_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_EPOXY=1)
        target_include_directories(kilocw PRIVATE ${EPOXY_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${EPOXY_LIBRARIES})
    endif()

    # Probe X11 optionally for instant Shift/Alt modifier key detection on desktop launcher clicks
    pkg_check_modules(X11 QUIET x11)
    if(X11_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_X11=1)
        target_include_directories(kilocw PRIVATE ${X11_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${X11_LIBRARIES})
    endif()
endif()

# Enforce strict warnings and Release -O3 optimization under GCC and Clang
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(kilocw PRIVATE -Wall -Wextra -Wpedantic $<$<CONFIG:Release>:-O3>)
endif()

# Install the compiled `kilocw` executable into the standard binary prefix (e.g., /usr/local/bin)
install(TARGETS kilocw RUNTIME DESTINATION bin)

# Install multi-resolution hicolor transparent PNG & scalable SVG brand icons for Ubuntu / OrdnanceOS launchers
foreach(_icon_dir 16x16 24x24 32x32 48x48 64x64 128x128 256x256 512x512 1024x1024 scalable)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/hicolor/${_icon_dir}/apps/kilocw.png")
        install(
            FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/hicolor/${_icon_dir}/apps/kilocw.png"
            DESTINATION "/usr/share/icons/hicolor/${_icon_dir}/apps"
        )
    endif()
endforeach()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/hicolor/scalable/apps/kilocw.svg")
    install(
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/hicolor/scalable/apps/kilocw.svg"
        DESTINATION "/usr/share/icons/hicolor/scalable/apps"
    )
endif()

# Refresh GTK icon theme cache during `cmake --install` when gtk-update-icon-cache is available
install(CODE "
    find_program(GTK_UPDATE_ICON_CACHE gtk-update-icon-cache)
    if(GTK_UPDATE_ICON_CACHE)
        execute_process(COMMAND \${GTK_UPDATE_ICON_CACHE} -f -t /usr/share/icons/hicolor RESULT_VARIABLE _rc ERROR_QUIET)
    endif()
")
