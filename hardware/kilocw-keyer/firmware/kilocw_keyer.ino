//---------------------------------------------
// @file: hardware/kilocw-keyer/firmware/kilocw_keyer.ino
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: ESP32-S3 USB CDC hardware-timed CW keyer firmware with sub-millisecond abort and optocoupler keying.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)
//
// KiloCW Keyer Hub — ESP32-S3 USB CDC + Hardware-Timed CW Keyer Firmware
// Target Board: Seeed Studio XIAO ESP32-S3 (USBMode=hwcdc or TinyUSB CDC)
// Transceiver:  YouKits HB-1B Mk3 (active-low Tip-to-Sleeve straight key via 4N35/LTV-817 optocoupler)
//
// Serial Protocol (115200 8N1 over USB CDC):
//   \x01ID?\n       -> KILOCW_KEYER_V1:HB1B\n   (Hardware handshake & identity query)
//   \x01WPM:<n>\n   -> Sets hardware CW timing speed (5-45 WPM, PARIS standard)
//   \x01PING\n      -> PONG\n                    (Host watchdog keep-alive)
//   \x01ABORT\n     -> Halts keying & clears TX ring buffer
//   0x18 / 0x1B     -> Immediate single-byte hardware abort (< 250 us key-up & flush)
//   K1\n / K0\n     -> Direct host-timed straight-key down / key up
//   X\n             -> Alternate line-oriented abort command
//   ASCII text      -> Hardware-timed CW transmission; echoes \x02<char> as each char finishes

#include <Arduino.h>

// Include TinyUSB stack header when building in software USB-OTG mode (ARDUINO_USB_MODE == 0)
#if ARDUINO_USB_MODE == 0
#include "USB.h"
#endif

// -----------------------------------------------------------------------------
// Hardware Pinout (Seeed Studio XIAO ESP32-S3)
// -----------------------------------------------------------------------------
/// Optocoupler drive pin: GPIO3 (D2) -> 330 ohm resistor -> 4N35/LTV-817 LED anode (active-HIGH key-down).
static constexpr uint8_t PIN_KEY_OUT = D2;          // GPIO3 -> 330R -> 4N35/LTV-817 Optocoupler LED
/// Onboard amber status LED mirroring key-down state (active-LOW on XIAO ESP32-S3).
static constexpr uint8_t PIN_STATUS_LED = LED_BUILTIN;

// -----------------------------------------------------------------------------
// Serial Framing & Timing Constants
// -----------------------------------------------------------------------------
static constexpr uint8_t CTRL_PREFIX = 0x01;  ///< SOH byte introducing a `\x01CMD\n` control frame.
static constexpr uint8_t ECHO_PREFIX = 0x02;  ///< STX byte prefixing each `\x02<char>` TX progress echo.
static constexpr uint8_t ABORT_CAN   = 0x18;  ///< ASCII CAN byte triggering immediate hardware key-up/abort.
static constexpr uint8_t ABORT_ESC   = 0x1B;  ///< ASCII ESC byte triggering immediate hardware key-up/abort.

static constexpr int MIN_WPM = 5;             ///< Minimum accepted PARIS CW speed (5 WPM).
static constexpr int MAX_WPM = 45;            ///< Maximum accepted PARIS CW speed (45 WPM).
static constexpr size_t TX_RING_CAP = 512;    ///< Capacity (in bytes) of the lock-free TX character ring buffer.

// -----------------------------------------------------------------------------
// Hardware Morse State Machine & TX Ring Buffer State
// -----------------------------------------------------------------------------
static char txRing[TX_RING_CAP];              ///< Circular FIFO storing queued ASCII characters awaiting CW keying.
static volatile size_t txHead = 0;            ///< Ring buffer write index (advanced on serial enqueue).
static volatile size_t txTail = 0;            ///< Ring buffer read index (advanced when keyer dequeues next char).

