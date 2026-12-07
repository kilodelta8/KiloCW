//---------------------------------------------
// @file: core/src/adif/adif_logger.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: ADIF 3.1.4 amateur radio QSO logger, parser, atomic file writer, and filtered exporter.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/adif/adif_logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace kilocw::adif {

namespace {
/*
/// @brief Strips leading and trailing ASCII whitespace characters from a string.
/// @param s Input string to trim.
/// @return Copy of @p s with all leading and trailing whitespace removed.
*/
std::string trim(const std::string& s) {
    // Advance start past any leading whitespace using unsigned char to avoid UB in std::isspace.
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    // Retreat end past any trailing whitespace without crossing start.
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    // Extract the trimmed slice.
    return s.substr(start, end - start);
}

/*
/// @brief Converts all ASCII lowercase characters in a string to uppercase.
/// @param s Input string taken by value for in-place transformation.
/// @return Uppercased version of @p s.
*/
std::string to_upper(std::string s) {
    // Transform each byte via unsigned char cast to avoid signed char UB in std::toupper.
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

/// @brief Sanitizes a single-line ADIF field value by flattening newlines and trimming ends.
/// @param s Raw string value intended for a single-line ADIF tag.
/// @return Sanitized single-line string safe for ADIF length-prefixed serialization.
std::string sanitize_adif_value(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    // Replace CR/LF characters with single spaces so single-line ADIF records stay on one line.
    for (char c : s) {
        if (c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    // Remove leading/trailing whitespace introduced by input or newline substitution.
    return trim(out);
}

}  // namespace

/// @brief Returns the current UTC calendar date formatted per ADIF (`YYYYMMDD`).
/// @return 8-character UTC date string suitable for `<QSO_DATE:8>`.
std::string AdifLogger::current_utc_date() {
    // Query system epoch clock and convert to thread-safe broken-down UTC time.
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) {
        utc = std::tm{};
    }
#else
    gmtime_r(&now, &utc);
#endif
    // Format zero-padded YYYYMMDD (tm_year is years since 1900; tm_mon is 0-based).
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return std::string(buf);
}

/// @brief Returns the current UTC wall-clock time formatted per ADIF (`HHMMSS`).
/// @return 6-character UTC time string suitable for `<TIME_ON:6>` / `<TIME_OFF:6>`.
std::string AdifLogger::current_utc_time() {
    // Query system epoch clock and convert to thread-safe broken-down UTC time.
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) {
        utc = std::tm{};
    }
#else
    gmtime_r(&now, &utc);
#endif
    // Format zero-padded 24-hour HHMMSS.
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02d%02d%02d",
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

/// @brief Maps a numeric operating frequency in MHz to its official ADIF 3.1.4 band name.
/// @param f Frequency in megahertz (MHz).
/// @return Lowercase ADIF band designator (e.g. `"20m"`, `"70cm"`), or empty string if out of band.
std::string AdifLogger::derive_band_from_freq_mhz(double f) {
    // Official ADIF 3.1.4 Band Enumeration (MHz): check LF/MF, HF, VHF, and UHF amateur allocations.
    if (f >= 0.1357 && f <= 0.1378) return "2190m";
    if (f >= 0.472 && f <= 0.479) return "630m";
    if (f >= 1.8 && f <= 2.0) return "160m";
    if (f >= 3.5 && f <= 4.0) return "80m";
    if (f >= 5.06 && f <= 5.45) return "60m";
    if (f >= 7.0 && f <= 7.3) return "40m";
    if (f >= 10.1 && f <= 10.15) return "30m";
    if (f >= 14.0 && f <= 14.35) return "20m";
    if (f >= 18.068 && f <= 18.168) return "17m";
    if (f >= 21.0 && f <= 21.45) return "15m";
    if (f >= 24.89 && f <= 24.99) return "12m";
    if (f >= 28.0 && f <= 29.7) return "10m";
    if (f >= 50.0 && f <= 54.0) return "6m";
    if (f >= 70.0 && f <= 71.0) return "4m";
    if (f >= 144.0 && f <= 148.0) return "2m";
    if (f >= 222.0 && f <= 225.0) return "1.25m";
    if (f >= 420.0 && f <= 450.0) return "70cm";
    if (f >= 902.0 && f <= 928.0) return "33cm";
    if (f >= 1240.0 && f <= 1300.0) return "23cm";
    // Frequency does not fall within any supported amateur allocation.
    return "";
}

/// @brief Parses a frequency string in MHz and derives the corresponding ADIF band name.
/// @param freq_mhz_str Textual frequency in MHz (e.g. `"14.035"`).
/// @return ADIF band designator, or empty string if the input is blank, non-numeric, or out of band.
std::string AdifLogger::derive_band_from_freq_str(const std::string& freq_mhz_str) {
    // Reject empty or whitespace-only input before invoking std::stod.
    const std::string cleaned = trim(freq_mhz_str);
    if (cleaned.empty()) {
        return "";
    }
    try {
        // Parse leading floating-point value and ensure at least one character was consumed.
        size_t pos = 0;
        const double val = std::stod(cleaned, &pos);
        if (pos == 0) {
            return "";
        }
        return derive_band_from_freq_mhz(val);
    } catch (...) {
        // Gracefully handle invalid_argument or out_of_range conversion exceptions.
        return "";
    }
}

/// @brief Formats a single-line ADIF data specifier (`<TAG:LEN>VALUE`).
/// @param tag ADIF field name (will be uppercased).
/// @param value Raw field payload (will be sanitized to a single trimmed line).
/// @return Formatted ADIF tag string, or empty string if sanitized @p value is empty.
std::string AdifLogger::format_field(const std::string& tag, const std::string& value) {
    // Sanitize newlines and trim; ADIF omits empty optional fields rather than writing length 0.
    const std::string clean = sanitize_adif_value(value);
    if (clean.empty()) {
        return {};
    }
    // Emit canonical <UPPER_TAG:BYTE_LEN>VALUE representation.
    std::ostringstream oss;
    oss << '<' << to_upper(tag) << ':' << clean.size() << '>' << clean;
    return oss.str();
}

/// @brief Formats a multi-line ADIF 3.1.4 MultilineString field (such as `<NOTES:LEN>`).
/// @param tag ADIF field name (will be uppercased).
/// @param value Raw potentially multi-line text.
/// @return Formatted ADIF tag preserving LF line breaks with exact byte length, or empty if blank.
std::string AdifLogger::format_multiline_field(const std::string& tag, const std::string& value) {
    // ADIF 3.1.4 MultilineString (e.g. <NOTES:len>) preserves line breaks with exact byte length.
    // Strip CR bytes so line endings are normalized to LF across platforms.
    std::string clean;
    clean.reserve(value.size());
    for (char c : value) {
        if (c != '\r') {
            clean.push_back(c);
        }
    }
    // Trim leading blank lines and spaces.
    while (!clean.empty() && (clean.front() == '\n' || clean.front() == ' ')) {
        clean.erase(clean.begin());
    }
    // Trim trailing blank lines and spaces.
    while (!clean.empty() && (clean.back() == '\n' || clean.back() == ' ')) {
        clean.pop_back();
    }
    // Omit the field entirely if nothing remains after trimming.
    if (clean.empty()) {
        return {};
    }
    // Emit length-prefixed ADIF tag where clean.size() matches exact byte count including '\n'.
    std::ostringstream oss;
    oss << '<' << to_upper(tag) << ':' << clean.size() << '>' << clean;
    return oss.str();
}

/// @brief Builds the standard ADIF 3.1.4 file header ending with `<EOH>`.
/// @return Complete ADIF header block including program metadata and UTC creation timestamp.
std::string AdifLogger::format_header() {
    // Leading free-form preamble text is permitted by ADIF before the first header field.
    std::ostringstream oss;
    oss << "Generated by KiloCW - Amateur Radio CW Decoder, Keyer & Logger\n";
    oss << format_field("ADIF_VER", "3.1.4") << '\n';
    oss << format_field("PROGRAMID", "KiloCW") << '\n';
    oss << format_field("PROGRAMVERSION", kVersionString) << '\n';
    oss << format_field("CREATED_TIMESTAMP", current_utc_date() + " " + current_utc_time()) << '\n';
    oss << "<EOH>\n\n";
    return oss.str();
}

/// @brief Serializes a single QsoRecord into an ADIF record line terminated by `<EOR>`.
/// @param rec QSO record structure to serialize.
/// @return ADIF-formatted record string ending with `" <EOR>\n"`.
std::string AdifLogger::format_record(const QsoRecord& rec) {
    std::vector<std::string> fields;
    // Helper lambda formats and appends non-empty single-line ADIF tags in canonical field order.
    auto push = [&](const char* tag, const std::string& val) {
        const std::string f = format_field(tag, val);
        if (!f.empty()) {
            fields.push_back(f);
        }
    };

    // Emit mandatory and optional QSO fields, supplying standard CW defaults when omitted.
    push("CALL", to_upper(rec.callsign));
    push("QSO_DATE", rec.qso_date);
    push("TIME_ON", rec.time_on);
    push("TIME_OFF", rec.time_off);
    push("FREQ", rec.freq_mhz);
    push("BAND", rec.band);
    push("MODE", rec.mode.empty() ? "CW" : to_upper(rec.mode));
    push("RST_SENT", rec.rst_sent.empty() ? "599" : rec.rst_sent);
    push("RST_RCVD", rec.rst_rcvd.empty() ? "599" : rec.rst_rcvd);
    push("CONTEST_ID", to_upper(rec.contest_id));
    push("STATION_CALLSIGN", to_upper(rec.station_callsign));
    push("OPERATOR", rec.operator_name);
    push("MY_GRIDSQUARE", to_upper(rec.my_gridsquare));
    push("MY_RIG", rec.my_rig);
    push("TX_PWR", rec.tx_pwr);
    push("MY_CQ_ZONE", rec.my_cq_zone);
    push("MY_ITU_ZONE", rec.my_itu_zone);
    push("COMMENT", rec.comment);

    // Append optional multi-line QSO chat transcript notes preserving line breaks.
    const std::string notes_field = format_multiline_field("NOTES", rec.notes);
    if (!notes_field.empty()) {
        fields.push_back(notes_field);
    }

    // Join populated fields with single spaces and close the record with <EOR>.
    std::ostringstream oss;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) {
            oss << ' ';
        }
        oss << fields[i];
    }
    oss << " <EOR>\n";
    return oss.str();
}

