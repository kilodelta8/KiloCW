<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 John Durham (KD8UFZ) -->

# KiloCW Keyer Hub — Hardware Build Plan & Wiring Guide (YouKits HB-1B Mk3)

The **KiloCW Keyer Hub** is a single-cable, galvanically isolated USB-C CW Keyer and RX Audio interface engineered for portable QRP transceivers such as the **YouKits HB-1B Mk3**. One USB-C cable connects to your Mac or Linux computer, while two 3.5 mm TRS cables connect to your transceiver's **PHONE (RX Audio)** and **KEY (Straight Key)** jacks with zero ground loops.

---

## System Architecture

```text
                                 ┌─────────────────────────────────────────────────┐
                                 │            KiloCW Keyer Hub (USB-C)             │
                                 │                                                 │
                   ┌─────────────┤  USB 2.0 Hub IC (USB2422 / FE1.1s)              │
   Host Computer   │  Single     │    ├─ Port 1 ──► Seeed XIAO ESP32-S3 (CDC)      │
   (macOS / Linux) ◄── USB-C ────┤    │               └─ GPIO D2 ─► R1 (330Ω)      │
   Running KiloCW  │  Cable      │    │                  └─► 4N35 / LTV-817 Opto   │
                   │             │    │                       ├─ C ──► KEY TIP     │──► HB-1B KEY Jack
                   │             │    │                       ├─ E ──► KEY SLEEVE  │    (3.5mm TRS:
                   │             │    │                       └─ RING = OPEN (NC!) │     Tip/Sleeve ONLY)
                   │             │    │                                            │
                   │             │    └─ Port 2 ──► TI PCM2902C / CM108B Codec     │
                   │             │                    ◄── 10µF ◄── Bourns 600:600  │
                   │             │                                 Isolation Xfmr  │
                   │             │                                 ◄── 20 dB Pad   │◄── HB-1B PHONE Jack
                   └─────────────┤                                 (10kΩ / 1kΩ)    │    (3.5mm TRS M-M)
                                 └─────────────────────────────────────────────────┘
```

---

## Key Design Details

### 1. USB Hub & Unified Single-Cable Enumeration
- **Hub Controller:** Microchip **USB2422** (2-port, ultra-low quiescent current) or Terminus **FE1.1s** (4-port, easy hand-solder SSOP-28).
- **Port 1 (Control & Keying):** **Seeed Studio XIAO ESP32-S3** running `firmware/kilocw_keyer.ino`, enumerating with custom USB descriptors (`"KiloCW Keyer Hub"`, `"KD8UFZ Labs"`).
- **Port 2 (RX Audio):** **TI PCM2902C** (or **C-Media CM108B**) USB audio codec receiving isolated transceiver audio via the unit's female 3.5 mm TRS audio-in jack.
- KiloCW automatically recognizes the KiloCW Keyer Hub on hot-plug (Priority 1), verifies the `\x01ID?\n` -> `KILOCW_KEYER_V1:HB1B` handshake, unlocks Text TX (`Ctrl+I` / `Cmd+I`), and binds the hub's audio codec automatically.

### 2. YouKits HB-1B Mk3 Straight-Key Output (Galvanically Isolated)
- **Optocoupler:** **4N35** (DIP-6) or **LTV-817** (DIP-4 / SMD-4) driven by XIAO ESP32-S3 `D2` (`GPIO3`) through `R1 = 330 Ω` (`~6 mA` LED forward current at `3.3 V`).
- **Active-Low Tip-to-Sleeve Wiring (CRITICAL):**
  - **3.5 mm TRS Tip** -> Optocoupler Collector (`Pin 5` on 4N35 / `Pin 4` on LTV-817)
  - **3.5 mm TRS Sleeve (GND)** -> Optocoupler Emitter (`Pin 4` on 4N35 / `Pin 3` on LTV-817)
  - **3.5 mm TRS Ring** -> **OPEN / NOT CONNECTED (NC)**
  - > **Why Ring must stay NC:** Grounding or bridging Ring on the HB-1B Mk3 engages its internal iambic paddle logic. Keeping Ring strictly open guarantees clean straight-key active-low Tip-to-Sleeve keying.
- **RF Immunity:** Place a `0.01 µF` (`10 nF`) ceramic NP0/C0G bypass capacitor (`C1`) directly across Tip and Sleeve at the jack, plus an optional ferrite bead (`FB1`) in series with Tip to prevent HF RF feedback from latching the optocoupler.

### 3. Isolated RX Audio Input & 20 dB Speaker-to-Line Attenuator Pad
The HB-1B Mk3 `PHONE` output is a headphone/speaker-level drive (~0.5–1.5 Vrms). Feeding it directly into a USB codec mic/line input causes clipping and ground-loop hum. Use a 20 dB L-pad ahead of a 1:1 600 Ω isolation transformer:

