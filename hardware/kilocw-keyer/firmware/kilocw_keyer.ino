// ============================================================================
// @file        hardware/kilocw-keyer/firmware/kilocw_keyer.ino
// @author      John Durham (KD8UFZ)
// @date        2026-12-09
// @description Multi-mode composite TinyUSB firmware for the KiloCW Keyer Hub
//              (Seeed Studio XIAO ESP32-S3) supporting:
//                - Mode 1: KiloCW Native Serial + Audio Hub (USBCDC 115200,
//                  live host TX, physical paddle/straight-key Iambic A/B/
//                  Ultimatic keyer + \x03<char> decoded paddle echo, <250 us
//                  hardware abort, optocoupler rig keying for HB-1B Mk3).
//                - Mode 2: Universal Browser & Mobile USB HID Keyer Mode
//                  (VBand, Vail, MorseChat, Morse Me Please, Ham Radio Duo CW
//                  Bot, OpenShack, iOS/Android apps) via boot-keyboard HID
//                  and <100 mA USB low-power enumeration.
//                - Mode 3: K3NG / K1EL Winkeyer2 Serial Emulation Mode
//                  (CWCom, MorseKOB, N1MM, Fldigi, SkookumLogger).
//              All user settings persist in ESP32-S3 NVS flash via Preferences.
// @license     SPDX-License-Identifier: GPL-3.0-or-later
// ============================================================================

#include <Arduino.h>
#include <Preferences.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>

#if defined(ARDUINO_USB_MODE) && (ARDUINO_USB_MODE == 0)
  #define KILOCW_TINYUSB_COMPOSITE 1
  #include "USB.h"
  #include "USBCDC.h"
  #include "USBHIDKeyboard.h"
  #include "USBHIDVendor.h"
#else
  #define KILOCW_TINYUSB_COMPOSITE 0
#endif

// ============================================================================
// Hardware Pinout (Seeed Studio XIAO ESP32-S3)
// ============================================================================
/// @brief Optocoupler rig key output (GPIO4 -> 330 Ohm -> PC817/4N35 Anode -> HB-1B Tip).
constexpr int PIN_KEY_OUT     = 4;
/// @brief Physical 3.5mm TRS paddle Tip (Dit / Straight Key, INPUT_PULLUP, active-LOW).
constexpr int PIN_PADDLE_TIP  = 5;
/// @brief Physical 3.5mm TRS paddle Ring (Dah, INPUT_PULLUP, active-LOW).
constexpr int PIN_PADDLE_RING = 6;
/// @brief Physical Mode Tactile Button (INPUT_PULLUP, active-LOW, cycles modes 1->2->3).
constexpr int PIN_MODE_BTN    = 7;
/// @brief External Status LED (key-down mirror + mode-switch blink indicator).
constexpr int PIN_STATUS_LED  = 8;
/// @brief Optional local piezo sidetone buzzer output (PWM tone, NVS toggleable).
constexpr int PIN_BUZZER      = 9;

constexpr uint16_t DEFAULT_SIDETONE_HZ = 700;
static uint16_t    g_sidetone_hz       = DEFAULT_SIDETONE_HZ;

// ============================================================================
// Operating Mode, HID Profile & Paddle Mode Enumerations
// ============================================================================
enum class HubUsbMode : uint8_t {
  KiloCwNative = 1,   ///< Mode 1: KiloCW Native Serial + Audio Hub (default)
  UniversalHid = 2,   ///< Mode 2: Browser & Mobile USB HID Keyer (VBand/Vail/MorseChat/Mobile)
  Winkeyer2    = 3,   ///< Mode 3: K1EL Winkeyer2 / K3NG Serial Emulation (CWCom/MorseKOB/N1MM)
};

enum class HidProfile : uint8_t {
  VBandCtrl     = 0,  ///< Left Ctrl (Tip/Dit) & Right Ctrl (Ring/Dah) — VBand, HRD CW Bot
  VBandBracket  = 1,  ///< '[' (Tip/Dit) & ']' (Ring/Dah) — VBand alternate mapping
  VailRaw       = 2,  ///< Raw dual-paddle Left Ctrl / Right Ctrl — Vail Adapter (browser iambic)
  VailIambic    = 3,  ///< Onboard ESP32-S3 Iambic A/B/Ultimatic -> Left Ctrl straight-key pulses
  SingleSpace   = 4,  ///< Single-key Spacebar down/up — MorseChat, Morse Me Please, OpenShack
  SinglePeriod  = 5,  ///< Single-key Period '.' down/up — MorseChat / mobile alternate
  SingleEnter   = 6,  ///< Single-key Return/Enter down/up — single-key web/mobile clients
};

enum class PaddleMode : uint8_t {
  Straight  = 0,
  IambicA   = 1,
  IambicB   = 2,
  Ultimatic = 3,
};

struct HubConfig {
  HubUsbMode usb_mode   = HubUsbMode::KiloCwNative;
  HidProfile hid_prof   = HidProfile::VBandCtrl;
  PaddleMode pad_mode   = PaddleMode::IambicB;
  bool       pad_swap   = false;  ///< false = Normal (Tip=Dit, Ring=Dah), true = Reversed
  uint8_t    wpm        = 20;     ///< 5..60 WPM
  bool       buzzer_on  = false;  ///< Optional local piezo sidetone buzzer
};

// ============================================================================
// USB Stack Objects
// ============================================================================
#if KILOCW_TINYUSB_COMPOSITE
USBCDC          UsbSerial;
USBHIDKeyboard  UsbKeyboard;
USBHIDVendor    UsbVendor;
#define HOST_SERIAL UsbSerial
#else
#define HOST_SERIAL Serial
#endif

static Preferences g_prefs;
static HubConfig   g_cfg;

// ============================================================================
// Morse Table (ITU-R M.1677-1 + Amateur Prosigns)
// ============================================================================
struct MorseEntry {
  char        ch;
  const char* pattern;
};