/// @brief Parses raw ADIF file content into a sequence of QsoRecord structs.
/// @param content Complete ADIF text buffer (with or without a header section).
/// @return Vector of decoded QSO records terminated by `<EOR>` markers.
std::vector<QsoRecord> AdifLogger::parse_adif_content(const std::string& content) {
    std::vector<QsoRecord> result;

    // Skip optional ADIF header section up to and including the case-insensitive <EOH> marker.
    size_t pos = 0;
    const std::string upper_all = to_upper(content);
    const size_t eoh = upper_all.find("<EOH>");
    if (eoh != std::string::npos) {
        pos = eoh + 5;
    }

    QsoRecord current{};
    bool has_fields = false;

    // Scan sequentially for `<...>` tag specifiers across the body of the ADIF stream.
    while (pos < content.size()) {
        const size_t lt = content.find('<', pos);
        if (lt == std::string::npos) {
            break;
        }
        const size_t gt = content.find('>', lt + 1);
        if (gt == std::string::npos) {
            break;
        }

        // Extract specifier text inside angle brackets and advance read cursor past '>'.
        const std::string header = content.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;

        // Tags without a colon are control markers such as <EOR>.
        const size_t colon = header.find(':');
        if (colon == std::string::npos) {
            const std::string marker = to_upper(trim(header));
            if (marker == "EOR" && has_fields) {
                // Commit accumulated record and reset state for the next QSO.
                result.push_back(current);
                current = QsoRecord{};
                has_fields = false;
            }
            continue;
        }

        // Parse `<FIELD_NAME:LENGTH[:DATA_TYPE]>` syntax; ignore optional data-type indicator.
        const std::string tag = to_upper(trim(header.substr(0, colon)));
        const std::string rest = header.substr(colon + 1);
        const size_t colon2 = rest.find(':');
        const std::string len_str = (colon2 == std::string::npos) ? rest : rest.substr(0, colon2);

        // Convert field byte length; skip malformed non-numeric lengths without aborting parse.
        size_t len = 0;
        try {
            len = static_cast<size_t>(std::stoul(len_str));
        } catch (...) {
            continue;
        }

        // Clamp length to remaining buffer bounds in case of a truncated file.
        if (pos + len > content.size()) {
            len = content.size() - pos;
        }
        const std::string val = content.substr(pos, len);
        pos += len;

        // Populate known QsoRecord fields; unknown ADIF tags are consumed and ignored.
        has_fields = true;
        if (tag == "CALL") current.callsign = val;
        else if (tag == "QSO_DATE") current.qso_date = val;
        else if (tag == "TIME_ON") current.time_on = val;
        else if (tag == "TIME_OFF") current.time_off = val;
        else if (tag == "FREQ") current.freq_mhz = val;
        else if (tag == "BAND") current.band = val;
        else if (tag == "MODE") current.mode = val;
        else if (tag == "RST_SENT") current.rst_sent = val;
        else if (tag == "RST_RCVD") current.rst_rcvd = val;
        else if (tag == "CONTEST_ID") current.contest_id = val;
        else if (tag == "STATION_CALLSIGN") current.station_callsign = val;
        else if (tag == "OPERATOR") current.operator_name = val;
        else if (tag == "MY_GRIDSQUARE") current.my_gridsquare = val;
        else if (tag == "MY_RIG") current.my_rig = val;
        else if (tag == "TX_PWR") current.tx_pwr = val;
        else if (tag == "MY_CQ_ZONE") current.my_cq_zone = val;
        else if (tag == "MY_ITU_ZONE") current.my_itu_zone = val;
        else if (tag == "COMMENT") current.comment = val;
        else if (tag == "NOTES") current.notes = val;
    }

    return result;
}

