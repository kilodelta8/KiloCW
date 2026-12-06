#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Interactive macOS Installer & ESP32-S3 Keyer Firmware Flasher
# Supports Apple Silicon & Intel, Release C++20 (-O3), native SwiftUI + Metal
# KiloCW.app, ad-hoc codesigning, and automatic ESP32-S3 USB chip detection.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_URL="https://github.com/kilodelta8/KiloCW.git"

# Support standalone script execution (e.g. downloaded directly from GitHub)
if [[ ! -f "${REPO_ROOT}/CMakeLists.txt" ]]; then
    SRC_DIR="${HOME}/.cache/kilocw-src"
    if [[ -d "${SRC_DIR}/.git" ]]; then
        printf "\033[1;36m[KiloCW]\033[0m Updating KiloCW source in %s...\n" "${SRC_DIR}"
        git -C "${SRC_DIR}" pull --ff-only
    else
        printf "\033[1;36m[KiloCW]\033[0m Cloning KiloCW source into %s...\n" "${SRC_DIR}"
        mkdir -p "$(dirname "${SRC_DIR}")"
        git clone --depth 1 "${REPO_URL}" "${SRC_DIR}"
    fi
    REPO_ROOT="${SRC_DIR}"
fi

BUILD_DIR="${REPO_ROOT}/build/macos-release"
CORE_BUILD_DIR="${BUILD_DIR}/core"
APP_BUNDLE="${BUILD_DIR}/KiloCW.app"
FIRMWARE_INO="${REPO_ROOT}/hardware/kilocw-keyer/firmware/kilocw_keyer.ino"

INSTALL_DIR="/Applications"
RUN_TESTS=1
BUILD_ONLY=0
UNIVERSAL=0
ACTION=""  # "", "app", "flash", "both"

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

while [[ $# -gt 0 ]]; do
    case "$1" in
        --app-only)
            ACTION="app"
            shift
            ;;
        --flash-only)
            ACTION="flash"
            shift
            ;;
        --both)
            ACTION="both"
            shift
            ;;
        --user)
            INSTALL_DIR="${HOME}/Applications"
            shift
            ;;
        --prefix)
            INSTALL_DIR="$2"
            shift 2
            ;;
        --build-only)
            BUILD_ONLY=1
            ACTION="app"
            shift
            ;;
        --universal)
            UNIVERSAL=1
            shift
            ;;
        --skip-tests)
            RUN_TESTS=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

log()  { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }
err()  { printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2; }

if [[ "$(uname -s)" != "Darwin" ]]; then
    err "This script is for macOS. Use scripts/install-linux.sh on Linux."
    exit 1
fi

