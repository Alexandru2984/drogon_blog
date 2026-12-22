#include "HttpCache.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace http_cache {

namespace {

// FNV-1a 64-bit. Good for a non-cryptographic resource-version hash:
// uniform over typical input, cheap, no dependencies. Collisions across
// genuinely-distinct ETag inputs would cause stale serves; the input
// shape (max_updated_at + count + cursor) makes a same-hash collision
// vanishingly unlikely in practice.
std::uint64_t fnv1a(std::string_view s)
{
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

std::string toHex16(std::uint64_t v)
{
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016lx", static_cast<unsigned long>(v));
    return buf;
}

// Strip surrounding whitespace and an optional W/ prefix, then return
// the inner quoted bytes. Returns empty string_view on shapes that
// don't look like a valid entity-tag.
std::string_view stripTag(std::string_view tok)
{
    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
    while (!tok.empty() && (tok.back()  == ' ' || tok.back()  == '\t')) tok.remove_suffix(1);
    if (tok.size() >= 2 && tok[0] == 'W' && tok[1] == '/') tok.remove_prefix(2);
    if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
        tok.remove_prefix(1);
        tok.remove_suffix(1);
    }
    return tok;
}

} // namespace

std::string makeWeakEtag(std::initializer_list<std::string_view> parts)
{
    // Concatenate parts with a separator that cannot appear inside the
    // values we feed (timestamps, ints, percent-encoded strings) so a
    // boundary cannot be mistaken for content.
    std::string joined;
    joined.reserve(64);
    for (auto p : parts) {
        joined.append(p.data(), p.size());
        joined.push_back('\x1f');     // ASCII unit separator
    }
    return std::string("W/\"") + toHex16(fnv1a(joined)) + '"';
}

// cppcheck-suppress passedByValue
// `etag` is std::string_view — already a small (16-byte) value handle.
// cppcheck < 2.8 (the version on Ubuntu 22.04, which is what the
// drogon CI image carries) doesn't recognise string_view as a
// small-by-value type and recommends pass-by-const-ref, which would
// in fact add a level of indirection. Suppressed here, not globally,
// so a future real passedByValue on std::string still surfaces.
bool ifNoneMatchHit(const drogon::HttpRequestPtr& req, std::string_view etag)
{
    const std::string& header = req->getHeader("If-None-Match");
    if (header.empty()) return false;

    std::string_view want = stripTag(etag);
    if (want.empty()) return false;

    // Split on commas. RFC 7232 allows whitespace between tokens.
    std::size_t i = 0;
    while (i < header.size()) {
        std::size_t j = header.find(',', i);
        std::string_view tok = std::string_view(header).substr(
            i, (j == std::string::npos) ? std::string::npos : (j - i));
        std::string_view inner = stripTag(tok);
        if (inner == "*" || inner == want) return true;
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return false;
}

void applyCacheHeaders(const drogon::HttpResponsePtr& resp,
                       std::string_view etag,
                       int maxAgeSeconds,
                       std::string_view varyHeader)
{
    resp->addHeader("ETag", std::string(etag));

    // public  → intermediaries (Cloudflare, nginx proxy_cache) may store
    // max-age=N → freshness window before the next revalidation
    // must-revalidate → after expiry, a cache must re-check, not serve stale
    //
    // For per-user responses we downgrade `public` to `private` to keep
    // shared caches from holding the body at all — the Vary alone is
    // belt-and-braces but a misconfigured intermediary that ignores it
    // would otherwise be a privacy leak.
    const bool perUser = !varyHeader.empty();
    char buf[96];
    std::snprintf(buf, sizeof(buf),
        "%s, max-age=%d, must-revalidate",
        perUser ? "private" : "public",
        maxAgeSeconds);
    resp->addHeader("Cache-Control", buf);

    if (!varyHeader.empty()) {
        resp->addHeader("Vary", std::string(varyHeader));
    }
}

// Both string_view args; see the rationale on ifNoneMatchHit above.
// Each parameter needs its own cppcheck-suppress because inline-suppr
// only consumes a comment on the line immediately preceding the
// diagnostic line.
// cppcheck-suppress passedByValue
drogon::HttpResponsePtr makeNotModified(std::string_view etag,
                                        int maxAgeSeconds,
                                        // cppcheck-suppress passedByValue
                                        std::string_view varyHeader)
{
    auto r = drogon::HttpResponse::newHttpResponse();
    r->setStatusCode(drogon::k304NotModified);
    applyCacheHeaders(r, etag, maxAgeSeconds, varyHeader);
    return r;
}

drogon::HttpResponsePtr jsonResponse(const drogon::HttpRequestPtr& req,
                                     const Json::Value& body,
                                     // cppcheck-suppress passedByValue
                                     std::string_view varyHeader,
                                     int maxAgeSeconds)
{
    static const Json::StreamWriterBuilder writer = [] {
        Json::StreamWriterBuilder b;
        b["indentation"]   = "";
        b["commentStyle"]  = "None";
        b["emitUTF8"]      = true;
        return b;
    }();
    auto text = Json::writeString(writer, body);
    const auto etag = makeWeakEtag({text});
    if (ifNoneMatchHit(req, etag))
        return makeNotModified(etag, maxAgeSeconds, varyHeader);

    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
    resp->setBody(std::move(text));
    applyCacheHeaders(resp, etag, maxAgeSeconds, varyHeader);
    return resp;
}

} // namespace http_cache