static const MorseEntry kMorseTable[] = {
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
  {'/', "-..-."},  {'?', "..--.."}, {'=', "-...-"},  {'+', ".-.-."},
  {'.', ".-.-.-"}, {',', "--..--"}, {'-', "-....-"}, {'@', ".--.-."},
  {'!', "-.-.--"},
};

static const char* lookup_morse(char ch) {
  const char u = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
  for (const auto& entry : kMorseTable) {
    if (entry.ch == u) return entry.pattern;
  }
  return nullptr;
}

static char decode_morse_pattern(const char* pattern) {
  for (const auto& entry : kMorseTable) {
    if (strcmp(entry.pattern, pattern) == 0) {
      return entry.ch;
    }
  }
  return '\0';
}

// ============================================================================
// Non-Blocking Host TX Ring Buffer & Keyer State
// ============================================================================
constexpr size_t TX_RING_SIZE = 512;
static char   g_tx_ring[TX_RING_SIZE];
static size_t g_tx_head = 0;
static size_t g_tx_tail = 0;

static volatile bool g_key_active      = false;
static bool          g_direct_key_hold = false;
static bool          g_wk_host_open    = false;
static bool          g_wk_paused       = false;
static bool          g_wk_was_busy     = false;

enum class TxElemState : uint8_t {
  Idle,
  KeyDown,
  InterElemGap,
  InterCharGap,
  WordGap,
};

static TxElemState g_tx_state      = TxElemState::Idle;
static char        g_cur_char      = 0;
static const char* g_cur_pattern   = nullptr;
static size_t      g_cur_elem_idx  = 0;
static uint32_t    g_tx_deadline   = 0;

// ============================================================================
// Physical Paddle / Straight-Key State Machine + Local Morse Decoder (\x03)
// ============================================================================
enum class PadKeyerState : uint8_t {
  Idle,
  SendingDit,
  SendingDah,
  InterElementGap,
};

static PadKeyerState g_pad_state        = PadKeyerState::Idle;
static uint32_t      g_pad_deadline     = 0;
static bool          g_dit_latched      = false;
static bool          g_dah_latched      = false;
static bool          g_last_was_dit     = false;
static bool          g_ultimatic_dit    = false;
static bool          g_prev_dit_raw     = false;
static bool          g_prev_dah_raw     = false;
static bool          g_straight_down    = false;
static bool          g_pad_key_down     = false;

// Local physical keyer -> ASCII decoder buffer for \x03<char> host chat echo.
static char     g_decode_buf[12];
static uint8_t  g_decode_len       = 0;
static uint32_t g_key_down_start   = 0;
static uint32_t g_key_up_start     = 0;
static bool     g_decode_word_sent = true;

// HID state tracking (prevent redundant USB reports).
static bool g_hid_left_held   = false;
static bool g_hid_right_held  = false;
static bool g_hid_single_held = false;

// Mode button & LED blink state.
static bool     g_btn_last_raw    = true;
static bool     g_btn_stable      = true;
static uint32_t g_btn_last_change = 0;
static uint8_t  g_led_blinks_left = 0;
static bool     g_led_blink_phase = false;
static uint32_t g_led_blink_next  = 0;

// Serial control frame state (\x01 ... \n and \x02<char>).
static bool   g_in_ctrl_frame = false;
static bool   g_expect_stx_ch = false;
static char   g_ctrl_buf[96];
static size_t g_ctrl_len      = 0;

// Winkeyer2 multi-byte parser state.
static uint8_t g_wk_cmd          = 0;
static uint8_t g_wk_args_needed  = 0;
static uint8_t g_wk_args[16];
static uint8_t g_wk_arg_idx      = 0;

// ============================================================================
// Timing Helpers
// ============================================================================
static inline uint32_t dit_us() {
  const uint32_t wpm = (g_cfg.wpm < 5) ? 5 : ((g_cfg.wpm > 60) ? 60 : g_cfg.wpm);
  return 1200000UL / wpm;
}

static inline bool tx_ring_empty() {
  return g_tx_head == g_tx_tail;
}

static inline bool tx_ring_push(char c) {
  const size_t next = (g_tx_head + 1) % TX_RING_SIZE;
  if (next == g_tx_tail) return false;
  g_tx_ring[g_tx_head] = c;
  g_tx_head = next;
  return true;
}

static inline bool tx_ring_pop(char& out) {
  if (tx_ring_empty()) return false;
  out = g_tx_ring[g_tx_tail];
  g_tx_tail = (g_tx_tail + 1) % TX_RING_SIZE;
  return true;
}

static inline void tx_ring_backspace() {
  if (!tx_ring_empty()) {
    g_tx_head = (g_tx_head == 0) ? (TX_RING_SIZE - 1) : (g_tx_head - 1);
  }
}

// ============================================================================
// NVS Persistent Preferences
// ============================================================================
static void save_config_nvs() {
  g_prefs.begin("kilocw_hub", false);
  g_prefs.putUChar("usb_mode", static_cast<uint8_t>(g_cfg.usb_mode));
  g_prefs.putUChar("hid_prof", static_cast<uint8_t>(g_cfg.hid_prof));
  g_prefs.putUChar("pad_mode", static_cast<uint8_t>(g_cfg.pad_mode));
  g_prefs.putBool("pad_swap",  g_cfg.pad_swap);
  g_prefs.putUChar("wpm",      g_cfg.wpm);
  g_prefs.putBool("buzzer",    g_cfg.buzzer_on);
  g_prefs.end();
}

