// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw/dsp/morse_table.hpp"

#include <array>
#include <cctype>

namespace kilocw::dsp {

namespace {

struct MorseEntry {
    const char* pattern;
    const char* text;
    char key;  // uppercase ASCII for encoding, '\0' for prosigns
};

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

    // Amateur radio prosigns (decode-only)
    {"...-.-", "<SK>", '\0'},
    {"-...-.-", "<BK>", '\0'},
    {"...---...", "<SOS>", '\0'},
    {"........", "<HH>", '\0'},
    {"-.-.-", "<CT>", '\0'},
    {"..-.-", "<INT>", '\0'},
    {".--.-", "<AA>", '\0'},
}};

}  // namespace

std::string MorseTable::decode(std::string_view pattern) {
    if (pattern.empty()) {
        return {};
    }
    for (const auto& entry : kTable) {
        if (pattern == entry.pattern) {
            return entry.text;
        }
    }
    return "?";
}

std::string_view MorseTable::encode(char ch) {
    const unsigned char uch = static_cast<unsigned char>(ch);
    const char upper = static_cast<char>(std::toupper(uch));
    if (upper == '\0' || upper == ' ') {
        return {};
    }
    for (const auto& entry : kTable) {
        if (entry.key == upper) {
            return entry.pattern;
        }
    }
    return {};
}

}  // namespace kilocw::dsp
