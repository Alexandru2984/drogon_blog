#include "SyncClient.h"

#include <drogon/drogon_test.h>

#include <sstream>
#include <string>
#include <vector>

using namespace drogon;
using test_support::SyncClient;
using test_support::unique;

namespace {

std::string s(int n) { return std::to_string(n); }

Json::Value poll(std::initializer_list<const char*> options)
{
    Json::Value p;
    p["question"] = "Which one?";
    p["options"]  = Json::Value(Json::arrayValue);
    for (const auto* o : options) p["options"].append(o);
    return p;
}

Json::Value draftOf(const std::string& title)
{
    Json::Value b;
    b["title"]   = title;
    b["content"] = "Body.";
    return b;
}

int idOf(const HttpResponsePtr& r)
{
    return r->getStatusCode() == k201Created
        ? (*r->getJsonObject())["post"]["id"].asInt() : 0;
}

HttpResponsePtr vote(SyncClient& c, int post, int option)
{
    Json::Value b;
    b["option_id"] = option;
    return c.post("/posts/" + s(post) + "/poll/vote", b);
}

} // namespace

DROGON_TEST(Poll_OneVoteEachAndAChangeOfMindMovesIt)
{
    SyncClient author, a, b, anon;
    REQUIRE(author.signUp("po_a_" + unique()));
    REQUIRE(a.signUp("po_b_" + unique()));
    REQUIRE(b.signUp("po_c_" + unique()));
    auto body = draftOf("With a poll");
    body["poll"] = poll({"Red", "Știință"});
    const int id = idOf(author.post("/posts", body));
    REQUIRE(id > 0);
    const auto path = "/posts/" + s(id);

    const auto shown = (*anon.get(path)->getJsonObject())["poll"];
    REQUIRE(shown["options"].size() == 2u);
    CHECK(shown["options"][1]["label"].asString() == "Știință");
    CHECK(shown["my_vote"].isNull());
    CHECK(!shown["closed"].asBool());
    const int red = shown["options"][0]["id"].asInt();
    const int sci = shown["options"][1]["id"].asInt();

    const auto listed = (*anon.get("/posts/user/" + s(author.id))->getJsonObject())["posts"][0];
    CHECK(listed["has_poll"].asBool());

    CHECK(vote(anon, id, red)->getStatusCode() == k403Forbidden);   // no CSRF token
    CHECK(vote(a, id, red)->getStatusCode() == k200OK);
    CHECK(vote(b, id, red)->getStatusCode() == k200OK);
    const auto moved = vote(a, id, sci);
    REQUIRE(moved->getStatusCode() == k200OK);
    const auto after = (*moved->getJsonObject())["poll"];
    CHECK(after["total"].asInt() == 2);
    CHECK(after["options"][0]["votes"].asInt() == 1);
    CHECK(after["options"][1]["votes"].asInt() == 1);
    CHECK(after["my_vote"].asInt() == sci);
    CHECK((*anon.get(path)->getJsonObject())["poll"]["my_vote"].isNull());

    // An option of someone else's poll is not an option here.
    auto other = draftOf("Another");
    other["poll"] = poll({"X", "Y"});
    const int id2 = idOf(author.post("/posts", other));
    const int foreign = (*anon.get("/posts/" + s(id2))->getJsonObject())
        ["poll"]["options"][0]["id"].asInt();
    CHECK(vote(a, id, foreign)->getStatusCode() == k400BadRequest);
    CHECK(vote(a, 999999, red)->getStatusCode() == k404NotFound);
}