static int currentWpm = 20;                   ///< Active CW keying speed in WPM (default 20 WPM = 60 ms dit).
static bool manualKeyDown = false;            ///< True while host holds the key closed via `K1\n`.
static bool hwKeyingActive = false;           ///< True while hardware state machine is actively keying a char or space.
static char activeChar = '\0';                ///< Uppercase ASCII character currently being transmitted (for echo).
static const char* activePattern = nullptr;   ///< Pointer into MORSE_TABLE for the active character's dit/dah string.
static size_t activeElemIdx = 0;              ///< Index of the current dit ('.') or dah ('-') element in activePattern.
static bool inMark = false;                   ///< True during a key-down mark (dit/dah); false during spaces.
static bool inCharGap = false;                ///< True during the trailing 3-dit inter-char gap (or 4-dit word extension).
static uint32_t nextEventMicros = 0;          ///< `micros()` timestamp at which the current timed element/space expires.

// -----------------------------------------------------------------------------
// Serial Line Accumulators
// -----------------------------------------------------------------------------
static char ctrlBuf[64];                      ///< Accumulator for `\x01...` control command payloads.
static size_t ctrlLen = 0;                    ///< Number of bytes currently buffered in ctrlBuf.
static bool readingCtrlFrame = false;         ///< True after receiving CTRL_PREFIX until newline terminates the frame.
static char rawCmdBuf[8];                     ///< Short lookahead buffer for disambiguating `K1\n`, `K0\n`, and `X\n`.
static size_t rawCmdLen = 0;                  ///< Number of bytes currently buffered in rawCmdBuf.

/// @struct MorsePair
/// @brief Maps a single uppercase ASCII character to its International Morse dit/dah sequence.
struct MorsePair {
    char ch;           ///< Uppercase ASCII character key.
    const char* code;  ///< Null-terminated string of '.' (1-dit) and '-' (3-dit) elements.
};

/// @brief Lookup table of ITU International Morse Code definitions (A-Z, 0-9, and common prosigns/punctuation).
static const MorsePair MORSE_TABLE[] = {
    {'A', ".-"},     {'B', "-..."},   {'C', "-.-."},   {'D', "-.."},
    {'E', "."},      {'F', "..-."},   {'G', "--."},    {'H', "...."},
    {'I', ".."},     {'J', ".---"},   {'K', "-.-"},    {'L', ".-.."},
    {'M', "--"},     {'N', "-."},     {'O', "---"},    {'P', ".--."},
    {'Q', "--.-"},   {'R', ".-."},    {'S', "..."},    {'T', "-"},
    {'U', "..-"},    {'V', "...-"},   {'W', ".--"},    {'X', "-..-"},
    {'Y', "-.--"},   {'Z', "--.."},
    {'0', "-----"},  {'1', ".----"},  {'2', "..---"},  {'3', "...--"},
    {'4', "....-"},  {'5', "....."},  {'6', "-...."},  {'7', "--..."},
    {'8', "---.."},  {'9', "----."},
    {'/', "-..-."},  {'?', "..--.."}, {'.', ".-.-.-"}, {',', "--..--"},
    {'-', "-....-"}, {'=', "-...-"},  {'+', ".-.-."},  {'@', ".--.-."},
};

/// @brief Drives the physical optocoupler key line and onboard visual status LED simultaneously.
/// @param down True for key-DOWN (optocoupler LED energized, rig keyed); false for key-UP (open circuit).
static inline void setHardwareKey(bool down) {
    digitalWrite(PIN_KEY_OUT, down ? HIGH : LOW);
    // XIAO ESP32-S3 built-in LED is active-LOW
    digitalWrite(PIN_STATUS_LED, down ? LOW : HIGH);
}

/// @brief Computes the duration of one Morse dit unit in microseconds using the PARIS formula.
/// @details PARIS standard defines 50 dit units per word: `T_dit = 1,200,000 us / WPM`.
/// @return Single dit duration in microseconds.
static inline uint32_t ditMicros() {
    return static_cast<uint32_t>(1200000UL / static_cast<unsigned long>(currentWpm));
}

/// @brief Looks up the Morse dit/dah pattern for an ASCII character (case-insensitive).
/// @param c Input ASCII character (lowercase letters are folded to uppercase).
/// @return Pointer to the null-terminated Morse string, or nullptr if unsupported.
static const char* lookupMorse(char c) {
    // Normalize lowercase ASCII a-z to uppercase A-Z
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    // Linear scan over the compact 44-entry table
    for (const auto& entry : MORSE_TABLE) {
        if (entry.ch == c) {
            return entry.code;
        }
    }
    return nullptr;
}