static void load_config_nvs() {
  g_prefs.begin("kilocw_hub", true);
  const uint8_t mode_u = g_prefs.getUChar("usb_mode", static_cast<uint8_t>(HubUsbMode::KiloCwNative));
  const uint8_t hid_u  = g_prefs.getUChar("hid_prof", static_cast<uint8_t>(HidProfile::VBandCtrl));
  const uint8_t pad_u  = g_prefs.getUChar("pad_mode", static_cast<uint8_t>(PaddleMode::IambicB));
  g_cfg.pad_swap       = g_prefs.getBool("pad_swap", false);
  g_cfg.wpm            = g_prefs.getUChar("wpm", 20);
  g_cfg.buzzer_on      = g_prefs.getBool("buzzer", false);
  g_prefs.end();

  if (mode_u >= 1 && mode_u <= 3) g_cfg.usb_mode = static_cast<HubUsbMode>(mode_u);
  if (hid_u <= static_cast<uint8_t>(HidProfile::SingleEnter)) g_cfg.hid_prof = static_cast<HidProfile>(hid_u);
  if (pad_u <= static_cast<uint8_t>(PaddleMode::Ultimatic)) g_cfg.pad_mode = static_cast<PaddleMode>(pad_u);
  if (g_cfg.wpm < 5 || g_cfg.wpm > 60) g_cfg.wpm = 20;
}

// ============================================================================
// Output Actuators: Optocoupler (GPIO4), Status LED (GPIO8), Buzzer (GPIO9), HID
// ============================================================================
static void release_all_hid_keys() {
#if KILOCW_TINYUSB_COMPOSITE
  if (g_hid_left_held || g_hid_right_held || g_hid_single_held) {
    UsbKeyboard.releaseAll();
  }
#endif
  g_hid_left_held   = false;
  g_hid_right_held  = false;
  g_hid_single_held = false;
}

static void set_led_pin(bool on) {
  digitalWrite(PIN_STATUS_LED, on ? HIGH : LOW);
#ifdef LED_BUILTIN
  if (LED_BUILTIN != PIN_STATUS_LED) {
    digitalWrite(LED_BUILTIN, on ? LOW : HIGH);  // XIAO ESP32-S3 onboard LED is active-LOW
  }
#endif
}

static void set_buzzer(bool on) {
  if (on && g_cfg.buzzer_on) {
    tone(PIN_BUZZER, g_sidetone_hz);
  } else {
    noTone(PIN_BUZZER);
  }
}

/// @brief Drives the HB-1B optocoupler key output (GPIO4), LED, and optional buzzer.
///        In Universal HID mode, the HF rig optocoupler stays safely key-up.
static void set_rig_key(bool down) {
  const bool allow_rig = (g_cfg.usb_mode != HubUsbMode::UniversalHid);
  g_key_active = down;
  digitalWrite(PIN_KEY_OUT, (down && allow_rig) ? HIGH : LOW);
  if (g_led_blinks_left == 0) {
    set_led_pin(down);
  }
  set_buzzer(down);
}

static void trigger_mode_led_blink(uint8_t count) {
  g_led_blinks_left = count;
  g_led_blink_phase = true;
  g_led_blink_next  = millis() + 140;
  set_led_pin(true);
}

static void service_led_blinks() {
  if (g_led_blinks_left == 0) return;
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_led_blink_next) < 0) return;

  if (g_led_blink_phase) {
    set_led_pin(false);
    g_led_blink_phase = false;
    g_led_blink_next  = now + 140;
    --g_led_blinks_left;
  } else {
    set_led_pin(true);
    g_led_blink_phase = true;
    g_led_blink_next  = now + 140;
  }
}

/// @brief Instant hardware abort (<250 us): key-up, flush TX queue, release HID.
static void abort_all_tx() {
  g_direct_key_hold = false;
  g_tx_head         = 0;
  g_tx_tail         = 0;
  g_tx_state        = TxElemState::Idle;
  g_cur_char        = 0;
  g_cur_pattern     = nullptr;
  g_cur_elem_idx    = 0;
  g_pad_state       = PadKeyerState::Idle;
  g_dit_latched     = false;
  g_dah_latched     = false;
  g_pad_key_down    = false;
  g_straight_down   = false;
  set_rig_key(false);
  release_all_hid_keys();
}

static void set_usb_mode(HubUsbMode new_mode, bool persist) {
  abort_all_tx();
  g_cfg.usb_mode = new_mode;
  g_wk_cmd = 0;
  g_wk_args_needed = 0;
  g_wk_arg_idx = 0;
  if (persist) save_config_nvs();
  trigger_mode_led_blink(static_cast<uint8_t>(new_mode));
}

// ============================================================================
// String Name Helpers & Status Report
// ============================================================================
static const char* mode_name(HubUsbMode m) {
  switch (m) {
    case HubUsbMode::KiloCwNative: return "KILOCW";
    case HubUsbMode::UniversalHid: return "HID";
    case HubUsbMode::Winkeyer2:    return "WINKEY";
  }
  return "KILOCW";
}

static const char* hid_profile_name(HidProfile p) {
  switch (p) {
    case HidProfile::VBandCtrl:    return "VBAND_CTRL";
    case HidProfile::VBandBracket: return "VBAND_BRACKET";
    case HidProfile::VailRaw:      return "VAIL_RAW";
    case HidProfile::VailIambic:   return "VAIL_IAMBIC";
    case HidProfile::SingleSpace:  return "SINGLE_SPACE";
    case HidProfile::SinglePeriod: return "SINGLE_PERIOD";
    case HidProfile::SingleEnter:  return "SINGLE_ENTER";
  }
  return "VBAND_CTRL";
}

static const char* paddle_mode_name(PaddleMode p) {
  switch (p) {
    case PaddleMode::Straight:  return "STRAIGHT";
    case PaddleMode::IambicA:   return "IAMBIC_A";
    case PaddleMode::IambicB:   return "IAMBIC_B";
    case PaddleMode::Ultimatic: return "ULTIMATIC";
  }
  return "IAMBIC_B";
}

static void send_status_banner() {
  HOST_SERIAL.printf("STATUS:MODE=%s;HID=%s;PADDLE=%s;SWAP=%d;WPM=%u;TONE=%d\n",
                     mode_name(g_cfg.usb_mode),
                     hid_profile_name(g_cfg.hid_prof),
                     paddle_mode_name(g_cfg.pad_mode),
                     g_cfg.pad_swap ? 1 : 0,
                     static_cast<unsigned>(g_cfg.wpm),
                     g_cfg.buzzer_on ? 1 : 0);
}