/// @brief Configures the persistent ADIF log path, loads existing QSOs, and performs backup recovery if needed.
/// @param path Filesystem path to the primary `.adi` log file.
/// @return True if the log file was loaded, recovered, or initialized cleanly; false on empty path or I/O failure.
bool AdifLogger::set_log_path(const std::string& path) {
    // Reset in-memory log state for the newly requested path.
    log_path_ = path;
    records_.clear();

    if (log_path_.empty()) {
        return false;
    }

    // Ensure parent directories exist before probing or creating log files.
    std::error_code ec;
    const std::filesystem::path p(log_path_);
    const std::filesystem::path bak(log_path_ + ".bak");
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }

    // Helper lambda reads and parses an entire ADIF file into a vector of QsoRecord entries.
    auto read_file_records = [](const std::filesystem::path& fpath) -> std::vector<QsoRecord> {
        std::ifstream ifs(fpath);
        if (!ifs.is_open()) {
            return {};
        }
        std::ostringstream ss;
        ss << ifs.rdbuf();
        return parse_adif_content(ss.str());
    };

    if (std::filesystem::exists(p, ec)) {
        records_ = read_file_records(p);
        // Self-healing backup recovery: if primary log was truncated/corrupted (0 valid QSOs)
        // while a valid .bak exists, automatically restore from backup.
        if (records_.empty() && std::filesystem::exists(bak, ec)) {
            auto recovered = read_file_records(bak);
            if (!recovered.empty()) {
                records_ = std::move(recovered);
                (void)write_atomic(log_path_, records_, false);
            }
        }
    } else if (std::filesystem::exists(bak, ec)) {
        // Primary log is missing but a backup survives; recover and rewrite primary atomically.
        records_ = read_file_records(bak);
        return write_atomic(log_path_, records_, false);
    } else {
        // Neither primary nor backup exists yet; initialize a fresh file with an ADIF header.
        return ensure_file_with_header();
    }
    return true;
}

