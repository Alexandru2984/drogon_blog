#include "CommunityController.h"

#include "../helpers/Community.h"
#include "../helpers/Db.h"
#include "../helpers/Notifications.h"
#include "../helpers/Workers.h"

#include <drogon/orm/Exception.h>

#include <algorithm>
#include <set>

using namespace drogon;
using namespace drogon::orm;

namespace {

HttpResponsePtr signInFirst()
{
    return api::error(k401Unauthorized, "Not authenticated");
}

Json::Value likeState(const DbClientPtr& db, int commentId, bool liked)
{
    Json::Value ret;
    ret["liked"] = liked;
    ret["likes"] = db->execSqlSync(
        "SELECT count(*) AS n FROM comment_likes WHERE comment_id = $1",
        commentId)[0]["n"].as<Json::Int64>();
    return ret;
}

Json::Value prefsJson(const DbClientPtr& db, int userId)
{
    std::set<std::string> muted;
    for (const auto& row : db->execSqlSync(
             "SELECT kind FROM notification_mutes WHERE user_id = $1", userId))
        muted.insert(row["kind"].as<std::string>());
    Json::Value ret(Json::objectValue);
    for (const auto* kind : notifications::kAllKinds)
        ret["prefs"][kind] = muted.count(kind) == 0;
    return ret;
}

} // namespace

void CommunityController::likeComment(const HttpRequestPtr& req,
                                      api::Callback&& callback, int commentId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }

    workers::offload(workers::Pool::Auth, callback, [me = *me, commentId, callback] {
        const auto db = app().getDbClient();
        // Only what the liker can see: a comment that is live, on a live post.
        const auto target = db->execSqlSync(
            "SELECT c.user_id, c.post_id FROM comments c "
            "  JOIN posts p ON p.id = c.post_id "
            " WHERE c.id = $1 AND c.hidden_at IS NULL AND c.deleted_at IS NULL "
            "   AND p.hidden_at IS NULL AND p.published_at IS NOT NULL",
            commentId);
        if (target.empty()) {
            callback(api::error(k404NotFound, "Comment not found"));
            return;
        }
        const int author = target[0]["user_id"].as<int>();
        if (community::hasBlocked(db, author, me)) {
            callback(api::error(k403Forbidden, "This person does not accept interactions from you"));
            return;
        }
        const bool fresh = !db->execSqlSync(
            "INSERT INTO comment_likes (comment_id, user_id) VALUES ($1, $2) "
            "ON CONFLICT DO NOTHING RETURNING 1", commentId, me).empty();
        if (fresh) {
            notifications::emit(db, author, me, notifications::Kind::CommentLike,
                                target[0]["post_id"].as<int>(), commentId);
        }
        callback(api::privateJson(likeState(db, commentId, true)));
    });
}

void CommunityController::unlikeComment(const HttpRequestPtr& req,
                                        api::Callback&& callback, int commentId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }

    workers::offload(workers::Pool::Auth, callback, [me = *me, commentId, callback] {
        const auto db = app().getDbClient();
        db->execSqlSync(
            "DELETE FROM comment_likes WHERE comment_id = $1 AND user_id = $2",
            commentId, me);
        callback(api::privateJson(likeState(db, commentId, false)));
    });
}

void CommunityController::block(const HttpRequestPtr& req,
                                api::Callback&& callback, int userId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    if (*me == userId) {
        callback(api::error(k400BadRequest, "You cannot block yourself"));
        return;
    }

    workers::offload(workers::Pool::Auth, callback, [me = *me, userId, callback] {
        bool found = false;
        db::inTransaction(app().getDbClient(), [&](const DbClientPtr& tx) {
            const auto target = tx->execSqlSync(
                "SELECT role FROM users WHERE id = $1 AND deleted_at IS NULL", userId);
            found = !target.empty();
            if (!found) return;
            tx->execSqlSync(
                "INSERT INTO user_blocks (blocker_id, blocked_id) VALUES ($1, $2) "
                "ON CONFLICT DO NOTHING", me, userId);
            // Following in either direction would keep the two in each
            // other's feeds, which is what the block is meant to end.
            tx->execSqlSync(
                "DELETE FROM follows WHERE (follower_id = $1 AND followee_id = $2) "
                "                       OR (follower_id = $2 AND followee_id = $1)",
                me, userId);
        });
        if (!found) {
            callback(api::error(k404NotFound, "User not found"));
            return;
        }
        Json::Value ret;
        ret["blocked"] = true;
        callback(api::privateJson(ret));
    });
}

void CommunityController::unblock(const HttpRequestPtr& req,
                                  api::Callback&& callback, int userId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }

    workers::offload(workers::Pool::Auth, callback, [me = *me, userId, callback] {
        app().getDbClient()->execSqlSync(
            "DELETE FROM user_blocks WHERE blocker_id = $1 AND blocked_id = $2",
            me, userId);
        Json::Value ret;
        ret["blocked"] = false;
        callback(api::privateJson(ret));
    });
}

void CommunityController::listBlocks(const HttpRequestPtr& req, api::Callback&& callback)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }

    workers::offload(workers::Pool::Auth, callback, [me = *me, callback] {
        Json::Value ret;
        ret["users"] = Json::Value(Json::arrayValue);
        for (const auto& row : app().getDbClient()->execSqlSync(
                 "SELECT u.id, u.username, COALESCE(u.profile_image, '') AS image "
                 "  FROM user_blocks b JOIN users u ON u.id = b.blocked_id "
                 " WHERE b.blocker_id = $1 AND u.deleted_at IS NULL "
                 " ORDER BY b.created_at DESC LIMIT 500", me)) {
            Json::Value user;
            user["id"]       = row["id"].as<int>();
            user["username"] = row["username"].as<std::string>();
            const auto image = row["image"].as<std::string>();
            if (!image.empty()) user["profile_image"] = image;
            ret["users"].append(user);
        }
        callback(api::privateJson(ret));
    });
}

void CommunityController::getNotificationPrefs(const HttpRequestPtr& req,
                                               api::Callback&& callback)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    workers::offload(workers::Pool::Auth, callback, [me = *me, callback] {
        callback(api::privateJson(prefsJson(app().getDbClient(), me)));
    });
}

void CommunityController::setNotificationPrefs(const HttpRequestPtr& req,
                                               api::Callback&& callback)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    const auto json = req->getJsonObject();
    if (!json || !json->isObject() || !(*json)["prefs"].isObject()) {
        callback(api::error(k400BadRequest, "Expected {\"prefs\": {kind: boolean}}"));
        return;
    }
    const Json::Value prefs = (*json)["prefs"];
    for (const auto& kind : prefs.getMemberNames()) {
        const bool known = std::any_of(
            std::begin(notifications::kAllKinds), std::end(notifications::kAllKinds),
            [&kind](const char* k) { return kind == k; });
        if (!known || !prefs[kind].isBool()) {
            callback(api::error(k400BadRequest, "Unknown notification kind"));
            return;
        }
    }

    workers::offload(workers::Pool::Auth, callback, [me = *me, prefs, callback] {
        const auto client = app().getDbClient();
        db::inTransaction(client, [&](const DbClientPtr& tx) {
            for (const auto& kind : prefs.getMemberNames()) {
                tx->execSqlSync(prefs[kind].asBool()
                    ? "DELETE FROM notification_mutes WHERE user_id = $1 AND kind = $2"
                    : "INSERT INTO notification_mutes (user_id, kind) VALUES ($1, $2) "
                      "ON CONFLICT DO NOTHING",
                    me, kind);
            }
        });
        callback(api::privateJson(prefsJson(client, me)));
    });
}