// ============================================================================
// KiloCW Control Frame Processor (\x01<CMD>\n)
// ============================================================================
static void handle_control_frame(const char* cmd) {
  if (strcmp(cmd, "ID?") == 0) {
    HOST_SERIAL.print("KILOCW_KEYER_V1:HB1B\n");
    return;
  }
  if (strcmp(cmd, "PING") == 0) {
    HOST_SERIAL.print("PONG\n");
    return;
  }
  if (strcmp(cmd, "STATUS?") == 0) {
    send_status_banner();
    return;
  }
  if (strcmp(cmd, "ABORT") == 0) {
    abort_all_tx();
    return;
  }
  if (strcmp(cmd, "K1") == 0) {
    g_direct_key_hold = true;
    set_rig_key(true);
    return;
  }
  if (strcmp(cmd, "K0") == 0) {
    g_direct_key_hold = false;
    set_rig_key(false);
    return;
  }
  if (strncmp(cmd, "WPM:", 4) == 0) {
    int parsed = atoi(cmd + 4);
    if (parsed < 5) parsed = 5;
    if (parsed > 60) parsed = 60;
    g_cfg.wpm = static_cast<uint8_t>(parsed);
    save_config_nvs();
    return;
  }
  if (strncmp(cmd, "MODE:", 5) == 0) {
    const char* arg = cmd + 5;
    if (strcmp(arg, "KILOCW") == 0 || strcmp(arg, "1") == 0) {
      set_usb_mode(HubUsbMode::KiloCwNative, true);
    } else if (strcmp(arg, "HID") == 0 || strcmp(arg, "2") == 0) {
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "WINKEY") == 0 || strcmp(arg, "WINKEYER") == 0 || strcmp(arg, "3") == 0) {
      set_usb_mode(HubUsbMode::Winkeyer2, true);
    } else if (strcmp(arg, "HID_VBAND_CTRL") == 0) {
      g_cfg.hid_prof = HidProfile::VBandCtrl;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_VBAND_BRACKET") == 0) {
      g_cfg.hid_prof = HidProfile::VBandBracket;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_VAIL_RAW") == 0 || strcmp(arg, "HID_VAIL") == 0) {
      g_cfg.hid_prof = HidProfile::VailRaw;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_VAIL_IAMBIC") == 0) {
      g_cfg.hid_prof = HidProfile::VailIambic;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_SINGLE_SPACE") == 0) {
      g_cfg.hid_prof = HidProfile::SingleSpace;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_SINGLE_PERIOD") == 0) {
      g_cfg.hid_prof = HidProfile::SinglePeriod;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    } else if (strcmp(arg, "HID_SINGLE_ENTER") == 0) {
      g_cfg.hid_prof = HidProfile::SingleEnter;
      set_usb_mode(HubUsbMode::UniversalHid, true);
    }
    return;
  }
  if (strncmp(cmd, "HID:", 4) == 0) {
    const char* arg = cmd + 4;
    if (strcmp(arg, "VBAND_CTRL") == 0)         g_cfg.hid_prof = HidProfile::VBandCtrl;
    else if (strcmp(arg, "VBAND_BRACKET") == 0) g_cfg.hid_prof = HidProfile::VBandBracket;
    else if (strcmp(arg, "VAIL_RAW") == 0)      g_cfg.hid_prof = HidProfile::VailRaw;
    else if (strcmp(arg, "VAIL_IAMBIC") == 0)   g_cfg.hid_prof = HidProfile::VailIambic;
    else if (strcmp(arg, "SINGLE_SPACE") == 0)  g_cfg.hid_prof = HidProfile::SingleSpace;
    else if (strcmp(arg, "SINGLE_PERIOD") == 0) g_cfg.hid_prof = HidProfile::SinglePeriod;
    else if (strcmp(arg, "SINGLE_ENTER") == 0)  g_cfg.hid_prof = HidProfile::SingleEnter;
    release_all_hid_keys();
    save_config_nvs();
    return;
  }
  if (strncmp(cmd, "PADDLE:", 7) == 0) {
    const char* arg = cmd + 7;
    if (strcmp(arg, "STRAIGHT") == 0)       g_cfg.pad_mode = PaddleMode::Straight;
    else if (strcmp(arg, "IAMBIC_A") == 0)  g_cfg.pad_mode = PaddleMode::IambicA;
    else if (strcmp(arg, "IAMBIC_B") == 0)  g_cfg.pad_mode = PaddleMode::IambicB;
    else if (strcmp(arg, "ULTIMATIC") == 0) g_cfg.pad_mode = PaddleMode::Ultimatic;
    save_config_nvs();
    return;
  }
  if (strncmp(cmd, "SWAP:", 5) == 0) {
    g_cfg.pad_swap = (cmd[5] == '1');
    save_config_nvs();
    return;
  }
  if (strncmp(cmd, "BUZZER:", 7) == 0) {
    g_cfg.buzzer_on = (cmd[7] == '1');
    if (!g_cfg.buzzer_on) noTone(PIN_BUZZER);
    save_config_nvs();
    return;
  }
  if (strncmp(cmd, "TONE:", 5) == 0) {
    const int val = atoi(cmd + 5);
    if (val <= 1) {
      g_cfg.buzzer_on = (val == 1);
      if (!g_cfg.buzzer_on) noTone(PIN_BUZZER);
      save_config_nvs();
    } else if (val >= 200 && val <= 1200) {
      g_sidetone_hz = static_cast<uint16_t>(val);
    }
    return;
  }
}

// ============================================================================
// Mode 3: K1EL Winkeyer2 Serial Protocol Handler
// ============================================================================
static void send_wk_status() {
  const bool busy = !tx_ring_empty() || (g_tx_state != TxElemState::Idle) || g_direct_key_hold;
  const uint8_t status = busy ? 0xC4 : 0xC0;
  HOST_SERIAL.write(status);
}

