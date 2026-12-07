#---------------------------------------------
# @file: scripts/install-windows.ps1
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Interactive Windows 10/11 PowerShell installer for KiloCW (builds native Win32/Direct2D/WASAPI KiloCW.exe, creates Start Menu shortcut, and flashes ESP32-S3 Keyer Hub firmware).
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

[CmdletBinding()]
param(
    [switch]$AppOnly,
    [switch]$FlashOnly,
    [switch]$Both,
    [switch]$BuildOnly,
    [switch]$SkipTests,
    [ValidateSet("x64", "ARM64")]
    [string]$Arch = "x64",
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\KiloCW"),
    [switch]$Help
)

$ErrorActionPreference = "Stop"

function Write-KiloLog {
    param([string]$Message)
    Write-Host "[KiloCW] " -ForegroundColor Cyan -NoNewline
    Write-Host $Message
}

function Write-KiloWarn {
    param([string]$Message)
    Write-Host "[KiloCW] " -ForegroundColor Yellow -NoNewline
    Write-Host $Message
}

function Write-KiloError {
    param([string]$Message)
    Write-Host "[KiloCW] " -ForegroundColor Red -NoNewline
    Write-Host $Message
    Write-Host "[KiloCW] Report this error:" -ForegroundColor Yellow
    Write-Host "         GitHub Issues: https://github.com/kilodelta8/KiloCW/issues/new?labels=bug"
    Write-Host "         Email:         kilo.kilo.delta8@gmail.com"
}

if ($Help) {
    Write-Host @"
KiloCW v0.1.7-alpha — Windows 10/11 Native Installer & ESP32-S3 Keyer Flasher

Usage: .\scripts\install-windows.ps1 [options]
  -AppOnly         Build and install KiloCW.exe non-interactively
  -FlashOnly       Detect and flash ESP32-S3 KiloCW Keyer Hub firmware
  -Both            Install KiloCW.exe and flash ESP32-S3 Keyer firmware
  -BuildOnly       Compile and test locally without copying to %LOCALAPPDATA%\Programs\KiloCW
  -SkipTests       Skip CTest core verification suite
  -Arch <x64|ARM64> Target architecture (default: x64)
  -InstallDir <dir> Custom installation directory (default: %LOCALAPPDATA%\Programs\KiloCW)
  -Help            Show this help message
"@
    exit 0
}

# Resolve repository root; if run standalone outside a clone, offer to clone KiloCW automatically.
$ScriptDir = if ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
$RepoRoot = Resolve-Path (Join-Path $ScriptDir "..") -ErrorAction SilentlyContinue
if (-not $RepoRoot -or -not (Test-Path (Join-Path $RepoRoot "CMakeLists.txt"))) {
    $CloneDir = Join-Path $env:TEMP "KiloCW-src"
    if (-not (Test-Path (Join-Path $CloneDir "CMakeLists.txt"))) {
        if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
            Write-KiloError "Run this script from a KiloCW git clone, or install Git first (winget install Git.Git)."
            exit 1
        }
        Write-KiloLog "Cloning KiloCW repository to $CloneDir..."
        git clone --depth 1 https://github.com/kilodelta8/KiloCW.git $CloneDir
    }
    $RepoRoot = $CloneDir
} else {
    $RepoRoot = $RepoRoot.Path
}

$BuildDir = Join-Path $RepoRoot "build\windows-$Arch"
$FirmwareIno = Join-Path $RepoRoot "hardware\kilocw-keyer\firmware\kilocw_keyer.ino"

# Determine selected action (interactive menu when no switch was passed).
$Action = ""
if ($AppOnly) { $Action = "app" }
elseif ($FlashOnly) { $Action = "flash" }
elseif ($Both) { $Action = "both" }
elseif ($BuildOnly) { $Action = "app" }

if (-not $Action) {
    Write-Host ""
    Write-Host "======================================================" -ForegroundColor Yellow
    Write-Host "  KiloCW v0.1.7-alpha — Windows Installer & Keyer Tool" -ForegroundColor Cyan
    Write-Host "======================================================" -ForegroundColor Yellow
    Write-Host "  [1] Install / Update KiloCW Desktop App (Windows)"
    Write-Host "  [2] Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)"
    Write-Host "  [3] Both (Install Windows App + Flash Keyer Hardware)"
    Write-Host ""
    $choice = Read-Host "Select an option [1-3] (default 1)"
    if ([string]::IsNullOrWhiteSpace($choice)) { $choice = "1" }
    switch ($choice.Trim()) {
        "1" { $Action = "app" }
        "2" { $Action = "flash" }
        "3" { $Action = "both" }
        default {
            Write-KiloError "Invalid choice: $choice"
            exit 1
        }
    }
}

