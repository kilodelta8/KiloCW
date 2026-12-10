//---------------------------------------------
// @file: core/include/kilocw/keyer/serial_keyer.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Cross-platform POSIX serial CW hardware keyer driver supporting KiloCW Native, K1EL WinKeyer, and DTR/RTS interfaces with self-healing reconnect.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include "kilocw/keyer/keyer_hal.hpp"
#include "kilocw/keyer/keyer_registry.hpp"

namespace kilocw::keyer {

/// @brief Profile-driven cross-platform POSIX serial hardware keyer driver.
/// @details Implements `hal::KeyerDriver` over POSIX termios/ioctl serial ports and supports:
///   - Proprietary KiloCW Hardware Keyer (`115200 8N1`, `ID? -> KILOCW` handshake, `K1`/`K0`/`W<n>`/`X` keying,
///     progress echo polling, and paired 3.5 mm TRS-to-USB audio routing).
///   - K1EL WinKeyer USB / WKUSB-AF / WKmini (`1200 8N2`, Host Mode `0x00 0x02`, WPM `0x02`,
///     Key Immediate `0x11`, Buffer Clear `0x0A`, Host Close `0x00 0x03`).
///   - Generic USB-Serial DTR-key / RTS-PTT interfaces (Digirig, optocoupler cables).
class SerialKeyer final : public hal::KeyerDriver {
public:
    /// @brief Constructs a closed serial keyer driver in default combined backend mode.
    SerialKeyer() = default;

    /// @brief Aborts active keying and closes the open serial descriptor on teardown.
    ~SerialKeyer() override;

    /// @brief Deleted copy constructor (owns a unique OS file descriptor).
    SerialKeyer(const SerialKeyer&) = delete;
    /// @brief Deleted copy assignment operator (owns a unique OS file descriptor).
    SerialKeyer& operator=(const SerialKeyer&) = delete;

    /// @brief Returns the human-readable driver name.
    /// @return Static string `"External USB Hardware Keyer"`.
    const char* name() const noexcept override { return "External USB Hardware Keyer"; }

    /// @brief Sets the low-level keying backend mode used by legacy `open()` calls.
    /// @param backend Keying signaling mode (`KeyerBackend`).
    void set_backend(KeyerBackend backend);

    /// @brief Returns the currently active low-level keying backend mode.
    /// @return Active `KeyerBackend`.
    KeyerBackend backend() const noexcept { return backend_.load(std::memory_order_relaxed); }

    /// @brief Opens a serial port using a declarative `KeyerProfile` and executes protocol initialization.
    /// @details Configures baud rate/framing via termios, runs the KiloCW handshake or WinKeyer Host Mode
    /// initialization sequence, and stores profile metadata for watchdog self-healing reconnects.
    /// @param device_path OS serial port path (e.g. `"/dev/cu.usbmodem101"`).
    /// @param profile Declarative keyer profile specifying protocol, framing, and modem line mapping.
    /// @param require_handshake When `true`, opening fails if the profile's handshake probe does not match.
    /// @return `true` if opened and initialized cleanly; `false` on failure (check `last_error()`).
    bool open_with_profile(const std::string& device_path,
                           const KeyerProfile& profile,
                           bool require_handshake = true);

    /// @brief Backward-compatible open using the currently configured `KeyerBackend` at 115200 baud 8N1.
    /// @param device_path OS serial port path.
    /// @return `true` if opened successfully; `false` on error.
    bool open(const std::string& device_path) override;

    /// @brief Safely releases key-down/PTT, closes WinKeyer Host Mode if active, and closes the POSIX file descriptor.
    void close() override;

    /// @brief Returns whether the serial port file descriptor is currently open.
    /// @return `true` if `fd_ >= 0`; `false` otherwise.
    bool is_open() const noexcept override { return fd_.load(std::memory_order_relaxed) >= 0; }

    /// @brief Returns the currently open serial device path.
    /// @return Copy of the active device path string (empty if closed).
    std::string device_path() const;

    /// @brief Returns the firmware identification banner received during handshake, if any.
    /// @return Copy of the firmware banner string.
    std::string firmware_banner() const;

    /// @brief Returns the most recent serial I/O, open, or handshake error message.
    /// @return Copy of the error description string (empty on clean state).
    std::string last_error() const;