static void execute_wk_command(uint8_t cmd, const uint8_t* args) {
  switch (cmd) {
    case 0x00: {  // Admin command
      const uint8_t sub = args[0];
      if (sub == 0x02) {         // Host Open -> reply WK2 version 23 (0x17)
        g_wk_host_open = true;
        HOST_SERIAL.write(static_cast<uint8_t>(0x17));
      } else if (sub == 0x03) {  // Host Close
        g_wk_host_open = false;
        abort_all_tx();
      } else if (sub == 0x04) {  // Echo Test (next byte handled by 2-arg path or immediate)
        // Handled specially in process_winkeyer_byte so echo byte is read cleanly.
      }
      break;
    }
    case 0x02: {  // Set Speed (WPM)
      if (args[0] >= 5 && args[0] <= 60) {
        g_cfg.wpm = args[0];
      }
      break;
    }
    case 0x06: {  // Pause
      g_wk_paused = (args[0] != 0);
      break;
    }
    case 0x0B: {  // Key Immediate
      g_direct_key_hold = (args[0] != 0);
      set_rig_key(g_direct_key_hold);
      break;
    }
    case 0x0E: {  // Set WK2 Mode Register (bits 5:4 = keyer mode, bit 3 = paddle swap)
      const uint8_t reg = args[0];
      g_cfg.pad_swap = ((reg & 0x08) != 0);
      const uint8_t km = (reg >> 4) & 0x03;
      if (km == 0)      g_cfg.pad_mode = PaddleMode::IambicB;
      else if (km == 1) g_cfg.pad_mode = PaddleMode::IambicA;
      else if (km == 2) g_cfg.pad_mode = PaddleMode::Ultimatic;
      else              g_cfg.pad_mode = PaddleMode::Straight;
      break;
    }
    default:
      break;
  }
}

static bool g_wk_expect_echo = false;

static void process_winkeyer_byte(uint8_t b) {
  // Always allow KiloCW \x01 control frame escape so KiloCW Settings can switch modes back.
  if (g_in_ctrl_frame) {
    if (b == '\n' || b == '\r') {
      g_ctrl_buf[g_ctrl_len] = '\0';
      g_in_ctrl_frame = false;
      handle_control_frame(g_ctrl_buf);
      g_ctrl_len = 0;
    } else if (g_ctrl_len + 1 < sizeof(g_ctrl_buf)) {
      g_ctrl_buf[g_ctrl_len++] = static_cast<char>(b);
    }
    return;
  }
  if (b == 0x01 && g_wk_args_needed == 0 && !g_wk_expect_echo) {
    g_in_ctrl_frame = true;
    g_ctrl_len = 0;
    return;
  }

  if (g_wk_expect_echo) {
    g_wk_expect_echo = false;
    HOST_SERIAL.write(b);
    return;
  }

  if (g_wk_args_needed > 0) {
    g_wk_args[g_wk_arg_idx++] = b;
    --g_wk_args_needed;
    if (g_wk_cmd == 0x00 && g_wk_arg_idx == 1 && b == 0x04) {
      // Admin 0x00 0x04 <echo_byte>
      g_wk_expect_echo = true;
      g_wk_cmd = 0;
      g_wk_arg_idx = 0;
      return;
    }
    if (g_wk_args_needed == 0) {
      execute_wk_command(g_wk_cmd, g_wk_args);
      g_wk_cmd = 0;
      g_wk_arg_idx = 0;
    }
    return;
  }

  // Single-byte / multi-byte Winkeyer2 command dispatch
  if (b < 0x20) {
    switch (b) {
      case 0x00: g_wk_cmd = 0x00; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Admin
      case 0x02: g_wk_cmd = 0x02; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Speed
      case 0x03: g_wk_cmd = 0x03; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Weight
      case 0x04: g_wk_cmd = 0x04; g_wk_args_needed = 2; g_wk_arg_idx = 0; break;  // PTT lead/tail
      case 0x05: g_wk_cmd = 0x05; g_wk_args_needed = 3; g_wk_arg_idx = 0; break;  // Speed pot
      case 0x06: g_wk_cmd = 0x06; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Pause
      case 0x07: HOST_SERIAL.write(static_cast<uint8_t>(0x80)); break;            // Get speed pot
      case 0x08: tx_ring_backspace(); break;                                      // Backspace
      case 0x09: g_wk_cmd = 0x09; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Pin config
      case 0x0A: abort_all_tx(); send_wk_status(); break;                         // Clear buffer
      case 0x0B: g_wk_cmd = 0x0B; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Key immediate
      case 0x0C: g_wk_cmd = 0x0C; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // HSCW
      case 0x0D: g_wk_cmd = 0x0D; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Farnsworth
      case 0x0E: g_wk_cmd = 0x0E; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Mode register
      case 0x0F: g_wk_cmd = 0x0F; g_wk_args_needed = 15; g_wk_arg_idx = 0; break; // Load defaults
      case 0x10: g_wk_cmd = 0x10; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // First ext
      case 0x11: g_wk_cmd = 0x11; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Key comp
      case 0x12: g_wk_cmd = 0x12; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Paddle sw point
      case 0x13: break;                                                           // Soft paddle
      case 0x14: g_wk_cmd = 0x14; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Request dit/dah
      case 0x15: send_wk_status(); break;                                         // Request status
      case 0x16: g_wk_cmd = 0x16; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Buffer pointer
      case 0x17: g_wk_cmd = 0x17; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Dit/dah ratio
      case 0x18: g_wk_cmd = 0x18; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // PTT on/off
      case 0x19: g_wk_cmd = 0x19; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Buffered key
      case 0x1A: g_wk_cmd = 0x1A; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Buffered wait
      case 0x1B: g_wk_cmd = 0x1B; g_wk_args_needed = 2; g_wk_arg_idx = 0; break;  // Merge letters
      case 0x1C: g_wk_cmd = 0x1C; g_wk_args_needed = 1; g_wk_arg_idx = 0; break;  // Buffered speed
      default: break;
    }
    return;
  }

  // Printable ASCII character to transmit
  if (b >= 0x20 && b <= 0x7E) {
    tx_ring_push(static_cast<char>(b));
  }
}