DROGON_TEST(Poll_CannotBeRewordedAfterVotesButCanBeClosed)
{
    SyncClient author, fan;
    REQUIRE(author.signUp("pw_a_" + unique()));
    REQUIRE(fan.signUp("pw_b_" + unique()));
    auto body = draftOf("Poll");
    body["poll"] = poll({"One", "Two"});
    const int id = idOf(author.post("/posts", body));
    REQUIRE(id > 0);
    const auto path = "/posts/" + s(id);

    Json::Value edit;
    edit["poll"] = poll({"One", "Two", "Three"});
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);
    const int first = (*fan.get(path)->getJsonObject())["poll"]["options"][0]["id"].asInt();
    REQUIRE(vote(fan, id, first)->getStatusCode() == k200OK);

    // Refused as a whole: the title in the same request is not saved either.
    edit["title"] = "Changed";
    edit["poll"]  = poll({"Uno", "Two", "Three"});
    CHECK(author.put(path, edit)->getStatusCode() == k409Conflict);
    CHECK((*fan.get(path)->getJsonObject())["title"].asString() == "Poll");

    edit = Json::Value();
    edit["poll"] = poll({"One", "Two", "Three"});
    edit["poll"]["closes_at"] = "2020-01-01T00:00:00Z";
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);
    const auto closed = (*fan.get(path)->getJsonObject())["poll"];
    CHECK(closed["closed"].asBool());
    CHECK(closed["total"].asInt() == 1);
    CHECK(vote(fan, id, first)->getStatusCode() == k409Conflict);

    // Saving the text alone leaves the poll as it was; null removes it.
    edit = Json::Value();
    edit["title"] = "Renamed";
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);
    CHECK((*fan.get(path)->getJsonObject())["poll"]["total"].asInt() == 1);
    edit["poll"] = Json::nullValue;
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);
    CHECK(!(*fan.get(path)->getJsonObject()).isMember("poll"));
}

DROGON_TEST(Poll_RejectsMalformedDefinitions)
{
    SyncClient author;
    REQUIRE(author.signUp("pm_" + unique()));
    std::vector<Json::Value> bad{poll({"Only"}), poll({"Same", " Same "}),
                                 poll({"A", ""}), Json::Value("text"),
                                 poll({"1", "2", "3", "4", "5", "6", "7", "8", "9"})};
    bad.push_back(poll({"A", "B"}));
    bad.back()["question"] = "   ";
    bad.push_back(poll({"A", "B"}));
    bad.back()["closes_at"] = "soon";
    bad.push_back(poll({"A", "B"}));
    bad.back()["closes_at"] = "infinity";
    bad.push_back(poll({"A", "B"}));
    bad.back()["options"].append(7);
    for (const auto& p : bad) {
        auto body = draftOf("Bad");
        body["poll"] = p;
        CHECK(author.post("/posts", body)->getStatusCode() == k400BadRequest);
    }
    const auto mine = app().getDbClient()->execSqlSync(
        "SELECT count(*) AS n FROM posts WHERE user_id = $1", author.id);
    CHECK(mine[0]["n"].as<int>() == 0);
}

DROGON_TEST(Series_KeepsOrderAndHidesUnpublishedParts)
{
    SyncClient author, reader;
    REQUIRE(author.signUp("se_a_" + unique()));
    REQUIRE(reader.signUp("se_b_" + unique()));
    auto body = draftOf("Part one");
    body["series"] = "Building a blog";
    const int one = idOf(author.post("/posts", body));
    body["title"]  = "Part two";
    body["series"] = "building A BLOG";          // same series, other case
    const int two = idOf(author.post("/posts", body));
    body["title"] = "Part three";
    body["draft"] = true;
    const int three = idOf(author.post("/posts", body));
    REQUIRE(one > 0);
    REQUIRE(two > 0);
    REQUIRE(three > 0);

    const auto seen = (*reader.get("/posts/" + s(two))->getJsonObject())["series"];
    CHECK(seen["title"].asString() == "Building a blog");
    REQUIRE(seen["posts"].size() == 2u);
    CHECK(seen["posts"][0]["id"].asInt() == one);
    CHECK(seen["posts"][1]["id"].asInt() == two);
    const int series = seen["id"].asInt();
    CHECK((*author.get("/posts/" + s(three))->getJsonObject())["series"]["posts"].size() == 3u);

    const auto page = reader.get("/series/" + s(series));
    REQUIRE(page->getStatusCode() == k200OK);
    CHECK((*page->getJsonObject())["posts"].size() == 2u);
    CHECK((*page->getJsonObject())["author"]["id"].asInt() == author.id);
    CHECK((*author.get("/account/series")->getJsonObject())["series"][0]["posts"].asInt() == 3);

    // The same title from someone else is their own series.
    auto theirs = draftOf("Elsewhere");
    theirs["series"] = "Building a blog";
    const int other = idOf(reader.post("/posts", theirs));
    CHECK((*reader.get("/posts/" + s(other))->getJsonObject())["series"]["id"].asInt() != series);

    // Leaving empties it, and an empty series is gone.
    Json::Value leave;
    leave["series"] = "";
    for (const int id : {one, two, three})
        CHECK(author.put("/posts/" + s(id), leave)->getStatusCode() == k200OK);
    CHECK(!(*reader.get("/posts/" + s(two))->getJsonObject()).isMember("series"));
    CHECK(reader.get("/series/" + s(series))->getStatusCode() == k404NotFound);
    CHECK((*author.get("/account/series")->getJsonObject())["series"].empty());
}

