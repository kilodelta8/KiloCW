//---------------------------------------------
// @file: core/src/diagnostics/error_reporter.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Implementation of KiloCW diagnostic error report formatting (GitHub Issues & email)
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/diagnostics/error_reporter.hpp"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <sstream>

namespace kilocw::diagnostics {

/// @brief Formats the current wall-clock UTC timestamp as "YYYY-MM-DD HH:MM:SSZ".
std::string ErrorReporter::current_utc_iso() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &now) != 0) {
        utc = std::tm{};
    }
#else
    gmtime_r(&now, &utc);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

/// @brief RFC 3986 percent-encoding for safe URL query string construction.
std::string ErrorReporter::url_encode(const std::string& input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2);
    for (unsigned char c : input) {
        if (std::isalnum(static_cast<int>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.append("%20");
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

/// @brief Stores a new structured diagnostic error under mutex protection.
void ErrorReporter::record(const std::string& component,
                           const std::string& summary,
                           const std::string& details,
                           const std::string& platform_info) {
    std::lock_guard<std::mutex> lock(mu_);
    latest_.component = component.empty() ? "General" : component;
    latest_.summary = summary;
    latest_.details = details;
    latest_.platform_info = platform_info;
    latest_.utc_timestamp = current_utc_iso();
    has_error_ = true;
}

/// @brief Clears any active recorded error report.
void ErrorReporter::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    has_error_ = false;
    latest_ = ErrorReport{};
}

/// @brief Returns true if an error report has been recorded since last clear().
bool ErrorReporter::has_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return has_error_;
}

/// @brief Returns a thread-safe snapshot of the most recent ErrorReport.
ErrorReport ErrorReporter::latest() const {
    std::lock_guard<std::mutex> lock(mu_);
    return latest_;
}

/// @brief Formats a structured Markdown/plain-text body shared by GitHub Issues, email, and stderr.
std::string ErrorReporter::format_plain_text(const ErrorReport& report) {
    std::ostringstream oss;
    oss << "KiloCW Diagnostic Error Report\n"
        << "==============================\n"
        << "Version:   KiloCW v" << kVersionString << "\n"
        << "Timestamp: " << (report.utc_timestamp.empty() ? current_utc_iso() : report.utc_timestamp) << "\n"
        << "Platform:  " << (report.platform_info.empty() ? "Unknown" : report.platform_info) << "\n"
        << "Component: " << (report.component.empty() ? "General" : report.component) << "\n"
        << "Summary:   " << report.summary << "\n";
    if (!report.details.empty()) {
        oss << "\nTechnical Details:\n" << report.details << "\n";
    }
    oss << "\nReport Destination:\n"
        << "  GitHub Issues: " << kGitHubIssuesUrl << "\n"
        << "  Email:         " << kMaintainerEmail << "\n";
    return oss.str();
}

/// @brief Builds a pre-populated GitHub New Issue URL with title, bug label, and diagnostic body.
std::string ErrorReporter::build_github_issue_url(const ErrorReport& report) {
    const std::string title =
        "[Bug][" + (report.component.empty() ? std::string("General") : report.component) + "] " +
        (report.summary.empty() ? std::string("Error report") : report.summary);

    // Trim body to a safe URL query length so browsers/GitHub accept it cleanly
    std::string body = format_plain_text(report);
    if (body.size() > 1800) {
        body.resize(1800);
        body += "\n...(truncated)\n";
    }

    return std::string(kGitHubIssuesUrl) +
           "?labels=bug&title=" + url_encode(title) +
           "&body=" + url_encode(body);
}

/// @brief Builds a pre-populated mailto: URI addressed to kilo.kilo.delta8@gmail.com.
std::string ErrorReporter::build_mailto_url(const ErrorReport& report) {
    const std::string subject =
        "KiloCW v" + std::string(kVersionString) + " Error Report [" +
        (report.component.empty() ? std::string("General") : report.component) + "]";

    std::string body = format_plain_text(report);
    if (body.size() > 1800) {
        body.resize(1800);
        body += "\n...(truncated)\n";
    }

    return std::string("mailto:") + kMaintainerEmail +
           "?subject=" + url_encode(subject) +
           "&body=" + url_encode(body);
}

}  // namespace kilocw::diagnostics
