//---------------------------------------------
// @file: core/include/kilocw/diagnostics/error_reporter.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Centralized diagnostic error report builder targeting GitHub Issues and maintainer email
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <mutex>
#include <string>

#include "kilocw/types.hpp"

namespace kilocw::diagnostics {

/// @brief Canonical destinations for KiloCW diagnostic error reports.
inline constexpr const char* kGitHubIssuesUrl = "https://github.com/kilodelta8/KiloCW/issues/new";
inline constexpr const char* kMaintainerEmail = "kilo.kilo.delta8@gmail.com";

/// @brief Structured error report captured by any KiloCW subsystem (CoreAudio, ALSA, Serial, DSP, ADIF).
struct ErrorReport {
    std::string component;      ///< Subsystem emitting the error (e.g., "CoreAudio", "SerialKeyer", "ADIF").
    std::string summary;        ///< Concise human-readable error message.
    std::string details;        ///< Extended technical context, exception reason, or stack/device info.
    std::string platform_info;  ///< OS / architecture string (e.g., "macOS 15.8.3 (x86_64)" or "Linux").
    std::string utc_timestamp;  ///< UTC timestamp when error occurred ("YYYY-MM-DD HH:MM:SSZ").
};

/// @brief Thread-safe diagnostic reporter that stores the latest error and formats
///        pre-filled GitHub Issue URLs, mailto links, and plain-text terminal summaries.
class ErrorReporter {
public:
    ErrorReporter() = default;

    /// @brief Record a new error report as the latest diagnostic event.
    /// @param component Subsystem name (e.g., "CoreAudio", "SerialKeyer", "ADIF").
    /// @param summary Short error summary.
    /// @param details Optional technical details / NSException reason / OSStatus.
    /// @param platform_info Host OS and architecture metadata.
    void record(const std::string& component,
                const std::string& summary,
                const std::string& details,
                const std::string& platform_info);

    /// @brief Clear the currently recorded error report.
    void clear();

    /// @brief Check whether an active error report is stored.
    bool has_error() const;

    /// @brief Retrieve a copy of the latest recorded error report.
    ErrorReport latest() const;

    /// @brief Build a pre-filled GitHub Issue creation URL for the given report.
    /// @param report Error report to encode into query parameters.
    /// @return Ready-to-open HTTPS URL targeting github.com/kilodelta8/KiloCW/issues/new.
    static std::string build_github_issue_url(const ErrorReport& report);

    /// @brief Build a pre-filled mailto: URL targeting kilo.kilo.delta8@gmail.com.
    /// @param report Error report to encode into subject/body query parameters.
    /// @return Ready-to-open mailto: URI.
    static std::string build_mailto_url(const ErrorReport& report);

    /// @brief Format a clean plain-text diagnostic block suitable for clipboard or stderr.
    /// @param report Error report to format.
    /// @return Multi-line human-readable report including GitHub and email instructions.
    static std::string format_plain_text(const ErrorReport& report);

    /// @brief RFC 3986 percent-encoding helper for query parameter values.
    static std::string url_encode(const std::string& input);

private:
    static std::string current_utc_iso();

    mutable std::mutex mu_;
    bool has_error_ = false;
    ErrorReport latest_{};
};

}  // namespace kilocw::diagnostics
