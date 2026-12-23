#!/usr/bin/env bash
#---------------------------------------------
# @file: scripts/install-macos.sh
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Interactive macOS installer for KiloCW.app (C++20 + SwiftUI/Metal) and ESP32-S3 keyer firmware flasher.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_URL="https://github.com/kilodelta8/KiloCW.git"

# When run standalone outside a git clone, cache the repo under ~/.cache/kilocw-src.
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
TARGET_ARCH=""
ACTION=""  # "", "app", "flash", "both"

# @fn usage
# @brief Prints usage and CLI flags to stdout.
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
  --arch <arch>     Build a single Mach-O slice ("arm64" or "x86_64"; defaults to host arch)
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
        --arch)
            TARGET_ARCH="$2"
            if [[ "${TARGET_ARCH}" != "arm64" && "${TARGET_ARCH}" != "x86_64" ]]; then
                echo "Invalid --arch value: ${TARGET_ARCH} (expected arm64 or x86_64)" >&2
                exit 1
            fi
            shift 2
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

# @fn log
# @brief Prints a cyan [KiloCW] status message to stdout.
# @param $* Message text.
# @return 0 always.
log()  { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }

# @fn warn
# @brief Prints a yellow [KiloCW] warning to stderr.
# @param $* Warning text.
# @return 0 always.
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }

# @fn err
# @brief Prints a red [KiloCW] error with bug-report links to stderr.
# @param $* Error text.
# @return 0 always.
err()  {
    printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2
    printf "\033[1;33m[KiloCW]\033[0m Report this error:\n" >&2
    printf "         GitHub Issues: https://github.com/kilodelta8/KiloCW/issues/new?labels=bug\n" >&2
    printf "         Email:         kilo.kilo.delta8@gmail.com\n" >&2
}

trap 'err "Installer failed unexpectedly at line ${LINENO} (exit code $?)"' ERR

if [[ "$(uname -s)" != "Darwin" ]]; then
    err "This script is for macOS. Use scripts/install-linux.sh on Linux."
    exit 1
fi

