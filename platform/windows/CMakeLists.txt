#---------------------------------------------
# @file: platform/windows/CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: CMake build definition for the native Windows 10/11 KiloCW.exe Win32 + Direct2D/Direct3D11 + WASAPI application.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

set(KILOCW_PNG_MASTER "${CMAKE_SOURCE_DIR}/assets/icon.png")
set(KILOCW_WIN_ICO    "${CMAKE_SOURCE_DIR}/assets/KiloCW.ico")

# Automatically generate/refresh assets/KiloCW.ico (16..256 px PNG-in-ICO) from assets/icon.png
# during CMake configure on Windows using built-in .NET System.Drawing via PowerShell when needed.
if(WIN32 AND EXISTS "${KILOCW_PNG_MASTER}")
    if(NOT EXISTS "${KILOCW_WIN_ICO}" OR "${KILOCW_PNG_MASTER}" IS_NEWER_THAN "${KILOCW_WIN_ICO}")
        find_program(POWERSHELL_EXE NAMES pwsh powershell)
        if(POWERSHELL_EXE)
            message(STATUS "[KiloCW] Generating ${KILOCW_WIN_ICO} from ${KILOCW_PNG_MASTER}...")
            set(_ico_gen_script "${CMAKE_CURRENT_BINARY_DIR}/gen_ico.ps1")
            file(WRITE "${_ico_gen_script}" [=[
param([string]$SrcPng, [string]$DstIco)
Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Image]::FromFile($SrcPng)
$sizes = @(16, 24, 32, 48, 64, 128, 256)
$blobs = New-Object System.Collections.Generic.List[byte[]]
foreach ($sz in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap($sz, $sz, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.DrawImage($src, 0, 0, $sz, $sz)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $blobs.Add($ms.ToArray())
    $ms.Dispose()
    $bmp.Dispose()
}
$src.Dispose()
$fs = [System.IO.File]::Create($DstIco)
$bw = New-Object System.IO.BinaryWriter($fs)
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $dim = if ($sizes[$i] -ge 256) { [byte]0 } else { [byte]$sizes[$i] }
    $bw.Write($dim); $bw.Write($dim); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$blobs[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $blobs[$i].Length
}
foreach ($b in $blobs) { $bw.Write($b) }
$bw.Dispose(); $fs.Dispose()
]=])
            execute_process(
                COMMAND "${POWERSHELL_EXE}" -NoProfile -ExecutionPolicy Bypass -File "${_ico_gen_script}" "${KILOCW_PNG_MASTER}" "${KILOCW_WIN_ICO}"
                RESULT_VARIABLE _ico_rc
            )
            if(NOT _ico_rc EQUAL 0)
                message(WARNING "[KiloCW] Failed regenerating KiloCW.ico from icon.png (rc=${_ico_rc}); falling back to pre-generated assets/KiloCW.ico if present.")
            endif()
        endif()
    endif()
endif()

# @target KiloCW
#   Native Windows 10/11 GUI executable linking libkilocw_core, WASAPI audio, SetupAPI/OVERLAPPED serial,
#   Direct2D/Direct3D11 hardware-accelerated waterfall, Win32 controls, and embedded KiloCW.ico resources.
add_executable(KiloCW WIN32
    src/audio_wasapi.cpp
    src/serial_win32.cpp
    src/main_win32.cpp
    kilocw.rc
)

target_include_directories(KiloCW
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_definitions(KiloCW
    PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
)

target_link_libraries(KiloCW
    PRIVATE
        kilocw_core
        d2d1
        dwrite
        d3d11
        dxgi
        dwmapi
        uxtheme
        ole32
        uuid
        avrt
        setupapi
        comdlg32
        comctl32
        shell32
        winspool
        gdi32
        user32
)

if(MSVC)
    target_compile_options(KiloCW PRIVATE /W4 /permissive- /utf-8 $<$<CONFIG:Release>:/O2>)
    set_target_properties(KiloCW PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# Install KiloCW.exe alongside its icon resource for standalone or Start Menu installations
install(TARGETS KiloCW RUNTIME DESTINATION .)
if(EXISTS "${KILOCW_WIN_ICO}")
    install(FILES "${KILOCW_WIN_ICO}" DESTINATION .)
endif()