/// @brief Pushes a single character onto the TX ring buffer if space is available.
/// @param c ASCII character to queue for hardware-timed CW transmission.
/// @note Drops the byte silently when the ring buffer is full (next == txTail) to avoid overwriting unread data.
static void enqueueTxChar(char c) {
    const size_t next = (txHead + 1) % TX_RING_CAP;
    if (next != txTail) {
        txRing[txHead] = c;
        txHead = next;
    }
}

/// @brief Pops the oldest queued character from the TX ring buffer.
/// @param[out] out Destination reference receiving the dequeued character on success.
/// @return True if a character was dequeued; false if the ring buffer is empty.
static bool dequeueTxChar(char& out) {
    if (txTail == txHead) {
        return false;
    }
    out = txRing[txTail];
    txTail = (txTail + 1) % TX_RING_CAP;
    return true;
}

/// @brief Sends a 2-byte live transmission progress echo (`\x02<char>`) back to the host over USB CDC.
/// @param c Uppercase character (or space) whose CW timing + inter-character gap has just completed.
static void emitProgressEcho(char c) {
    uint8_t frame[2] = {ECHO_PREFIX, static_cast<uint8_t>(c)};
    Serial.write(frame, sizeof(frame));
}

/// @brief Immediate hardware abort: forces optocoupler key-UP and clears all TX/parser state in < 50 us.
///
/// Invoked upon receiving single-byte `ABORT_CAN` (0x18), `ABORT_ESC` (0x1B), `\x01ABORT\n`,
/// or `X\n` so the transceiver is unkeyed instantaneously without waiting for queued elements.
static void immediateHardwareAbort() {
    setHardwareKey(false);
    manualKeyDown = false;
    hwKeyingActive = false;
    activeChar = '\0';
    activePattern = nullptr;
    activeElemIdx = 0;
    inMark = false;
    inCharGap = false;
    // Flush TX ring buffer by resetting head and tail indices
    txHead = 0;
    txTail = 0;
    // Abandon any partially accumulated control or raw-key frames
    readingCtrlFrame = false;
    ctrlLen = 0;
    rawCmdLen = 0;
}

/// @brief Dispatches a completed `\x01<CMD>\n` control command received from the host.
/// @param cmd Null-terminated command payload (without leading 0x01 or trailing CR/LF).
static void handleControlCommand(const char* cmd) {
    if (strcmp(cmd, "ID?") == 0) {
        // Respond with the proprietary KiloCW firmware identification banner
        Serial.print("KILOCW_KEYER_V1:HB1B\n");
    } else if (strcmp(cmd, "PING") == 0) {
        // Respond to host health-check ping
        Serial.print("PONG\n");
    } else if (strcmp(cmd, "ABORT") == 0) {
        // Halt active keying and flush ring buffer
        immediateHardwareAbort();
    } else if (strncmp(cmd, "WPM:", 4) == 0) {
        // Parse and range-check requested PARIS WPM speed before updating timing
        const int parsed = atoi(cmd + 4);
        if (parsed >= MIN_WPM && parsed <= MAX_WPM) {
            currentWpm = parsed;
        }
    }
}