if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v1.1.1-Alpha — macOS Installer & Keyer Tool\033[0m\n"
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
        # Default to building the app when stdin is not a TTY (CI/pipes).
        ACTION="app"
    fi
fi

# @fn ensure_homebrew
# @brief Installs Homebrew if missing and loads it into PATH.
# @return 0 if Homebrew is available; exits 1 on non-interactive hosts when absent.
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

# @fn install_desktop_app
# @brief Builds libkilocw_core, runs CTest, compiles and ad-hoc signs KiloCW.app, and installs to INSTALL_DIR.
# @return 0 on success; exits non-zero on error.
install_desktop_app() {
    # Xcode CLT provides clang++, swiftc, codesign, and lipo.
    if ! xcode-select -p >/dev/null 2>&1; then
        warn "Xcode Command Line Tools are not installed."
        log "Launching xcode-select --install..."
        xcode-select --install || true
        warn "Finish installing Xcode Command Line Tools, then re-run this script."
        exit 1
    fi

    local need_pkgs=()
    command -v cmake >/dev/null 2>&1 || need_pkgs+=("cmake")
    command -v ninja >/dev/null 2>&1 || need_pkgs+=("ninja")
    if [[ ${#need_pkgs[@]} -gt 0 ]]; then
        ensure_homebrew
        log "Installing minimal build tools via Homebrew: ${need_pkgs[*]}"
        brew install "${need_pkgs[@]}"
    fi

    local host_arch arch sdk_path module_cache cmake_archs arch_label
    host_arch="$(uname -m)"
    arch="${TARGET_ARCH:-${host_arch}}"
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

    log "Configuring & building libkilocw_core (C++20 Release, ${arch_label})..."
    cmake -S "${REPO_ROOT}" -B "${CORE_BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
        -DCMAKE_OSX_ARCHITECTURES="${cmake_archs}" \
        -DKILOCW_BUILD_TESTS=ON \
        -DKILOCW_BUILD_LINUX=OFF
    cmake --build "${CORE_BUILD_DIR}" --config Release

    if [[ ${RUN_TESTS} -eq 1 ]]; then
        if [[ ${UNIVERSAL} -eq 1 || "${arch}" == "${host_arch}" ]]; then
            log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
            ctest --test-dir "${CORE_BUILD_DIR}" --output-on-failure
        else
            log "Cross-compiling ${arch} on ${host_arch} host — skipping native ctest execution for this slice."
        fi
    fi

    rm -rf "${APP_BUNDLE}"
    mkdir -p "${APP_BUNDLE}/Contents/MacOS" "${APP_BUNDLE}/Contents/Resources"

    local swift_sources=("${REPO_ROOT}"/platform/macos/Sources/*.swift)
    local ncpu
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

    # @fn compile_swift_slice
    # @brief Compiles ObjCExceptionCatcher.m and the SwiftUI/Metal sources for one Mach-O slice.
    # @param $1 Target arch ("arm64" or "x86_64").
    # @param $2 Output Mach-O binary path.
    # @return 0 on success.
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
    # macOS TCC aborts audio capture without NSMicrophoneUsageDescription in Info.plist.
    if ! /usr/libexec/PlistBuddy -c "Print :NSMicrophoneUsageDescription" "${APP_BUNDLE}/Contents/Info.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Add :NSMicrophoneUsageDescription string 'KiloCW requires audio input access to receive transceiver CW audio for waterfall visualization and Morse decoding.'" "${APP_BUNDLE}/Contents/Info.plist"
    fi
    if /usr/libexec/PlistBuddy -c "Print :CFBundleIconFile" "${APP_BUNDLE}/Contents/Info.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon" "${APP_BUNDLE}/Contents/Info.plist"
    else
        /usr/libexec/PlistBuddy -c "Add :CFBundleIconFile string AppIcon" "${APP_BUNDLE}/Contents/Info.plist"
    fi
    if /usr/libexec/PlistBuddy -c "Print :NSSupportsAutomaticGraphicsSwitching" "${APP_BUNDLE}/Contents/Info.plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :NSSupportsAutomaticGraphicsSwitching true" "${APP_BUNDLE}/Contents/Info.plist"
    else
        /usr/libexec/PlistBuddy -c "Add :NSSupportsAutomaticGraphicsSwitching bool true" "${APP_BUNDLE}/Contents/Info.plist"
    fi
    cp "${REPO_ROOT}/platform/macos/Shaders/Waterfall.metal" "${APP_BUNDLE}/Contents/Resources/Waterfall.metal"

    # Rebuild KiloCW.icns if missing or older than assets/icon.png.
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

    # Strip extended attributes before codesign; resource forks or Finder detritus fail strict verification.
    xattr -cr "${APP_BUNDLE}" 2>/dev/null || true
    log "Ad-hoc signing ${APP_BUNDLE}..."
    codesign --force --deep --sign - "${APP_BUNDLE}"
    codesign --verify --deep --strict "${APP_BUNDLE}"

    if [[ ${BUILD_ONLY} -eq 1 ]]; then
        log "Build complete: ${APP_BUNDLE}"
        return 0
    fi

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

    # Force LaunchServices and Dock to pick up the updated AppIcon.
    if [[ -x "/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister" ]]; then
        /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "${dest_app}" 2>/dev/null || true
    fi
    killall Dock 2>/dev/null || true

    log "KiloCW installed successfully at ${dest_app}!"
    log "Launch with: open \"${dest_app}\""
}

# @fn detect_esp32s3_macos
# @brief Probes IOKit USB registry and /dev/cu.* for an ESP32-S3 / KiloCW Keyer Hub (VID 0x303A).
# @return Prints the matched /dev/cu.* path and returns 0 if found; 1 otherwise.
detect_esp32s3_macos() {
    # ioreg reports idVendor in decimal (12346 == 0x303A).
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

# @fn flash_kilocw_keyer_firmware
# @brief Detects an attached XIAO ESP32-S3, installs arduino-cli / esp32 core if missing, compiles, and flashes.
# @return 0 on flash or when no board is connected; exits 1 on missing sketch or upload error.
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

    # arduino-cli requires the sketch directory name to match the .ino basename.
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
