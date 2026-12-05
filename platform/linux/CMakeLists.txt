# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)

find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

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

if(PkgConfig_FOUND)
    pkg_check_modules(ALSA QUIET alsa)
    if(ALSA_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_ALSA=1)
        target_include_directories(kilocw PRIVATE ${ALSA_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${ALSA_LIBRARIES})
    endif()

    pkg_check_modules(PULSE_SIMPLE QUIET libpulse-simple)
    if(PULSE_SIMPLE_FOUND)
        target_compile_definitions(kilocw PRIVATE KILOCW_HAS_PULSE=1)
        target_include_directories(kilocw PRIVATE ${PULSE_SIMPLE_INCLUDE_DIRS})
        target_link_libraries(kilocw PRIVATE ${PULSE_SIMPLE_LIBRARIES})
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(kilocw PRIVATE -Wall -Wextra -Wpedantic $<$<CONFIG:Release>:-O3>)
endif()

install(TARGETS kilocw RUNTIME DESTINATION bin)
