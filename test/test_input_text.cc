#include "../helpers/PostMeta.h"
#include "../helpers/Security.h"
#include "../helpers/Text.h"
#include "SyncClient.h"

#include <drogon/drogon_test.h>

using namespace drogon;
using test_support::SyncClient;
using test_support::unique;

DROGON_TEST(Text_AcceptsUtf8AndRejectsWhatPostgresWould)
{
    CHECK(text::storable(std::string_view("plain ășțîâ 漢字 🙂\n\t")));
    CHECK(!text::storable(std::string_view("nul\0byte", 8)));
    CHECK(!text::storable(std::string_view("\xC3")));              // truncated
    CHECK(!text::storable(std::string_view("\xC0\xAF")));          // overlong
    CHECK(!text::storable(std::string_view("\xED\xA0\x80")));      // surrogate
    CHECK(!text::storable(std::string_view("\xF4\x90\x80\x80")));  // too large

    Json::Value nested;
    nested["list"].append("ok");
    CHECK(text::storableJson(nested));
    nested["list"].append(std::string("\xFF"));
    CHECK(!text::storableJson(nested));
}

DROGON_TEST(Text_TruncatesBetweenCharacters)
{
    CHECK(text::truncateBytes("aș", 2) == "a");
    CHECK(text::truncateBytes("aș", 3) == "aș");
    CHECK(text::truncateChars("șțăîâ", 3) == "șță");
    CHECK(text::scrub("a\xFF" "b", 10) == "a?b");
    CHECK(text::withoutXmlControls("a\x08" "b\tc") == "ab\tc");

    // An excerpt of a single unbroken word used to be cut mid-character.
    std::string cjk;
    for (int i = 0; i < 300; ++i) cjk += "漢";
    CHECK(text::storable(std::string_view(post_meta::makeExcerpt(cjk))));
}

DROGON_TEST(Security_RateLimitKeyGroupsIpv6ByNetwork)
{
    CHECK(security::rateLimitIpKey("198.51.100.4") == "198.51.100.4");
    CHECK(security::rateLimitIpKey("2001:db8:1:2::1") ==
          security::rateLimitIpKey("2001:db8:1:2:ffff:ffff:ffff:ffff"));
    CHECK(security::rateLimitIpKey("2001:db8:1:2::1") !=
          security::rateLimitIpKey("2001:db8:1:3::1"));
    CHECK(security::rateLimitIpKey("::ffff:198.51.100.4") == "198.51.100.4");
    CHECK(security::rateLimitIpKey("not-an-ip") == "not-an-ip");
}

DROGON_TEST(Input_UnstorableTextIsABadRequestNotAServerError)
{
    SyncClient c;
    REQUIRE(c.signUp("txt_" + unique()));

    Json::Value post;
    post["title"]   = std::string("nul\0title", 9);
    post["content"] = "body";
    CHECK(c.post("/posts", post)->getStatusCode() == k400BadRequest);

    auto search = HttpRequest::newHttpRequest();
    search->setPath("/posts/search");
    search->setParameter("q", "\xFF\xFE");
    CHECK(c.send(search)->getStatusCode() == k400BadRequest);

    // Text that merely has no spaces, or a long accented tag, is fine.
    std::string cjk;
    for (int i = 0; i < 300; ++i) cjk += "漢";
    post["title"]   = "漢字";
    post["content"] = cjk;
    post["tags"].append("ănțelegerea-programării-în-limbajul-c-modern-și-rapid");
    const auto ok = c.post("/posts", post);
    REQUIRE(ok->getStatusCode() == k201Created);
    CHECK((*ok->getJsonObject())["post"]["tags"].size() == 1);
}