/// @brief Atomically writes a complete ADIF file via a `.tmp` staging file and optional `.bak` snapshot.
/// @param dest_path Target filesystem path to write.
/// @param recs Collection of QSO records to serialize after the ADIF header.
/// @param maintain_backup If true, copies any non-empty existing target file to `dest_path + ".bak"` prior to swap.
/// @return True on successful write and swap; false on invalid path or I/O error.
bool AdifLogger::write_atomic(const std::string& dest_path,
                              const std::vector<QsoRecord>& recs,
                              bool maintain_backup) const {
    if (dest_path.empty()) {
        return false;
    }
    // Create missing parent directories quietly (non-throwing error_code overload).
    std::error_code ec;
    const std::filesystem::path target(dest_path);
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
    }

    const std::filesystem::path tmp_path(dest_path + ".tmp");
    const std::filesystem::path bak_path(dest_path + ".bak");

    {
        // Write header and all records to temporary file in binary mode to guarantee exact LF byte counts.
        std::ofstream ofs(tmp_path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!ofs.is_open()) {
            return false;
        }
        ofs << format_header();
        for (const auto& rec : recs) {
            ofs << format_record(rec);
        }
        ofs.flush();
        // Verify stream health before replacing the live log; remove partial temp file on failure.
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmp_path, ec);
            return false;
        }
    }

    // Preserve previous valid primary file as .bak before atomic swap.
    if (maintain_backup && std::filesystem::exists(target, ec) && std::filesystem::file_size(target, ec) > 0) {
        std::filesystem::copy_file(target, bak_path, std::filesystem::copy_options::overwrite_existing, ec);
    }

    // Atomically move staged file into place on the same filesystem.
    std::filesystem::rename(tmp_path, target, ec);
    if (ec) {
        // Fallback copy+remove if rename across devices/filesystems or Windows target lock fails.
        ec.clear();
        std::filesystem::copy_file(tmp_path, target, std::filesystem::copy_options::overwrite_existing, ec);
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return !ec;
    }
    return true;
}

