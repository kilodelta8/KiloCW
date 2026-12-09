#!/usr/bin/env bash
#---------------------------------------------
# @file: scripts/install-macos.sh
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Interactive macOS installer for KiloCW.app (C++20 + SwiftUI/Metal) and ESP32-S3 keyer firmware flasher.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Interactive macOS Installer & ESP32-S3 Keyer Firmware Flasher
# Supports Apple Silicon & Intel, Release C++20 (-O3), native SwiftUI + Metal
# KiloCW.app, ad-hoc codesigning, and automatic ESP32-S3 USB chip detection.

# Exit immediately on command errors, unset variables, or failed pipeline stages
set -euo pipefail

# Resolve script directory and expected repository root
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_URL="https://github.com/kilodelta8/KiloCW.git"

# Support standalone script execution (e.g. downloaded directly from GitHub without a full clone):
# if CMakeLists.txt is missing alongside the script, clone or fast-forward into ~/.cache/kilocw-src
if [[ ! -f "${REPO_ROOT}/CMakeLists.txt" ]]; then
    SRC_DIR="${HOME}/.cache/kilocw-src"
    if [[ -d "${SRC_DIR}/.git" ]]; then
        # Existing cached repository found: update cleanly via fast-forward pull
        printf "\033[1;36m[KiloCW]\033[0m Updating KiloCW source in %s...\n" "${SRC_DIR}"
        git -C "${SRC_DIR}" pull --ff-only
    else
        # Fresh standalone execution: perform shallow clone of KiloCW
        printf "\033[1;36m[KiloCW]\033[0m Cloning KiloCW source into %s...\n" "${SRC_DIR}"
        mkdir -p "$(dirname "${SRC_DIR}")"
        git clone --depth 1 "${REPO_URL}" "${SRC_DIR}"
    fi
    REPO_ROOT="${SRC_DIR}"
fi

# Build output directories and source firmware sketch location
BUILD_DIR="${REPO_ROOT}/build/macos-release"
CORE_BUILD_DIR="${BUILD_DIR}/core"
APP_BUNDLE="${BUILD_DIR}/KiloCW.app"
FIRMWARE_INO="${REPO_ROOT}/hardware/kilocw-keyer/firmware/kilocw_keyer.ino"

# Default CLI configuration flags
INSTALL_DIR="/Applications"
RUN_TESTS=1
BUILD_ONLY=0
UNIVERSAL=0
ACTION=""  # "", "app", "flash", "both"

# @fn usage
# @brief Prints command-line usage instructions and supported options to stdout.
# @return 0 always.
usage() {
    cat <<EOF
Usage: $(basename "$0") [options]
  --app-only        Install / Update KiloCW Desktop App (skip interactive menu)
  --flash-only      Flash Proprietary KiloCW Keyer Firmware (ESP32-S3) only
  --both            Install KiloCW Desktop App AND flash ESP32-S3 keyer firmware
  --user            Install to ~/Applications/KiloCW.app instead of /Applications
  --prefix <dir>    Install KiloCW.app into a custom directory
  --build-only      Compile and sign KiloCW.app without copying to Applications (non-interactive)
  --universal       Build a Universal macOS binary (arm64 Apple Silicon + x86_64 Intel)
  --skip-tests      Skip running core C++20 unit tests
  -h, --help        Show this help message
EOF
}

# Parse command-line arguments and populate installer mode/path overrides
while [[ $# -gt 0 ]]; do
    case "$1" in
        --app-only)
            # Non-interactively build and install only the desktop app
            ACTION="app"
            shift
            ;;
        --flash-only)
            # Non-interactively detect and flash only the ESP32-S3 keyer hardware
            ACTION="flash"
            shift
            ;;
        --both)
            # Perform desktop app installation followed by keyer firmware flashing
            ACTION="both"
            shift
            ;;
        --user)
            # Install into user-owned ~/Applications to avoid requiring sudo
            INSTALL_DIR="${HOME}/Applications"
            shift
            ;;
        --prefix)
            # Install KiloCW.app into a caller-specified directory
            INSTALL_DIR="$2"
            shift 2
            ;;
        --build-only)
            # Compile, bundle, and ad-hoc sign without installing into Applications
            BUILD_ONLY=1
            ACTION="app"
            shift
            ;;
        --universal)
            # Compile both arm64 and x86_64 slices and fuse them with lipo
            UNIVERSAL=1
            shift
            ;;
        --skip-tests)
            # Bypass CTest verification after compiling libkilocw_core
            RUN_TESTS=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            # Reject unrecognized flags with usage summary on stderr
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