# @fn Test-BuildPrerequisites
# @brief Verifies CMake and MSVC Build Tools / Visual Studio are available, printing winget install hints if missing.
function Test-BuildPrerequisites {
    $missing = @()

    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
        $missing += "CMake -> winget install --id Kitware.CMake -e"
    }

    $hasMsvc = $false
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
        $hasMsvc = $true
    } else {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
        if (Test-Path $vswhere) {
            $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
            if (-not [string]::IsNullOrWhiteSpace($vsPath)) {
                $hasMsvc = $true
            }
        }
    }

    if (-not $hasMsvc) {
        $missing += "MSVC C++ Build Tools -> winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override `"--quiet --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended`""
    }

    if ($missing.Count -gt 0) {
        Write-KiloWarn "Missing Windows native build prerequisites:"
        foreach ($item in $missing) {
            Write-Host "  * $item" -ForegroundColor Yellow
        }
        Write-Host ""
        Write-KiloError "Install the tool(s) above (or download the prebuilt KiloCW-*-windows-x64.zip from GitHub Releases) and re-run."
        exit 1
    }
}

# @fn Install-KiloCwDesktopApp
# @brief Configures & builds libkilocw_core + native Win32/Direct2D KiloCW.exe, runs CTest, installs to %LOCALAPPDATA%\Programs\KiloCW, and creates a Start Menu shortcut.
function Install-KiloCwDesktopApp {
    Test-BuildPrerequisites

    Write-KiloLog "Configuring KiloCW ($Arch Release) with CMake..."
    cmake -S $RepoRoot -B $BuildDir -A $Arch `
        -DKILOCW_BUILD_TESTS=ON `
        -DKILOCW_BUILD_LINUX=OFF `
        -DKILOCW_BUILD_WINDOWS=ON
    if ($LASTEXITCODE -ne 0) {
        Write-KiloError "CMake configuration failed (exit code $LASTEXITCODE)."
        exit $LASTEXITCODE
    }

    Write-KiloLog "Building libkilocw_core and native Windows KiloCW.exe (Release)..."
    cmake --build $BuildDir --config Release --parallel
    if ($LASTEXITCODE -ne 0) {
        Write-KiloError "CMake build failed (exit code $LASTEXITCODE)."
        exit $LASTEXITCODE
    }

    if (-not $SkipTests) {
        Write-KiloLog "Running C++20 core DSP, Keyer & ADIF 3.1.4 test suite..."
        ctest --test-dir $BuildDir -C Release --output-on-failure
        if ($LASTEXITCODE -ne 0) {
            Write-KiloError "Core unit tests failed (exit code $LASTEXITCODE)."
            exit $LASTEXITCODE
        }
    }

    $BuiltExe = Join-Path $BuildDir "platform\windows\Release\KiloCW.exe"
    if (-not (Test-Path $BuiltExe)) {
        Write-KiloError "Expected binary not found at $BuiltExe"
        exit 1
    }

    if ($BuildOnly) {
        Write-KiloLog "Build complete (-BuildOnly): $BuiltExe"
        return
    }

    Write-KiloLog "Installing KiloCW.exe -> $InstallDir..."
    New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
    Copy-Item -Force $BuiltExe (Join-Path $InstallDir "KiloCW.exe")

    $IcoSrc = Join-Path $RepoRoot "assets\KiloCW.ico"
    $IcoDst = Join-Path $InstallDir "KiloCW.ico"
    if (Test-Path $IcoSrc) {
        Copy-Item -Force $IcoSrc $IcoDst
    }

    # Create Start Menu shortcut with KiloCW.ico
    $StartMenuDir = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
    $ShortcutPath = Join-Path $StartMenuDir "KiloCW.lnk"
    try {
        $shell = New-Object -ComObject WScript.Shell
        $sc = $shell.CreateShortcut($ShortcutPath)
        $sc.TargetPath = (Join-Path $InstallDir "KiloCW.exe")
        $sc.WorkingDirectory = $InstallDir
        $sc.Description = "KiloCW — Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger"
        if (Test-Path $IcoDst) {
            $sc.IconLocation = "$IcoDst,0"
        } else {
            $sc.IconLocation = "$(Join-Path $InstallDir 'KiloCW.exe'),0"
        }
        $sc.Save()
        Write-KiloLog "Start Menu shortcut created at $ShortcutPath"
    } catch {
        Write-KiloWarn "Could not create Start Menu shortcut: $($_.Exception.Message)"
    }

    Write-KiloLog "KiloCW installed successfully at $(Join-Path $InstallDir 'KiloCW.exe')!"
}