/// @brief Ensures the configured primary log file exists and is non-empty, writing a header if needed.
/// @return True if the file exists with content or was initialized successfully; false otherwise.
bool AdifLogger::ensure_file_with_header() const {
    if (log_path_.empty()) {
        return false;
    }
    std::error_code ec;
    const std::filesystem::path p(log_path_);
    // Initialize an empty or absent file with a valid ADIF header and zero QSO records.
    if (!std::filesystem::exists(p, ec) || std::filesystem::file_size(p, ec) == 0) {
        return write_atomic(log_path_, {}, false);
    }
    return true;
}

/// @brief Normalizes, appends, and persists a new QSO record to the active log.
/// @param record QSO record to log (taken by value so defaults and sanitization can be applied).
/// @return True if the record was accepted and persisted (or stored in memory when no path is set); false if callsign is empty or disk write fails.
bool AdifLogger::log_qso(QsoRecord record) {
    // Callsign is the minimum mandatory identifier for a valid QSO record.
    record.callsign = to_upper(trim(record.callsign));
    if (record.callsign.empty()) {
        return false;
    }

    // Auto-fill missing UTC date/time stamps at logging time.
    if (record.qso_date.empty()) {
        record.qso_date = current_utc_date();
    }
    if (record.time_on.empty()) {
        record.time_on = current_utc_time();
    }
    if (record.time_off.empty()) {
        record.time_off = current_utc_time();
    }
    // Trim frequency and automatically derive ADIF band if caller left band empty.
    record.freq_mhz = trim(record.freq_mhz);
    if (record.band.empty() && !record.freq_mhz.empty()) {
        record.band = derive_band_from_freq_str(record.freq_mhz);
    }
    // Apply standard CW mode and 599 RST defaults when unspecified.
    if (record.mode.empty()) {
        record.mode = "CW";
    }
    if (record.rst_sent.empty()) {
        record.rst_sent = "599";
    }
    if (record.rst_rcvd.empty()) {
        record.rst_rcvd = "599";
    }
    // Normalize contest identifier and single-line comment before storing.
    record.contest_id = to_upper(sanitize_adif_value(record.contest_id));
    record.comment = sanitize_adif_value(record.comment);

    // Auto-populate station metadata from the active StationProfile when omitted on the record.
    if (record.station_callsign.empty() && !station_profile_.station_callsign.empty()) {
        record.station_callsign = to_upper(sanitize_adif_value(station_profile_.station_callsign));
    }
    if (record.operator_name.empty() && !station_profile_.operator_name.empty()) {
        record.operator_name = sanitize_adif_value(station_profile_.operator_name);
    }
    if (record.my_gridsquare.empty() && !station_profile_.my_gridsquare.empty()) {
        record.my_gridsquare = to_upper(sanitize_adif_value(station_profile_.my_gridsquare));
    }
    if (record.my_rig.empty() && !station_profile_.my_rig.empty()) {
        record.my_rig = sanitize_adif_value(station_profile_.my_rig);
    }
    if (record.tx_pwr.empty() && !station_profile_.tx_pwr.empty()) {
        record.tx_pwr = sanitize_adif_value(station_profile_.tx_pwr);
    }
    if (record.my_cq_zone.empty() && !station_profile_.my_cq_zone.empty()) {
        record.my_cq_zone = sanitize_adif_value(station_profile_.my_cq_zone);
    }
    if (record.my_itu_zone.empty() && !station_profile_.my_itu_zone.empty()) {
        record.my_itu_zone = sanitize_adif_value(station_profile_.my_itu_zone);
    }

    records_.push_back(record);

    // Flush the full log atomically (updating .bak) whenever a backing file path is configured.
    if (!log_path_.empty()) {
        return write_atomic(log_path_, records_, true);
    }
    return true;
}

