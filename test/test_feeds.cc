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

namespace {

std::string bodyOf(const HttpResponsePtr& r) { return std::string(r->getBody()); }
bool has(const std::string& text, const std::string& part)
{ return text.find(part) != std::string::npos; }

} // namespace

// Pages a crawler can follow from one to the next, and nothing on any of
// them that is not published.
DROGON_TEST(Public_PagesListOnlyWhatIsPublished)
{
    SyncClient author, silent, anon;
    REQUIRE(author.signUp("seo_a_" + unique()));
    REQUIRE(silent.signUp("seo_b_" + unique()));
    const std::string topic = "Știri" + unique();
    const std::string slug  = "stiri" + topic.substr(std::string("Știri").size());

    const auto write = [&](const char* title, bool draft, bool series) {
        Json::Value b;
        b["title"]   = title;
        b["content"] = "Salut și bun venit în această încercare. "
                       "[out](https://elsewhere.example/x) ![p](/uploads/pic.webp)";
        b["draft"]   = draft;
        b["tags"].append(topic);
        if (series) b["series"] = topic;
        const auto r = author.post("/posts", b);
        return r->getStatusCode() == k201Created
            ? (*r->getJsonObject())["post"]["id"].asInt() : 0;
    };
    const int shown  = write("Shown <b>", false, true);
    const int hidden = write("Hidden draft", true, true);
    REQUIRE(shown > 0);
    REQUIRE(hidden > 0);
    const auto path = "/preview/posts/" + std::to_string(shown);

    const auto post = bodyOf(anon.get(path));
    CHECK(has(post, "<article lang=\"ro\">"));
    CHECK(has(post, "Shown &lt;b&gt;"));
    CHECK(!has(post, "Shown <b>"));
    CHECK(has(post, "<a rel=\"nofollow ugc\" href=\"https://elsewhere.example/x\">"));
    CHECK(has(post, "og:image\" content=\"http"));
    CHECK(has(post, "/uploads/pic.webp\">\n  <meta name=\"twitter:card\" content=\"summary_large_image\""));
    CHECK(has(post, "href=\"/preview/tags/" + slug + "\""));
    const auto at = post.find("/preview/series/");
    REQUIRE(at != std::string::npos);
    const auto series = post.substr(at, post.find('"', at) - at);

    const auto by = "/preview/authors/" + std::to_string(author.id);
    for (const auto& page : {std::string("/preview/archive"), "/preview/tags/" + slug, by, series}) {
        const auto r = anon.get(page);
        CHECK(r->getStatusCode() == k200OK);
        CHECK(has(bodyOf(r), "href=\"" + path + "\""));
        CHECK(has(bodyOf(r), "Shown &lt;b&gt;"));
        CHECK(!has(bodyOf(r), "Hidden draft"));
        CHECK(has(bodyOf(r), "rel=\"canonical\" href=\"http"));
    }
    CHECK(anon.get(by + "?page=2")->getStatusCode() == k404NotFound);
    CHECK(anon.get(by + "?page=x")->getStatusCode() == k404NotFound);
    CHECK(anon.get("/preview/authors/" + std::to_string(silent.id))->getStatusCode() == k404NotFound);
    CHECK(anon.get("/preview/authors/zero")->getStatusCode() == k404NotFound);
    CHECK(anon.get("/preview/tags/%27%20OR%201=1")->getStatusCode() == k404NotFound);

    const auto map = bodyOf(anon.get("/sitemap.xml"));
    CHECK(has(map, path + "</loc>"));
    CHECK(has(map, by + "</loc>"));
    CHECK(has(map, series + "</loc>"));
    CHECK(has(map, "/preview/tags/" + slug + "</loc>"));
    CHECK(has(map, "/preview/archive</loc>"));
    CHECK(!has(map, "/preview/posts/" + std::to_string(hidden) + "<"));
    CHECK(!has(map, "/preview/authors/" + std::to_string(silent.id) + "<"));
}

DROGON_TEST(Feeds_CanFollowOneTagOrOneAuthor)
{
    SyncClient a, b, anon;
    REQUIRE(a.signUp("fa_" + unique()));
    REQUIRE(b.signUp("fb_" + unique()));
    const std::string tag = "feedtag" + unique();
    Json::Value p;
    p["title"]   = "Tagged one " + tag;
    p["content"] = "x";
    p["tags"].append(tag);
    REQUIRE(a.post("/posts", p)->getStatusCode() == k201Created);
    const std::string other = "Another one " + unique();
    REQUIRE(b.publish(other, "y") > 0);

    const auto byTag = bodyOf(anon.get("/feed.xml?tag=" + tag));
    CHECK(has(byTag, "Tagged one " + tag));
    CHECK(!has(byTag, other));
    CHECK(has(byTag, "/feed.xml?tag=" + tag + "\" rel=\"self\""));
    const auto byAuthor = bodyOf(anon.get("/feed.xml?author=" + std::to_string(b.id)));
    CHECK(has(byAuthor, other));
    CHECK(!has(byAuthor, "Tagged one"));
    CHECK(anon.get("/feed.xml?author=abc")->getStatusCode() == k400BadRequest);
    CHECK(has(bodyOf(anon.get("/feed.xml")), other));
}
