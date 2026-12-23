> [!CAUTION]
> **WARNING — ALPHA SOFTWARE / USE AT YOUR OWN RISK**
>
> This software is a work in progress therefor there is currently no guarantee and you install/use it at your own risk.

<p align="center">
  <img src="assets/icon.png" alt="KiloCW Emblem" width="144" height="144" />
</p>

<h1 align="center">KiloCW — Native Amateur Radio CW Decoder, Keyer &amp; ADIF 3.1.4 Logger</h1>

<p align="center">
  <a href="TESTING.md">
    <img src="https://img.shields.io/badge/Alpha%20Testing-v1.1.1--Alpha-b8422a?style=for-the-badge&amp;labelColor=000000" alt="Alpha Testing Guide" />
  </a>
  <a href="https://kilodelta8.github.io/OrdnanceOS/">
    <img src="https://img.shields.io/badge/OrdnanceOS-Ecosystem-556B2F?style=for-the-badge&amp;labelColor=000000" alt="OrdnanceOS Ecosystem" />
  </a>
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/License-GPL--3.0--or--later-c6a961?style=for-the-badge&amp;labelColor=000000" alt="GPL-3.0-or-later" />
  </a>
  <a href="https://kilodelta8.github.io/KiloCW/api/">
    <img src="https://img.shields.io/badge/API%20Docs-Doxygen-6a784b?style=for-the-badge&amp;labelColor=000000" alt="Doxygen API Reference" />
  </a>
  <a href="assets/icon.svg">
    <img src="https://img.shields.io/badge/Vector%20Emblem-icon.svg-4e5936?style=for-the-badge&amp;labelColor=000000" alt="Vector Icon SVG" />
  </a>
</p>