# @fn log
# @brief Prints an informational [KiloCW] status message in cyan to stdout.
# @param $* Message text to display.
# @return 0 always.
log()  { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }

# @fn warn
# @brief Prints a warning [KiloCW] message in yellow to stderr.
# @param $* Warning text to display.
# @return 0 always.
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }

# @fn err
# @brief Prints a red [KiloCW] error message to stderr with GitHub Issues & email report instructions.
# @param $* Error text to display.
# @return 0 always.
err()  {
    printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2
    printf "\033[1;33m[KiloCW]\033[0m Report this error:\n" >&2
    printf "         GitHub Issues: https://github.com/kilodelta8/KiloCW/issues/new?labels=bug\n" >&2
    printf "         Email:         kilo.kilo.delta8@gmail.com\n" >&2
}

trap 'err "Installer failed unexpectedly at line ${LINENO} (exit code $?)"' ERR

# Guard against accidental invocation on non-macOS operating systems
if [[ "$(uname -s)" != "Darwin" ]]; then
    err "This script is for macOS. Use scripts/install-linux.sh on Linux."
    exit 1
fi

# Interactive Menu Prompt when no explicit action flag was supplied on a TTY
if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        # Present interactive numbered menu when stdin is an interactive terminal
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v0.1.7-alpha — macOS Installer & Keyer Tool\033[0m\n"
        printf "\033[1;33m======================================================\033[0m\n"
        printf "  [1] Install / Update KiloCW Desktop App\n"
        printf "  [2] Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)\n"
        printf "  [3] Both (Install KiloCW App + Flash Keyer Hardware)\n\n"
        read -r -p "Select an option [1-3] (default 1): " CHOICE || CHOICE="1"
        case "${CHOICE:-1}" in
            1) ACTION="app" ;;
            2) ACTION="flash" ;;
            3) ACTION="both" ;;
            *)
                err "Invalid choice: ${CHOICE}"
                exit 1
                ;;
        esac
    else
        # Non-interactive pipe/CI fallback defaults to building the desktop app
        ACTION="app"
    fi
fi

# @fn ensure_homebrew
# @brief Ensures Homebrew is installed and loaded into PATH before installing missing tools.
# @return 0 if Homebrew is available; exits 1 on non-interactive hosts when Homebrew is absent.
ensure_homebrew() {
    if ! command -v brew >/dev/null 2>&1; then
        warn "Homebrew is required to install missing tools."
        if [[ -t 0 ]]; then
            # Run official Homebrew installer and load its environment for Apple Silicon or Intel
            log "Installing Homebrew..."
            /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
            if [[ -x /opt/homebrew/bin/brew ]]; then
                eval "$(/opt/homebrew/bin/brew shellenv)"
            elif [[ -x /usr/local/bin/brew ]]; then
                eval "$(/usr/local/bin/brew shellenv)"
            fi
        else
            err "Please install Homebrew (https://brew.sh) and re-run."
            exit 1
        fi
    fi
}

