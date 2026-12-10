#---------------------------------------------
# @file: core/CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: CMake build definition for the static libkilocw_core C++20 library and its CTest suite.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

# @target kilocw_core
#   Platform-independent static library containing DSP (FFT, biquad, Goertzel,
#   adaptive CW decoder, RX pipeline, test signal generator), ADIF 3.1.4 logging,
#   chat transcript buffering, hardware/sidetone keyers, network sync, and the C ABI bridge.
add_library(kilocw_core STATIC
    # DSP
    src/dsp/fft.cpp
    src/dsp/biquad.cpp
    src/dsp/goertzel.cpp
    src/dsp/morse_table.cpp
    src/dsp/cw_decoder.cpp
    src/dsp/test_signal.cpp
    src/dsp/rx_pipeline.cpp
    # ADIF 3.1.4 logbook, session transcript, diagnostics
    src/adif/adif_logger.cpp
    src/chat/chat_transcript.cpp
    src/diagnostics/error_reporter.cpp
    # Keyer registry, TX queue, sidetone, serial drivers
    src/keyer/keyer_registry.cpp
    src/keyer/tx_queue.cpp
    src/keyer/sidetone_keyer.cpp
    src/keyer/serial_keyer.cpp
    # OrdnanceOS sync
    src/net/ordnance_sync.cpp
    # Engine and C FFI bridge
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
elseif(MSVC)
    target_compile_definitions(kilocw_core PUBLIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(kilocw_core PRIVATE /W4 /permissive- /utf-8 $<$<CONFIG:Release>:/O2>)
endif()

# @target kilocw_core_tests
#   Unit and integration test suite covering DSP, keyer timing, and ADIF 3.1.4 I/O.
if(KILOCW_BUILD_TESTS)
    add_executable(kilocw_core_tests tests/test_core.cpp)
    target_link_libraries(kilocw_core_tests PRIVATE kilocw_core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(kilocw_core_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME kilocw_core_tests COMMAND kilocw_core_tests)
endif()
