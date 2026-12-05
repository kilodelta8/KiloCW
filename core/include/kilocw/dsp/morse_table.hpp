// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#pragma once

#include <string>
#include <string_view>

namespace kilocw::dsp {

class MorseTable {
public:
    // Decode a dot/dash pattern (e.g. ".-") into text (usually 1 char, or prosign like "<AR>").
    // Returns "?" for unknown patterns.
    static std::string decode(std::string_view pattern);

    // Encode an ASCII character (case-insensitive) into its dot/dash pattern.
    // Returns empty view for unsupported characters or space.
    static std::string_view encode(char ch);
};

}  // namespace kilocw::dsp
