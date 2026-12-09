#!/usr/bin/env bash
#---------------------------------------------
# @file: scripts/install-linux.sh
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Interactive Ubuntu/Debian Linux installer for KiloCW native host and ESP32-S3 keyer firmware flasher.
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)
# KiloCW — Interactive Ubuntu/Debian Installer & ESP32-S3 Keyer Firmware Flasher
# Installs minimal build/audio headers, builds libkilocw_core + Linux native target,
# installs /usr/local/bin/kilocw + .desktop launcher, and supports auto-flashing ESP32-S3.

# Abort on any unhandled error, undefined variable expansion, or failed pipeline stage
set -euo pipefail

# Resolve script directory and inferred repository root
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_URL="https://github.com/kilodelta8/KiloCW.git"

# Support standalone script execution (e.g. downloaded directly from GitHub):
# when CMakeLists.txt is not found locally, clone or fast-forward into ~/.cache/kilocw-src
if [[ ! -f "${REPO_ROOT}/CMakeLists.txt" ]]; then
    SRC_DIR="${HOME}/.cache/kilocw-src"
    if [[ -d "${SRC_DIR}/.git" ]]; then
        # Reuse existing cached checkout with a fast-forward update
        printf "\033[1;36m[KiloCW]\033[0m Updating KiloCW source in %s...\n" "${SRC_DIR}"
        git -C "${SRC_DIR}" pull --ff-only
    else
        # Perform a shallow clone into the cache directory
        printf "\033[1;36m[KiloCW]\033[0m Cloning KiloCW source into %s...\n" "${SRC_DIR}"
        mkdir -p "$(dirname "${SRC_DIR}")"
        git clone --depth 1 "${REPO_URL}" "${SRC_DIR}"
    fi
    REPO_ROOT="${SRC_DIR}"
fi

# Build workspace and ESP32-S3 Arduino sketch paths
BUILD_DIR="${REPO_ROOT}/build/linux-release"
FIRMWARE_INO="${REPO_ROOT}/hardware/kilocw-keyer/firmware/kilocw_keyer.ino"

# Default CLI option state
USER_INSTALL=0
SKIP_APT=0
RUN_TESTS=1
ACTION=""  # "", "app", "flash", "both"

# @fn usage
# @brief Displays command-line usage and supported options to stdout.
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

# Parse command-line flags sequentially
while [[ $# -gt 0 ]]; do
    case "$1" in
        --app-only)
            # Build and install only the Linux native KiloCW binary + desktop launcher
            ACTION="app"
            shift
            ;;
        --flash-only)
            # Detect and flash only the ESP32-S3 hardware keyer firmware
            ACTION="flash"
            shift
            ;;
        --both)
            # Install the Linux native binary and flash the ESP32-S3 keyer firmware
            ACTION="both"
            shift
            ;;
        --user)
            # Install per-user into ~/.local/bin and ~/.local/share/applications without sudo
            USER_INSTALL=1
            shift
            ;;
        --skip-apt)
            # Skip apt-get dependency installation (for pre-provisioned or non-Debian systems)
            SKIP_APT=1
            shift
            ;;
        --skip-tests)
            # Skip executing the CTest C++20 unit test suite after building
            RUN_TESTS=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            # Fail fast on unrecognized options
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

# @fn log
# @brief Prints a cyan [KiloCW] informational message to stdout.
# @param $* Message text.
# @return 0 always.
log()  { printf "\033[1;36m[KiloCW]\033[0m %s\n" "$*"; }

# @fn warn
# @brief Prints a yellow [KiloCW] warning message to stderr.
# @param $* Warning text.
# @return 0 always.
warn() { printf "\033[1;33m[KiloCW]\033[0m %s\n" "$*" >&2; }

# @fn err
# @brief Prints a red [KiloCW] error message to stderr with GitHub Issues & email report instructions.
# @param $* Error text.
# @return 0 always.
err()  {
    printf "\033[1;31m[KiloCW]\033[0m %s\n" "$*" >&2
    printf "\033[1;33m[KiloCW]\033[0m Report this error:\n" >&2
    printf "         GitHub Issues: https://github.com/kilodelta8/KiloCW/issues/new?labels=bug\n" >&2
    printf "         Email:         kilo.kilo.delta8@gmail.com\n" >&2
}

trap 'err "Linux installer failed unexpectedly at line ${LINENO} (exit code $?)"' ERR

# Verify we are executing on a Linux kernel before invoking Linux-specific tools
if [[ "$(uname -s)" != "Linux" ]]; then
    err "This script is for Linux (Ubuntu/Debian). Use scripts/install-macos.sh on macOS."
    exit 1
fi

# Prefix privileged operations with sudo only when not already running as root (UID 0)
SUDO=""
if [[ ${EUID} -ne 0 ]]; then
    SUDO="sudo"
fi