// ============================================================================
// Mode 1 & Mode 2 Serial RX Processor (KiloCW Native + Control Channel)
// ============================================================================
static char g_k_cmd_prev = 0;

static void process_serial_input() {
  while (HOST_SERIAL.available() > 0) {
    const int raw = HOST_SERIAL.read();
    if (raw < 0) break;
    const uint8_t b = static_cast<uint8_t>(raw);

    if (g_cfg.usb_mode == HubUsbMode::Winkeyer2) {
      process_winkeyer_byte(b);
      continue;
    }

    // Immediate single-byte hardware abort (<250 us)
    if (b == 0x18 || b == 0x1B) {
      abort_all_tx();
      g_in_ctrl_frame = false;
      g_expect_stx_ch = false;
      g_ctrl_len      = 0;
      g_k_cmd_prev    = 0;
      continue;
    }

    // Control frame accumulation: \x01 ... \n
    if (b == 0x01) {
      g_in_ctrl_frame = true;
      g_expect_stx_ch = false;
      g_ctrl_len      = 0;
      g_k_cmd_prev    = 0;
      continue;
    }
    if (g_in_ctrl_frame) {
      if (b == '\n' || b == '\r') {
        g_ctrl_buf[g_ctrl_len] = '\0';
        g_in_ctrl_frame = false;
        handle_control_frame(g_ctrl_buf);
        g_ctrl_len = 0;
      } else if (g_ctrl_len + 1 < sizeof(g_ctrl_buf)) {
        g_ctrl_buf[g_ctrl_len++] = static_cast<char>(b);
      }
      continue;
    }

    // Explicit live text TX prefix: \x02<char>
    if (b == 0x02) {
      g_expect_stx_ch = true;
      g_k_cmd_prev    = 0;
      continue;
    }
    if (g_expect_stx_ch) {
      g_expect_stx_ch = false;
      if (g_cfg.usb_mode == HubUsbMode::KiloCwNative && b >= 0x20 && b <= 0x7E) {
        tx_ring_push(static_cast<char>(b));
      }
      continue;
    }

    // Direct manual key commands: K1\n / K0\n
    if (g_cfg.usb_mode == HubUsbMode::KiloCwNative) {
      if (b == 'K' && g_k_cmd_prev == 0 && tx_ring_empty() && g_tx_state == TxElemState::Idle) {
        g_k_cmd_prev = 'K';
        continue;
      }
      if (g_k_cmd_prev == 'K') {
        g_k_cmd_prev = 0;
        if (b == '1') {
          g_direct_key_hold = true;
          set_rig_key(true);
          continue;
        } else if (b == '0') {
          g_direct_key_hold = false;
          set_rig_key(false);
          continue;
        } else {
          tx_ring_push('K');
        }
      }

      if (b == '\r' || b == '\n') continue;
      if (b >= 0x20 && b <= 0x7E) {
        tx_ring_push(static_cast<char>(b));
      }
    }
  }
}

// ============================================================================
// Non-Blocking Host Text TX State Machine (Modes 1 & 3)
// ============================================================================
static void service_host_tx() {
  if (g_cfg.usb_mode == HubUsbMode::UniversalHid) return;
  if (g_direct_key_hold || g_pad_key_down) return;
  if (g_cfg.usb_mode == HubUsbMode::Winkeyer2 && g_wk_paused) return;

  const uint32_t now = micros();
  const uint32_t dit = dit_us();

  switch (g_tx_state) {
    case TxElemState::Idle: {
      char next_c = 0;
      if (!tx_ring_pop(next_c)) {
        if (g_cfg.usb_mode == HubUsbMode::Winkeyer2 && g_wk_was_busy) {
          g_wk_was_busy = false;
          send_wk_status();
        }
        return;
      }
      if (g_cfg.usb_mode == HubUsbMode::Winkeyer2 && !g_wk_was_busy) {
        g_wk_was_busy = true;
        send_wk_status();
      }
      g_cur_char = next_c;
      if (next_c == ' ') {
        g_tx_state    = TxElemState::WordGap;
        g_tx_deadline = now + (4 * dit);  // 3 dit char gap + 4 dit = 7 dit word gap
        return;
      }
      g_cur_pattern = lookup_morse(next_c);
      if (!g_cur_pattern) {
        return;
      }
      g_cur_elem_idx = 0;
      set_rig_key(true);
      const uint32_t dur = (g_cur_pattern[0] == '-') ? (3 * dit) : dit;
      g_tx_state    = TxElemState::KeyDown;
      g_tx_deadline = now + dur;
      break;
    }

    case TxElemState::KeyDown: {
      if (static_cast<int32_t>(now - g_tx_deadline) < 0) return;
      set_rig_key(false);
      ++g_cur_elem_idx;
      if (g_cur_pattern[g_cur_elem_idx] != '\0') {
        g_tx_state    = TxElemState::InterElemGap;
        g_tx_deadline = now + dit;
      } else {
        // Character finished keying -> echo progress back to host
        if (g_cfg.usb_mode == HubUsbMode::KiloCwNative) {
          HOST_SERIAL.write(static_cast<uint8_t>(0x02));
          HOST_SERIAL.write(static_cast<uint8_t>(g_cur_char));
        } else if (g_cfg.usb_mode == HubUsbMode::Winkeyer2) {
          HOST_SERIAL.write(static_cast<uint8_t>(g_cur_char));
        }
        g_tx_state    = TxElemState::InterCharGap;
        g_tx_deadline = now + (3 * dit);
      }
      break;
    }

    case TxElemState::InterElemGap: {
      if (static_cast<int32_t>(now - g_tx_deadline) < 0) return;
      set_rig_key(true);
      const uint32_t dur = (g_cur_pattern[g_cur_elem_idx] == '-') ? (3 * dit) : dit;
      g_tx_state    = TxElemState::KeyDown;
      g_tx_deadline = now + dur;
      break;
    }

    case TxElemState::InterCharGap:
    case TxElemState::WordGap: {
      if (static_cast<int32_t>(now - g_tx_deadline) < 0) return;
      if (g_tx_state == TxElemState::WordGap) {
        if (g_cfg.usb_mode == HubUsbMode::KiloCwNative) {
          HOST_SERIAL.write(static_cast<uint8_t>(0x02));
          HOST_SERIAL.write(static_cast<uint8_t>(' '));
        } else if (g_cfg.usb_mode == HubUsbMode::Winkeyer2) {
          HOST_SERIAL.write(static_cast<uint8_t>(' '));
        }
      }
      g_tx_state = TxElemState::Idle;
      break;
    }
  }
}

