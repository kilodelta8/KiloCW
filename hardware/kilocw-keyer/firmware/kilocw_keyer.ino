// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)
//
// KiloCW Keyer Hub — ESP32-S3 USB CDC + Hardware-Timed CW Keyer Firmware
// Target Board: Seeed Studio XIAO ESP32-S3 (USBMode=hwcdc or TinyUSB CDC)
// Transceiver:  YouKits HB-1B Mk3 (active-low Tip-to-Sleeve straight key via 4N35/LTV-817 optocoupler)
//
// Protocol (115200 8N1):
//   \x01ID?\n       -> KILOCW_KEYER_V1:HB1B\n
//   \x01WPM:<n>\n   -> Sets hardware CW timing speed (5-45 WPM)
//   \x01PING\n      -> PONG\n
//   \x01ABORT\n     -> Halts keying & clears TX ring buffer
//   0x18 / 0x1B     -> Immediate single-byte hardware abort (< 250 us key-up & flush)
//   K1\n / K0\n     -> Direct host-timed straight-key down / key up
//   ASCII text      -> Hardware-timed CW transmission; echoes \x02<char> as each char finishes

#include <Arduino.h>

#if ARDUINO_USB_MODE == 0
#include "USB.h"
#endif

// Hardware Pinout (Seeed Studio XIAO ESP32-S3)
static constexpr uint8_t PIN_KEY_OUT = D2;          // GPIO3 -> 330R -> 4N35/LTV-817 Optocoupler LED
static constexpr uint8_t PIN_STATUS_LED = LED_BUILTIN;

// Protocol Constants
static constexpr uint8_t CTRL_PREFIX = 0x01;
static constexpr uint8_t ECHO_PREFIX = 0x02;
static constexpr uint8_t ABORT_CAN   = 0x18;
static constexpr uint8_t ABORT_ESC   = 0x1B;

static constexpr int MIN_WPM = 5;
static constexpr int MAX_WPM = 45;
static constexpr size_t TX_RING_CAP = 512;

// Hardware Morse State Machine
static char txRing[TX_RING_CAP];
static volatile size_t txHead = 0;
static volatile size_t txTail = 0;

static int currentWpm = 20;
static bool manualKeyDown = false;
static bool hwKeyingActive = false;
static char activeChar = '\0';
static const char* activePattern = nullptr;
static size_t activeElemIdx = 0;
static bool inMark = false;
static bool inCharGap = false;
static uint32_t nextEventMicros = 0;

// Line accumulator for \x01 control commands and K1/K0 direct key commands
static char ctrlBuf[64];
static size_t ctrlLen = 0;
static bool readingCtrlFrame = false;
static char rawCmdBuf[8];
static size_t rawCmdLen = 0;

struct MorsePair {
    char ch;
    const char* code;
};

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

static inline void setHardwareKey(bool down) {
    digitalWrite(PIN_KEY_OUT, down ? HIGH : LOW);
    // XIAO ESP32-S3 built-in LED is active-LOW
    digitalWrite(PIN_STATUS_LED, down ? LOW : HIGH);
}

static inline uint32_t ditMicros() {
    return static_cast<uint32_t>(1200000UL / static_cast<unsigned long>(currentWpm));
}

static const char* lookupMorse(char c) {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    for (const auto& entry : MORSE_TABLE) {
        if (entry.ch == c) {
            return entry.code;
        }
    }
    return nullptr;
}

static void enqueueTxChar(char c) {
    const size_t next = (txHead + 1) % TX_RING_CAP;
    if (next != txTail) {
        txRing[txHead] = c;
        txHead = next;
    }
}

static bool dequeueTxChar(char& out) {
    if (txTail == txHead) {
        return false;
    }
    out = txRing[txTail];
    txTail = (txTail + 1) % TX_RING_CAP;
    return true;
}

static void emitProgressEcho(char c) {
    uint8_t frame[2] = {ECHO_PREFIX, static_cast<uint8_t>(c)};
    Serial.write(frame, sizeof(frame));
}

// Immediate hardware abort: forces optocoupler key-UP and clears TX queue in < 50 us.
static void immediateHardwareAbort() {
    setHardwareKey(false);
    manualKeyDown = false;
    hwKeyingActive = false;
    activeChar = '\0';
    activePattern = nullptr;
    activeElemIdx = 0;
    inMark = false;
    inCharGap = false;
    txHead = 0;
    txTail = 0;
    readingCtrlFrame = false;
    ctrlLen = 0;
    rawCmdLen = 0;
}