    /// @brief Returns a copy of the currently active `KeyerProfile`.
    /// @return Active `KeyerProfile` structure.
    KeyerProfile active_profile() const;

    /// @brief Asserts or releases transmitter key-down according to the active protocol and modem wiring.
    /// @param down `true` to assert key-down (transmit mark), `false` to release key-up (space).
    void set_key_down(bool down) override;

    /// @brief Asserts or releases the hardware PTT control line when configured in the active profile.
    /// @param active `true` to engage PTT, `false` to release PTT.
    void set_ptt(bool active);

    /// @brief Sends an updated keying speed in WPM to intelligent hardware keyers (KiloCW Native / WinKeyer).
    /// @param wpm Desired keying speed in words per minute.
    void set_wpm(float wpm) override;

    /// @brief Sends an updated sidetone pitch in Hertz to hardware keyers supporting onboard sidetone control.
    /// @param freq_hz Desired sidetone pitch in Hz.
    void set_sidetone_hz(float freq_hz);

    /// @brief Immediately aborts active keying, clears hardware TX buffers, and releases key/PTT lines.
    void abort() override;

    /// @brief Executes a self-healing link health check and attempts transparent reconnection if the port dropped.
    /// @details Sends `\x01PING\n` on KiloCW Native connections, detects disconnected or stale file descriptors,
    /// and attempts a clean close, re-open, `\x01ID?\n` re-handshake, and WPM/sidetone restoration if disconnected.
    /// @return `true` if the serial keyer link is healthy (or was successfully recovered); `false` if unavailable.
    bool check_health_and_reconnect();

    /// @brief Non-blocking poll for `\x02<char>` character progress echo frames emitted by the KiloCW Keyer Hub.
    /// @return String of newly echoed characters received since the previous poll (empty if none).
    std::string poll_progress_echo();

    /// @brief Non-blocking poll for `\x03<char>` locally hand-keyed physical paddle/straight-key echoes.
    /// @details Enables physical paddle CW keyed on the KiloCW Keyer Hub to stream live into KiloCW's TX chat bubbles.
    /// @return String of newly decoded paddle characters received since the previous poll (empty if none).
    std::string poll_paddle_echo();

    /// @brief Sends a single SOH-framed (`\x01<command>\n`) control command to a connected KiloCW Keyer Hub.
    /// @param command Control payload without leading `\x01` or trailing `\n` (e.g. `"HID:VBAND_CTRL"`).
    /// @return `true` if sent to an open KiloCW Native serial port; `false` otherwise.
    bool send_hub_control(const std::string& command);

    /// @brief Configures the connected ESP32-S3 KiloCW Keyer Hub operating mode, HID profile, paddle mode, swap, and buzzer.
    /// @param usb_mode Target USB mode (`"KILOCW"`, `"HID"`, `"WINKEY"`).
    /// @param hid_profile Target HID mapping (`"VBAND_CTRL"`, `"VBAND_BRACKET"`, `"VAIL_RAW"`, `"VAIL_IAMBIC"`, `"SINGLE_SPACE"`, `"SINGLE_PERIOD"`, `"SINGLE_ENTER"`).
    /// @param paddle_mode Target onboard paddle keyer (`"STRAIGHT"`, `"IAMBIC_A"`, `"IAMBIC_B"`, `"ULTIMATIC"`).
    /// @param swap_paddles `true` to swap Dit/Dah paddle polarity (`Reverse`), `false` for `Normal`.
    /// @param buzzer_enabled `true` to enable optional local piezo sidetone buzzer on `GPIO9`.
    /// @return `true` if commands were transmitted to an open KiloCW Native keyer; `false` otherwise.
    bool configure_kilocw_hub(const std::string& usb_mode,
                              const std::string& hid_profile,
                              const std::string& paddle_mode,
                              bool swap_paddles,
                              bool buzzer_enabled);

private:
    /// @brief Configures raw POSIX termios serial parameters (baud rate, 8N1/8N2, no flow control).
    /// @note Caller must hold `mu_`.
    /// @param fd Open POSIX serial file descriptor.
    /// @param baud_rate Serial baud rate in bps.
    /// @param stop_bits Number of stop bits (`1` or `2`).
    /// @return `true` on success; `false` on `tcgetattr`/`tcsetattr` error.
    bool configure_termios_locked(int fd, int baud_rate, int stop_bits);