// ============================================================================
// Local Physical Paddle Morse Decoder -> \x03<char> Echo (Mode 1)
// ============================================================================
static void on_local_paddle_element(bool is_dah) {
  if (g_cfg.usb_mode != HubUsbMode::KiloCwNative) return;
  if (g_decode_len + 1 < sizeof(g_decode_buf)) {
    g_decode_buf[g_decode_len++] = is_dah ? '-' : '.';
    g_decode_buf[g_decode_len]   = '\0';
  }
  g_key_up_start     = micros();
  g_decode_word_sent = false;
}

static void service_local_paddle_decoder() {
  if (g_cfg.usb_mode != HubUsbMode::KiloCwNative) return;
  if (g_pad_key_down) return;

  const uint32_t elapsed = micros() - g_key_up_start;
  const uint32_t dit     = dit_us();

  // Flush character after >= 2.4 dits of key-up silence
  if (g_decode_len > 0 && elapsed >= (dit * 12 / 5)) {
    const char decoded = decode_morse_pattern(g_decode_buf);
    g_decode_len = 0;
    g_decode_buf[0] = '\0';
    if (decoded != '\0') {
      HOST_SERIAL.write(static_cast<uint8_t>(0x03));
      HOST_SERIAL.write(static_cast<uint8_t>(decoded));
    }
  }

  // Emit word space after >= 6 dits of silence following a decoded character
  if (g_decode_len == 0 && !g_decode_word_sent && elapsed >= (dit * 6)) {
    g_decode_word_sent = true;
    HOST_SERIAL.write(static_cast<uint8_t>(0x03));
    HOST_SERIAL.write(static_cast<uint8_t>(' '));
  }
}

// ============================================================================
// USB HID Keyboard Actuator (Mode 2)
// ============================================================================
static uint8_t single_hid_keycode() {
#if KILOCW_TINYUSB_COMPOSITE
  switch (g_cfg.hid_prof) {
    case HidProfile::VailIambic:   return KEY_LEFT_CTRL;
    case HidProfile::SingleSpace:  return ' ';
    case HidProfile::SinglePeriod: return '.';
    case HidProfile::SingleEnter:  return KEY_RETURN;
    default:                       return KEY_LEFT_CTRL;
  }
#else
  return ' ';
#endif
}

static void set_hid_single_key(bool down) {
  if (down == g_hid_single_held) return;
  g_hid_single_held = down;
#if KILOCW_TINYUSB_COMPOSITE
  const uint8_t kc = single_hid_keycode();
  if (down) UsbKeyboard.press(kc);
  else      UsbKeyboard.release(kc);
#endif
  if (g_led_blinks_left == 0) set_led_pin(down);
  set_buzzer(down);
}

static void set_hid_dual_paddles(bool left_down, bool right_down) {
#if KILOCW_TINYUSB_COMPOSITE
  const uint8_t left_kc  = (g_cfg.hid_prof == HidProfile::VBandBracket) ? '[' : KEY_LEFT_CTRL;
  const uint8_t right_kc = (g_cfg.hid_prof == HidProfile::VBandBracket) ? ']' : KEY_RIGHT_CTRL;

  if (left_down != g_hid_left_held) {
    g_hid_left_held = left_down;
    if (left_down) UsbKeyboard.press(left_kc);
    else           UsbKeyboard.release(left_kc);
  }
  if (right_down != g_hid_right_held) {
    g_hid_right_held = right_down;
    if (right_down) UsbKeyboard.press(right_kc);
    else            UsbKeyboard.release(right_kc);
  }
#else
  g_hid_left_held  = left_down;
  g_hid_right_held = right_down;
#endif
  const bool any_down = left_down || right_down;
  if (g_led_blinks_left == 0) set_led_pin(any_down);
  set_buzzer(any_down);
}

// ============================================================================
// Physical Paddle & Straight-Key Service (All Modes)
// ============================================================================
static void set_paddle_output_state(bool down) {
  g_pad_key_down = down;
  if (g_cfg.usb_mode == HubUsbMode::UniversalHid) {
    set_hid_single_key(down);
  } else {
    set_rig_key(down);
  }
}

