# KiloCW Keyer Hub — Universal ESP32-S3 CW Keyer & Audio Interface (HB-1B Mk3)

An ultra-compact, open-hardware **Seeed Studio XIAO ESP32-S3** composite USB-C CW keyer and isolated TRS audio hub engineered for portable QRP transceivers (such as the **YouKits HB-1B Mk3**) **and** universal plug-and-play operation across **KiloCW**, **Web CW platforms**, **iOS/Android mobile apps**, and **Winkeyer2 desktop loggers**.

Because the ESP32-S3 runs a native **TinyUSB composite stack (`USBCDC` + `USBHIDKeyboard` + `USBHIDVendor`)** with `<100 mA` low-power enumeration (`90 mA` USB descriptor) and persistent onboard **NVS flash preferences**, you can configure it once or cycle modes on the fly using the physical **Mode Button (`GPIO7`)** and plug it straight into a Mac, Linux PC, Windows PC, iPhone/iPad, or Android phone with **zero drivers**.

---

## 1. System Architecture & Signal Flow

```text
                           [ Single USB-C Cable to Host / Phone / Tablet ]
                                                 |
                                                 v
                         +-----------------------------------------------+
                         |      Internal 2-Port USB 2.0 Hub (FE1.1s)     |
                         +----------------------+------------------------+
                                                |
                   +----------------------------+----------------------------+
                   |                                                         |
                   v                                                         v
     +-------------------------------+                       +-------------------------------+
     |  Seeed Studio XIAO ESP32-S3   |                       |    CM108 USB Sound Module     |
     |  (USBCDC + Boot HID + Vendor) |                       |  ("KiloCW Audio Hub" RX In)   |
     |                               |                       +---------------+---------------+
     |  GPIO5 <--- 3.5mm Paddle Tip  |                                       ^
     |  GPIO6 <--- 3.5mm Paddle Ring |                                       | AC-Coupled (10 uF)
     |  GPIO7 <--- Tactile Mode Btn  |                       +---------------+---------------+
     |  GPIO8 ---> Status / Mode LED |                       |   EI14 600:600 Audio Isol.    |
     |  GPIO9 ---> Piezo Buzzer (opt)|                       |    Transformer (Galvanic)     |
     |                               |                       +---------------+---------------+
     |  GPIO4 ---> 330 Ohm -> PC817  |                                       ^
     +---------------+---------------+                                       | 10:1 Pad (-20 dB)
                     |                                                       | 10 kOhm Series /
                     | Galvanic Isolation (5 kV)                             | 1 kOhm Shunt
                     v                                                       |
     +-------------------------------+                       +---------------+---------------+
     |  3.5mm TRS Rig KEY Out Jack   |                       |  3.5mm TRS Rig RX Audio Jack  |
     |  Tip=Collector, Sleeve=Emit.  |                       |  (Male-to-Male 3.5mm TRS      |
     |  Ring = NC (No Connection)    |                       |   from HB-1B Mk3 PHONE Out)   |
     +-------------------------------+                       +-------------------------------+
```

---

## 2. XIAO ESP32-S3 Complete Pinout

| Pin | Function | Electrical Interface | Notes |
|---|---|---|---|
| **`GPIO4`** | **Rig Optocoupler Key Output** | `OUTPUT`, active-HIGH -> `330 Ω` (`R1`) -> `PC817` / `4N35` Anode (`10 kΩ` pulldown `R4`) | Shorts **HB-1B Mk3 KEY Tip to Sleeve** via isolated phototransistor. **Ring MUST remain open (NC)**. Stays key-up safely in Mode 2 (HID practice/web chat). |
| **`GPIO5`** | **Paddle Tip (Dit / Straight Key)** | `INPUT_PULLUP`, active-LOW to GND | Wired to Tip of the 3.5mm TRS Paddle/Straight-Key Input Jack (`J4`). In Straight mode, Tip or Ring keys directly. |
| **`GPIO6`** | **Paddle Ring (Dah)** | `INPUT_PULLUP`, active-LOW to GND | Wired to Ring of the 3.5mm TRS Paddle Input Jack (`J4`). Swappable with Tip via `\x01SWAP:1` or Settings. |
| **`GPIO7`** | **Physical Mode Tactile Button** | `INPUT_PULLUP`, active-LOW momentary switch to GND | Debounced press cycles operating modes **`1 -> 2 -> 3 -> 1`**, saves to ESP32-S3 NVS flash, and flashes `GPIO8` status LED. |
| **`GPIO8`** | **Status / Keying LED** | `OUTPUT` -> `330 Ω` -> LED -> GND | Mirrors active key-down pulses and blinks **1× / 2× / 3×** on boot or mode change to show active mode. |
| **`GPIO9`** | **Local Sidetone Buzzer (Optional)** | `OUTPUT` PWM (`tone()`) -> Piezo transducer | Optional local sidetone (`700 Hz` default) for standalone phone/web/mobile practice. Toggled via `\x01BUZZER:1` / Settings and saved in NVS. |

