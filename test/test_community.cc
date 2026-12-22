#include "../helpers/Community.h"
#include "SyncClient.h"

#include <drogon/drogon_test.h>

#include <string>
#include <vector>

using namespace drogon;
using test_support::SyncClient;
using test_support::unique;

namespace {

std::string s(int n) { return std::to_string(n); }

int comment(SyncClient& c, int post, const std::string& text, int parent = 0)
{
    Json::Value body;
    body["content"] = text;
    if (parent) body["parent_id"] = parent;
    const auto r = c.post("/posts/" + s(post) + "/comments", body);
    return r->getStatusCode() == k201Created
        ? (*r->getJsonObject())["comment"]["id"].asInt() : 0;
}

int notified(int user, const std::string& kind)
{
    return app().getDbClient()->execSqlSync(
        "SELECT count(*) AS n FROM notifications WHERE user_id = $1 AND kind = $2",
        user, kind)[0]["n"].as<int>();
}

} // namespace

DROGON_TEST(Mentions_ParserFindsNamesAndNotAddresses)
{
    using V = std::vector<std::string>;
    CHECK(community::parseMentions("hi @Ana and @bob_1, @ANA again") == (V{"ana", "bob_1"}));
    CHECK(community::parseMentions("mail ana@example.com") == V{});
    CHECK(community::parseMentions("(@ana-) @ab @") == V{"ana"});
    std::string many;
    for (int i = 0; i < 40; ++i) many += "@user" + s(i) + " ";
    CHECK(community::parseMentions(many).size() == 10);
}

DROGON_TEST(Community_CommentLikesCountOnceAndNotifyOnce)
{
    SyncClient author, fan, anon;
    REQUIRE(author.signUp("cl_a_" + unique()));
    REQUIRE(fan.signUp("cl_f_" + unique()));
    const int post = author.publish("Post", "Body.");
    const int id = comment(author, post, "Like me");
    const auto path = "/comments/" + s(id) + "/like";

    CHECK(anon.post(path)->getStatusCode() == k403Forbidden);   // no CSRF token
    for (int i = 0; i < 3; ++i) {
        const auto on = fan.post(path);
        REQUIRE(on->getStatusCode() == k200OK);
        CHECK((*on->getJsonObject())["likes"].asInt() == 1);
        CHECK((*fan.del(path)->getJsonObject())["likes"].asInt() == 0);
    }
    fan.post(path);
    CHECK(notified(author.id, "comment_like") == 1);

    const auto list = "/posts/" + s(post) + "/comments";
    const auto mine = (*fan.get(list)->getJsonObject())["comments"][0];
    CHECK(mine["likes"].asInt() == 1);
    CHECK(mine["liked"].asBool());
    CHECK(!(*anon.get(list)->getJsonObject())["comments"][0]["liked"].asBool());
    CHECK(fan.post("/comments/999999/like")->getStatusCode() == k404NotFound);
}

DROGON_TEST(Community_MentionsNotifyNewNamesOnly)
{
    SyncClient author, writer, named;
    REQUIRE(author.signUp("mn_a_" + unique()));
    REQUIRE(writer.signUp("mn_w_" + unique()));
    REQUIRE(named.signUp("mn_n_" + unique()));
    const int post = author.publish("Post", "Body.");
    const int id = comment(writer, post,
        "@" + named.username + " and the author @" + author.username);
    REQUIRE(id > 0);
    CHECK(notified(named.id, "mention") == 1);
    CHECK(notified(author.id, "mention") == 0);   // already told: "comment"
    CHECK(notified(author.id, "comment") == 1);

    const auto c = (*writer.get("/posts/" + s(post) + "/comments")
                         ->getJsonObject())["comments"][0];
    CHECK(c["mentions"].size() == 2);

    Json::Value edit;
    edit["content"] = "Still @" + named.username;
    CHECK(writer.put("/comments/" + s(id), edit)->getStatusCode() == k200OK);
    CHECK(notified(named.id, "mention") == 1);
}

DROGON_TEST(Community_BlockingStopsEveryWayToReachSomeone)
{
    SyncClient a, b;
    REQUIRE(a.signUp("bl_a_" + unique()));
    REQUIRE(b.signUp("bl_b_" + unique()));
    const int post = a.publish("Post", "Body.");
    const int own = comment(a, post, "First");
    REQUIRE(b.post("/users/" + s(a.id) + "/follow")->getStatusCode() == k200OK);

    REQUIRE(a.post("/users/" + s(b.id) + "/block")->getStatusCode() == k200OK);
    CHECK(a.post("/users/" + s(a.id) + "/block")->getStatusCode() == k400BadRequest);
    CHECK((*a.get("/account/blocks")->getJsonObject())["users"].size() == 1);

    CHECK(comment(b, post, "Still here") == 0);
    CHECK(b.post("/comments/" + s(own) + "/like")->getStatusCode() == k403Forbidden);
    CHECK(b.post("/users/" + s(a.id) + "/follow")->getStatusCode() == k403Forbidden);
    Json::Value dm;
    dm["receiver_id"] = a.id;
    dm["content"] = "hello";
    CHECK(b.post("/messages", dm)->getStatusCode() == k403Forbidden);
    dm["receiver_id"] = b.id;
    CHECK(a.post("/messages", dm)->getStatusCode() == k403Forbidden);
    const auto stats = b.get("/users/" + s(a.id) + "/follow-stats")->getJsonObject();
    CHECK((*stats)["followers"].asInt() == 0);
    CHECK(!(*stats)["is_blocked"].asBool());   // b is not told who blocked them
    CHECK((*a.get("/users/" + s(b.id) + "/follow-stats")->getJsonObject())
              ["is_blocked"].asBool());
    // A like on the post still counts, but it does not reach the author.
    b.post("/posts/" + s(post) + "/like");
    CHECK(notified(a.id, "like") == 0);

    REQUIRE(a.del("/users/" + s(b.id) + "/block")->getStatusCode() == k200OK);
    CHECK(comment(b, post, "Back") > 0);
}

DROGON_TEST(Community_MutedKindsAreNotDelivered)
{
    SyncClient a, b;
    REQUIRE(a.signUp("mu_a_" + unique()));
    REQUIRE(b.signUp("mu_b_" + unique()));
    const int post = a.publish("Post", "Body.");
    Json::Value body;
    body["prefs"]["like"] = false;
    const auto saved = a.put("/account/notification-prefs", body);
    REQUIRE(saved->getStatusCode() == k200OK);
    CHECK(!(*saved->getJsonObject())["prefs"]["like"].asBool());
    CHECK((*saved->getJsonObject())["prefs"]["comment"].asBool());

    b.post("/posts/" + s(post) + "/like");
    comment(b, post, "Hi");
    CHECK(notified(a.id, "like") == 0);
    CHECK(notified(a.id, "comment") == 1);

    Json::Value bad;
    bad["prefs"]["nonsense"] = true;
    CHECK(a.put("/account/notification-prefs", bad)->getStatusCode() == k400BadRequest);
}
