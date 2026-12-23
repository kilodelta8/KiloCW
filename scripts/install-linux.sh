#!/usr/bin/env bash
#---------------------------------------------
# @file: scripts/install-linux.sh
# @author: John Durham (KD8UFZ)
# @date: 2026-12-23
# @description: Interactive Ubuntu/Debian/OrdnanceOS Linux installer for KiloCW v1.1.1-Alpha (GTK4 GUI + CLI) and ESP32-S3 keyer firmware flasher.
# @andMore: Never installs llvm unless host is verified OrdnanceOS with explicit ORDNANCE_AI_OPT_IN=1.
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

BUILD_DIR="${REPO_ROOT}/build/linux-release"
FIRMWARE_INO="${REPO_ROOT}/hardware/kilocw-keyer/firmware/kilocw_keyer.ino"

USER_INSTALL=0
SKIP_APT=0
RUN_TESTS=1
ACTION=""  # "", "app", "flash", "both"

# @fn usage
# @brief Prints usage and CLI flags to stdout.
# @return 0 always.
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

trap 'err "Linux installer failed unexpectedly at line ${LINENO} (exit code $?)"' ERR

if [[ "$(uname -s)" != "Linux" ]]; then
    err "This script is for Linux (Ubuntu/Debian). Use scripts/install-macos.sh on macOS."
    exit 1
fi

SUDO=""
if [[ ${EUID} -ne 0 ]]; then
    SUDO="sudo"
fi