DROGON_TEST(Revisions_KeepWhatWasReplacedForTheAuthorOnly)
{
    SyncClient author, other;
    REQUIRE(author.signUp("rv_a_" + unique()));
    REQUIRE(other.signUp("rv_b_" + unique()));
    const int id = author.publish("First title", "First text.");
    const auto path = "/posts/" + s(id);
    Json::Value edit;
    edit["title"]   = "First title";
    edit["content"] = "First text.";
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);     // nothing differs
    CHECK((*author.get(path + "/revisions")->getJsonObject())["revisions"].empty());

    edit["content"] = "Second text.";
    CHECK(author.put(path, edit)->getStatusCode() == k200OK);
    const auto list = (*author.get(path + "/revisions")->getJsonObject())["revisions"];
    REQUIRE(list.size() == 1u);
    const auto one = path + "/revisions/" + list[0]["id"].asString();
    CHECK((*author.get(one)->getJsonObject())["content"].asString() == "First text.");

    CHECK(other.get(path + "/revisions")->getStatusCode() == k404NotFound);
    CHECK(other.get(one)->getStatusCode() == k404NotFound);
    const int foreign = other.publish("Theirs", "Text.");
    CHECK(other.get("/posts/" + s(foreign) + "/revisions/" + list[0]["id"].asString())
              ->getStatusCode() == k404NotFound);

    for (int i = 0; i < 23; ++i) {
        edit["content"] = "Text " + s(i);
        author.put(path, edit);
    }
    CHECK((*author.get(path + "/revisions")->getJsonObject())["revisions"].size() == 20u);
}

DROGON_TEST(Stats_CountReadersPerDayAndBelongToTheAuthor)
{
    SyncClient author, reader, anon;
    REQUIRE(author.signUp("st_a_" + unique()));
    REQUIRE(reader.signUp("st_b_" + unique()));
    const int id = author.publish("Counted", "Body.");
    const auto path = "/posts/" + s(id);
    reader.get(path);
    reader.get(path);
    author.get(path);
    reader.post(path + "/like");

    const auto r = author.get("/account/stats");
    REQUIRE(r->getStatusCode() == k200OK);
    const auto stats = *r->getJsonObject();
    CHECK(stats["totals"]["posts"].asInt() == 1);
    CHECK(stats["totals"]["views"].asInt() == 1);
    CHECK(stats["totals"]["likes"].asInt() == 1);
    REQUIRE(stats["daily"].size() == 30u);
    CHECK(stats["daily"][29]["views"].asInt() == 1);
    CHECK(stats["daily"][0]["views"].asInt() == 0);
    CHECK(stats["top"][0]["id"].asInt() == id);
    CHECK((*reader.get("/account/stats")->getJsonObject())["totals"]["views"].asInt() == 0);
    CHECK(anon.get("/account/stats")->getStatusCode() == k401Unauthorized);
}