/// @brief Drains all currently available USB CDC serial bytes and feeds the protocol parser.
///
/// Priority order per byte:
/// 1. Single-byte hardware abort (`0x18` CAN / `0x1B` ESC) — preempts everything immediately.
/// 2. Control frame prefix (`0x01`) and payload accumulation up to CR/LF.
/// 3. Direct host-timed straight-key line commands (`K1\n`, `K0\n`, `X\n`).
/// 4. Arbitrary ASCII text enqueued into `txRing` for hardware-timed Morse generation.
static void pollSerialInput() {
    while (Serial.available() > 0) {
        const int raw = Serial.read();
        if (raw < 0) {
            break;
        }
        const uint8_t b = static_cast<uint8_t>(raw);

        // Highest priority: immediate single-byte hardware abort (0x18 CAN or 0x1B ESC)
        if (b == ABORT_CAN || b == ABORT_ESC) {
            immediateHardwareAbort();
            continue;
        }

        // Control frame prefix (\x01 ... \n): begin capturing a framed control command
        if (b == CTRL_PREFIX) {
            readingCtrlFrame = true;
            ctrlLen = 0;
            rawCmdLen = 0;
            continue;
        }

        // Accumulate bytes belonging to an active \x01 control frame until CR or LF
        if (readingCtrlFrame) {
            if (b == '\n' || b == '\r') {
                ctrlBuf[ctrlLen] = '\0';
                readingCtrlFrame = false;
                if (ctrlLen > 0) {
                    handleControlCommand(ctrlBuf);
                }
                ctrlLen = 0;
            } else if (ctrlLen + 1 < sizeof(ctrlBuf)) {
                ctrlBuf[ctrlLen++] = static_cast<char>(b);
            }
            continue;
        }

        // Support direct host-timed straight-key commands ("K1\n", "K0\n", "X\n")
        if (b == '\n' || b == '\r') {
            rawCmdBuf[rawCmdLen] = '\0';
            if (strcmp(rawCmdBuf, "K1") == 0) {
                // Enter manual key-DOWN override (suspends autonomous CW state machine)
                hwKeyingActive = false;
                manualKeyDown = true;
                setHardwareKey(true);
            } else if (strcmp(rawCmdBuf, "K0") == 0) {
                // Release manual straight-key override
                manualKeyDown = false;
                setHardwareKey(false);
            } else if (strcmp(rawCmdBuf, "X") == 0) {
                // Line-oriented abort shortcut
                immediateHardwareAbort();
            } else {
                // Any other short line (e.g. "K\n") is not a raw command: queue it for CW keying
                for (size_t i = 0; i < rawCmdLen; ++i) {
                    enqueueTxChar(rawCmdBuf[i]);
                }
            }
            rawCmdLen = 0;
            continue;
        }

        // Lookahead state machine for distinguishing "K1\n"/"K0\n"/"X\n" from ordinary CW text
        if (rawCmdLen == 0 && (b == 'K' || b == 'X')) {
            // Hold potential command prefix until we see '0'/'1' or newline
            rawCmdBuf[rawCmdLen++] = static_cast<char>(b);
        } else if (rawCmdLen > 0 && rawCmdLen + 1 < sizeof(rawCmdBuf) &&
                   (b == '0' || b == '1')) {
            // Second byte matches K0/K1 pattern; wait for terminating newline
            rawCmdBuf[rawCmdLen++] = static_cast<char>(b);
        } else {
            // Byte breaks the raw-command pattern: flush held prefix chars and enqueue current byte
            for (size_t i = 0; i < rawCmdLen; ++i) {
                enqueueTxChar(rawCmdBuf[i]);
            }
            rawCmdLen = 0;
            enqueueTxChar(static_cast<char>(b));
        }
    }
}