# Interactive Menu Prompt when no explicit action flag was supplied on a TTY
if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v0.0.4-alpha — macOS Installer & Keyer Tool\033[0m\n"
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
        ACTION="app"
    fi
fi

ensure_homebrew() {
    if ! command -v brew >/dev/null 2>&1; then
        warn "Homebrew is required to install missing tools."
        if [[ -t 0 ]]; then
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

install_desktop_app() {
    # 1. Verify Xcode Command Line Tools
    if ! xcode-select -p >/dev/null 2>&1; then
        warn "Xcode Command Line Tools are not installed."
        log "Launching xcode-select --install..."
        xcode-select --install || true
        warn "Finish installing Xcode Command Line Tools, then re-run this script."
        exit 1
    fi

    # 2. Ensure cmake & ninja are available
    local need_pkgs=()
    command -v cmake >/dev/null 2>&1 || need_pkgs+=("cmake")
    command -v ninja >/dev/null 2>&1 || need_pkgs+=("ninja")
    if [[ ${#need_pkgs[@]} -gt 0 ]]; then
        ensure_homebrew
        log "Installing minimal build tools via Homebrew: ${need_pkgs[*]}"
        brew install "${need_pkgs[@]}"
    fi

    local arch sdk_path module_cache cmake_archs arch_label
    arch="$(uname -m)"
    sdk_path="$(xcrun --sdk macosx --show-sdk-path)"
    module_cache="${BUILD_DIR}/module-cache"
    mkdir -p "${CORE_BUILD_DIR}" "${module_cache}"

    if [[ ${UNIVERSAL} -eq 1 ]]; then
        cmake_archs="arm64;x86_64"
        arch_label="universal: arm64 + x86_64"
    else
        cmake_archs="${arch}"
        arch_label="${arch}"
    fi

    # 3. Build libkilocw_core in Release mode (-O3)
    log "Configuring & building libkilocw_core (C++20 Release, ${arch_label})..."
    cmake -S "${REPO_ROOT}" -B "${CORE_BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
        -DCMAKE_OSX_ARCHITECTURES="${cmake_archs}" \
        -DKILOCW_BUILD_TESTS=ON \
        -DKILOCW_BUILD_LINUX=OFF
    cmake --build "${CORE_BUILD_DIR}" --config Release

    if [[ ${RUN_TESTS} -eq 1 ]]; then
        log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
        ctest --test-dir "${CORE_BUILD_DIR}" --output-on-failure
    fi

    # 4. Build native SwiftUI + Metal macOS .app bundle
    rm -rf "${APP_BUNDLE}"
    mkdir -p "${APP_BUNDLE}/Contents/MacOS" "${APP_BUNDLE}/Contents/Resources"

    local swift_sources=("${REPO_ROOT}"/platform/macos/Sources/*.swift)
    local ncpu
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

    compile_swift_slice() {
        local slice_arch="$1"
        local out_bin="$2"
        local swift_target="${slice_arch}-apple-macosx13.0"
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
            "${swift_sources[@]}" \
            "${CORE_BUILD_DIR}/core/libkilocw_core.a" \
            -lc++ \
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

    cp "${REPO_ROOT}/platform/macos/Info.plist" "${APP_BUNDLE}/Contents/Info.plist"
    cp "${REPO_ROOT}/platform/macos/Shaders/Waterfall.metal" "${APP_BUNDLE}/Contents/Resources/Waterfall.metal"
    printf "APPL????" > "${APP_BUNDLE}/Contents/PkgInfo"

    # 5. Ad-hoc codesign KiloCW.app
    log "Ad-hoc signing ${APP_BUNDLE}..."
    codesign --force --deep --sign - "${APP_BUNDLE}"
    codesign --verify --deep --strict "${APP_BUNDLE}"

    if [[ ${BUILD_ONLY} -eq 1 ]]; then
        log "Build complete: ${APP_BUNDLE}"
        return 0
    fi

    # 6. Install to /Applications (or ~/Applications / --prefix)
    mkdir -p "${INSTALL_DIR}"
    local dest_app="${INSTALL_DIR}/KiloCW.app"
    log "Installing KiloCW.app -> ${dest_app}..."
    if [[ -w "${INSTALL_DIR}" ]]; then
        rm -rf "${dest_app}"
        cp -R "${APP_BUNDLE}" "${dest_app}"
    else
        warn "${INSTALL_DIR} requires elevated privileges; using sudo (or re-run with --user for ~/Applications)."
        sudo rm -rf "${dest_app}"
        sudo cp -R "${APP_BUNDLE}" "${dest_app}"
    fi

    log "KiloCW installed successfully at ${dest_app}!"
    log "Launch with: open \"${dest_app}\""
}

detect_esp32s3_macos() {
    # Check IOKit USB tree for Espressif VID 0x303a (decimal 12346) or KiloCW Keyer Hub descriptor
    local has_esp_usb=0
    if ioreg -p IOUSB -l -w 0 2>/dev/null | grep -Eiq '"idVendor" = 12346|0x303a|KiloCW Keyer|Espressif|XIAO ESP32S3'; then
        has_esp_usb=1
    fi

    local candidate=""
    local port
    for port in /dev/cu.usbmodem* /dev/cu.usbserial*; do
        if [[ -e "${port}" ]]; then
            candidate="${port}"
            break
        fi
    done

    if [[ ${has_esp_usb} -eq 1 && -n "${candidate}" ]]; then
        echo "${candidate}"
        return 0
    fi
    return 1
}

flash_kilocw_keyer_firmware() {
    log "Scanning macOS USB bus for Espressif ESP32-S3 / KiloCW Keyer Hub (VID 0x303A)..."
    local port=""
    if ! port="$(detect_esp32s3_macos)"; then
        warn "No ESP32-S3 / KiloCW Keyer detected on USB — plug in USB-C cable and retry"
        return 0
    fi

    log "Detected ESP32-S3 / KiloCW Keyer on port: ${port}"

    if [[ ! -f "${FIRMWARE_INO}" ]]; then
        err "Firmware sketch not found at ${FIRMWARE_INO}"
        exit 1
    fi

    if ! command -v arduino-cli >/dev/null 2>&1; then
        ensure_homebrew
        log "Installing arduino-cli via Homebrew..."
        brew install arduino-cli
    fi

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
