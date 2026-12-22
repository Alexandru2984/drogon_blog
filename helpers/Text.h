#pragma once

#include <json/json.h>

#include <cstddef>
#include <string>
#include <string_view>

// Text that has to survive a round trip through PostgreSQL, JSON and XML.
//
// PostgreSQL refuses two things a std::string will happily hold: bytes that
// are not UTF-8, and U+0000. Either one fails the statement, so untrusted
// input is checked once at the edge (see security::registerAdvices) and
// anything this application shortens is shortened between characters.
namespace text {

// Well-formed UTF-8 (no overlongs, surrogates or values past U+10FFFF) and
// free of U+0000.
bool storable(std::string_view s);

// storable() over every key and string in a JSON document.
bool storableJson(const Json::Value& v);

// Longest prefix of at most `maxBytes` bytes that does not split a character.
std::string truncateBytes(std::string_view s, std::size_t maxBytes);

// Same, counted in code points; matches PostgreSQL's char_length().
std::string truncateChars(std::string_view s, std::size_t maxChars);

// For values taken from request headers, which never pass the edge check:
// malformed bytes become '?', then truncateBytes().
std::string scrub(std::string_view s, std::size_t maxBytes);

// XML 1.0 has no way to express most control characters, escaped or not. One
// of them in a title makes the whole feed unparseable, so they are dropped.
std::string withoutXmlControls(std::string_view s);

} // namespace text
