// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <string>
#include <vector>

#include "kilocw/types.hpp"

namespace kilocw::adif {

// ADIF 3.1.4 native serializer, band mapper, and real-time file logger.
class AdifLogger {
public:
    AdifLogger() = default;

    // Set default persistent logbook path (e.g. ~/Documents/KiloCW/kilocw_log.adi).
    // Loads any existing records from disk so QSO count & recent list persist.
    bool set_log_path(const std::string& path);
    const std::string& log_path() const noexcept { return log_path_; }

    // Append a new QSO record to memory and immediately flush to the local .adi file.
    // Auto-fills empty fields (UTC date/time, band from freq, mode="CW", RST="599").
    bool log_qso(QsoRecord record);

    // Export all logged QSOs to a standalone ADIF 3.1.4 file at `dest_path`.
    bool export_adif(const std::string& dest_path) const;

    // Read-only view of logged QSOs (chronological order).
    const std::vector<QsoRecord>& records() const noexcept { return records_; }
    size_t count() const noexcept { return records_.size(); }

    // Pure helpers (usable standalone & in unit tests).
    static std::string derive_band_from_freq_mhz(double freq_mhz);
    static std::string derive_band_from_freq_str(const std::string& freq_mhz_str);
    static std::string format_header();
    static std::string format_field(const std::string& tag, const std::string& value);
    static std::string format_multiline_field(const std::string& tag, const std::string& value);
    static std::string format_record(const QsoRecord& rec);
    static std::vector<QsoRecord> parse_adif_content(const std::string& content);

    static std::string current_utc_date();  // YYYYMMDD
    static std::string current_utc_time();  // HHMMSS

private:
    bool ensure_file_with_header() const;

    std::string log_path_;
    std::vector<QsoRecord> records_;
};

}  // namespace kilocw::adif
