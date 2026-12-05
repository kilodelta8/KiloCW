#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Automated One-Command Ubuntu/Debian Linux Installer
# Installs minimal build, ALSA/PulseAudio/PipeWire, and UI dev headers,
# compiles libkilocw_core + Linux native target in Release mode, installs
# /usr/local/bin/kilocw, and registers a .desktop launcher.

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

BUILD_DIR="${REPO_ROOT}/build/linux-release"

USER_INSTALL=0
SKIP_APT=0
RUN_TESTS=1

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]
  --user         Install binary to ~/.local/bin/kilocw and ~/.local/share/applications
  --skip-apt     Skip apt-get dependency installation
  --skip-tests   Skip running core C++20 unit tests
  -h, --help     Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --user)
            USER_INSTALL=1
            shift
            ;;
        --skip-apt)
            SKIP_APT=1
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

if [[ "$(uname -s)" != "Linux" ]]; then
    err "This script is for Linux (Ubuntu/Debian). Use scripts/install-macos.sh on macOS."
    exit 1
fi

SUDO=""
if [[ ${EUID} -ne 0 ]]; then
    SUDO="sudo"
fi

# 1. Install build, audio, and lightweight UI dev headers via apt-get
if [[ ${SKIP_APT} -eq 0 ]]; then
    if command -v apt-get >/dev/null 2>&1; then
        log "Installing build, ALSA/PulseAudio, and UI toolkit dev packages via apt-get..."
        ${SUDO} apt-get update
        ${SUDO} apt-get install -y \
            build-essential \
            cmake \
            ninja-build \
            pkg-config \
            libasound2-dev \
            libpulse-dev \
            libsdl2-dev \
            libgtk-4-dev || \
        ${SUDO} apt-get install -y \
            build-essential \
            cmake \
            ninja-build \
            pkg-config \
            libasound2-dev \
            libpulse-dev \
            libsdl2-dev
    else
        warn "apt-get not detected. Ensure C++20 compiler, cmake, ninja, ALSA & PulseAudio dev headers are installed."
    fi
fi

# 2. Configure & build libkilocw_core + Linux native target in Release mode
log "Configuring & building KiloCW (C++20 Release)..."
cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DKILOCW_BUILD_TESTS=ON \
    -DKILOCW_BUILD_LINUX=ON
cmake --build "${BUILD_DIR}" --config Release

if [[ ${RUN_TESTS} -eq 1 ]]; then
    log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
    ctest --test-dir "${BUILD_DIR}" --output-on-failure
fi

# 3. Install binary and .desktop launcher entry
if [[ ${USER_INSTALL} -eq 1 ]]; then
    BIN_DIR="${HOME}/.local/bin"
    APP_DIR="${HOME}/.local/share/applications"
    mkdir -p "${BIN_DIR}" "${APP_DIR}"
    install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${BIN_DIR}/kilocw"
    cat > "${APP_DIR}/kilocw.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger
Exec=${BIN_DIR}/kilocw
Terminal=true
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
EOF
else
    BIN_DIR="/usr/local/bin"
    APP_DIR="/usr/local/share/applications"
    ${SUDO} mkdir -p "${BIN_DIR}" "${APP_DIR}"
    ${SUDO} install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${BIN_DIR}/kilocw"
    ${SUDO} tee "${APP_DIR}/kilocw.desktop" >/dev/null <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger
Exec=${BIN_DIR}/kilocw
Terminal=true
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
EOF
fi

log "KiloCW installed successfully to ${BIN_DIR}/kilocw!"
log "Desktop launcher created at ${APP_DIR}/kilocw.desktop"
log "Tip: add your user to the 'dialout' group for /dev/ttyUSB* / /dev/ttyACM* serial keyer access:"
log "  sudo usermod -aG dialout \$USER"
