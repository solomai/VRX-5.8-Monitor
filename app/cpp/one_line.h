// SPDX-License-Identifier: GPL-2.0-only
// A long message as one log line. Qt, for example, adds the whole shader text to an error in it
#pragma once
#include <cctype>
#include <string>
#include <string_view>

// The first non-empty line, and if it ends with a colon, the second too, no longer than most bytes: "Failed to compile
// shader: 0:16: Undeclared variable 'corner' (+19 lines)"
inline std::string one_line(std::string_view text, size_t most = 400) {
    std::string out;
    size_t more = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view one = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        while (!one.empty() && std::isspace(static_cast<unsigned char>(one.back()))) one.remove_suffix(1);
        while (!one.empty() && std::isspace(static_cast<unsigned char>(one.front()))) one.remove_prefix(1);
        if (one.empty()) continue;
        if (out.empty() || (more == 0 && out.back() == ':')) out += (out.empty() ? "" : " ") + std::string(one);
        else more++;
    }
    if (out.size() > most) {
        size_t cut = most;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) cut--;  // not in the middle of a UTF-8 letter
        out = out.substr(0, cut) + "...";
    }
    if (more) out += " (+" + std::to_string(more) + (more == 1 ? " line)" : " lines)");
    return out;
}