---

## 3. RX Audio Isolation Interface (`EI14 600:600` + `10:1` Pad -> `CM108`)

To feed speaker-level audio from the **YouKits HB-1B Mk3** `PHONE` jack cleanly into the **CM108** USB sound module without ground-loop hum or ADC clipping:

```text
HB-1B PHONE Tip ──[ FB1 ]──[ R2: 10 kΩ ]──┬── Primary (+) [ EI14 600:600 ] Secondary (+) ──[ C2: 10 µF ]──► CM108 MIC/LINE IN
                                          │
                                     [ R3: 1 kΩ ]
                                          │
HB-1B PHONE Sleeve ───────────────────────┴── Primary (-) [ EI14 600:600 ] Secondary (-) ─────────────────► CM108 AGND
```

- **10:1 Voltage Attenuator Pad (`10 kΩ` series / `1 kΩ` shunt):** Drops `~2 Vpp` speaker output by `-20.8 dB` (`~180 mVpp`) to match the CM108 input headroom cleanly.
- **`EI14 600Ω:600Ω` 1:1 Audio Isolation Transformer:** Breaks DC ground loops between the computer/phone USB supply and the transceiver chassis, eliminating USB switching noise on the waterfall.
- **HF RF Protection:** Place `10 nF` NP0/C0G bypass capacitor (`C1`) and `120 Ω @ 100 MHz` ferrite bead (`FB1`) across the HB-1B `KEY` jack Tip/Sleeve so nearby QRP antenna RF never latches the optocoupler.

---

## 4. Quick-Reference Mode Switch & LED Status Table

Press the physical **Mode Button (`GPIO7`)** anytime—or switch from **KiloCW → Settings → Keyer → Keyer Hub Hardware**—to switch between modes. The active mode persists in **ESP32-S3 NVS flash** across reboots.

| Mode | LED Blinks (`GPIO8`) | Serial / USB Profile | Target Platforms & Apps | Paddle / Rig Behavior |
|---|---|---|---|---|
| **Mode 1** | **1 Blink** | **KiloCW Native Serial + Audio Hub** (`USBCDC 115200 8N1`) | **KiloCW** (macOS, Linux, Windows) | Full `\x01ID?` handshake, host text TX (`\x02<char>`), `<250 µs` abort (`0x18`), optocoupler rig keying (`GPIO4`), **and** onboard Iambic A/B/Ultimatic/Straight paddle keying echoed back as **`\x03<char>`** straight into KiloCW's TX chat bubbles & ADIF `<NOTES>`. |
| **Mode 2** | **2 Blinks** | **Universal USB Boot-Keyboard HID** (`USBHIDKeyboard`, `<100 mA`) | **Web:** VBand (`hamradio.solutions/vband`), Vail (`vail.woozle.org`), MorseChat (`morse.halb.it`), Morse Me Please (`morsemeplease.com`), Ham Radio Duo CW Bot (`cw-bot.hamradioduo.com`), OpenShack CW Chat<br>**Mobile (iOS/iPadOS/Android):** Dong Digital `Morse Chat`, `MorseKeyer`, `CW Studio` | Keys standard USB HID keystrokes directly from `GPIO5`/`GPIO6` with **zero drivers**:<br>• `VBAND_CTRL` / `VAIL_RAW`: Left Ctrl (Tip) & Right Ctrl (Ring)<br>• `VBAND_BRACKET`: `[` (Tip) & `]` (Ring)<br>• `VAIL_IAMBIC`: Onboard Iambic A/B -> Left Ctrl<br>• `SINGLE_SPACE` / `SINGLE_PERIOD` / `SINGLE_ENTER`: Straight or onboard Iambic -> Space / `.` / Enter<br>*(Rig optocoupler `GPIO4` stays safely key-up.)* |
| **Mode 3** | **3 Blinks** | **K3NG / K1EL Winkeyer2 Emulation** (`USBCDC` binary protocol) | **CWCom / MorseKOB**, **N1MM+**, **Fldigi**, **SkookumLogger**, standard Winkeyer2 loggers | Responds to WK2 Admin Host Open (`0x00 0x02` -> `0x17`), Speed (`0x02 <wpm>`), Clear Buffer (`0x0A`), Key Immediate (`0x0B`), Mode Register (`0x0E`), ASCII TX stream, and `0xC0`/`0xC4` status bytes while driving `GPIO4` optocoupler. Still accepts `\x01MODE:KILOCW\n` to switch back. |