static void handleControlCommand(const char* cmd) {
    if (strcmp(cmd, "ID?") == 0) {
        Serial.print("KILOCW_KEYER_V1:HB1B\n");
    } else if (strcmp(cmd, "PING") == 0) {
        Serial.print("PONG\n");
    } else if (strcmp(cmd, "ABORT") == 0) {
        immediateHardwareAbort();
    } else if (strncmp(cmd, "WPM:", 4) == 0) {
        const int parsed = atoi(cmd + 4);
        if (parsed >= MIN_WPM && parsed <= MAX_WPM) {
            currentWpm = parsed;
        }
    }
}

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

        // Control frame prefix (\x01 ... \n)
        if (b == CTRL_PREFIX) {
            readingCtrlFrame = true;
            ctrlLen = 0;
            rawCmdLen = 0;
            continue;
        }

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
                hwKeyingActive = false;
                manualKeyDown = true;
                setHardwareKey(true);
            } else if (strcmp(rawCmdBuf, "K0") == 0) {
                manualKeyDown = false;
                setHardwareKey(false);
            } else if (strcmp(rawCmdBuf, "X") == 0) {
                immediateHardwareAbort();
            } else {
                // Any other short line is queued for hardware-timed CW keying
                for (size_t i = 0; i < rawCmdLen; ++i) {
                    enqueueTxChar(rawCmdBuf[i]);
                }
            }
            rawCmdLen = 0;
            continue;
        }

        if (rawCmdLen == 0 && (b == 'K' || b == 'X')) {
            rawCmdBuf[rawCmdLen++] = static_cast<char>(b);
        } else if (rawCmdLen > 0 && rawCmdLen + 1 < sizeof(rawCmdBuf) &&
                   (b == '0' || b == '1')) {
            rawCmdBuf[rawCmdLen++] = static_cast<char>(b);
        } else {
            // Flush any buffered prefix char and enqueue straight into hardware CW ring
            for (size_t i = 0; i < rawCmdLen; ++i) {
                enqueueTxChar(rawCmdBuf[i]);
            }
            rawCmdLen = 0;
            enqueueTxChar(static_cast<char>(b));
        }
    }
}

static void stepHardwareKeyer() {
    if (manualKeyDown) {
        return;
    }

    const uint32_t now = micros();

    if (!hwKeyingActive) {
        char nextCh = '\0';
        if (!dequeueTxChar(nextCh)) {
            return;
        }

        if (nextCh == ' ') {
            // 4 extra dits beyond previous 3-dit char gap = 7-dit word space
            hwKeyingActive = true;
            activeChar = ' ';
            activePattern = nullptr;
            inMark = false;
            inCharGap = true;
            setHardwareKey(false);
            nextEventMicros = now + (4UL * ditMicros());
            return;
        }

        const char* pat = lookupMorse(nextCh);
        if (pat == nullptr) {
            return;
        }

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

    // Wait until current timed element expires (wrap-safe signed delta)
    if (static_cast<int32_t>(now - nextEventMicros) < 0) {
        return;
    }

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

    if (inMark) {
        // End of dit/dah mark -> key UP
        setHardwareKey(false);
        inMark = false;
        ++activeElemIdx;

        if (activePattern != nullptr && activePattern[activeElemIdx] != '\0') {
            // 1-dit intra-character space
            nextEventMicros = now + ditMicros();
        } else {
            // 3-dit inter-character space
            inCharGap = true;
            nextEventMicros = now + (3UL * ditMicros());
        }
    } else {
        // End of intra-character space -> key DOWN for next element
        inMark = true;
        setHardwareKey(true);
        const uint32_t dur = (activePattern[activeElemIdx] == '-') ? (3UL * ditMicros()) : ditMicros();
        nextEventMicros = now + dur;
    }
}

void setup() {
    pinMode(PIN_KEY_OUT, OUTPUT);
    pinMode(PIN_STATUS_LED, OUTPUT);
    setHardwareKey(false);

#if ARDUINO_USB_MODE == 0
    USB.productName("KiloCW Keyer Hub");
    USB.manufacturerName("KD8UFZ Labs");
    USB.begin();
#endif

    Serial.begin(115200);
}

void loop() {
    pollSerialInput();
    stepHardwareKeyer();
}