static void service_physical_paddles() {
  const bool raw_tip  = (digitalRead(PIN_PADDLE_TIP) == LOW);
  const bool raw_ring = (digitalRead(PIN_PADDLE_RING) == LOW);

  const bool dit_in = g_cfg.pad_swap ? raw_ring : raw_tip;
  const bool dah_in = g_cfg.pad_swap ? raw_tip  : raw_ring;

  // Paddle break-in: touching physical paddle aborts buffered computer TX immediately
  if ((dit_in || dah_in) && (g_tx_state != TxElemState::Idle || !tx_ring_empty())) {
    g_tx_head = g_tx_tail = 0;
    g_tx_state = TxElemState::Idle;
    set_rig_key(false);
  }

  // Raw dual-paddle HID mode (VBand Ctrl, VBand Brackets, Vail Raw Adapter)
  if (g_cfg.usb_mode == HubUsbMode::UniversalHid &&
      (g_cfg.hid_prof == HidProfile::VBandCtrl ||
       g_cfg.hid_prof == HidProfile::VBandBracket ||
       g_cfg.hid_prof == HidProfile::VailRaw)) {
    set_hid_dual_paddles(dit_in, dah_in);
    g_prev_dit_raw = dit_in;
    g_prev_dah_raw = dah_in;
    return;
  }

  const uint32_t now = micros();
  const uint32_t dit = dit_us();

  // Straight-key mode (Tip or Ring active-LOW keys directly)
  if (g_cfg.pad_mode == PaddleMode::Straight) {
    const bool down = raw_tip || raw_ring;
    if (down != g_straight_down) {
      g_straight_down = down;
      if (down) {
        g_key_down_start = now;
        set_paddle_output_state(true);
      } else {
        set_paddle_output_state(false);
        const uint32_t dur = now - g_key_down_start;
        // Classify dot vs dash at 2.0 * dit threshold
        if (dur > 8000UL) {  // > 8 ms debounce guard
          on_local_paddle_element(dur >= (dit * 2));
        }
      }
    }
    return;
  }

  // Track last-pressed paddle for Ultimatic mode
  if (dit_in && !g_prev_dit_raw) g_ultimatic_dit = true;
  if (dah_in && !g_prev_dah_raw) g_ultimatic_dit = false;
  g_prev_dit_raw = dit_in;
  g_prev_dah_raw = dah_in;

  // Latch squeeze memory during active elements (Iambic A/B)
  if (g_pad_state == PadKeyerState::SendingDit && dah_in) {
    g_dah_latched = true;
  } else if (g_pad_state == PadKeyerState::SendingDah && dit_in) {
    g_dit_latched = true;
  }

  switch (g_pad_state) {
    case PadKeyerState::Idle: {
      bool send_dit = false;
      bool send_dah = false;
      if (dit_in && dah_in) {
        if (g_cfg.pad_mode == PaddleMode::Ultimatic) {
          send_dit = g_ultimatic_dit;
          send_dah = !g_ultimatic_dit;
        } else {
          send_dit = !g_last_was_dit;
          send_dah = g_last_was_dit;
        }
      } else if (dit_in || g_dit_latched) {
        send_dit = true;
      } else if (dah_in || g_dah_latched) {
        send_dah = true;
      }

      if (send_dit) {
        g_dit_latched  = false;
        g_last_was_dit = true;
        set_paddle_output_state(true);
        g_pad_state    = PadKeyerState::SendingDit;
        g_pad_deadline = now + dit;
      } else if (send_dah) {
        g_dah_latched  = false;
        g_last_was_dit = false;
        set_paddle_output_state(true);
        g_pad_state    = PadKeyerState::SendingDah;
        g_pad_deadline = now + (3 * dit);
      }
      break;
    }

    case PadKeyerState::SendingDit:
    case PadKeyerState::SendingDah: {
      if (static_cast<int32_t>(now - g_pad_deadline) < 0) return;
      const bool was_dah = (g_pad_state == PadKeyerState::SendingDah);
      set_paddle_output_state(false);
      on_local_paddle_element(was_dah);

      // Iambic A drops squeeze latch once paddles are released; Iambic B completes extra element.
      if (g_cfg.pad_mode == PaddleMode::IambicA && !dit_in && !dah_in) {
        g_dit_latched = false;
        g_dah_latched = false;
      }

      g_pad_state    = PadKeyerState::InterElementGap;
      g_pad_deadline = now + dit;
      break;
    }

    case PadKeyerState::InterElementGap: {
      if (static_cast<int32_t>(now - g_pad_deadline) < 0) return;
      g_pad_state = PadKeyerState::Idle;
      break;
    }
  }
}

// ============================================================================
// Physical Mode Tactile Button (GPIO7)
// ============================================================================
static void service_mode_button() {
  const bool raw = (digitalRead(PIN_MODE_BTN) == HIGH);
  const uint32_t now = millis();
  if (raw != g_btn_last_raw) {
    g_btn_last_raw    = raw;
    g_btn_last_change = now;
  }
  if ((now - g_btn_last_change) >= 35 && raw != g_btn_stable) {
    g_btn_stable = raw;
    if (!g_btn_stable) {
      // Active-LOW button press: cycle Mode 1 -> Mode 2 -> Mode 3 -> Mode 1
      HubUsbMode next = HubUsbMode::KiloCwNative;
      if (g_cfg.usb_mode == HubUsbMode::KiloCwNative)      next = HubUsbMode::UniversalHid;
      else if (g_cfg.usb_mode == HubUsbMode::UniversalHid) next = HubUsbMode::Winkeyer2;
      else                                                 next = HubUsbMode::KiloCwNative;
      set_usb_mode(next, true);
    }
  }
}

// ============================================================================
// Arduino Lifecycle Entry Points
// ============================================================================
void setup() {
  pinMode(PIN_KEY_OUT, OUTPUT);
  digitalWrite(PIN_KEY_OUT, LOW);

  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);
#ifdef LED_BUILTIN
  if (LED_BUILTIN != PIN_STATUS_LED) {
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, HIGH);
  }
#endif

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  pinMode(PIN_PADDLE_TIP,  INPUT_PULLUP);
  pinMode(PIN_PADDLE_RING, INPUT_PULLUP);
  pinMode(PIN_MODE_BTN,    INPUT_PULLUP);

  load_config_nvs();

#if KILOCW_TINYUSB_COMPOSITE
  // Configure composite USB device descriptors & <100 mA power budget for iOS/Android
  USB.productName("KiloCW Keyer Hub");
  USB.manufacturerName("KD8UFZ Labs");
  USB.usbPower(90);  // 90 mA maxPower prevents iOS/iPadOS/Android accessory power warnings
  UsbSerial.begin(115200);
  UsbKeyboard.begin();
  UsbVendor.begin();
  USB.begin();
#else
  Serial.begin(115200);
#endif

  // Blink startup mode indicator (1 = KiloCW Native, 2 = Universal HID, 3 = Winkeyer2)
  trigger_mode_led_blink(static_cast<uint8_t>(g_cfg.usb_mode));
}

void loop() {
  service_mode_button();
  service_led_blinks();
  process_serial_input();
  service_physical_paddles();
  service_local_paddle_decoder();
  service_host_tx();
}