/// @brief Non-blocking microsecond-timed Morse keying state machine invoked every `loop()` pass.
///
/// State transitions:
/// - **Manual override** (`manualKeyDown == true`): yields immediately without touching key output.
/// - **Idle** (`!hwKeyingActive`): dequeues the next character from `txRing`:
///   - Space `' '` schedules a 4-dit extension (combined with previous 3-dit char gap = 7-dit word space).
///   - Valid Morse char keys DOWN for element 0 (`1 * dit` for '.', `3 * dit` for '-').
///   - Unrecognized char is silently skipped.
/// - **Active element wait**: compares `now - nextEventMicros` using signed 32-bit wrap-safe arithmetic.
/// - **End of inter-char / word gap** (`inCharGap`): emits `\x02<char>` progress echo and returns to Idle.
/// - **End of mark** (`inMark`): keys UP, advances `activeElemIdx`, and schedules either a 1-dit
///   intra-character space (more elements remain) or a 3-dit inter-character gap (character complete).
/// - **End of intra-char space** (`!inMark && !inCharGap`): keys DOWN for the next dit/dah element.
static void stepHardwareKeyer() {
    // Do not interfere while host is directly controlling the straight-key line via K1/K0
    if (manualKeyDown) {
        return;
    }

    const uint32_t now = micros();

    // State 1: Idle — dequeue the next pending ASCII character if available
    if (!hwKeyingActive) {
        char nextCh = '\0';
        if (!dequeueTxChar(nextCh)) {
            return;
        }

        // Handle word space: 4 extra dits beyond previous 3-dit char gap = 7-dit standard word space
        if (nextCh == ' ') {
            hwKeyingActive = true;
            activeChar = ' ';
            activePattern = nullptr;
            inMark = false;
            inCharGap = true;
            setHardwareKey(false);
            nextEventMicros = now + (4UL * ditMicros());
            return;
        }

        // Resolve Morse pattern; ignore characters not present in MORSE_TABLE
        const char* pat = lookupMorse(nextCh);
        if (pat == nullptr) {
            return;
        }

        // Begin keying the first dit/dah element of the dequeued character
        hwKeyingActive = true;
        activeChar = (nextCh >= 'a' && nextCh <= 'z') ? static_cast<char>(nextCh - 'a' + 'A') : nextCh;
        activePattern = pat;
        activeElemIdx = 0;
        inMark = true;
        inCharGap = false;
        setHardwareKey(true);
        const uint32_t dur = (activePattern[0] == '-') ? (3UL * ditMicros()) : ditMicros();
        nextEventMicros = now + dur;
        return;
    }

    // State 2: Active wait — remain in current state until target microsecond deadline expires
    // (cast to signed int32_t handles 32-bit micros() rollover every ~71.6 minutes safely)
    if (static_cast<int32_t>(now - nextEventMicros) < 0) {
        return;
    }

    // State 3: Inter-character gap (or word-space extension) elapsed -> echo char & return to Idle
    if (inCharGap) {
        // Character + inter-character gap complete -> emit live \x02<char> progress echo
        if (activeChar != '\0') {
            emitProgressEcho(activeChar);
        }
        hwKeyingActive = false;
        activeChar = '\0';
        activePattern = nullptr;
        inCharGap = false;
        return;
    }

    // State 4: Mark (dit/dah) elapsed -> transition to key-UP intra-character or inter-character space
    if (inMark) {
        // End of dit/dah mark -> key UP
        setHardwareKey(false);
        inMark = false;
        ++activeElemIdx;

        if (activePattern != nullptr && activePattern[activeElemIdx] != '\0') {
            // More elements remain in this character: schedule 1-dit intra-character space
            nextEventMicros = now + ditMicros();
        } else {
            // Final element finished: enter 3-dit inter-character gap before echoing completion
            inCharGap = true;
            nextEventMicros = now + (3UL * ditMicros());
        }
    } else {
        // State 5: Intra-character 1-dit space elapsed -> key DOWN for the next dit/dah element
        inMark = true;
        setHardwareKey(true);
        const uint32_t dur = (activePattern[activeElemIdx] == '-') ? (3UL * ditMicros()) : ditMicros();
        nextEventMicros = now + dur;
    }
}

/// @brief Arduino initialization entrypoint executed once on ESP32-S3 boot/reset.
///
/// Configures the optocoupler output and status LED pins safely in the key-UP state,
/// sets custom TinyUSB product/manufacturer descriptors when `ARDUINO_USB_MODE == 0`,
/// and initializes the 115200 baud USB CDC serial interface.
void setup() {
    pinMode(PIN_KEY_OUT, OUTPUT);
    pinMode(PIN_STATUS_LED, OUTPUT);
    // Guarantee the transceiver starts unkeyed immediately upon power-up
    setHardwareKey(false);

#if ARDUINO_USB_MODE == 0
    // Advertise recognizable USB descriptor strings for host auto-detection on macOS/Linux
    USB.productName("KiloCW Keyer Hub");
    USB.manufacturerName("KD8UFZ Labs");
    USB.begin();
#endif

    Serial.begin(115200);
}

/// @brief Main Arduino polling loop executed continuously at maximum MCU frequency.
///
/// Polls incoming USB CDC bytes first so single-byte abort commands (`0x18`/`0x1B`) are
/// serviced immediately before advancing the microsecond-timed CW keyer state machine.
void loop() {
    pollSerialInput();
    stepHardwareKeyer();
}
