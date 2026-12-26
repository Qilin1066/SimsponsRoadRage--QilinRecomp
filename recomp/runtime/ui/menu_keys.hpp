// The keys' names in the menu's language, for the table of keys on the Controls page: SDL names them in
// English ("Space", "Left Shift"). Apart from menu_text.hpp's phrases, as no text of the code has them.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "menu_text.hpp"

namespace qilin::text {

inline constexpr Phrase kKeyWords[] = {
#include "menu_keys.inc"
};

inline std::string key_words(Language language, std::string_view name) {
    if (language == Language::English) return std::string(name);
    for (const Phrase& key : kKeyWords)
        if (name == key.english) return key.other[static_cast<std::size_t>(language) - 1];
    // "Keypad 8": the word, then the key.
    constexpr std::string_view kKeypad = "Keypad ";
    if (name.starts_with(kKeypad)) return key_words(language, "Keypad") + " " + key_words(language, name.substr(kKeypad.size()));
    return std::string(name);
}

}  // namespace qilin::text
