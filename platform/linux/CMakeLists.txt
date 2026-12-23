#---------------------------------------------
# @file: platform/linux/CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-17
# @description: CMake build configuration for the Linux native KiloCW executable with required GTK4 GUI, ALSA, PulseAudio, and POSIX serial HAL.
# @andMore: Fails configure when KILOCW_BUILD_LINUX_GUI=ON and gtk4 is missing so CI never emits a headless CLI .deb.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

find_package(Threads REQUIRED)
if(KILOCW_BUILD_LINUX_GUI)
    find_package(PkgConfig REQUIRED)
else()
    find_package(PkgConfig QUIET)
endif()

add_executable(kilocw
    src/audio_alsa.cpp
    src/audio_pulse.cpp
    src/serial_linux.cpp
    src/main_linux.cpp
)

target_include_directories(kilocw
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(kilocw
    PRIVATE
        kilocw_core
        Threads::Threads
)

# Optional audio, GUI, and X11 modifier-detection backends via pkg-config.
if(PkgConfig_FOUND)
    pkg_check_modules(ALSA QUIET alsa)
    if(ALSA_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_ALSA=1)
        target_include_directories(kilocw PRIVATE ${ALSA_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${ALSA_LIBRARIES})
    endif()

    # Covers both PulseAudio and PipeWire's pulse compatibility layer.
    pkg_check_modules(PULSE_SIMPLE QUIET libpulse-simple)
    if(PULSE_SIMPLE_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_PULSE=1)
        target_include_directories(kilocw PRIVATE ${PULSE_SIMPLE_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${PULSE_SIMPLE_LIBRARIES})
    endif()

    if(KILOCW_BUILD_LINUX_GUI)
        pkg_check_modules(GTK4 REQUIRED gtk4)
    else()
        pkg_check_modules(GTK4 QUIET gtk4)
    endif()
    if(GTK4_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_GTK4=1)
        target_include_directories(kilocw PRIVATE ${GTK4_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${GTK4_LIBRARIES})
    endif()

    pkg_check_modules(EPOXY QUIET epoxy)
    if(EPOXY_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_EPOXY=1)
        target_include_directories(kilocw PRIVATE ${EPOXY_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${EPOXY_LIBRARIES})
    endif()

    # Optional X11 linkage lets startup check Shift/Alt state before GTK initializes.
    pkg_check_modules(X11 QUIET x11)
    if(X11_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_X11=1)
        target_include_directories(kilocw PRIVATE ${X11_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${X11_LIBRARIES})
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(kilocw PRIVATE -Wall -Wextra -Wpedantic $<$<CONFIG:Release>:-O3>)
endif()

install(TARGETS kilocw RUNTIME DESTINATION bin)

# Install hicolor theme icons for desktop launchers.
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

# Refresh GTK icon cache when available.
install(CODE "
    find_program(GTK_UPDATE_ICON_CACHE gtk-update-icon-cache)
    if(GTK_UPDATE_ICON_CACHE)
        execute_process(COMMAND \${GTK_UPDATE_ICON_CACHE} -f -t /usr/share/icons/hicolor RESULT_VARIABLE _rc ERROR_QUIET)
    endif()
")
