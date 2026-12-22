#include "Text.h"

namespace text {

namespace {

// Length of the well-formed sequence starting at s[i], or 0.
std::size_t sequenceLength(std::string_view s, std::size_t i)
{
    const auto byte = [&s](std::size_t at) {
        return at < s.size() ? static_cast<unsigned char>(s[at]) : 0U;
    };
    const auto continuation = [&byte](std::size_t at) {
        return (byte(at) & 0xC0U) == 0x80U;
    };
    const unsigned lead = byte(i);
    const unsigned next = byte(i + 1);
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return continuation(i + 1) ? 2 : 0;
    if (lead >= 0xE0 && lead <= 0xEF) {
        if (!continuation(i + 1) || !continuation(i + 2)) return 0;
        if (lead == 0xE0 && next < 0xA0) return 0;   // overlong
        if (lead == 0xED && next > 0x9F) return 0;   // surrogate
        return 3;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        if (!continuation(i + 1) || !continuation(i + 2) || !continuation(i + 3))
            return 0;
        if (lead == 0xF0 && next < 0x90) return 0;   // overlong
        if (lead == 0xF4 && next > 0x8F) return 0;   // past U+10FFFF
        return 4;
    }
    return 0;
}

bool isContinuation(char c)
{
    return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
}

} // namespace

bool storable(std::string_view s)
{
    for (std::size_t i = 0; i < s.size();) {
        const auto n = sequenceLength(s, i);
        if (n == 0 || s[i] == '\0') return false;
        i += n;
    }
    return true;
}

bool storableJson(const Json::Value& v)
{
    if (v.isString()) return storable(v.asString());
    if (v.isArray()) {
        for (const auto& item : v)
            if (!storableJson(item)) return false;
    } else if (v.isObject()) {
        for (auto it = v.begin(); it != v.end(); ++it)
            if (!storable(it.name()) || !storableJson(*it))
                return false;
    }
    return true;
}

std::string truncateBytes(std::string_view s, std::size_t maxBytes)
{
    if (s.size() <= maxBytes) return std::string(s);
    std::size_t end = maxBytes;
    while (end > 0 && isContinuation(s[end])) --end;
    return std::string(s.substr(0, end));
}

std::string truncateChars(std::string_view s, std::size_t maxChars)
{
    std::size_t chars = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (isContinuation(s[i])) continue;
        if (chars++ == maxChars) return std::string(s.substr(0, i));
    }
    return std::string(s);
}

std::string scrub(std::string_view s, std::size_t maxBytes)
{
    std::string out;
    out.reserve(s.size() < maxBytes ? s.size() : maxBytes);
    for (std::size_t i = 0; i < s.size() && out.size() < maxBytes;) {
        const auto n = sequenceLength(s, i);
        if (n == 0 || s[i] == '\0') {
            out.push_back('?');
            ++i;
        } else {
            out.append(s.substr(i, n));
            i += n;
        }
    }
    return truncateBytes(out, maxBytes);
}

std::string withoutXmlControls(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 && c != '\t' && c != '\n' && c != '\r') continue;
        out.push_back(c);
    }
    return out;
}

} // namespace text
