//---------------------------------------------
// @file: core/include/kilocw/dsp/morse_table.hpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Bidirectional International Morse code lookup table for decoding dot/dash patterns and encoding ASCII characters.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#pragma once

#include <string>
#include <string_view>

namespace kilocw::dsp {

/// @brief Static International Morse code lookup utility covering letters, digits, punctuation, and prosigns.
class MorseTable {
public:
    /// @brief Decodes a dot/dash Morse pattern into its corresponding text representation.
    /// @param pattern String view consisting of `'.'` (dit) and `'-'` (dah) characters, e.g. `".-"`.
    /// @return Decoded character string (typically a single uppercase character or prosign such as `"<AR>"`),
    ///         or `"?"` when the pattern is unrecognized.
    static std::string decode(std::string_view pattern);

    /// @brief Encodes an ASCII character (case-insensitive) into its dot/dash Morse pattern.
    /// @param ch Input ASCII character to encode.
    /// @return Non-owning string view of `'.'`/`'-'` elements, or an empty view for spaces or unsupported characters.
    static std::string_view encode(char ch);
};

}  // namespace kilocw::dsp