```text
  HB-1B PHONE Jack (3.5mm TRS Female on Hub)
   Tip (Audio) ──┬──[ R2: 10 kΩ ]──┬──► Primary (+)  ┌──────────────┐  Secondary (+) ──[ C2: 10µF ]──► PCM2902C VINL
                 │                 │                 │    Bourns    │
  Ring (NC/Mono) │              [ R3: 1 kΩ ]         │ LM-NP-1001-  │
                 │                 │                 │     B1L      │
  Sleeve (GND) ──┴─────────────────┴──► Primary (-)  │  600Ω : 600Ω │  Secondary (-) ───────────────► Codec AGND
                                                     └──────────────┘
```

- **Attenuation:** `20 * log10(1 kΩ / (10 kΩ + 1 kΩ)) = -20.8 dB`, giving clean headroom on the KiloCW vertical waterfall level strip (`-18 dBFS` to `-6 dBFS`) with zero ADC clipping.
- **Galvanic Isolation:** The **Bourns LM-NP-1001-B1L** (`600 Ω : 600 Ω`, 1:1) transformer completely breaks DC ground continuity between the computer USB ground and transceiver RF ground.

---

## Pin-by-Pin Netlist Summary

| Net | From | To | Component / Note |
|---|---|---|---|
| `USB_VBUS` | USB-C Receptacle `VBUS` | Hub `VDD5`, XIAO `5V`, PCM2902C `VBUS` | 5 V bus powered (<150 mA total) |
| `USB_DP/DM` | USB-C `D+/D-` | Hub Upstream `DP0/DM0` | 90 Ω differential pair |
| `HUB_P1_DP/DM` | Hub Downstream Port 1 | XIAO ESP32-S3 `D+/D-` | Control CDC interface |
| `HUB_P2_DP/DM` | Hub Downstream Port 2 | PCM2902C `D+/D-` (or CM108B) | RX Audio interface |
| `KEY_DRV` | XIAO `D2` (`GPIO3`) | `R1` (`330 Ω`) -> Opto Anode | Active-HIGH drives opto LED |
| `KEY_LED_K` | Opto Cathode | XIAO `GND` | Digital ground side |
| `KEY_TIP` | Opto Collector | `J2` 3.5mm TRS **Tip** | Through `FB1`; `C1 = 10nF` to Sleeve |
| `KEY_RING` | — | `J2` 3.5mm TRS **Ring** | **OPEN / NC** |
| `KEY_SLV` | Opto Emitter | `J2` 3.5mm TRS **Sleeve** | Radio-side isolated ground |
| `RX_PAD_IN` | `J3` 3.5mm TRS **Tip** | `R2` (`10 kΩ`) -> `T1` Pri `+` | Male-to-male TRS from HB-1B PHONE |
| `RX_PAD_SHUNT` | `T1` Pri `+` | `R3` (`1 kΩ`) -> `J3` **Sleeve** / `T1` Pri `-` | -20.8 dB speaker-to-line pad |
| `RX_ISO_OUT` | `T1` Sec `+` | `C2` (`10 µF`) -> Codec `VINL` | Isolated line-level CW audio |

---

## Serial Control Protocol (115200 8N1)

| Direction | Frame | Behavior |
|---|---|---|
| Host -> Keyer | `\x01ID?\n` | Returns `KILOCW_KEYER_V1:HB1B\n` |
| Host -> Keyer | `\x01WPM:<n>\n` | Sets hardware Morse speed (`5`–`45` WPM) |
| Host -> Keyer | `\x01PING\n` | Returns `PONG\n` (self-healing watchdog heartbeat) |
| Host -> Keyer | `\x01ABORT\n` | Halts keying and clears TX buffer |
| Host -> Keyer | `0x18` (`CAN`) or `0x1B` (`ESC`) | **Immediate single-byte hardware abort** (< 250 µs key-up + flush) |
| Host -> Keyer | `K1\n` / `K0\n` | Direct straight-key down / key up (host-timed keying mode) |
| Host -> Keyer | Plain ASCII text + `\n` | Hardware-timed Morse transmission at active WPM |
| Keyer -> Host | `\x02<char>` | Live character progress echo emitted as each character finishes keying |

---

## Flashing the Firmware

Run the KiloCW automated installer script and select **`[2] Flash Proprietary KiloCW Keyer Firmware (ESP32-S3)`** (or **`[3] Both`**):

```bash
./scripts/install-macos.sh   # macOS
./scripts/install-linux.sh   # Linux (Ubuntu/Debian)
```

The script automatically detects the connected ESP32-S3 (`VID 0x303A`), installs `arduino-cli` and the `esp32:esp32` board package if missing, compiles [firmware/kilocw_keyer.ino](firmware/kilocw_keyer.ino), and flashes the XIAO ESP32-S3 over USB-C.
