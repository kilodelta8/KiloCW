#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Automated One-Command macOS Installer (Apple Silicon & Intel)
# Builds libkilocw_core (C++20 Release -O3), compiles native SwiftUI + Metal
# KiloCW.app, ad-hoc codesigns it, and installs to /Applications (or ~/Applications).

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

INSTALL_DIR="/Applications"
RUN_TESTS=1
BUILD_ONLY=0
UNIVERSAL=0

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]
  --user            Install to ~/Applications/KiloCW.app instead of /Applications
  --prefix <dir>    Install KiloCW.app into a custom directory
  --build-only      Compile and sign KiloCW.app without copying to Applications
  --universal       Build a Universal macOS binary (arm64 Apple Silicon + x86_64 Intel)
  --skip-tests      Skip running core C++20 unit tests
  -h, --help        Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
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

log() { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }
err() { printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2; }

if [[ "$(uname -s)" != "Darwin" ]]; then
    err "This script is for macOS. Use scripts/install-linux.sh on Linux."
    exit 1
fi

# 1. Verify Xcode Command Line Tools
if ! xcode-select -p >/dev/null 2>&1; then
    warn "Xcode Command Line Tools are not installed."
    log "Launching xcode-select --install..."
    xcode-select --install || true
    warn "Finish installing Xcode Command Line Tools, then re-run this script."
    exit 1
fi

# 2. Ensure cmake & ninja are available (via Homebrew if needed)
NEED_PKGS=()
command -v cmake >/dev/null 2>&1 || NEED_PKGS+=("cmake")
command -v ninja >/dev/null 2>&1 || NEED_PKGS+=("ninja")

if [[ ${#NEED_PKGS[@]} -gt 0 ]]; then
    if ! command -v brew >/dev/null 2>&1; then
        warn "Missing build tools (${NEED_PKGS[*]}) and Homebrew is not installed."
        if [[ -t 0 ]]; then
            log "Installing Homebrew..."
            /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
            if [[ -x /opt/homebrew/bin/brew ]]; then
                eval "$(/opt/homebrew/bin/brew shellenv)"
            elif [[ -x /usr/local/bin/brew ]]; then
                eval "$(/usr/local/bin/brew shellenv)"
            fi
        else
            err "Please install Homebrew (https://brew.sh) or install ${NEED_PKGS[*]} manually, then re-run."
            exit 1
        fi
    fi
    log "Installing minimal build tools via Homebrew: ${NEED_PKGS[*]}"
    brew install "${NEED_PKGS[@]}"
fi

ARCH="$(uname -m)"
SDK_PATH="$(xcrun --sdk macosx --show-sdk-path)"
MODULE_CACHE="${BUILD_DIR}/module-cache"
mkdir -p "${CORE_BUILD_DIR}" "${MODULE_CACHE}"

# 3. Build libkilocw_core in Release mode (-O3)
if [[ ${UNIVERSAL} -eq 1 ]]; then
    CMAKE_ARCHS="arm64;x86_64"
    ARCH_LABEL="universal: arm64 + x86_64"
else
    CMAKE_ARCHS="${ARCH}"
    ARCH_LABEL="${ARCH}"
fi

log "Configuring & building libkilocw_core (C++20 Release, ${ARCH_LABEL})..."
cmake -S "${REPO_ROOT}" -B "${CORE_BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
    -DCMAKE_OSX_ARCHITECTURES="${CMAKE_ARCHS}" \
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

SWIFT_SOURCES=("${REPO_ROOT}"/platform/macos/Sources/*.swift)
NCPU="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

compile_swift_slice() {
    local slice_arch="$1"
    local out_bin="$2"
    local swift_target="${slice_arch}-apple-macosx13.0"
    log "Compiling native macOS SwiftUI + Metal app (${swift_target})..."
    TMPDIR="${BUILD_DIR}" swiftc \
        -O \
        -num-threads "${NCPU}" \
        -swift-version 5 \
        -parse-as-library \
        -module-cache-path "${MODULE_CACHE}" \
        -target "${swift_target}" \
        -sdk "${SDK_PATH}" \
        -import-objc-header "${REPO_ROOT}/platform/macos/BridgingHeader.h" \
        -I "${REPO_ROOT}/core/include" \
        "${SWIFT_SOURCES[@]}" \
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
    compile_swift_slice "${ARCH}" "${APP_BUNDLE}/Contents/MacOS/KiloCW"
fi

# Copy bundle metadata & Metal shader source
cp "${REPO_ROOT}/platform/macos/Info.plist" "${APP_BUNDLE}/Contents/Info.plist"
cp "${REPO_ROOT}/platform/macos/Shaders/Waterfall.metal" "${APP_BUNDLE}/Contents/Resources/Waterfall.metal"
printf "APPL????" > "${APP_BUNDLE}/Contents/PkgInfo"

# 5. Ad-hoc codesign KiloCW.app
log "Ad-hoc signing ${APP_BUNDLE}..."
codesign --force --deep --sign - "${APP_BUNDLE}"
codesign --verify --deep --strict "${APP_BUNDLE}"

if [[ ${BUILD_ONLY} -eq 1 ]]; then
    log "Build complete: ${APP_BUNDLE}"
    exit 0
fi

# 6. Install to /Applications (or ~/Applications / --prefix)
mkdir -p "${INSTALL_DIR}"
DEST_APP="${INSTALL_DIR}/KiloCW.app"
log "Installing KiloCW.app -> ${DEST_APP}..."

if [[ -w "${INSTALL_DIR}" ]]; then
    rm -rf "${DEST_APP}"
    cp -R "${APP_BUNDLE}" "${DEST_APP}"
else
    warn "${INSTALL_DIR} requires elevated privileges; using sudo (or re-run with --user for ~/Applications)."
    sudo rm -rf "${DEST_APP}"
    sudo cp -R "${APP_BUNDLE}" "${DEST_APP}"
fi

log "KiloCW installed successfully at ${DEST_APP}!"
log "Launch with: open \"${DEST_APP}\""
