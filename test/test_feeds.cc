#include "../helpers/PostMeta.h"
#include "SyncClient.h"

#include <drogon/drogon_test.h>

#include <string>
#include <vector>

using namespace drogon;
using test_support::SyncClient;
using test_support::unique;

namespace {

HttpResponsePtr conditional(SyncClient& c, const std::string& path,
                            const std::string& etag)
{
    auto req = HttpRequest::newHttpRequest();
    req->setPath(path);
    req->addHeader("If-None-Match", etag);
    return c.send(req);
}

} // namespace

// The old tag was max(updated_at) plus a count over a full page, so hiding a
// post in the middle pulled in an older one and nothing in the tag moved:
// readers kept a cached page showing what a moderator had removed.
DROGON_TEST(Feeds_HidingAPostInvalidatesACachedPage)
{
    SyncClient c;
    REQUIRE(c.signUp("feed_" + unique()));
    std::vector<int> ids;
    for (int i = 0; i < 4; ++i)
        ids.push_back(c.publish("Post " + std::to_string(i), "Body."));

    const auto path = "/posts/user/" + std::to_string(c.id) + "?limit=3";
    const auto first = c.get(path);
    REQUIRE(first->getStatusCode() == k200OK);
    const auto etag = first->getHeader("ETag");
    auto cached = HttpRequest::newHttpRequest();
    cached->setPath("/posts/user/" + std::to_string(c.id));
    cached->setParameter("limit", "3");
    cached->addHeader("If-None-Match", etag);
    CHECK(c.send(cached)->getStatusCode() == k304NotModified);

    app().getDbClient()->execSqlSync(
        "UPDATE posts SET hidden_at = now() WHERE id = $1", ids[2]);
    auto again = HttpRequest::newHttpRequest();
    again->setPath("/posts/user/" + std::to_string(c.id));
    again->setParameter("limit", "3");
    again->addHeader("If-None-Match", etag);
    const auto after = c.send(again);
    CHECK(after->getStatusCode() == k200OK);
    for (const auto& p : (*after->getJsonObject())["posts"])
        CHECK(p["id"].asInt() != ids[2]);
}

DROGON_TEST(Feeds_TagOnlyEditInvalidatesThePost)
{
    SyncClient c;
    REQUIRE(c.signUp("tagedit_" + unique()));
    const auto path = "/posts/" + std::to_string(c.publish("Tagged", "Body."));
    const auto etag = c.get(path)->getHeader("ETag");
    CHECK(conditional(c, path, etag)->getStatusCode() == k304NotModified);

    Json::Value edit;
    edit["tags"].append("retagged");
    CHECK(c.put(path, edit)->getStatusCode() == k200OK);
    CHECK(conditional(c, path, etag)->getStatusCode() == k200OK);
}

// A draft started before other posts but published after them is the newest
// thing on the site, and has to page like it.
DROGON_TEST(Feeds_OrderByPublicationAndPageAcrossIt)
{
    SyncClient c;
    REQUIRE(c.signUp("order_" + unique()));
    const int draft = c.publish("Started early", "Body.", true);
    const int older = c.publish("Older", "Body.");
    const int newer = c.publish("Newer", "Body.");
    Json::Value go;
    go["draft"] = false;
    REQUIRE(c.put("/posts/" + std::to_string(draft), go)->getStatusCode() == k200OK);

    const auto base = "/posts/user/" + std::to_string(c.id) + "?limit=1";
    std::vector<int> seen;
    std::string next;
    for (int i = 0; i < 4; ++i) {
        const auto page = c.get(base + next)->getJsonObject();
        for (const auto& p : (*page)["posts"]) seen.push_back(p["id"].asInt());
        if ((*page)["next_cursor"].isNull()) break;
        next = "&before=" + (*page)["next_cursor"].asString();
    }
    CHECK(seen == (std::vector<int>{draft, newer, older}));
}

DROGON_TEST(Feeds_ListingsCarryAnExcerptInsteadOfTheArticle)
{
    SyncClient c;
    REQUIRE(c.signUp("slim_" + unique()));
    const int id = c.publish("Long read", "Opening line.\n\n" + std::string(5000, 'x'));
    // Rows from before the excerpt column must still show a summary.
    app().getDbClient()->execSqlSync(
        "UPDATE posts SET excerpt = NULL WHERE id = $1", id);

    const auto page = c.get("/posts/user/" + std::to_string(c.id))->getJsonObject();
    REQUIRE((*page)["posts"].size() == 1);
    const auto& post = (*page)["posts"][0];
    CHECK(!post.isMember("content"));
    CHECK(!post.isMember("content_html"));
    CHECK(post["excerpt"].asString().find("Opening line.") == 0);
    CHECK(post["comment_count"].asInt() == 0);
}

// The author of a post a moderator hid could take it to draft and publish it
// again; the post stayed hidden but every follower was still told about it.
DROGON_TEST(Posts_RepublishingAHiddenPostNotifiesNobody)
{
    SyncClient author, fan;
    REQUIRE(author.signUp("hidden_" + unique()));
    REQUIRE(fan.signUp("fan_" + unique()));
    REQUIRE(fan.post("/users/" + std::to_string(author.id) + "/follow")
                ->getStatusCode() == k200OK);
    const int id = author.publish("Draft", "Body.", true);
    auto db = app().getDbClient();
    db->execSqlSync("UPDATE posts SET hidden_at = now() WHERE id = $1", id);

    Json::Value go;
    go["draft"] = false;
    CHECK(author.put("/posts/" + std::to_string(id), go)->getStatusCode() == k200OK);
    CHECK(db->execSqlSync("SELECT 1 FROM notifications WHERE post_id = $1", id).empty());
}
