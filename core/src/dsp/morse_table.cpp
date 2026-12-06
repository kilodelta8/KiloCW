//---------------------------------------------
// @file: core/src/dsp/morse_table.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: International Morse Code bidirectional lookup table for letters, digits, punctuation, and amateur prosigns.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#include "kilocw/dsp/morse_table.hpp"

#include <array>
#include <cctype>

namespace kilocw::dsp {

namespace {

/// @brief Single bidirectional entry in the International Morse Code lookup table.
struct MorseEntry {
    const char* pattern;  ///< Dit/dah sequence using '.' and '-' characters.
    const char* text;     ///< Decoded textual representation (single char or prosign token like `"<SK>"`).
    char key;  // uppercase ASCII for encoding, '\0' for prosigns
};

/// @brief Complete compile-time International Morse Code table (26 letters, 10 digits, 17 punctuation symbols, 7 prosigns).
constexpr std::array<MorseEntry, 60> kTable = {{
    // Letters A-Z
    {".-", "A", 'A'},
    {"-...", "B", 'B'},
    {"-.-.", "C", 'C'},
    {"-..", "D", 'D'},
    {".", "E", 'E'},
    {"..-.", "F", 'F'},
    {"--.", "G", 'G'},
    {"....", "H", 'H'},
    {"..", "I", 'I'},
    {".---", "J", 'J'},
    {"-.-", "K", 'K'},
    {".-..", "L", 'L'},
    {"--", "M", 'M'},
    {"-.", "N", 'N'},
    {"---", "O", 'O'},
    {".--.", "P", 'P'},
    {"--.-", "Q", 'Q'},
    {".-.", "R", 'R'},
    {"...", "S", 'S'},
    {"-", "T", 'T'},
    {"..-", "U", 'U'},
    {"...-", "V", 'V'},
    {".--", "W", 'W'},
    {"-..-", "X", 'X'},
    {"-.--", "Y", 'Y'},
    {"--..", "Z", 'Z'},

    // Digits 0-9
    {"-----", "0", '0'},
    {".----", "1", '1'},
    {"..---", "2", '2'},
    {"...--", "3", '3'},
    {"....-", "4", '4'},
    {".....", "5", '5'},
    {"-....", "6", '6'},
    {"--...", "7", '7'},
    {"---..", "8", '8'},
    {"----.", "9", '9'},

    // Punctuation & common CW characters
    {".-.-.-", ".", '.'},
    {"--..--", ",", ','},
    {"..--..", "?", '?'},
    {"-..-.", "/", '/'},
    {"-....-", "-", '-'},
    {"-...-", "=", '='},      // Also <BT>
    {".-.-.", "+", '+'},      // Also <AR>
    {".----.", "'", '\''},
    {"-.-.--", "!", '!'},
    {"-.--.", "(", '('},      // Also <KN>
    {"-.--.-", ")", ')'},
    {".-...", "&", '&'},      // Also <AS>
    {"---...", ":", ':'},
    {"-.-.-.", ";", ';'},
    {"..--.-", "_", '_'},
    {".-..-.", "\"", '"'},
    {".--.-.", "@", '@'},

    // Amateur radio prosigns (decode-only; key == '\0' prevents single-char encode collision)
    {"...-.-", "<SK>", '\0'},
    {"-...-.-", "<BK>", '\0'},
    {"...---...", "<SOS>", '\0'},
    {"........", "<HH>", '\0'},
    {"-.-.-", "<CT>", '\0'},
    {"..-.-", "<INT>", '\0'},
    {".--.-", "<AA>", '\0'},
}};

}  // namespace

/// @brief Decodes a dit/dah Morse pattern into its corresponding character or amateur prosign string.
/// @param pattern Sequence of `'.'` and `'-'` elements.
/// @return Decoded character/prosign string, empty string if @p pattern is empty, or `"?"` for unrecognized patterns.
std::string MorseTable::decode(std::string_view pattern) {
    // Empty pattern carries no symbol and emits nothing.
    if (pattern.empty()) {
        return {};
    }
    // Linear scan over the 60-entry constexpr table is cache-resident and executes in a few dozen nanoseconds.
    for (const auto& entry : kTable) {
        if (pattern == entry.pattern) {
            return entry.text;
        }
    }
    // Emit standard '?' placeholder when a corrupted or non-standard sequence is received.
    return "?";
}

/// @brief Encodes an ASCII character (case-insensitive) into its International Morse dit/dah string.
/// @param ch Input ASCII character to encode.
/// @return Non-owning view of the static Morse pattern (e.g. `".-"` for `'a'`/`'A'`), or empty view if unsupported/space.
std::string_view MorseTable::encode(char ch) {
    // Convert via unsigned char to avoid signed-char UB in std::toupper.
    const unsigned char uch = static_cast<unsigned char>(ch);
    const char upper = static_cast<char>(std::toupper(uch));
    // NUL and space have no mark pattern (spaces are handled as 7-dit word gaps by callers).
    if (upper == '\0' || upper == ' ') {
        return {};
    }
    // Match against encodable entries (decode-only prosigns have key == '\0' and cannot match).
    for (const auto& entry : kTable) {
        if (entry.key == upper) {
            return entry.pattern;
        }
    }
    return {};
}

}  // namespace kilocw::dsp