# @fn Find-Esp32S3ComPort
# @brief Scans Windows Win32_PnPEntity for an attached Espressif ESP32-S3 (VID_303A) COM port.
function Find-Esp32S3ComPort {
    $devices = Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue | Where-Object {
        $_.PNPDeviceID -match "VID_303A" -and $_.Name -match "\(COM(\d+)\)"
    }
    foreach ($dev in $devices) {
        if ($dev.Name -match "\((COM\d+)\)") {
            return $Matches[1]
        }
    }
    return $null
}

# @fn Invoke-FlashKiloCwKeyer
# @brief Detects an Espressif ESP32-S3 COM port and flashes kilocw_keyer.ino via arduino-cli or esptool.
function Invoke-FlashKiloCwKeyer {
    Write-KiloLog "Scanning Windows USB PnP devices for Espressif ESP32-S3 / KiloCW Keyer Hub (VID_303A)..."
    $port = Find-Esp32S3ComPort
    if (-not $port) {
        Write-KiloWarn "No ESP32-S3 / KiloCW Keyer detected (VID_303A) — plug in the USB-C cable and retry."
        return
    }
    Write-KiloLog "Detected Espressif ESP32-S3 on $port!"

    if (-not (Test-Path $FirmwareIno)) {
        Write-KiloError "Firmware sketch not found at $FirmwareIno"
        exit 1
    }

    if (Get-Command arduino-cli -ErrorAction SilentlyContinue) {
        Write-KiloLog "Ensuring esp32:esp32 Arduino core is installed..."
        arduino-cli config init --overwrite 2>$null | Out-Null
        arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json 2>$null | Out-Null
        $coreList = arduino-cli core list 2>$null
        if (-not ($coreList -match "esp32:esp32")) {
            arduino-cli core update-index
            arduino-cli core install esp32:esp32
        }

        $SketchDir = Join-Path $BuildDir "firmware\kilocw_keyer"
        New-Item -ItemType Directory -Force -Path $SketchDir | Out-Null
        Copy-Item -Force $FirmwareIno (Join-Path $SketchDir "kilocw_keyer.ino")

        $fqbn = "esp32:esp32:XIAO_ESP32S3:USBMode=default,CDCOnBoot=cdc"
        Write-KiloLog "Compiling KiloCW Keyer Hub firmware ($fqbn)..."
        arduino-cli compile --fqbn $fqbn $SketchDir
        if ($LASTEXITCODE -ne 0) {
            Write-KiloError "arduino-cli compile failed (exit code $LASTEXITCODE)."
            exit $LASTEXITCODE
        }

        Write-KiloLog "Flashing firmware to $port (hold BOOT + tap RESET if upload stalls)..."
        arduino-cli upload -p $port --fqbn $fqbn $SketchDir
        if ($LASTEXITCODE -ne 0) {
            Write-KiloError "arduino-cli upload failed on $port."
            exit $LASTEXITCODE
        }
        Write-KiloLog "KiloCW Keyer Hub firmware flashed successfully to $port!"
    } elseif (Get-Command esptool -ErrorAction SilentlyContinue) {
        $PrebuiltBin = Join-Path $BuildDir "firmware\kilocw_keyer\kilocw_keyer.ino.bin"
        if (Test-Path $PrebuiltBin) {
            Write-KiloLog "Flashing prebuilt binary via esptool to $port..."
            esptool --chip esp32s3 --port $port --baud 460800 write_flash -z 0x10000 $PrebuiltBin
        } else {
            Write-KiloWarn "esptool is installed, but arduino-cli is required to compile kilocw_keyer.ino."
            Write-Host "  Install arduino-cli via: winget install --id ArduinoSA.CLI -e" -ForegroundColor Yellow
            exit 1
        }
    } else {
        Write-KiloWarn "Neither arduino-cli nor esptool was found on PATH."
        Write-Host "  Install arduino-cli via: winget install --id ArduinoSA.CLI -e" -ForegroundColor Yellow
        exit 1
    }
}

try {
    switch ($Action) {
        "app"   { Install-KiloCwDesktopApp }
        "flash" { Invoke-FlashKiloCwKeyer }
        "both"  { Install-KiloCwDesktopApp; Invoke-FlashKiloCwKeyer }
    }
} catch {
    Write-KiloError $_.Exception.Message
    exit 1
}
