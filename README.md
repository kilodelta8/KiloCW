# KiloCW — Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger

NOTE: This is in alpha testing!  It's not quite ready for human or public consumption.  Use at your own risk!  And keep an eye on the updates!

**KiloCW** is a fast, ultra-lightweight (~1.8 MB), native desktop Morse code (CW) decoder, hardware/sidetone keyer, and rapid ADIF 3.1.4 QSO logger built in pure C++20 and native macOS SwiftUI + Metal (with Linux ALSA / PipeWire / PulseAudio support).

![KiloCW Main Workspace](assets/MainScreen_TestActivity002.png)

---

## Installation

Download and run the installer script for your platform. Each script is idempotent and automatically checks/installs minimal build tools, compiles `libkilocw_core` in Release mode (`-O3`), runs the core unit tests, and installs KiloCW.

### macOS (Apple Silicon & Intel — macOS 13+)

Download `install-macos.sh` and run it in Terminal:

```bash
curl -fsSLO https://raw.githubusercontent.com/kilodelta8/KiloCW/main/scripts/install-macos.sh
chmod +x install-macos.sh
./install-macos.sh
```

This builds, ad-hoc signs, and installs **`/Applications/KiloCW.app`**. Launch KiloCW from Applications or via:

```bash
open /Applications/KiloCW.app
```

**Optional macOS installer flags:**
- `./install-macos.sh --user` — install to `~/Applications/KiloCW.app` (no admin password needed)
- `./install-macos.sh --build-only` — build and sign locally without copying to Applications

### Linux (Ubuntu / Debian)

Download `install-linux.sh` and run it in Terminal:

```bash
curl -fsSLO https://raw.githubusercontent.com/kilodelta8/KiloCW/main/scripts/install-linux.sh
chmod +x install-linux.sh
./install-linux.sh
```

This installs minimal build and audio dependencies (`build-essential`, `cmake`, `ninja-build`, `libasound2-dev`, `libpulse-dev`, UI dev headers), compiles KiloCW in Release mode, installs `/usr/local/bin/kilocw`, and creates a desktop launcher entry.

> **Linux serial keyer permissions:** To key an external USB straight-key controller (`/dev/ttyUSB*` or `/dev/ttyACM*`) without `sudo`, add your user to the `dialout` group and log back in:
> ```bash
> sudo usermod -aG dialout $USER
> ```

**Optional Linux installer flags:**
- `./install-linux.sh --user` — install to `~/.local/bin/kilocw` and `~/.local/share/applications/kilocw.desktop`

### Installing from a Local Git Clone

If you prefer to clone the repository first:

```bash
git clone https://github.com/kilodelta8/KiloCW.git
cd KiloCW
./scripts/install-macos.sh   # macOS
# or
./scripts/install-linux.sh   # Linux (Ubuntu/Debian)
```

---

## How to Use KiloCW

KiloCW is organized as a minimalist, high-contrast **3-Pane Focused Workspace** designed for dim shack, mobile, or portable QRP field operations:

1. **Top / Left:** Slim Audio Bar, Interactive Metal Waterfall (`300–1,200 Hz`), and RX Decoded Text Stream.
2. **Adjacent Split (`Cmd+I` / `Ctrl+I`):** TX Compose & Sequential FIFO Queue Pane.
3. **Right Pane:** Rapid Keyboard-Only QSO ADIF 3.1.4 Logger.

### 1. Audio Input & Built-In Offline Test Signal

1. Select your transceiver's audio interface (or microphone/line-in) from the **Audio Input** dropdown in the top bar and click **Start**.
2. Watch the **Peak / RMS** level bar and **CLIP** indicator to set clean receive audio levels without overloading the ADC.
3. **Verify offline anytime:** Click **Test Signal** in the top bar to inject a simulated 700 Hz CW transmission (`CQ CQ DE KD8UFZ KD8UFZ K`) mixed with realistic HF band noise, QSB fading, and static crashes directly into the DSP pipeline — no radio or microphone required.

### 2. Waterfall Click-to-Lock, Sidetone Snap & Fine Tuning

1. Incoming CW traces scroll vertically across the **`300–1,200 Hz`** GPU-accelerated waterfall.
2. **Click or drag** directly onto any CW trace to snap the vertical lock reticle and narrow bandpass + Goertzel detector onto that exact audio frequency.
3. **Sidetone Pitch Snap:** Choose your transceiver's configured CW sidetone (`600 Hz`, `650 Hz`, `700 Hz`, or `750 Hz`) in the **PITCH** selector and click **Snap** (`Cmd+Shift+S`) to lock instantly without hunting.
4. **Fine-Tune (±5 Hz):** Scroll your mouse wheel over the waterfall or press the **`←` / `→`** arrow keys to nudge the lock frequency in `5 Hz` steps.

<!-- SCREENSHOT_SLOT: assets/Waterfall_TestSignal_Decoding.png -->

### 3. Live RX Decoding & Token Capture

- The **RX Stream** pane tracks sender speed automatically from **5 WPM to 45 WPM** (shown in the live WPM badge) alongside **SNR (dB)** and an adaptive noise-floor **SQL** (squelch) slider that prevents static crashes from printing false characters.
- Use the pause/auto-scroll button (`↓`) to freeze scrolling while reading, or **Clear** to wipe the receive buffer.
- **One-click QSO capture:**
  - **Double-click** any decoded callsign/token (highlighted in gold when it matches callsign patterns) to send it straight into the QSO Logger's **CALLSIGN** field and stamp **Time ON (UTC)**.
  - **Right-click** any token to choose **Send to Callsign**, **Send to RST Rcvd**, **Append to Notes**, or **Copy Token**.

