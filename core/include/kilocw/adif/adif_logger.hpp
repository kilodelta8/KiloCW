//---------------------------------------------
// @file: core/include/kilocw/adif/adif_logger.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native ADIF 3.1.4 serializer, parser, band mapper, and atomic persistent QSO logbook writer.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::adif {

/// @brief ADIF 3.1.4 native serializer, band mapper, parser, and real-time persistent file logger.
/// @details Maintains an in-memory chronological vector of `QsoRecord` entries synchronized with
/// an on-disk `.adi` logbook file using atomic write-and-rename persistence and backup retention.
/// Supports full log exports as well as filtered exports by contest identifier or UTC date range.
class AdifLogger {
public:
    /// @brief Constructs an empty ADIF logger with no active file path attached.
    AdifLogger() = default;

    /// @brief Sets the persistent logbook file path and loads any existing QSO records from disk.
    /// @details Creates parent directories and initializes a valid ADIF 3.1.4 header if the target
    /// file does not yet exist (e.g. `~/Documents/KiloCW/kilocw_log.adi`).
    /// @param path Filesystem path to the persistent `.adi` logbook file.
    /// @return `true` if the path was initialized/loaded successfully; `false` on I/O failure.
    bool set_log_path(const std::string& path);

    /// @brief Configures operator/station defaults auto-populated into every newly logged ADIF 3.1.4 record.
    /// @param profile Station profile (`STATION_CALLSIGN`, `OPERATOR`, `MY_GRIDSQUARE`, `MY_RIG`, `TX_PWR`, zones).
    void set_station_profile(const StationProfile& profile) { station_profile_ = profile; }

    /// @brief Returns the active station profile used to auto-populate ADIF 3.1.4 station fields.
    const StationProfile& station_profile() const noexcept { return station_profile_; }

    /// @brief Returns the currently configured persistent logbook path.
    /// @return Reference to the active logbook path string (empty if unset).
    const std::string& log_path() const noexcept { return log_path_; }

    /// @brief Appends a QSO record to memory and immediately flushes the logbook atomically to disk.
    /// @details Automatically fills omitted fields: UTC date/time (`YYYYMMDD` / `HHMMSS`),
    /// amateur band derived from `freq_mhz`, default mode `"CW"`, and default signal reports `"599"`.
    /// @param record QSO record to normalize, store, and persist.
    /// @return `true` if the record was stored and written to disk (or stored in memory when no path is set); `false` on write error.
    bool log_qso(QsoRecord record);

    /// @brief Exports all logged QSO records to a standalone ADIF 3.1.4 file.
    /// @param dest_path Destination filesystem path for the exported `.adi` file.
    /// @return `true` on successful atomic write; `false` otherwise.
    bool export_adif(const std::string& dest_path) const;

    /// @brief Exports only QSO records matching `contest_id` (case-insensitive) to a standalone ADIF file.
    /// @param dest_path Destination filesystem path for the exported `.adi` file.
    /// @param contest_id ADIF `<CONTEST_ID>` filter string (e.g. `"POTA"`, `"CWT"`).
    /// @return `true` on successful atomic write; `false` otherwise.
    bool export_adif_by_contest(const std::string& dest_path,
                                const std::string& contest_id) const;

    /// @brief Exports only QSO records whose `QSO_DATE` falls within `[start_date_yyyymmdd, end_date_yyyymmdd]` inclusive.
    /// @param dest_path Destination filesystem path for the exported `.adi` file.
    /// @param start_date_yyyymmdd Inclusive start date in `YYYYMMDD` format (empty for unbounded lower end).
    /// @param end_date_yyyymmdd Inclusive end date in `YYYYMMDD` format (empty for unbounded upper end).
    /// @return `true` on successful atomic write; `false` otherwise.
    bool export_adif_by_date_range(const std::string& dest_path,
                                   const std::string& start_date_yyyymmdd,
                                   const std::string& end_date_yyyymmdd) const;

    /// @brief Returns a read-only chronological view of all logged QSO records.
    /// @return Const reference to the internal QSO record vector.
    const std::vector<QsoRecord>& records() const noexcept { return records_; }

