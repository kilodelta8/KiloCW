<!--
  @file        TESTING.md
  @author      John Durham (KD8UFZ)
  @date        2026-12-23
  @description End-to-end public alpha testing guide, checklist scope, and submission workflow for KiloCW v1.1.1-Alpha.
  @andMore     macOS is ready for consumer/alpha testing; Windows, Linux, and Raspberry Pi are coming soon.
  @license     SPDX-License-Identifier: GPL-3.0-or-later
-->

> [!CAUTION]
> **WARNING — ALPHA SOFTWARE / USE AT YOUR OWN RISK**
>
> This software is a work in progress therefor there is currently no guarantee and you install/use it at your own risk.

# KiloCW v1.1.1-Alpha — Public Testing Guide

> **Platform Readiness:**
> - **macOS (Apple Silicon & Intel, macOS 13+):** **Ready for Consumer / Alpha Testing**
> - **Windows 10/11, Linux (Ubuntu / Debian / OrdnanceOS), and Raspberry Pi:** **Coming Soon — Not Ready for Consumer Testing Yet**

Download the official testing worksheet before you begin:

- **[KiloCW-v1.0.0-Alpha-Master-Testing-Document.docx](docs/KiloCW-v1.0.0-Alpha-Master-Testing-Document.docx)**

---

## What We Are Looking For in Testers

We need honest, reproducible field and bench testing across real hardware:

- **Target Operating Systems:**
  - **macOS (Active Alpha Testing — Ready Now):** Apple Silicon and Intel (macOS 13+) via `./scripts/install-macos.sh` or the GitHub Release `.zip`
  - **Linux (Ubuntu / Debian / OrdnanceOS), Windows 10/11, and Raspberry Pi:** *Coming Soon — Not Ready for Consumer Testing Yet* (developer/CI builds only)
- **Reproducible Defect Reports:** Crashes, audio dropouts, clipping, UI layout bugs, missing runtime libraries, serial/microphone permission errors, unexpected fan/GPU heat spikes, and USB/serial enumeration issues.
- **Strict `llvm` Opt-Out Verification:** Confirm that no installer, `.deb` package, or CI artifact pulls in `llvm` on standard macOS, Linux, or Windows hosts. (`llvm` is only ever permitted on verified OrdnanceOS hosts with explicit operator AI opt-in.)
- **Hardware Compatibility Notes:** Please note your transceiver (e.g., **YouKits HB-1B Mk3** or other HF rig), audio path (Built-in Mic, 3.5mm TRRS headset/line-in splitter, or USB sound card such as Digirig/Signalink/CM108), and USB keyer (`KiloKeyer` ESP32-S3, K1EL WinKeyer, VBand/Vail HID, or generic DTR/RTS adapter).

---

## Full Testing Scope (End-to-End: Install → Operate → Uninstall)

Run through each section below and record pass/fail results plus notes in the Master Testing Document.

### 1. Installation & Packaging Verification
- **macOS:** Run `./scripts/install-macos.sh` (Option 1), verify `/Applications/KiloCW.app` installs cleanly, clear quarantine (`xattr -cr /Applications/KiloCW.app`) if downloading a release `.zip`, and verify microphone access prompts normally on first run.
- **Linux (Source Installer):** Run `./scripts/install-linux.sh` on a clean Ubuntu/Debian/OrdnanceOS machine. Confirm missing `apt` packages install automatically (with **no `llvm`**) and your user is automatically added to the `dialout` group.
- **Linux (`.deb` Package):** Install via `sudo apt install -y ./kilocw_*.deb`. Verify:
  - `dpkg-deb -I kilocw_*.deb` lists `libgtk-4-1` in `Depends:` and does **not** list `llvm`.
  - `/usr/share/applications/kilocw.desktop` contains `Terminal=false` and `Icon=kilocw`.
  - `ldd /usr/local/bin/kilocw` resolves `libgtk-4.so.1` cleanly.
- **Windows (`x64`):** Run `.\scripts\install-windows.ps1` or extract the release `.zip` and launch `KiloCW.exe`. Confirm zero missing DLL errors and Start Menu shortcut creation.
- **Strict `llvm` Opt-Out Check:** Confirm `llvm` was not installed or requested during installation.

### 2. Launch, Iconography & CLI Mode
- Verify the OrdnanceOS olive-drab `icon002` emblem renders crisply with transparent outer corners (no white or grey square halo) in the macOS Dock/Finder, Linux hicolor app launcher, and Windows taskbar/Explorer.
- On Linux, verify a normal click on the **KiloCW** desktop icon launches the full native GTK4 GUI.
- On Linux, verify holding **`Shift`** while clicking the desktop icon—or running `kilocw --cli` in a terminal—launches the lightweight terminal CLI mode.