> **Alpha Testing (`v1.1.1-Alpha`):** **macOS** is **Ready for Consumer / Alpha Testing**! See **[TESTING.md](TESTING.md)** for the full end-to-end test guide and **[Master Testing Document](docs/KiloCW-v1.0.0-Alpha-Master-Testing-Document.docx)**, or file bugs via [GitHub Issues](https://github.com/kilodelta8/KiloCW/issues/new?labels=bug) or `kilo.kilo.delta8@gmail.com`.

## Platform Readiness & Release Packaging

| Platform / Package | Status | Artifact / Notes |
|---|---|---|
| **macOS (Apple Silicon `arm64` & Intel `x86_64`, macOS 13+)** | **Ready for Consumer / Alpha Testing** | Universal `.zip` (`KiloCW-v*-macOS.zip`) — SwiftUI + integrated-GPU Metal + CoreAudio AUHAL |
| **Windows 10/11 (`x64`)** | **Coming Soon — Not Ready for Consumer Testing Yet** | Portable `.zip` (Win32 + Direct2D + WASAPI under active internal development) |
| **Linux — Ubuntu / Debian / OrdnanceOS (`x86_64`)** | **Coming Soon — Not Ready for Consumer Testing Yet** | `.deb` & `.tar.gz` (native GTK4 + ALSA/PulseAudio, GCC-only, under active internal development) |
| **Raspberry Pi (`ARM64`)** | **Coming Soon — Not Ready for Consumer Testing Yet** | Planned portable ARM64 field build |
| **Linux — RHEL / Fedora (`x86_64`)** | **Experimental / Nightly** | `.rpm` built via `rpmbuild` (GCC-only, untested) |
| **Linux — openSUSE (`x86_64`)** | **Experimental / Nightly** | openSUSE-tagged `.rpm` built via `rpmbuild` (GCC-only, untested) |
| **Linux — Arch Linux (`x86_64`)** | **Experimental / Nightly** | `.pkg.tar.zst` built via `makepkg` (GCC-only, untested) |
| **Linux — Gentoo (`amd64` / `arm64`)** | **Experimental / Source-Only** | Overlay `.ebuild` + source tarball (`KiloCW-*-gentoo-overlay.tar.gz`, GCC-only, untested) |
| **Android (`.apk`)** | **Experimental / Source-Only** | CI packaging scaffolded; native UI shell pending |
| **iOS (`.ipa`)** | **Experimental / Source-Only** | CI packaging scaffolded; native UI shell pending |

Every GitHub Release includes **`SHA256SUMS.txt`** covering all attached binaries and archives (`shasum -a 256 -c SHA256SUMS.txt` on macOS or `sha256sum -c SHA256SUMS.txt` on Linux).

**KiloCW** is a fast, native desktop Morse code (CW) decoder, hardware/sidetone keyer, and ADIF 3.1.4 QSO logger. All DSP and protocol logic lives in a zero-dependency **C++20 core (`libkilocw_core`)** with native UIs for **macOS (SwiftUI + Metal + CoreAudio AUHAL)**, and in-progress builds for **Windows 10/11** and **Linux (GTK4 + Cairo + ALSA / PipeWire / PulseAudio + optional CLI/TUI mode)**.

![KiloCW Main Workspace](assets/MainScreen_TestActivity001.png)

---

## Quick Install

Prebuilt binaries are published on the **[GitHub Releases](https://github.com/kilodelta8/KiloCW/releases)** page for every release tag, or you can build natively from source in seconds using the interactive installer scripts below.

### macOS (Apple Silicon & Intel — macOS 13+)

#### Option A: Prebuilt GitHub Release (`.zip`)
1. Download **`KiloCW-vX.Y.Z-macOS.zip`** from [GitHub Releases](https://github.com/kilodelta8/KiloCW/releases).
2. Unzip and drag **`KiloCW.app`** into **`/Applications/`**.
3. Clear the macOS unsigned-app quarantine flag and launch:
   ```bash
   xattr -cr /Applications/KiloCW.app
   open /Applications/KiloCW.app
   ```
4. **Microphone Permission:** On first launch, macOS will prompt for **Microphone** access so CoreAudio (`AUHAL`) can capture transceiver audio from your USB soundcard, 3.5mm line-in, or built-in mic. If you accidentally click Don't Allow, re-enable **KiloCW** under **System Settings → Privacy & Security → Microphone**.

#### Option B: Build & Install from Source (3 Lines)
```bash
git clone https://github.com/kilodelta8/KiloCW.git
cd KiloCW
./scripts/install-macos.sh
```
The interactive menu lets you choose **`[1]` Install / Update KiloCW Desktop App**, **`[2]` Flash ESP32-S3 Keyer Hub Firmware**, or **`[3]` Both**.
- Optional flags: `--app-only`, `--user` (`~/Applications/KiloCW.app`), `--universal` (`arm64` + `x86_64`), `--build-only`.

---

### Linux (Ubuntu / Debian / OrdnanceOS) — *Coming Soon (Not Ready for Consumer Testing Yet)*

#### Option A: Prebuilt `.deb` or `.tar.gz` (GitHub Releases)
Download the latest Linux package from [GitHub Releases](https://github.com/kilodelta8/KiloCW/releases):

```bash
# Ubuntu / Debian / OrdnanceOS (.deb package — installs binary, hicolor icons & .desktop launcher)
sudo apt install ./kilocw_*_amd64.deb

# Or portable tarball (.tar.gz)
tar -xzf KiloCW-v*-linux-x86_64.tar.gz
cd KiloCW-v*-linux-x86_64 && ./kilocw --help
```

#### Option B: Build & Install from Source
```bash
git clone https://github.com/kilodelta8/KiloCW.git
cd KiloCW
./scripts/install-linux.sh
```
This installs minimal build and audio dependencies (`build-essential`, `cmake`, `ninja-build`, `libasound2-dev`, `libpulse-dev`), compiles KiloCW in Release mode (`-O3`), installs `/usr/local/bin/kilocw`, installs transparent `hicolor` PNG icons into `/usr/share/icons/hicolor/`, and registers `/usr/share/applications/kilocw.desktop`.

> **Linux serial keyer permissions:** To access `/dev/ttyUSB*` or `/dev/ttyACM*` without `sudo`, add your user to `dialout` and log back in:
> ```bash
> sudo usermod -aG dialout $USER
> ```
> Optional flags: `--app-only`, `--user` (`~/.local/bin/kilocw`), `--skip-apt`.

#### Option C: Multi-Distro Experimental Packages (Fedora/RHEL, openSUSE, Arch, Gentoo)
Experimental / Nightly packages built with GCC are attached to [GitHub Releases](https://github.com/kilodelta8/KiloCW/releases) alongside `SHA256SUMS.txt` (not yet ready for consumer testing):
```bash
# Verify checksums first
sha256sum -c SHA256SUMS.txt

# Fedora / RHEL (Experimental / Nightly)
sudo dnf install ./kilocw-*.fedora*.rpm

# openSUSE (Experimental / Nightly)
sudo zypper install ./kilocw-*.opensuse*.rpm

# Arch Linux (Experimental / Nightly)
sudo pacman -U ./kilocw-*.pkg.tar.zst

# Gentoo (Experimental / Source-Only — unpack local overlay + ebuild)
tar -xzf KiloCW-*-gentoo-overlay.tar.gz
```

---

### Windows 10/11 (x64 & ARM64) — *Coming Soon (Not Ready for Consumer Testing Yet)*

#### Option A: Prebuilt Portable `.zip` (GitHub Releases)
1. Download **`KiloCW-vX.Y.Z-windows-x64.zip`** from [GitHub Releases](https://github.com/kilodelta8/KiloCW/releases).
2. Extract the folder anywhere (e.g., `C:\Tools\KiloCW\`).
3. Double-click **`KiloCW.exe`** — zero installation or runtime frameworks required.

#### Option B: Build & Install from Source (PowerShell)
Open **PowerShell** and run:
```powershell
git clone https://github.com/kilodelta8/KiloCW.git
cd KiloCW
.\scripts\install-windows.ps1
```
The interactive PowerShell installer checks for CMake and MSVC Build Tools (with one-line `winget` commands if missing) and offers:
- **`[1]` Install / Update KiloCW Desktop App (Windows)** — builds `Release\KiloCW.exe` (native Win32 + Direct2D/Direct3D11 + WASAPI), installs to `%LOCALAPPDATA%\Programs\KiloCW\`, and creates a Start Menu shortcut with `KiloCW.ico`.
- **`[2]` Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)** — detects `VID_303A` COM ports via `Win32_PnPEntity` and flashes `kilocw_keyer.ino`.
- **`[3]` Both (Install Windows App + Flash Keyer Hardware)**.
- Optional flags: `-AppOnly`, `-FlashOnly`, `-Both`, `-BuildOnly`, `-Arch x64|ARM64`.

---

### KiloCW Keyer Hub (Universal ESP32-S3 Multi-Mode USB CW Interface)

KiloCW pairs directly with the open-hardware **KiloCW Keyer Hub** — a pocket-sized **Seeed Studio XIAO ESP32-S3 + PC817 optocoupler + EI14 600:600 / CM108 isolated audio hub** built for QRP field rigs like the **YouKits HB-1B Mk3** (and any transceiver with a 3.5mm straight-key jack).

The hardware is not tied to KiloCW alone. Because it runs a **composite TinyUSB stack** (`USBCDC` + boot-compatible `USBHIDKeyboard` + `<100 mA` low-power mobile enumeration) with onboard **NVS flash storage**, pressing the Mode Button (`GPIO7`) or changing profiles in **Settings → Keyer → Keyer Hub Hardware** switches it across desktop, web, and mobile CW tools with no extra drivers:

- **Mode 1 — KiloCW Native Serial + Audio Hub:** Automatic handshake (`\x01ID?` → `KILOCW_KEYER_V1:HB1B`), live WPM sync (`5–60 WPM`), host text TX (`\x02<char>`), `<250 µs` hardware abort (`0x18`), isolated rig keying, **and** onboard physical paddle/straight-key decoding (`\x03<char>`) so hand-keyed transmissions appear live inside KiloCW's TX chat bubbles and ADIF `<NOTES>`.
- **Mode 2 — Universal Browser & Mobile USB HID Keyer (Zero Drivers):** Works out-of-the-box with physical paddles or straight keys across:
  - **Web CW Platforms:** [VBand](https://hamradio.solutions/vband) (`Left/Right Ctrl` or `[` / `]`), [Vail](https://vail.woozle.org) (raw dual-paddle Vail Adapter or onboard Iambic A/B), [MorseChat](https://morse.halb.it), [Morse Me Please](https://morsemeplease.com), [Ham Radio Duo CW Bot](https://cw-bot.hamradioduo.com), and **OpenShack CW Chat**.
  - **Mobile Apps (iOS / iPadOS / Android):** Dong Digital **`Morse Chat`**, **`MorseKeyer`** (iOS/iPadOS), and **`CW Studio`** (Android) — powered directly over USB-C / Lightning with `<100 mA` enumeration.
- **Mode 3 — K3NG / K1EL Winkeyer2 Serial Emulation:** Plug-and-play Winkeyer2 compatibility for **CWCom / MorseKOB**, **N1MM+**, **Fldigi**, **SkookumLogger**, and legacy telegraphy / contest loggers.
- Full schematic, `GPIO4`–`GPIO9` pinout, `EI14 600:600` + `CM108` RX audio wiring, Mode/LED quick-reference table, BOM, and ESP32-S3 firmware: **[`hardware/kilocw-keyer/README.md`](hardware/kilocw-keyer/README.md)**.

---

## How to Use KiloCW

KiloCW uses a dark, high-contrast **3-Pane Workspace** laid out for dim shack, mobile, and portable QRP setups:

1. **Top Audio & Keyer Bar + Interactive Waterfall (`200–1,200 Hz`):**
   - **Zero-Click 5-Tier Audio Auto-Start:** Automatically activates the highest-priority input on launch and hot-plug (`P1 KiloCW Hub` → `P2 Rig Interface` → `P3 USB Audio` → `P4 3.5mm Line-In` → `P5 Built-In Mic`).
   - **Live Speaker Monitor:** Low-latency RX audio pass-through to your speakers/headphones with a volume slider, automatic mute during active TX, and acoustic-feedback-safe default OFF for built-in laptop microphones.
   - **Click-to-Lock, Bandwidth Cursor & Nearest-Signal `SNAP`:** Click or drag anywhere on the `200–1,200 Hz` GPU waterfall to lock the narrowband Goertzel/biquad detector, select filter bandwidth (`200–750 Hz`) to dynamically resize both the waterfall passband bracket and DSP filter width, click **`SNAP`** to jump dead-on to the nearest identifiable CW signal peak above noise, or nudge `±5 Hz` via mouse wheel or `←` / `→` keys.
   - **Contest Mode:** Toggle **`CONTEST`** in the top bar to select from 15 common CW contests (`POTA`, `SOTA`, `SKCC WES`, `CWT`, `ARRL Field Day`, `CQ WW CW`, `Ohio QSO Party`, and more) or enter a custom contest ID that persists across consecutive QSOs.
   - **Built-In Offline Test Signal:** Click **Test Signal** to inject realistic noisy CW (`CQ CQ DE KD8UFZ K`) directly into the DSP pipeline without a radio attached.
2. **Bottom-Left Chat-Room RX/TX Stream & Permanent Bottom TX Bar (`Cmd+I` / `Ctrl+I`):**
   - Adaptive **5–45 WPM** word-cohesion decoder handling machine CW, Farnsworth spacing, and straight-key jitter without single-letter fragmentation.
   - **Single-click** any recognized ITU callsign in the chat stream to populate the QSO logger immediately; right-click any token for Callsign / RST / Notes.
   - **Left-click `Clear`** hides only the visible chat display while keeping session history intact in RAM; **Right-click `Clear`** opens **"Delete All Chat Messages"** to wipe both visible and session memory. Configure optional auto-clear on QSO logged or new signal lock in **Settings**.
   - **Permanent Bottom TX Bar:** Always visible (grayed out when no USB keyer is connected; unlocked automatically on keyer attach or Simulated Keyer). Toggle **`SAIT` ("Send As I Text")** for live character-by-character keying, or queue lines sequentially with **`Enter`**.
   - Export ephemeral RAM-only session transcripts to **PDF** anytime.
3. **Collapsible Right-Hand QSL & ADIF 3.1.4 Logger (`Cmd+L` / `Ctrl+L`):**
   - Interactive **Band** square (`160m`–`70cm`, auto-filling standard CW frequencies; supports manual MHz or kHz input with `OOB` detection) and interactive **Mode** square (`CW`, `SSB`, `USB`, `LSB`, `AM`, `FM`, `FT8`, `JS8`, `RTTY`, `PSK31`, `DATA`).
   - Separate **`NAME`**, **`QTH`**, and **`NOTES`** fields with full `Enter`-key progression (`Freq` → `Callsign` → `RST Rcvd` → `RST Sent` → `Name` → `QTH` → `Notes` → commit QSO & refocus `Callsign`) plus automatic `<NOTES>` chat transcript embedding.
   - Persistent ADIF 3.1.4 logbook stored at `~/Documents/KiloCW/kilocw_log.adi` with automatic `.bak` self-healing recovery.
   - Date & Contest grouping + Contest filter dropdown, **Print Log** (`ALL` or `CONTEST` via native macOS Print), and **All / Contest / Date-Range** ADIF 3.1.4 export.

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Cmd+I` / `Ctrl+I` | Toggle & focus inline bottom TX bar (requires Keyer or Sim Keyer) |
| `Cmd+L` / `Ctrl+L` | Show / hide right-hand QSL & ADIF 3.1.4 logger pane |
| `Esc` | Stage 1: hide TX bar (FIFO finishes) · Stage 2: instant TX abort (`0x18`) |
| `←` / `→` (or Mouse Scroll on Waterfall) | Fine-tune lock frequency `±5 Hz` across `200–1,200 Hz` |
| `Cmd+Shift+S` | Snap waterfall center line to nearest identifiable CW signal peak |
| `Cmd+P` | Print QSO Logbook (All QSOs) |
| `Cmd+Shift+T` | Toggle built-in CW Test Signal (`CQ CQ DE KD8UFZ K`) |
| `Cmd+Shift+K` | Toggle offline Simulated KiloCW Keyer |
| `Cmd+E` | Export ADIF 3.1.4 logbook |
| `Cmd+Shift+P` | Export session chat transcript to PDF / Print |

---

## Documentation & API Reference

- **Project Site:** [https://kilodelta8.github.io/KiloCW/](https://kilodelta8.github.io/KiloCW/)
- **Doxygen API Reference:** [https://kilodelta8.github.io/KiloCW/api/](https://kilodelta8.github.io/KiloCW/api/) — generated from `Doxyfile` for `libkilocw_core` (C++20), `kilocw_bridge.h` (C ABI), and platform HALs. To build locally: `doxygen Doxyfile` (outputs HTML to `docs/doxygen/html/index.html`).

---

## Architecture

- **`core/` (`libkilocw_core`)** — Zero-dependency C++20 static library containing the FFT/Goertzel/biquad DSP engine, adaptive 5–45 WPM decoder, ADIF 3.1.4 serializer/parser with `.bak` recovery, TX FIFO queue, raised-cosine sidetone, keyer profile registry, diagnostic error reporter, abstract `AudioHAL` / `KeyerDriver` / `CatRadioHAL` interfaces, and C ABI (`kilocw_bridge.h`).
- **`platform/macos/`** — Native macOS SwiftUI + Metal + standalone CoreAudio `AUHAL` (`kAudioUnitSubType_HALOutput`) application (`KiloCW.app`) with IOKit serial hot-plug discovery.
- **`platform/windows/`** — Native Windows 10/11 Win32 + Direct2D/Direct3D11 + WASAPI + SetupAPI/`OVERLAPPED` COM keyer desktop application (`KiloCW.exe`).
- **`platform/linux/`** — Native Ubuntu/Debian/OrdnanceOS CMake target with ALSA (`libasound2`), PulseAudio/PipeWire (`libpulse-simple`), `/dev/ttyUSB*` / `/dev/ttyACM*` serial HAL, and `hicolor` XDG desktop icons.
- **`hardware/kilocw-keyer/`** — Open-source ESP32-S3 + PC817 optocoupler KiloCW Keyer Hub schematic, BOM, and Arduino firmware.

---

## License

Copyright © 2026 John Durham (KD8UFZ).

KiloCW is free software licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** for compatibility with **[OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS)** and the amateur radio open-source ecosystem. See [LICENSE](LICENSE) for the full license text.