    /// @brief Returns the total number of logged QSO records currently in memory.
    /// @return QSO record count.
    size_t count() const noexcept { return records_.size(); }

    /// @brief Maps a numeric frequency in megahertz to its standard ADIF 3.1.4 amateur band name.
    /// @param freq_mhz Operating frequency in MHz (e.g. `7.030`).
    /// @return Standard ADIF band string (e.g. `"40m"`), or empty string if outside amateur allocations.
    static std::string derive_band_from_freq_mhz(double freq_mhz);

    /// @brief Parses a frequency string in megahertz and maps it to its ADIF amateur band name.
    /// @param freq_mhz_str String representation of frequency in MHz (e.g. `"14.028"`).
    /// @return Standard ADIF band string, or empty string if unparseable or out of band.
    static std::string derive_band_from_freq_str(const std::string& freq_mhz_str);

    /// @brief Generates the standard ADIF 3.1.4 file header including `<ADIF_VER>`, `<PROGRAMID>`, `<PROGRAMVERSION>`, and `<EOH>`.
    /// @return Formatted ADIF header string.
    static std::string format_header();

    /// @brief Formats a single-line ADIF tag/length/value field (`<TAG:LEN>VALUE`).
    /// @param tag Uppercase ADIF field identifier (e.g. `"CALL"`).
    /// @param value Field value; returns an empty string if `value` is empty.
    /// @return Formatted ADIF field string with trailing space, or empty string.
    static std::string format_field(const std::string& tag, const std::string& value);

    /// @brief Formats a multi-line ADIF field such as `<NOTES>`, preserving line breaks and exact byte count.
    /// @param tag Uppercase ADIF field identifier (e.g. `"NOTES"`).
    /// @param value Multi-line field text; returns an empty string if `value` is empty.
    /// @return Formatted ADIF field string with accurate byte length prefix, or empty string.
    static std::string format_multiline_field(const std::string& tag, const std::string& value);

    /// @brief Serializes a complete `QsoRecord` into an ADIF 3.1.4 record terminated by `<EOR>`.
    /// @param rec QSO record to serialize.
    /// @return Complete ADIF record string ending in `<EOR>\n`.
    static std::string format_record(const QsoRecord& rec);

    /// @brief Parses raw ADIF file text into a vector of `QsoRecord` structures.
    /// @param content Full text contents of an `.adi` file.
    /// @return Vector of parsed QSO records in file order.
    static std::vector<QsoRecord> parse_adif_content(const std::string& content);

    /// @brief Returns the current UTC calendar date formatted as `YYYYMMDD`.
    /// @return Eight-character UTC date string.
    static std::string current_utc_date();  // YYYYMMDD

    /// @brief Returns the current UTC wall-clock time formatted as `HHMMSS`.
    /// @return Six-character UTC time string.
    static std::string current_utc_time();  // HHMMSS

private:
    /// @brief Atomically writes a set of QSO records to `dest_path` via a temporary file and rename.
    /// @param dest_path Final target `.adi` file path.
    /// @param recs Records to serialize after the ADIF header.
    /// @param maintain_backup When `true`, rotates the prior logbook file to a `.bak` backup before replacing.
    /// @return `true` if the atomic write succeeded; `false` on I/O error.
    bool write_atomic(const std::string& dest_path,
                      const std::vector<QsoRecord>& recs,
                      bool maintain_backup) const;

    /// @brief Ensures `log_path_` exists on disk and contains at least a valid ADIF 3.1.4 header.
    /// @return `true` if the file exists or was successfully initialized; `false` on I/O error.
    bool ensure_file_with_header() const;

    /// @brief Active persistent `.adi` file path on disk.
    std::string log_path_;
    /// @brief Chronological in-memory store of logged QSO records.
    std::vector<QsoRecord> records_;
    /// @brief Operator & station profile auto-populated into exported ADIF 3.1.4 records.
    StationProfile station_profile_;
};

}  // namespace kilocw::adif