# @fn install_desktop_app
# @brief Compiles libkilocw_core (C++20 Release), runs CTest, compiles the native SwiftUI + Metal
#        KiloCW.app bundle (single-arch or Universal), ad-hoc signs it, and copies it to INSTALL_DIR.
# @return 0 on success; exits non-zero if prerequisites or build steps fail.
install_desktop_app() {
    # 1. Verify Xcode Command Line Tools are installed (required for clang++, swiftc, codesign, lipo)
    if ! xcode-select -p >/dev/null 2>&1; then
        warn "Xcode Command Line Tools are not installed."
        log "Launching xcode-select --install..."
        xcode-select --install || true
        warn "Finish installing Xcode Command Line Tools, then re-run this script."
        exit 1
    fi

    # 2. Ensure cmake & ninja are available; install any missing tools via Homebrew
    local need_pkgs=()
    command -v cmake >/dev/null 2>&1 || need_pkgs+=("cmake")
    command -v ninja >/dev/null 2>&1 || need_pkgs+=("ninja")
    if [[ ${#need_pkgs[@]} -gt 0 ]]; then
        ensure_homebrew
        log "Installing minimal build tools via Homebrew: ${need_pkgs[*]}"
        brew install "${need_pkgs[@]}"
    fi

    # Detect host architecture, macOS SDK path, and initialize build/Swift module cache directories
    local arch sdk_path module_cache cmake_archs arch_label
    arch="$(uname -m)"
    sdk_path="$(xcrun --sdk macosx --show-sdk-path)"
    module_cache="${BUILD_DIR}/module-cache"
    mkdir -p "${CORE_BUILD_DIR}" "${module_cache}"

    # Configure either dual-architecture Universal build or native host architecture
    if [[ ${UNIVERSAL} -eq 1 ]]; then
        cmake_archs="arm64;x86_64"
        arch_label="universal: arm64 + x86_64"
    else
        cmake_archs="${arch}"
        arch_label="${arch}"
    fi

    # 3. Build libkilocw_core in Release mode (-O3) targeting macOS 13.0+
    log "Configuring & building libkilocw_core (C++20 Release, ${arch_label})..."
    cmake -S "${REPO_ROOT}" -B "${CORE_BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
        -DCMAKE_OSX_ARCHITECTURES="${cmake_archs}" \
        -DKILOCW_BUILD_TESTS=ON \
        -DKILOCW_BUILD_LINUX=OFF
    cmake --build "${CORE_BUILD_DIR}" --config Release

    # Execute C++20 unit & integration tests unless --skip-tests was requested
    if [[ ${RUN_TESTS} -eq 1 ]]; then
        log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
        ctest --test-dir "${CORE_BUILD_DIR}" --output-on-failure
    fi

    # 4. Build native SwiftUI + Metal macOS .app bundle layout
    rm -rf "${APP_BUNDLE}"
    mkdir -p "${APP_BUNDLE}/Contents/MacOS" "${APP_BUNDLE}/Contents/Resources"

    local swift_sources=("${REPO_ROOT}"/platform/macos/Sources/*.swift)
    local ncpu
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

    # @fn compile_swift_slice
    # @brief Compiles the Objective-C NSException guard (ObjCExceptionCatcher.m) and all macOS
    #        SwiftUI/Metal sources, linking libkilocw_core.a for a single Mach-O architecture slice.
    # @param $1 Target CPU architecture slice ("arm64" or "x86_64").
    # @param $2 Output Mach-O executable file path.
    # @return 0 if clang and swiftc compilation and linking succeed.
    compile_swift_slice() {
        local slice_arch="$1"
        local out_bin="$2"
        local swift_target="${slice_arch}-apple-macosx13.0"
        local objc_obj="${BUILD_DIR}/ObjCExceptionCatcher-${slice_arch}.o"
        log "Compiling Objective-C NSException guard (${slice_arch})..."
        clang -c -O2 -fobjc-arc -Wall -Wextra \
            -arch "${slice_arch}" \
            -mmacosx-version-min=13.0 \
            -isysroot "${sdk_path}" \
            "${REPO_ROOT}/platform/macos/Sources/ObjCExceptionCatcher.m" \
            -o "${objc_obj}"

        log "Compiling native macOS SwiftUI + Metal app (${swift_target})..."
        TMPDIR="${BUILD_DIR}" swiftc \
            -O \
            -num-threads "${ncpu}" \
            -swift-version 5 \
            -parse-as-library \
            -module-cache-path "${module_cache}" \
            -target "${swift_target}" \
            -sdk "${sdk_path}" \
            -import-objc-header "${REPO_ROOT}/platform/macos/BridgingHeader.h" \
            -I "${REPO_ROOT}/core/include" \
            -I "${REPO_ROOT}/platform/macos" \
            "${swift_sources[@]}" \
            "${objc_obj}" \
            "${CORE_BUILD_DIR}/core/libkilocw_core.a" \
            -lc++ \
            -framework Foundation \
            -framework SwiftUI \
            -framework AppKit \
            -framework Metal \
            -framework MetalKit \
            -framework AVFoundation \
            -framework AudioToolbox \
            -framework CoreAudio \
            -framework IOKit \
            -framework UniformTypeIdentifiers \
            -o "${out_bin}"
    }

    # Build either a Universal fat binary via lipo or a single native slice
    if [[ ${UNIVERSAL} -eq 1 ]]; then
        compile_swift_slice "arm64" "${BUILD_DIR}/KiloCW-arm64"
        compile_swift_slice "x86_64" "${BUILD_DIR}/KiloCW-x86_64"
        log "Creating Universal Mach-O binary (arm64 + x86_64)..."
        lipo -create \
            "${BUILD_DIR}/KiloCW-arm64" \
            "${BUILD_DIR}/KiloCW-x86_64" \
            -output "${APP_BUNDLE}/Contents/MacOS/KiloCW"
        rm -f "${BUILD_DIR}/KiloCW-arm64" "${BUILD_DIR}/KiloCW-x86_64"
        lipo -info "${APP_BUNDLE}/Contents/MacOS/KiloCW"
    else
        compile_swift_slice "${arch}" "${APP_BUNDLE}/Contents/MacOS/KiloCW"
    fi

    # Stage bundle metadata (Info.plist, PkgInfo), Metal waterfall shader, and native AppIcon.icns
    cp "${REPO_ROOT}/platform/macos/Info.plist" "${APP_BUNDLE}/Contents/Info.plist"
    # Guarantee NSMicrophoneUsageDescription and CFBundleIconFile are set in Info.plist
    if ! /usr/libexec/PlistBuddy -c "Print :NSMicrophoneUsageDescription" "${APP_BUNDLE}/Contents/Info.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Add :NSMicrophoneUsageDescription string 'KiloCW requires audio input access to receive transceiver CW audio for waterfall visualization and Morse decoding.'" "${APP_BUNDLE}/Contents/Info.plist"
    fi
    if /usr/libexec/PlistBuddy -c "Print :CFBundleIconFile" "${APP_BUNDLE}/Contents/Info.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon" "${APP_BUNDLE}/Contents/Info.plist"
    else
        /usr/libexec/PlistBuddy -c "Add :CFBundleIconFile string AppIcon" "${APP_BUNDLE}/Contents/Info.plist"
    fi
    cp "${REPO_ROOT}/platform/macos/Shaders/Waterfall.metal" "${APP_BUNDLE}/Contents/Resources/Waterfall.metal"

    # Rebuild assets/KiloCW.icns via sips + iconutil if missing or older than assets/icon.png
    local icns_src="${REPO_ROOT}/assets/KiloCW.icns"
    local png_master="${REPO_ROOT}/assets/icon.png"
    if [[ -f "${png_master}" && ( ! -f "${icns_src}" || "${png_master}" -nt "${icns_src}" ) ]]; then
        log "Compiling macOS AppIcon.icns from assets/icon.png..."
        local tmp_iconset="${BUILD_DIR}/KiloCW.iconset"
        rm -rf "${tmp_iconset}"
        mkdir -p "${tmp_iconset}"
        sips -z 16 16     "${png_master}" --out "${tmp_iconset}/icon_16x16.png" >/dev/null
        sips -z 32 32     "${png_master}" --out "${tmp_iconset}/icon_16x16@2x.png" >/dev/null
        sips -z 32 32     "${png_master}" --out "${tmp_iconset}/icon_32x32.png" >/dev/null
        sips -z 64 64     "${png_master}" --out "${tmp_iconset}/icon_32x32@2x.png" >/dev/null
        sips -z 128 128   "${png_master}" --out "${tmp_iconset}/icon_128x128.png" >/dev/null
        sips -z 256 256   "${png_master}" --out "${tmp_iconset}/icon_128x128@2x.png" >/dev/null
        sips -z 256 256   "${png_master}" --out "${tmp_iconset}/icon_256x256.png" >/dev/null
        sips -z 512 512   "${png_master}" --out "${tmp_iconset}/icon_256x256@2x.png" >/dev/null
        sips -z 512 512   "${png_master}" --out "${tmp_iconset}/icon_512x512.png" >/dev/null
        cp "${png_master}" "${tmp_iconset}/icon_512x512@2x.png"
        iconutil -c icns "${tmp_iconset}" -o "${icns_src}" || warn "iconutil could not regenerate ${icns_src}; using existing icon if present."
        rm -rf "${tmp_iconset}"
    fi
    if [[ -f "${icns_src}" ]]; then
        cp "${icns_src}" "${APP_BUNDLE}/Contents/Resources/AppIcon.icns"
    else
        warn "App icon not found at ${icns_src}; KiloCW.app will use the default macOS application icon."
    fi

    printf "APPL????" > "${APP_BUNDLE}/Contents/PkgInfo"

    # 5. Strip quarantine/extended attributes, ad-hoc codesign KiloCW.app, and verify strict integrity
    xattr -cr "${APP_BUNDLE}" 2>/dev/null || true
    log "Ad-hoc signing ${APP_BUNDLE}..."
    codesign --force --deep --sign - "${APP_BUNDLE}"
    codesign --verify --deep --strict "${APP_BUNDLE}"

    # Stop here when invoked with --build-only (e.g. CI artifact generation)
    if [[ ${BUILD_ONLY} -eq 1 ]]; then
        log "Build complete: ${APP_BUNDLE}"
        return 0
    fi

    # 6. Install to /Applications (or ~/Applications / --prefix), clearing quarantine flags cleanly
    mkdir -p "${INSTALL_DIR}"
    local dest_app="${INSTALL_DIR}/KiloCW.app"
    log "Installing KiloCW.app -> ${dest_app}..."
    if [[ -w "${INSTALL_DIR}" ]]; then
        rm -rf "${dest_app}"
        cp -R "${APP_BUNDLE}" "${dest_app}"
        xattr -cr "${dest_app}" 2>/dev/null || true
        touch "${dest_app}"
    else
        warn "${INSTALL_DIR} requires elevated privileges; using sudo (or re-run with --user for ~/Applications)."
        sudo rm -rf "${dest_app}"
        sudo cp -R "${APP_BUNDLE}" "${dest_app}"
        sudo xattr -cr "${dest_app}" 2>/dev/null || true
        sudo touch "${dest_app}"
    fi

    # Notify LaunchServices and refresh Finder/Dock icon caches so the new AppIcon renders immediately
    if [[ -x "/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister" ]]; then
        /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "${dest_app}" 2>/dev/null || true
    fi
    killall Dock 2>/dev/null || true

    log "KiloCW installed successfully at ${dest_app}!"
    log "Launch with: open \"${dest_app}\""
}

# @fn detect_esp32s3_macos
# @brief Scans the macOS IOKit USB registry and /dev/cu.* nodes for a connected ESP32-S3
#        or KiloCW Keyer Hub device (Espressif VID 0x303A / decimal 12346).
# @return Prints the matched /dev/cu.* device path to stdout and returns 0 if found; returns 1 otherwise.
detect_esp32s3_macos() {
    # Check IOKit USB tree for Espressif VID 0x303a (decimal 12346) or KiloCW Keyer Hub descriptor
    local has_esp_usb=0
    if ioreg -p IOUSB -l -w 0 2>/dev/null | grep -Eiq '"idVendor" = 12346|0x303a|KiloCW Keyer|Espressif|XIAO ESP32S3'; then
        has_esp_usb=1
    fi

    # Locate the first available macOS USB CDC/serial callout device node
    local candidate=""
    local port
    for port in /dev/cu.usbmodem* /dev/cu.usbserial*; do
        if [[ -e "${port}" ]]; then
            candidate="${port}"
            break
        fi
    done

    # Require both a matching USB VID/descriptor and an active /dev/cu.* port
    if [[ ${has_esp_usb} -eq 1 && -n "${candidate}" ]]; then
        echo "${candidate}"
        return 0
    fi
    return 1
}

# @fn flash_kilocw_keyer_firmware
# @brief Detects an attached XIAO ESP32-S3, installs arduino-cli and the esp32:esp32 core
#        if absent, compiles kilocw_keyer.ino, and flashes it over USB CDC.
# @return 0 if flashed or skipped due to no hardware detected; exits 1 on missing sketch or upload error.
flash_kilocw_keyer_firmware() {
    log "Scanning macOS USB bus for Espressif ESP32-S3 / KiloCW Keyer Hub (VID 0x303A)..."
    local port=""
    if ! port="$(detect_esp32s3_macos)"; then
        warn "No ESP32-S3 / KiloCW Keyer detected on USB — plug in USB-C cable and retry"
        return 0
    fi

    log "Detected ESP32-S3 / KiloCW Keyer on port: ${port}"

    # Verify the firmware sketch exists before installing toolchains
    if [[ ! -f "${FIRMWARE_INO}" ]]; then
        err "Firmware sketch not found at ${FIRMWARE_INO}"
        exit 1
    fi

    # Ensure arduino-cli is available via Homebrew
    if ! command -v arduino-cli >/dev/null 2>&1; then
        ensure_homebrew
        log "Installing arduino-cli via Homebrew..."
        brew install arduino-cli
    fi

    # Configure Espressif board manager index and install esp32:esp32 core if not yet present
    log "Ensuring esp32:esp32 Arduino core is installed..."
    arduino-cli config init --overwrite >/dev/null 2>&1 || true
    arduino-cli config add board_manager.additional_urls \
        https://espressif.github.io/arduino-esp32/package_esp32_index.json >/dev/null 2>&1 || true
    if ! arduino-cli core list 2>/dev/null | grep -q "^esp32:esp32"; then
        arduino-cli core update-index
        arduino-cli core install esp32:esp32
    fi

    # Stage sketch in a matching folder name required by arduino-cli (kilocw_keyer/kilocw_keyer.ino)
    local sketch_dir="${BUILD_DIR}/firmware/kilocw_keyer"
    mkdir -p "${sketch_dir}"
    cp "${FIRMWARE_INO}" "${sketch_dir}/kilocw_keyer.ino"

    # Compile and upload for Seeed Studio XIAO ESP32-S3 with USB CDC enabled on boot
    local fqbn="esp32:esp32:XIAO_ESP32S3:USBMode=default,CDCOnBoot=cdc"
    log "Compiling KiloCW Keyer Hub firmware (${fqbn})..."
    arduino-cli compile --fqbn "${fqbn}" "${sketch_dir}"

    log "Flashing firmware to ${port}..."
    log "Tip: if upload stalls, hold the BOOT button on the XIAO ESP32-S3, tap RESET, then release BOOT."
    if arduino-cli upload -p "${port}" --fqbn "${fqbn}" "${sketch_dir}"; then
        log "KiloCW Keyer Hub firmware flashed successfully to ${port}!"
    else
        warn "Upload did not complete — hold BOOT while reconnecting USB-C and re-run option [2]."
        exit 1
    fi
}

# Dispatch selected installer action ("app", "flash", or "both")
case "${ACTION}" in
    app)
        install_desktop_app
        ;;
    flash)
        flash_kilocw_keyer_firmware
        ;;
    both)
        install_desktop_app
        flash_kilocw_keyer_firmware
        ;;
esac