### 3. Audio Routing, Input/Output Selection & Monitor
- Test switching devices in the **Input** dropdown (including macOS 3.5mm TRRS `External Microphone` vs `Internal Microphone` DataSource switching).
- Test the **Monitor Output** dropdown beside the Input selector and `Mon` toggle:
  - Confirm it defaults to built-in speakers (e.g., `MacBook Pro Speakers` on macOS) rather than `External Headphones` when a TRRS splitter is plugged in.
  - Switch output devices while `Mon` is ON and verify playback rebinds immediately.
  - Toggle `Mon` OFF and verify the monitor audio output graph tears down cleanly (no lingering hiss, CPU burn, or audio lock).
- Verify only the single taller vertical audio level strip docked to the right of the waterfall is present (no small horizontal duplicate in the top bar).
- Test the `SQL` squelch slider and `Test 700Hz` toggle for clean continuous decoding (confirm the old `->200` / `->700` toggle button has been removed).

### 4. DSP Decoding, Waterfall, Bandwidth Cursor, `SNAP` & Thermal Performance
- Verify the `200–1,200 Hz` waterfall scrolls cleanly, clicks lock the reticle accurately, and scroll wheel / `Left`/`Right` arrow keys fine-tune by `±5 Hz`.
- Change the top-bar **`BW`** filter bandwidth dropdown (`200 Hz`–`750 Hz`) and confirm the waterfall passband bracket widens/narrows to match the exact Hz span while keeping the center line on the tuned pitch.
- Click **`SNAP`** (and verify it keeps one fixed geometric shape at both normal and maximized window sizes) and confirm the waterfall center line jumps dead-on to the **nearest identifiable CW signal peak** above noise relative to the cursor.
- Test live on-air HF CW decoding (or recorded CW audio) across varying speeds (`5–45 WPM`), Farnsworth spacing, and straight-key sending; verify intact word grouping without single-letter fragmentation (`C Q   D E`).
- **macOS Thermal / CPU / GPU Check:** Open **Activity Monitor → CPU & Energy** while KiloCW runs live audio and waterfall rendering. Confirm **`Requires High Perf GPU: No`**, low single-digit/teens main-thread CPU (no 86% SwiftUI spin), and cool chassis operation.

### 5. TX Entry Bar, ProSigns, Callsign Links & Chat Clear Semantics
- Verify the horizontal TX entry bar is permanently visible at the bottom of the chat pane without needing `Ctrl+I` / `Cmd+I` to reveal it (`Ctrl+I` / `Cmd+I` focuses the cursor inside it).
- Verify the TX entry bar and `SAIT` toggle appear clearly grayed out/disabled when no USB keyer (or Simulated Keyer) is connected, and unlock immediately once connected.
- Verify incoming RX CW accumulates across **multiple lines inside a single chat bubble**, opening a new bubble only on end-of-turn ProSign (`K`, `KN`, `AR`, `SK`, `EE`, custom), local TX reply, or retuning/`SNAP`ping to a different signal.
- **Single-Click Callsign Capture:** Verify recognized ITU callsigns (e.g., `KD8UFZ`, `W1AW`, `K7RAT/P`) are visually underlined/clickable and populate the QSO Logger `Callsign` field on a **single click** (while `CQ`, `DE`, `5NN`, `73`, `EM79`, etc. are not treated as callsigns).
- **Clear Button Semantics & Auto-Clear Policy:** Verify **Left-click `Clear`** hides only the visible chat display while preserving session history, **Right-click `Clear`** offers **"Delete All Chat Messages"** to wipe everything, and **Settings → Audio → Transcript Auto-Clear Policy** toggles work as configured.

