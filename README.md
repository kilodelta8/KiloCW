# KiloCW — Native Amateur Radio CW Decoder, Keyer & ADIF 3.1.4 Logger

**KiloCW** is an ultra-lightweight, native desktop Morse code (CW) decoder, hardware/sidetone keyer, and rapid ADIF 3.1.4 QSO logger engineered for shack, portable, and field operations.

## Architecture

- **`core/` (`libkilocw_core`)** — Zero-dependency, POSIX-standard C++20 static library housing:
  - **DSP Engine (`core/include/kilocw/dsp/`)**: 4× decimated 2048-pt Hann-windowed FFT waterfall (`300–1,200 Hz`, 256 bins), 3-stage narrow bandpass filter + Hann-windowed Goertzel tone detector, adaptive noise-floor AGC/squelch with static-crash rejection, and 5–45 WPM adaptive Morse speed tracker.
  - **TX FIFO Queue & Keyer HAL (`core/include/kilocw/keyer/`)**: Sequential `[SENDING]` / `[QUEUED]` / `[SENT]` FIFO queue supporting **Send on Enter** and **Send As You Type** modes, click-free raised-cosine **Built-in Audio Sidetone Keyer**, and **External USB Serial Keyer** (`115200` baud protocol + DTR/RTS keying for ESP32-S3 / RP2040 optocoupler straight-key controllers such as a YouKits HB-1B Mk3).
  - **ADIF 3.1.4 Logger (`core/include/kilocw/adif/`)**: Auto-derives amateur band from MHz frequency, stamps UTC date/time, appends immediately to `~/Documents/KiloCW/kilocw_log.adi`, and exports standalone `.adi` files.
  - **C ABI Bridge (`core/include/kilocw/kilocw_bridge.h`)**: Clean C ABI bridging `libkilocw_core` directly to Swift/macOS or any native frontend.
- **`platform/macos/`** — Native macOS SwiftUI + Metal application (`KiloCW.app`) with GPU-accelerated scrolling waterfall (`Waterfall.metal`), CoreAudio input/output, and IOKit `/dev/cu.*` serial port discovery.
- **`platform/linux/`** — Ubuntu/Debian-ready Linux CMake target with ALSA (`libasound2`), PulseAudio/PipeWire (`libpulse-simple`), and `/dev/ttyUSB*` / `/dev/ttyACM*` serial HAL implementations.

## One-Command Installation

### macOS (Apple Silicon & Intel)

```bash
./scripts/install-macos.sh
```

Options:
- `./scripts/install-macos.sh --user` — install to `~/Applications/KiloCW.app`
- `./scripts/install-macos.sh --build-only` — build & ad-hoc sign `build/macos-release/KiloCW.app` without installing

### Linux (Ubuntu / Debian)

```bash
./scripts/install-linux.sh
```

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

## License

Copyright © 2026 John Durham (KD8UFZ).

KiloCW is free software licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** for compatibility with **OrdnanceOS** and the amateur radio open-source ecosystem. See [LICENSE](LICENSE) for the full license text.