/// @brief Exports all currently loaded QSO records to a separate ADIF file.
/// @param dest_path Destination file path for the exported ADIF file.
/// @return True if export succeeded; false on I/O error.
bool AdifLogger::export_adif(const std::string& dest_path) const {
    return write_atomic(dest_path, records_, false);
}

/// @brief Exports only QSO records matching a specific contest identifier.
/// @param dest_path Destination file path for the filtered ADIF export.
/// @param contest_id Case-insensitive contest ID filter (e.g. `"POTA"`, `"CQ-WW-CW"`).
/// @return True if export succeeded; false on I/O error.
bool AdifLogger::export_adif_by_contest(const std::string& dest_path,
                                        const std::string& contest_id) const {
    // Normalize target contest ID once and filter records by exact case-insensitive match.
    const std::string target = to_upper(trim(contest_id));
    std::vector<QsoRecord> filtered;
    for (const auto& rec : records_) {
        if (to_upper(trim(rec.contest_id)) == target) {
            filtered.push_back(rec);
        }
    }
    return write_atomic(dest_path, filtered, false);
}

/// @brief Exports QSO records whose `qso_date` falls within an inclusive `YYYYMMDD` date range.
/// @param dest_path Destination file path for the filtered ADIF export.
/// @param start_date_yyyymmdd Inclusive lower bound (`YYYYMMDD`), or empty for unbounded start.
/// @param end_date_yyyymmdd Inclusive upper bound (`YYYYMMDD`), or empty for unbounded end.
/// @return True if export succeeded; false on I/O error.
bool AdifLogger::export_adif_by_date_range(const std::string& dest_path,
                                           const std::string& start_date_yyyymmdd,
                                           const std::string& end_date_yyyymmdd) const {
    const std::string start = trim(start_date_yyyymmdd);
    const std::string end = trim(end_date_yyyymmdd);
    std::vector<QsoRecord> filtered;
    // Lexicographical comparison is exact for fixed-width YYYYMMDD strings.
    for (const auto& rec : records_) {
        const bool ge_start = start.empty() || rec.qso_date >= start;
        const bool le_end = end.empty() || rec.qso_date <= end;
        if (ge_start && le_end) {
            filtered.push_back(rec);
        }
    }
    return write_atomic(dest_path, filtered, false);
}

}  // namespace kilocw::adif