### 6. Settings, Operator Profile, Contest Mode, Cut Numbers, RST/ADIF Logging & Printing
- **Interactive Band & Mode Squares:** Click the **Band** square (`160m`–`70cm`) and verify it sets the band and standard CW frequency; type manual MHz (`7.040`) or kHz (`7040`) and verify Band auto-detects (or displays `OOB` out of band). Click the **Mode** square (`CW`, `SSB`, `USB`, `LSB`, `AM`, `FM`, `FT8`, `JS8`, `RTTY`, `PSK31`, `DATA`) and confirm ADIF `<MODE>` persists.
- **Separate `NAME`, `QTH`, `NOTES` & `Enter` Progression:** Verify `Enter` progresses through `Freq` → `Callsign` → `RST Rcvd` → `RST Sent` → `Name` → `QTH` → `Notes`, and pressing `Enter` on `Notes` commits the QSO, preserves Band/Freq/Mode & Contest Mode, and returns focus to `Callsign`.
- **Contest Mode & Print Log:** Toggle **CONTEST** in the top bar, pick a preset or `Manual...` custom name, log QSOs, filter the log list by contest, and test **Print → Print ALL** and **Print → Print Specific Contest** via native macOS Print.
- **Settings → ProSigns Manager:** Confirm standard ProSigns (`BT`, `EE`, `AR`, `SK`, `KN`, `BK`, `CQ`) are pre-populated; add, edit, toggle End-of-Turn on, and delete a custom ProSign and confirm persistence across restarts.
- **Settings → Operator / Station Info:** Fill in Callsign, Name, Grid Square, QTH, Rig, Antenna, Power, CQ/ITU Zone, and Time Zone. Confirm these auto-populate exported ADIF 3.1.4 headers (`<STATION_CALLSIGN>`, `<OPERATOR>`, `<MY_GRIDSQUARE>`, `<MY_RIG>`, `<TX_PWR>`, `<MY_CQ_ZONE>`, `<MY_ITU_ZONE>`), PDF transcript headers, and TX macros.
- **Cut-Number `N`/`n` → `9`:** Type `N` or `n` in numeric fields (RST, Frequency, WPM, Power, CQ/ITU Zone) and verify automatic conversion to `9`.
- **Smart RST Digit Stepping:** Tab into or click `RST Rcvd` / `RST Sent`; confirm digit `0` auto-highlights, typing `5NN` steps `0 → 1 → 2` entering `599`, and the 3rd digit automatically tabs focus to the next field (`RST Rcvd` → `RST Sent` → `Name`).
- **ADIF 3.1.4 Export:** Log several QSOs across dates/contests, export via **All**, **Contest**, and **Date Range**, and confirm valid ADIF 3.1.4 tags including `<NAME>`, `<QTH>`, and `<NOTES>`.

### 7. Keyer Hardware & External Compatibility
- Connect a `KiloKeyer` (Seeed Studio XIAO ESP32-S3) over USB-C and verify automatic `\x01ID?` → `KILOCW_KEYER_V1:HB1B` handshake.
- Verify physical paddle/straight-key transmissions echo live (`\x03<char>`) into KiloCW's TX chat bubbles and ADIF `<NOTES>`.
- Switch the Keyer Hub via `GPIO7` button or **Settings → Keyer → Keyer Hub Hardware** and test:
  - Mode 2 USB HID on VBand, Vail, MorseChat, or mobile apps (iOS/Android)
  - Mode 3 Winkeyer2 emulation with CWCom / MorseKOB / N1MM / Fldigi

### 8. Clean Shutdown & Uninstallation
- Quit KiloCW normally and confirm the process exits cleanly with no hung background process or locked audio/serial device.
- **macOS Uninstall:** Remove `/Applications/KiloCW.app` (and optionally `~/Library/Preferences/org.kilocw.KiloCW.plist`). Verify `~/Documents/KiloCW/kilocw_log.adi` remains intact unless explicitly removed by the user.
- **Linux Uninstall:** Run `sudo apt remove kilocw` (for `.deb` installs) or remove `/usr/local/bin/kilocw`, `/usr/share/applications/kilocw.desktop`, and `/usr/share/icons/hicolor/*/apps/kilocw.*` (for source installs). Confirm `~/Documents/KiloCW/kilocw_log.adi` is preserved.
- **Windows Uninstall:** Remove `%LOCALAPPDATA%\Programs\KiloCW\` and the Start Menu shortcut; confirm `%USERPROFILE%\Documents\KiloCW\kilocw_log.adi` is preserved.

---

## How to Submit Your Completed Test Report

1. Download and fill out **[docs/KiloCW-v1.0.0-Alpha-Master-Testing-Document.docx](docs/KiloCW-v1.0.0-Alpha-Master-Testing-Document.docx)** with:
   - Date, Name, Email, and optional Amateur Radio Callsign
   - OS version, CPU/GPU model, audio interface, transceiver, and keyer hardware
   - Completed checkboxes and section notes
   - Relevant diagnostic logs where helpful (e.g., `ldd /usr/local/bin/kilocw`, `dpkg-deb -I kilocw_*.deb`, terminal output, or macOS Activity Monitor GPU status)
2. Copy and paste the **entire completed document** directly into an email.
3. Send the email to **`kilo.kilo.delta8@gmail.com`** using the subject format:
   ```text
   KiloCW v1.1.1-Alpha Test Report - [Your Name] - [OS/Hardware]
   ```

Thank you for helping test KiloCW v1.1.1-Alpha before release.
