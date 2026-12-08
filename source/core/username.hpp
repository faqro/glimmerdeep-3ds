#pragma once
#include <string>

inline constexpr const char* DEFAULT_USERNAME = "Wanderer";

// Player-typed usernames: only ASCII letters, digits, spaces, underscores and dashes survive, leading/trailing spaces are
// clipped, and a name without at least one letter or digit falls back. Names received from other players must not go through this.
inline std::string sanitizeUsername(const std::string& raw, const std::string& fallback = DEFAULT_USERNAME) {
    std::string cleaned;
    bool alnum = false;
    for (char c : raw) {
        const bool an = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (an || c == ' ' || c == '_' || c == '-') {
            cleaned += c;
            alnum = alnum || an;
        }
    }
    if (!alnum) return fallback;
    const size_t first = cleaned.find_first_not_of(' ');
    const size_t last = cleaned.find_last_not_of(' ');
    return cleaned.substr(first, last - first + 1);
}