    /// @brief Executes the KiloCW Native ASCII/binary identification handshake and validates the firmware banner.
    /// @note Caller must hold `mu_`.
    /// @param fd Open POSIX serial file descriptor.
    /// @param profile Profile providing `handshake_cmd` and `handshake_expect`.
    /// @return `true` if the expected banner prefix was received; `false` otherwise.
    bool perform_kilocw_handshake_locked(int fd, const KeyerProfile& profile);

    /// @brief Opens K1EL WinKeyer Host Mode (`0x00 0x02`), verifies revision byte, and applies initial WPM.
    /// @note Caller must hold `mu_`.
    /// @param fd Open POSIX serial file descriptor.
    /// @return `true` if WinKeyer acknowledged Host Mode; `false` on timeout or error.
    bool perform_winkeyer_init_locked(int fd);

    /// @brief Sets or clears a POSIX TIOCM modem control bit (e.g., `TIOCM_DTR`, `TIOCM_RTS`) via `ioctl`.
    /// @note Caller must hold `mu_`.
    /// @param bit POSIX modem status bitmask (`TIOCM_DTR` or `TIOCM_RTS`).
    /// @param high `true` to assert the line high, `false` to deassert low.
    void set_modem_line_locked(int bit, bool high);

    /// @brief Writes raw bytes to the open serial file descriptor and updates `last_error_` on I/O error.
    /// @note Caller must hold `mu_`.
    /// @param data Pointer to bytes to transmit.
    /// @param len Byte length to write.
    void write_bytes_locked(const void* data, size_t len);

    /// @brief Writes a null-terminated ASCII command string to the open serial port.
    /// @note Caller must hold `mu_`.
    /// @param cmd Null-terminated command string.
    void write_command_locked(const char* cmd);

    /// @brief Mutex serializing all serial port state transitions, ioctls, reads, and writes.
    mutable std::mutex mu_;
    /// @brief Open POSIX file descriptor (`-1` when closed).
    std::atomic<int> fd_{-1};
    /// @brief Active low-level keying backend mode.
    std::atomic<KeyerBackend> backend_{KeyerBackend::SerialCombined};
    /// @brief Profile currently governing protocol framing and modem control mapping.
    KeyerProfile active_profile_{};
    /// @brief Cached prior key-down state used to avoid redundant serial transitions.
    bool last_key_down_ = false;
    /// @brief Cached prior PTT state.
    bool ptt_active_ = false;
    /// @brief Active serial device node path while open.
    std::string device_path_;
    /// @brief Last successfully opened device path remembered for automatic reconnection.
    std::string last_known_device_path_;
    /// @brief Last successfully opened profile remembered for automatic reconnection.
    KeyerProfile last_known_profile_{};
    /// @brief Last WPM setting pushed to hardware (re-applied after reconnect).
    float last_wpm_ = kDefaultTxWpm;
    /// @brief Last sidetone pitch pushed to hardware (re-applied after reconnect).
    float last_sidetone_hz_ = kDefaultSidetoneHz;
    /// @brief True once a connection has been established (enables reconnect attempts if USB drops).
    bool had_connection_ = false;
    /// @brief Parser state tracking a trailing `\x02` (TX echo) or `\x03` (paddle echo) prefix across partial reads.
    uint8_t prev_echo_prefix_ = 0;
    /// @brief Buffered `\x02<char>` host TX progress echoes awaiting drain.
    std::string pending_tx_echo_;
    /// @brief Buffered `\x03<char>` physical paddle/straight-key decoded echoes awaiting drain.
    std::string pending_paddle_echo_;
    /// @brief Reads non-blockingly from the open KiloCW Native serial port and demultiplexes `\x02` and `\x03` frames.
    /// @note Caller must hold `mu_`.
    void drain_serial_echoes_locked();
    /// @brief Identification banner reported by the connected keyer firmware.
    std::string firmware_banner_;
    /// @brief Human-readable description of the most recent serial or handshake failure.
    std::string last_error_;
};

}  // namespace kilocw::keyer
