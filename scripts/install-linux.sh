#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Interactive Ubuntu/Debian Installer & ESP32-S3 Keyer Firmware Flasher
# Installs minimal build/audio headers, builds libkilocw_core + Linux native target,
# installs /usr/local/bin/kilocw + .desktop launcher, and supports auto-flashing ESP32-S3.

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
FIRMWARE_INO="${REPO_ROOT}/hardware/kilocw-keyer/firmware/kilocw_keyer.ino"

USER_INSTALL=0
SKIP_APT=0
RUN_TESTS=1
ACTION=""  # "", "app", "flash", "both"

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]
  --app-only     Install / Update KiloCW Desktop App (skip interactive menu)
  --flash-only   Flash Proprietary KiloCW Keyer Firmware (ESP32-S3) only
  --both         Install KiloCW App AND flash ESP32-S3 keyer firmware
  --user         Install binary to ~/.local/bin/kilocw and ~/.local/share/applications
  --skip-apt     Skip apt-get dependency installation
  --skip-tests   Skip running core C++20 unit tests
  -h, --help     Show this help message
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

log()  { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }
err()  { printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2; }

if [[ "$(uname -s)" != "Linux" ]]; then
    err "This script is for Linux (Ubuntu/Debian). Use scripts/install-macos.sh on macOS."
    exit 1
fi

SUDO=""
if [[ ${EUID} -ne 0 ]]; then
    SUDO="sudo"
fi

# Interactive Menu Prompt when no explicit action flag was supplied on a TTY
if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v0.0.4-alpha — Linux Installer & Keyer Tool\033[0m\n"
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

install_linux_app() {
    if [[ ${SKIP_APT} -eq 0 ]]; then
        if command -v apt-get >/dev/null 2>&1; then
            log "Installing build, ALSA/PulseAudio, and UI toolkit dev packages via apt-get..."
            ${SUDO} apt-get update
            ${SUDO} apt-get install -y \
                build-essential \
                cmake \
                ninja-build \
                pkg-config \
                usbutils \
                libasound2-dev \
                libpulse-dev \
                libsdl2-dev \
                libgtk-4-dev || \
            ${SUDO} apt-get install -y \
                build-essential \
                cmake \
                ninja-build \
                pkg-config \
                usbutils \
                libasound2-dev \
                libpulse-dev \
                libsdl2-dev
        else
            warn "apt-get not detected. Ensure C++20 compiler, cmake, ninja, ALSA & PulseAudio dev headers are installed."
        fi
    fi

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

    local bin_dir app_dir
    if [[ ${USER_INSTALL} -eq 1 ]]; then
        bin_dir="${HOME}/.local/bin"
        app_dir="${HOME}/.local/share/applications"
        mkdir -p "${bin_dir}" "${app_dir}"
        install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${bin_dir}/kilocw"
        cat > "${app_dir}/kilocw.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger
Exec=${bin_dir}/kilocw
Terminal=true
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
EOF
    else
        bin_dir="/usr/local/bin"
        app_dir="/usr/local/share/applications"
        ${SUDO} mkdir -p "${bin_dir}" "${app_dir}"
        ${SUDO} install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${bin_dir}/kilocw"
        ${SUDO} tee "${app_dir}/kilocw.desktop" >/dev/null <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger
Exec=${bin_dir}/kilocw
Terminal=true
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
EOF
    fi

    log "KiloCW installed successfully to ${bin_dir}/kilocw!"
    log "Desktop launcher created at ${app_dir}/kilocw.desktop"
    log "Tip: add your user to the 'dialout' group for /dev/ttyUSB* / /dev/ttyACM* serial keyer access:"
    log "  sudo usermod -aG dialout \$USER"
}

detect_esp32s3_linux() {
    local has_esp_usb=0
    if command -v lsusb >/dev/null 2>&1; then
        if lsusb 2>/dev/null | grep -Eiq '303a:|KiloCW|Espressif'; then
            has_esp_usb=1
        fi
    fi

    local candidate=""
    local port
    for port in /dev/ttyACM* /dev/ttyUSB*; do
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
    log "Scanning Linux USB bus for Espressif ESP32-S3 / KiloCW Keyer Hub (VID 303a:*)..."
    local port=""
    if ! port="$(detect_esp32s3_linux)"; then
        warn "No ESP32-S3 / KiloCW Keyer detected on USB — plug in USB-C cable and retry"
        return 0
    fi

    log "Detected ESP32-S3 / KiloCW Keyer on port: ${port}"

    if [[ ! -f "${FIRMWARE_INO}" ]]; then
        err "Firmware sketch not found at ${FIRMWARE_INO}"
        exit 1
    fi

    if ! command -v arduino-cli >/dev/null 2>&1; then
        log "Installing arduino-cli to ~/.local/bin..."
        mkdir -p "${HOME}/.local/bin"
        curl -fsSL https://raw.githubusercontent.com/arduino/arduino-cli/master/install.sh | BINDIR="${HOME}/.local/bin" sh
        export PATH="${HOME}/.local/bin:${PATH}"
    fi

    log "Ensuring esp32:esp32 Arduino core is installed..."
    arduino-cli config init --overwrite >/dev/null 2>&1 || true
    arduino-cli config add board_manager.additional_urls \
        https://espressif.github.io/arduino-esp32/package_esp32_index.json >/dev/null 2>&1 || true
    if ! arduino-cli core list 2>/dev/null | grep -q "^esp32:esp32"; then
        arduino-cli core update-index
        arduino-cli core install esp32:esp32
    fi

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
        warn "Upload did not complete — ensure you are in the 'dialout' group or hold BOOT while reconnecting USB-C."
        exit 1
    fi
}

case "${ACTION}" in
    app)
        install_linux_app
        ;;
    flash)
        flash_kilocw_keyer_firmware
        ;;
    both)
        install_linux_app
        flash_kilocw_keyer_firmware
        ;;
esac