<!-- SCREENSHOT_SLOT: assets/RX_TokenCapture_Menu.png -->

### 4. TX Compose Split Pane (`Cmd+I` / `Ctrl+I`) & FIFO Queue

1. Press **`Cmd+I`** (or **`Ctrl+I`**) — or click **TX ⌘I** in the top-right bar — to slide open and auto-focus the **TX Compose** pane right alongside the RX stream.
2. Choose between two send modes:
   - **Enter FIFO (default):** Type a line and press **`Enter`** to transmit. Press **`Enter`** again with a new message while still sending to stack strings sequentially behind the active transmission. Queue rows show live status styling: **`[SENDING]`** (amber, with sent characters turning green live), **`[QUEUED]`** (cyan), and **`[SENT]`** (dimmed).
   - **Live Type (Send As You Type):** Key character-by-character immediately at TX WPM as you type.
3. **TX Speed:** Synced to the decoded RX WPM by default (**Sync RX**), or drag the WPM slider to set an independent speed (`5–45 WPM`).
4. **Emergency Stop / Close (`Esc`):** Pressing **`Esc`** immediately aborts active keying and clears pending transmission if sending; pressing **`Esc`** while idle closes the TX pane.

<!-- SCREENSHOT_SLOT: assets/TX_Compose_FIFOQueue.png -->

### 5. Built-In Sidetone & External USB Straight-Key Controller

Click **Sidetone** (or **USB Keyer**) in the top-right bar to open the Keyer Hardware popover:

- **Built-in Audio Sidetone (Active Immediately):** Produces a clean, click-free raised-cosine (5 ms rise/fall) audio sidetone through your system output so you can practice or test TX queuing with zero external hardware.
- **External USB Straight-Key Controller:** Select your `/dev/cu.*` (macOS) or `/dev/ttyUSB*` / `/dev/ttyACM*` (Linux) serial port, choose keying mode (**Protocol + DTR/RTS**, **115200 Protocol** for ESP32-S3 / RP2040 optocoupler keyers, **DTR Keying**, or **RTS Keying**), and click **Connect (115200)** to drive the straight-key jack of QRP transceivers such as a YouKits HB-1B Mk3.

<!-- SCREENSHOT_SLOT: assets/Keyer_Hardware_Popover.png -->

### 6. Rapid Keyboard-Only QSO Logging & ADIF 3.1.4 Export

1. **UTC Date & Time ON / OFF** update automatically in real time.
2. Enter your operating frequency in **FREQ (MHz)** (e.g., `7.030` or `14.060`). The frequency is **sticky** across QSOs until changed, and **BAND** (`40m`, `20m`, etc.) and **MODE** (`CW`) populate automatically.
3. Log contacts without touching the mouse using the **`Tab`** sequence:
   `CALLSIGN` → `RST RCVD` (`599`) → `RST SENT` (`599`) → `NAME / QTH / NOTES`
4. Press **`Enter`** in the notes field (or click **Log QSO**) to immediately append a valid ADIF 3.1.4 record to **`~/Documents/KiloCW/kilocw_log.adi`**, increment the live QSO counter, update the collapsible **Recent QSOs** list, clear the contact fields, and return cursor focus straight back to **CALLSIGN**.
5. Click **Export ADIF** (`Cmd+E`) at any time to save a standalone ADIF 3.1.4 `.adi` logbook anywhere on disk.

<!-- SCREENSHOT_SLOT: assets/QSO_Logger_ADIF.png -->

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Cmd+I` / `Ctrl+I` | Toggle & focus adjacent TX Compose split pane |
| `Esc` | Abort active TX immediately (if transmitting) or close TX pane |
| `←` / `→` (or Mouse Scroll on Waterfall) | Fine-tune lock frequency `±5 Hz` |
| `Cmd+Shift+S` | Snap lock reticle to selected Sidetone Pitch (`600 / 650 / 700 / 750 Hz`) |
| `Cmd+Shift+T` | Toggle built-in 700 Hz CW Test Signal (`CQ CQ DE KD8UFZ K`) |
| `Double-click` / `Right-click` RX token | Capture Callsign, RST Rcvd, or Notes into QSO Logger |
| `Tab` in QSO Logger | `Callsign` → `RST Rcvd` → `RST Sent` → `Name / QTH / Notes` (`Enter` commits & resets focus) |
| `Cmd+E` | Export ADIF 3.1.4 logbook |

---

## Architecture

- **`core/` (`libkilocw_core`)** — Zero-dependency, POSIX-standard C++20 static library containing the FFT/Goertzel DSP engine, adaptive 5–45 WPM decoder, ADIF 3.1.4 serializer/parser, TX FIFO queue, raised-cosine sidetone & POSIX serial keyer drivers, abstract `AudioHAL` / `KeyerDriver` / `CatRadioHAL` interfaces, and clean C ABI (`kilocw_bridge.h`).
- **`platform/macos/`** — Native macOS SwiftUI + Metal application (`KiloCW.app`) with GPU-accelerated scrolling waterfall (`Waterfall.metal`), CoreAudio input/output, and IOKit `/dev/cu.*` serial port discovery.
- **`platform/linux/`** — Ubuntu/Debian-ready Linux CMake target with ALSA (`libasound2`), PulseAudio/PipeWire (`libpulse-simple`), and `/dev/ttyUSB*` / `/dev/ttyACM*` serial HAL implementations.

---

## License

Copyright © 2026 John Durham (KD8UFZ).

KiloCW is free software licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** for compatibility with **[OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS)** and the amateur radio open-source ecosystem. See [LICENSE](LICENSE) for the full license text.