# Install required build, audio, and GTK4 dev packages via apt before git/cmake run.
bootstrap_linux_prerequisites() {
    if [[ ${SKIP_APT} -eq 1 ]]; then
        return 0
    fi
    if command -v apt-get >/dev/null 2>&1; then
        # Strict policy: never install llvm here (only permitted on verified OrdnanceOS with ORDNANCE_AI_OPT_IN=1).
        local required_pkgs=(
            git
            build-essential
            cmake
            ninja-build
            pkg-config
            usbutils
            desktop-file-utils
            libasound2-dev
            libpulse-dev
            libgtk-4-dev
            libepoxy-dev
            libx11-dev
        )
        local missing_pkgs=()
        local pkg
        for pkg in "${required_pkgs[@]}"; do
            if ! dpkg -s "${pkg}" >/dev/null 2>&1; then
                missing_pkgs+=("${pkg}")
            fi
        done
        if [[ ${#missing_pkgs[@]} -gt 0 ]]; then
            log "Installing missing Linux prerequisites non-interactively: ${missing_pkgs[*]}"
            DEBIAN_FRONTEND=noninteractive ${SUDO} apt-get update -qq
            DEBIAN_FRONTEND=noninteractive ${SUDO} apt-get install -y -qq "${missing_pkgs[@]}"
        else
            log "All Ubuntu/Debian build, audio, and GTK4 prerequisites are already installed."
        fi
    else
        warn "apt-get not detected. Ensure git, C++20 compiler, cmake, ninja, ALSA, PulseAudio, GTK4 & epoxy dev headers are installed."
    fi
}

# Add the invoking user to dialout so /dev/ttyUSB* and /dev/ttyACM* work without root.
configure_dialout_group() {
    local target_user="${SUDO_USER:-${USER:-}}"
    if [[ -z "${target_user}" || "${target_user}" == "root" ]]; then
        return 0
    fi
    if getent group dialout >/dev/null 2>&1; then
        if id -nG "${target_user}" 2>/dev/null | grep -qw dialout; then
            log "User '${target_user}' is already a member of the 'dialout' serial keyer group."
        else
            log "Adding '${target_user}' to 'dialout' group for USB serial keyer access..."
            ${SUDO} usermod -aG dialout "${target_user}"
            log "Confirmed: '${target_user}' added to 'dialout' (log out and back in once for serial permissions to take effect)."
        fi
    fi
}

bootstrap_linux_prerequisites

if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v1.1.1-Alpha — Linux Installer & Keyer Tool\033[0m\n"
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
        # Default to app install when stdin is not a TTY (CI/pipes).
        ACTION="app"
    fi
fi

# @fn install_linux_app
# @brief Configures dialout access, builds libkilocw_core and kilocw, runs CTest, and installs the binary, icons, and .desktop file.
# @return 0 on success; exits non-zero on error.
install_linux_app() {
    configure_dialout_group

    log "Configuring & building KiloCW (C++20 Release)..."
    cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DKILOCW_BUILD_TESTS=ON \
        -DKILOCW_BUILD_LINUX=ON \
        -DKILOCW_BUILD_LINUX_GUI=ON
    cmake --build "${BUILD_DIR}" --config Release

    if [[ ${RUN_TESTS} -eq 1 ]]; then
        log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
        ctest --test-dir "${BUILD_DIR}" --output-on-failure
    fi

    local bin_dir app_dir icon_root
    local hicolor_src="${REPO_ROOT}/platform/linux/assets/hicolor"
    local icon_sizes=(16x16 24x24 32x32 48x48 64x64 128x128 256x256 512x512 1024x1024 scalable)

    if [[ ${USER_INSTALL} -eq 1 ]]; then
        bin_dir="${HOME}/.local/bin"
        app_dir="${HOME}/.local/share/applications"
        icon_root="${HOME}/.local/share/icons/hicolor"
        mkdir -p "${bin_dir}" "${app_dir}"
        install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${bin_dir}/kilocw"

        for sz in "${icon_sizes[@]}"; do
            if [[ -f "${hicolor_src}/${sz}/apps/kilocw.png" ]]; then
                mkdir -p "${icon_root}/${sz}/apps"
                install -m 0644 "${hicolor_src}/${sz}/apps/kilocw.png" "${icon_root}/${sz}/apps/kilocw.png"
            fi
        done
        if [[ -f "${hicolor_src}/scalable/apps/kilocw.svg" ]]; then
            mkdir -p "${icon_root}/scalable/apps"
            install -m 0644 "${hicolor_src}/scalable/apps/kilocw.svg" "${icon_root}/scalable/apps/kilocw.svg"
        fi
        if command -v gtk-update-icon-cache >/dev/null 2>&1; then
            gtk-update-icon-cache -f -t "${icon_root}" 2>/dev/null || true
        fi

        cat > "${app_dir}/kilocw.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger (Hold Shift for CLI)
Exec=${bin_dir}/kilocw
Icon=kilocw
Terminal=false
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
Actions=cli;

[Desktop Action cli]
Name=Launch KiloCW in Terminal CLI Mode
Exec=x-terminal-emulator -e ${bin_dir}/kilocw --cli
EOF
        if command -v update-desktop-database >/dev/null 2>&1; then
            update-desktop-database "${app_dir}" 2>/dev/null || true
        fi
    else
        bin_dir="/usr/local/bin"
        app_dir="/usr/share/applications"
        icon_root="/usr/share/icons/hicolor"
        ${SUDO} mkdir -p "${bin_dir}" "${app_dir}"
        ${SUDO} install -m 0755 "${BUILD_DIR}/platform/linux/kilocw" "${bin_dir}/kilocw"

        for sz in "${icon_sizes[@]}"; do
            if [[ -f "${hicolor_src}/${sz}/apps/kilocw.png" ]]; then
                ${SUDO} mkdir -p "${icon_root}/${sz}/apps"
                ${SUDO} install -m 0644 "${hicolor_src}/${sz}/apps/kilocw.png" "${icon_root}/${sz}/apps/kilocw.png"
            fi
        done
        if [[ -f "${hicolor_src}/scalable/apps/kilocw.svg" ]]; then
            ${SUDO} mkdir -p "${icon_root}/scalable/apps"
            ${SUDO} install -m 0644 "${hicolor_src}/scalable/apps/kilocw.svg" "${icon_root}/scalable/apps/kilocw.svg"
        fi
        if command -v gtk-update-icon-cache >/dev/null 2>&1; then
            ${SUDO} gtk-update-icon-cache -f -t "${icon_root}" 2>/dev/null || true
        fi

        ${SUDO} tee "${app_dir}/kilocw.desktop" >/dev/null <<EOF
[Desktop Entry]
Type=Application
Name=KiloCW
Comment=Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger (Hold Shift for CLI)
Exec=${bin_dir}/kilocw
Icon=kilocw
Terminal=false
Categories=HamRadio;AudioVideo;Utility;
Keywords=CW;Morse;Amateur Radio;Ham;ADIF;Keyer;
Actions=cli;

[Desktop Action cli]
Name=Launch KiloCW in Terminal CLI Mode
Exec=x-terminal-emulator -e ${bin_dir}/kilocw --cli
EOF
        if command -v update-desktop-database >/dev/null 2>&1; then
            ${SUDO} update-desktop-database "${app_dir}" 2>/dev/null || true
        fi
    fi

    log "KiloCW v1.1.1-Alpha installed successfully to ${bin_dir}/kilocw!"
    log "Hicolor icons installed under ${icon_root}/<size>/apps/kilocw.png"
    log "Desktop launcher created at ${app_dir}/kilocw.desktop (Normal click = GTK4 GUI | Hold Shift or --cli = Terminal mode)"
}

# @fn detect_esp32s3_linux
# @brief Probes lsusb for VID 303a:* and returns the first /dev/ttyACM* or /dev/ttyUSB* node.
# @return Prints the serial path and returns 0 if found; 1 otherwise.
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

# @fn flash_kilocw_keyer_firmware
# @brief Detects an ESP32-S3 on Linux, installs arduino-cli / esp32 core if missing, compiles, and flashes.
# @return 0 on flash or when no board is connected; exits 1 on missing sketch or flash failure.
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