# Zero-Touch Prerequisite Bootstrap: install required Ubuntu/Debian/OrdnanceOS packages
# non-interactively BEFORE running git or cmake so fresh systems succeed with zero manual steps.
bootstrap_linux_prerequisites() {
    if [[ ${SKIP_APT} -eq 1 ]]; then
        return 0
    fi
    if command -v apt-get >/dev/null 2>&1; then
        local required_pkgs=(
            git
            build-essential
            cmake
            ninja-build
            pkg-config
            usbutils
            libasound2-dev
            libpulse-dev
            libgtk-4-dev
            libepoxy-dev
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

# Automatically configure the operator's dialout group membership for /dev/ttyUSB* / /dev/ttyACM*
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

# Run zero-touch dependency check immediately before any git/cmake operation
bootstrap_linux_prerequisites

# Interactive Menu Prompt when no explicit action flag was supplied on a TTY
if [[ -z "${ACTION}" ]]; then
    if [[ -t 0 ]]; then
        # Display interactive selector when stdin is attached to a terminal
        printf "\n\033[1;33m======================================================\033[0m\n"
        printf "\033[1;36m  KiloCW v0.1.7-alpha — Linux Installer & Keyer Tool\033[0m\n"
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
        # Non-interactive invocation defaults to installing the Linux application
        ACTION="app"
    fi
fi

# @fn install_linux_app
# @brief Installs Ubuntu/Debian build & audio development dependencies (unless --skip-apt),
#        builds libkilocw_core and the Linux native kilocw executable in Release mode,
#        optionally runs CTest, and installs the binary plus an XDG .desktop launcher.
# @return 0 on success; exits non-zero if CMake, build, tests, or installation fail.
install_linux_app() {
    # 1. Configure dialout serial keyer permissions automatically (zero-touch)
    configure_dialout_group

    # 2. Configure and build C++20 core library + Linux native GTK4/CLI host in Release mode using Ninja
    log "Configuring & building KiloCW (C++20 Release)..."
    cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DKILOCW_BUILD_TESTS=ON \
        -DKILOCW_BUILD_LINUX=ON
    cmake --build "${BUILD_DIR}" --config Release

    # 3. Execute core C++20 unit & integration tests unless suppressed by --skip-tests
    if [[ ${RUN_TESTS} -eq 1 ]]; then
        log "Running core DSP, Keyer & ADIF 3.1.4 test suite..."
        ctest --test-dir "${BUILD_DIR}" --output-on-failure
    fi

    # 4. Install executable, hicolor PNG icons, and XDG .desktop launcher (user-local or system-wide)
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
    fi

    log "KiloCW v0.1.7-alpha installed successfully to ${bin_dir}/kilocw!"
    log "Hicolor icons installed under ${icon_root}/<size>/apps/kilocw.png"
    log "Desktop launcher created at ${app_dir}/kilocw.desktop (Normal click = GTK4 GUI | Hold Shift or --cli = Terminal mode)"
}

# @fn detect_esp32s3_linux
# @brief Checks lsusb for Espressif VID 303a:* (or KiloCW/Espressif descriptor) and locates
#        an attached Linux /dev/ttyACM* or /dev/ttyUSB* character device node.
# @return Prints the detected serial device path to stdout and returns 0 if found; returns 1 otherwise.
detect_esp32s3_linux() {
    # Probe USB bus descriptors via lsusb when usbutils is installed
    local has_esp_usb=0
    if command -v lsusb >/dev/null 2>&1; then
        if lsusb 2>/dev/null | grep -Eiq '303a:|KiloCW|Espressif'; then
            has_esp_usb=1
        fi
    fi

    # Scan standard Linux USB CDC ACM and USB-UART device nodes
    local candidate=""
    local port
    for port in /dev/ttyACM* /dev/ttyUSB*; do
        if [[ -e "${port}" ]]; then
            candidate="${port}"
            break
        fi
    done

    # Require both a matching USB VID/product string and an active TTY node
    if [[ ${has_esp_usb} -eq 1 && -n "${candidate}" ]]; then
        echo "${candidate}"
        return 0
    fi
    return 1
}

# @fn flash_kilocw_keyer_firmware
# @brief Detects an attached ESP32-S3 keyer on Linux, installs arduino-cli to ~/.local/bin
#        and the esp32:esp32 core if missing, compiles kilocw_keyer.ino, and uploads firmware.
# @return 0 on successful flash or if no hardware is attached; exits 1 on missing sketch or flash failure.
flash_kilocw_keyer_firmware() {
    log "Scanning Linux USB bus for Espressif ESP32-S3 / KiloCW Keyer Hub (VID 303a:*)..."
    local port=""
    if ! port="$(detect_esp32s3_linux)"; then
        warn "No ESP32-S3 / KiloCW Keyer detected on USB — plug in USB-C cable and retry"
        return 0
    fi

    log "Detected ESP32-S3 / KiloCW Keyer on port: ${port}"

    # Verify the Arduino sketch file is present in the workspace
    if [[ ! -f "${FIRMWARE_INO}" ]]; then
        err "Firmware sketch not found at ${FIRMWARE_INO}"
        exit 1
    fi

    # Bootstrap arduino-cli into ~/.local/bin when not already on PATH
    if ! command -v arduino-cli >/dev/null 2>&1; then
        log "Installing arduino-cli to ~/.local/bin..."
        mkdir -p "${HOME}/.local/bin"
        curl -fsSL https://raw.githubusercontent.com/arduino/arduino-cli/master/install.sh | BINDIR="${HOME}/.local/bin" sh
        export PATH="${HOME}/.local/bin:${PATH}"
    fi

    # Register Espressif board index and install the esp32:esp32 core on first run
    log "Ensuring esp32:esp32 Arduino core is installed..."
    arduino-cli config init --overwrite >/dev/null 2>&1 || true
    arduino-cli config add board_manager.additional_urls \
        https://espressif.github.io/arduino-esp32/package_esp32_index.json >/dev/null 2>&1 || true
    if ! arduino-cli core list 2>/dev/null | grep -q "^esp32:esp32"; then
        arduino-cli core update-index
        arduino-cli core install esp32:esp32
    fi

    # Stage sketch inside a folder matching its basename as required by arduino-cli
    local sketch_dir="${BUILD_DIR}/firmware/kilocw_keyer"
    mkdir -p "${sketch_dir}"
    cp "${FIRMWARE_INO}" "${sketch_dir}/kilocw_keyer.ino"

    # Compile and flash firmware for Seeed Studio XIAO ESP32-S3 with CDC-on-boot enabled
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

# Execute the chosen workflow ("app", "flash", or "both")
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
