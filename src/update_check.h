#pragma once
// The optional update notice: asks GitHub for the version of the latest
// release and nothing else. It never downloads or installs anything; the app
// only opens the release page when the user asks for it.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <array>
#include <cstddef>
#include <memory>
#include <string>

namespace clickshade {

using VersionNumber = std::array<unsigned, 3>;

// Accepts "1.2", "v1.2" and "v1.2.3" and nothing else, so text from the
// network never reaches the interface: only the parsed numbers do.
inline bool ParseVersion(const std::wstring& text, VersionNumber& version) noexcept {
    version = {};
    std::size_t at = !text.empty() && (text[0] == L'v' || text[0] == L'V') ? 1 : 0;
    std::size_t part = 0;
    unsigned digits = 0;
    for (; at < text.size(); ++at) {
        if (text[at] == L'.') {
            if (!digits || ++part == version.size()) return false;
            digits = 0;
        } else if (text[at] >= L'0' && text[at] <= L'9' && ++digits <= 5) {
            version[part] = version[part] * 10 + static_cast<unsigned>(text[at] - L'0');
        } else return false;
    }
    return digits && part;
}

// "1.2", or "1.2.3" when the third number is used.
inline std::wstring VersionText(const VersionNumber& version) {
    return std::to_wstring(version[0]) + L"." + std::to_wstring(version[1]) +
           (version[2] ? L"." + std::to_wstring(version[2]) : std::wstring());
}

inline bool IsNewerVersion(const std::wstring& candidate, const std::wstring& current) noexcept {
    VersionNumber first{}, second{};
    return ParseVersion(candidate, first) && ParseVersion(current, second) && first > second;
}

// The value of "tag_name" in the release object itself. Nested objects and
// text inside the release notes that looks the same are skipped.
inline std::string ReleaseTag(const std::string& json) {
    int depth = 0;
    std::size_t at = 0;
    const auto text = [&](std::string& value) { // json[at] is the opening quote.
        value.clear();
        for (++at; at < json.size(); ++at) {
            if (json[at] == '"') { ++at; return true; }
            if (json[at] == '\\' && ++at == json.size()) return false;
            value.push_back(json[at]);
        }
        return false;
    };
    const auto space = [&] {
        while (at < json.size() && (json[at] == ' ' || json[at] == '\t' || json[at] == '\r' || json[at] == '\n')) ++at;
    };
    std::string value;
    while (at < json.size()) {
        const char c = json[at];
        if (c == '"') {
            if (!text(value)) return {};
            if (depth != 1 || value != "tag_name") continue;
            space();
            if (at >= json.size() || json[at] != ':') continue; // A value, not a name.
            ++at; space();
            if (at >= json.size() || json[at] != '"' || !text(value)) return {};
            return value;
        }
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        ++at;
    }
    return {};
}

// A day after the last answer, or at once when the clock was set back.
inline bool UpdateCheckDue(unsigned checkedAt, unsigned now) noexcept {
    return now < checkedAt || now - checkedAt >= 24u * 60u * 60u;
}
unsigned UnixTime() noexcept;

struct UpdateAnswer {
    bool reached = false;  // GitHub answered with a version.
    std::wstring version;  // "1.3"
};

// Runs one request at a time on a background thread.
class UpdateChecker {
public:
    // Posts message to window when Answer() is ready. False while a request
    // is still running or when no thread could be started.
    bool Start(HWND window, UINT message);
    bool Busy() const;
    UpdateAnswer Answer() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace clickshade
