# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)

add_library(kilocw_core STATIC
    src/dsp/fft.cpp
    src/dsp/biquad.cpp
    src/dsp/goertzel.cpp
    src/dsp/morse_table.cpp
    src/dsp/cw_decoder.cpp
    src/dsp/test_signal.cpp
    src/dsp/rx_pipeline.cpp
    src/adif/adif_logger.cpp
    src/chat/chat_transcript.cpp
    src/keyer/keyer_registry.cpp
    src/keyer/tx_queue.cpp
    src/keyer/sidetone_keyer.cpp
    src/keyer/serial_keyer.cpp
    src/net/ordnance_sync.cpp
    src/engine.cpp
    src/kilocw_bridge.cpp
)

target_include_directories(kilocw_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(kilocw_core PUBLIC cxx_std_20)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(kilocw_core PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror=return-type
        $<$<CONFIG:Release>:-O3>
    )
endif()

if(KILOCW_BUILD_TESTS)
    add_executable(kilocw_core_tests tests/test_core.cpp)
    target_link_libraries(kilocw_core_tests PRIVATE kilocw_core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(kilocw_core_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME kilocw_core_tests COMMAND kilocw_core_tests)
endif()