DROGON_TEST(Activity_CountsOnlyWhatIsPublic)
{
    SyncClient author, anon;
    REQUIRE(author.signUp("ac_" + unique()));
    const int id = author.publish("Public", "Body.");
    author.publish("Private", "Body.", true);
    Json::Value c;
    c["content"] = "A comment";
    author.post("/posts/" + s(id) + "/comments", c);
    const auto r = anon.get("/users/" + s(author.id) + "/activity");
    REQUIRE(r->getStatusCode() == k200OK);
    REQUIRE((*r->getJsonObject())["days"].size() == 1u);
    CHECK((*r->getJsonObject())["days"][0]["count"].asInt() == 2);
    CHECK(anon.get("/users/999999/activity")->getStatusCode() == k404NotFound);

    const auto any = anon.get("/posts/random");
    REQUIRE(any->getStatusCode() == k200OK);
    const auto target = anon.get("/posts/" + (*any->getJsonObject())["id"].asString());
    CHECK(target->getStatusCode() == k200OK);
}

DROGON_TEST(Profile_WebsiteAcceptsOnlyWebAddresses)
{
    SyncClient me;
    REQUIRE(me.signUp("ws_" + unique()));
    const auto set = [&me](const Json::Value& v) {
        Json::Value b;
        b["website"] = v;
        return me.put("/users/profile", b)->getStatusCode();
    };
    const auto shown = [&me] {
        return (*me.get("/users/" + s(me.id))->getJsonObject())["website"].asString();
    };
    CHECK(set("https://example.test/me") == k200OK);
    CHECK(shown() == "https://example.test/me");
    for (const auto* bad : {"javascript:alert(1)", "https://", "//example.test", "example.test",
                            "https://a\" onclick=\"x", "data:text/html,x"})
        CHECK(set(bad) == k400BadRequest);
    CHECK(set(5) == k400BadRequest);
    CHECK(shown() == "https://example.test/me");
    CHECK(set("") == k200OK);
    CHECK(shown().empty());
}

DROGON_TEST(Privacy_ExportAndErasureCoverPollsSeriesAndVersions)
{
    SyncClient me, author;
    REQUIRE(me.signUp("pe_a_" + unique()));
    REQUIRE(author.signUp("pe_b_" + unique()));
    auto theirs = draftOf("Their poll");
    theirs["poll"] = poll({"Yes", "No"});
    const int voted = idOf(author.post("/posts", theirs));
    REQUIRE(voted > 0);
    const int yes = (*me.get("/posts/" + s(voted))->getJsonObject())["poll"]["options"][0]["id"].asInt();
    REQUIRE(vote(me, voted, yes)->getStatusCode() == k200OK);

    auto mine = draftOf("Mine");
    mine["series"] = "Mine too";
    const int id = idOf(me.post("/posts", mine));
    Json::Value edit;
    edit["content"] = "Rewritten.";
    edit["website"] = "https://example.test";
    me.put("/posts/" + s(id), edit);
    me.put("/users/profile", edit);

    Json::Value pw;
    pw["password"] = SyncClient::kPassword;
    const auto exported = me.post("/account/export", pw);
    REQUIRE(exported->getStatusCode() == k200OK);
    Json::Value all;
    std::istringstream(std::string(exported->getBody())) >> all;
    CHECK(all["account"]["website"].asString() == "https://example.test");
    CHECK(all["poll_votes"][0]["answer"].asString() == "Yes");
    CHECK(all["post_revisions"][0]["content"].asString() == "Body.");

    pw["confirm"] = me.username;
    REQUIRE(me.post("/account/delete", pw)->getStatusCode() == k200OK);
    CHECK((*author.get("/posts/" + s(voted))->getJsonObject())["poll"]["total"].asInt() == 0);
    const auto left = app().getDbClient()->execSqlSync(
        "SELECT (SELECT count(*) FROM series WHERE user_id = $1) + "
        "       (SELECT count(*) FROM post_revisions WHERE post_id = $2) + "
        "       (SELECT count(*) FROM users WHERE id = $1 AND website IS NOT NULL) AS n",
        me.id, id);
    CHECK(left[0]["n"].as<int>() == 0);
}