---

## 5. USB CDC Control Protocol (`115200 8N1`)

All control commands are framed with `SOH` (`0x01`) and newline (`\n`) and work in Mode 1 and Mode 2 (and as an escape command in Mode 3):

| Direction | Frame | Description |
|---|---|---|
| Host → Keyer | `\x01ID?\n` | Returns `KILOCW_KEYER_V1:HB1B\n` |
| Host → Keyer | `\x01PING\n` | Watchdog liveness probe; returns `PONG\n` |
| Host → Keyer | `\x01STATUS?\n` | Returns `STATUS:MODE=...;HID=...;PADDLE=...;SWAP=...;WPM=...;TONE=...` |
| Host → Keyer | `\x01WPM:<5-60>\n` | Sets character keying speed (`5`–`60` WPM) and persists to NVS |
| Host → Keyer | `\x01MODE:<id>\n` | Switches mode & persists to NVS: `KILOCW`, `HID`, `WINKEY`, `HID_VBAND_CTRL`, `HID_VBAND_BRACKET`, `HID_VAIL_RAW`, `HID_VAIL_IAMBIC`, `HID_SINGLE_SPACE`, `HID_SINGLE_PERIOD`, `HID_SINGLE_ENTER` |
| Host → Keyer | `\x01HID:<profile>\n` | Sets Mode 2 HID profile (`VBAND_CTRL`, `VBAND_BRACKET`, `VAIL_RAW`, `VAIL_IAMBIC`, `SINGLE_SPACE`, `SINGLE_PERIOD`, `SINGLE_ENTER`) and saves NVS |
| Host → Keyer | `\x01PADDLE:<mode>\n` | Sets onboard paddle mode (`STRAIGHT`, `IAMBIC_A`, `IAMBIC_B`, `ULTIMATIC`) and saves NVS |
| Host → Keyer | `\x01SWAP:<0\|1>\n` | `0` = Normal (`Tip=Dit, Ring=Dah`), `1` = Reverse (`Tip=Dah, Ring=Dit`), saved to NVS |
| Host → Keyer | `\x01BUZZER:<0\|1>\n` | Enables/disables optional local piezo buzzer (`GPIO9`) and saves NVS |
| Host → Keyer | `\x01TONE:<200-1200>\n` | Sets local sidetone buzzer pitch in Hz (`0`/`1` also toggles buzzer) |
| Host → Keyer | `\x02<char>` or ASCII | Enqueues character into 512-byte TX ring buffer (Mode 1) |
| Host → Keyer | `0x18` (CAN) or `0x1B` (ESC) | **Instant `<250 µs` hardware abort**: flushes ring buffer, releases `GPIO4` & HID keys |
| Keyer → Host | `\x02<char>` | Live host-TX character completion echo |
| Keyer → Host | `\x03<char>` | **Live hand-keyed physical paddle/straight-key decoded echo** (streams into KiloCW TX chat bubbles & ADIF `<NOTES>`) |

---

## 6. Flashing Firmware (Automated)

Connect the **Seeed Studio XIAO ESP32-S3** over USB-C and run the interactive installer for your OS:

- **macOS:** `./scripts/install-macos.sh` → choose **`[2]` Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)**
- **Linux:** `./scripts/install-linux.sh` → choose **`[2]` Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)**
- **Windows:** `.\scripts\install-windows.ps1` → choose **`[2]` Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)**

The script automatically detects the Espressif ESP32-S3 (`VID 0x303A`), installs `arduino-cli` + `esp32:esp32` if needed, and compiles with TinyUSB composite mode enabled (`esp32:esp32:XIAO_ESP32S3:USBMode=default,CDCOnBoot=cdc`).

See [`BOM.csv`](BOM.csv) for the complete Bill of Materials and [`firmware/kilocw_keyer.ino`](firmware/kilocw_keyer.ino) for the GPL-3.0-or-later firmware source.
