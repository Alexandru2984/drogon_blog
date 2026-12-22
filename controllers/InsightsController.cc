#include "InsightsController.h"

#include "../helpers/HttpCache.h"
#include "../helpers/PostExtras.h"
#include "../helpers/PostMeta.h"
#include "../helpers/Workers.h"

#include <drogon/orm/Exception.h>

using namespace drogon;
using namespace drogon::orm;

namespace {

HttpResponsePtr signInFirst()
{
    return api::error(k401Unauthorized, "Not authenticated");
}

// The caller's own post, or null. Someone else's is reported as missing, so
// the answer does not confirm that a draft exists.
bool owns(const DbClientPtr& db, int userId, int postId)
{
    return !db->execSqlSync("SELECT 1 FROM posts WHERE id = $1 AND user_id = $2",
                            postId, userId).empty();
}

} // namespace

void InsightsController::vote(const HttpRequestPtr& req, api::Callback&& callback, int postId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    const auto json = req->getJsonObject();
    if (!json || !json->isObject() || !(*json)["option_id"].isInt()) {
        callback(api::error(k400BadRequest, "option_id is required"));
        return;
    }
    const int optionId = (*json)["option_id"].asInt();

    workers::offload(workers::Pool::Auth, callback, [me = *me, postId, optionId, callback] {
        const auto db = app().getDbClient();
        const auto stored = db->execSqlSync(
            "INSERT INTO poll_votes (poll_id, user_id, option_id) "
            "SELECT pl.id, $2::int, o.id FROM polls pl "
            "  JOIN poll_options o ON o.poll_id = pl.id AND o.id = $3::int "
            "  JOIN posts p ON p.id = pl.post_id "
            " WHERE pl.post_id = $1 AND p.hidden_at IS NULL AND p.published_at IS NOT NULL "
            "   AND (pl.closes_at IS NULL OR pl.closes_at > now()) "
            "ON CONFLICT (poll_id, user_id) DO UPDATE "
            "   SET option_id = EXCLUDED.option_id, voted_at = now() RETURNING 1",
            postId, me, optionId);
        const auto row = db->execSqlSync(
            std::string("SELECT ") + post_extras::kPollColumn + " AS poll FROM posts p "
            " WHERE p.id = $1 AND p.hidden_at IS NULL AND p.published_at IS NOT NULL",
            postId, me);
        if (row.empty() || row[0]["poll"].isNull()) {
            callback(api::error(k404NotFound, "Poll not found"));
            return;
        }
        Json::Value ret;
        ret["poll"] = post_meta::jsonFromText(row[0]["poll"].as<std::string>());
        if (stored.empty()) {
            const bool closed = ret["poll"]["closed"].asBool();
            callback(closed ? api::error(k409Conflict, "This poll is closed")
                            : api::error(k400BadRequest, "Unknown option"));
            return;
        }
        callback(api::privateJson(ret));
    });
}

void InsightsController::series(const HttpRequestPtr& req, api::Callback&& callback, int seriesId)
{
    workers::offload(workers::Pool::Auth, callback, [req, seriesId, callback] {
        const auto db = app().getDbClient();
        const auto head = db->execSqlSync(
            "SELECT s.id, s.title, u.id AS author_id, u.username FROM series s "
            "  JOIN users u ON u.id = s.user_id WHERE s.id = $1", seriesId);
        static const std::string kSql =
            post_meta::feedSelect() + "WHERE p.series_id = $1 AND" +
            post_meta::kPublicOnly + "ORDER BY p.series_position, p.id LIMIT 200";
        const auto rows = db->execSqlSync(kSql, seriesId);
        // A series with nothing published is not announced.
        if (head.empty() || rows.empty()) {
            callback(api::error(k404NotFound, "Series not found"));
            return;
        }
        Json::Value ret;
        ret["id"]                 = head[0]["id"].as<int>();
        ret["title"]              = head[0]["title"].as<std::string>();
        ret["author"]["id"]       = head[0]["author_id"].as<int>();
        ret["author"]["username"] = head[0]["username"].as<std::string>();
        ret["posts"] = Json::Value(Json::arrayValue);
        for (const auto& row : rows) ret["posts"].append(post_meta::feedRowJson(row));
        callback(http_cache::jsonResponse(req, ret));
    });
}

void InsightsController::mySeries(const HttpRequestPtr& req, api::Callback&& callback)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    workers::offload(workers::Pool::Auth, callback, [me = *me, callback] {
        Json::Value ret;
        ret["series"] = Json::Value(Json::arrayValue);
        for (const auto& row : app().getDbClient()->execSqlSync(
                 "SELECT s.id, s.title, count(p.id) AS posts FROM series s "
                 "  LEFT JOIN posts p ON p.series_id = s.id "
                 " WHERE s.user_id = $1 GROUP BY s.id ORDER BY s.id DESC LIMIT 200", me)) {
            Json::Value s;
            s["id"]    = row["id"].as<int>();
            s["title"] = row["title"].as<std::string>();
            s["posts"] = row["posts"].as<Json::Int64>();
            ret["series"].append(s);
        }
        callback(api::privateJson(ret));
    });
}

void InsightsController::revisions(const HttpRequestPtr& req, api::Callback&& callback, int postId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    workers::offload(workers::Pool::Auth, callback, [me = *me, postId, callback] {
        const auto db = app().getDbClient();
        if (!owns(db, me, postId)) {
            callback(api::error(k404NotFound, "Post not found"));
            return;
        }
        Json::Value ret;
        ret["revisions"] = Json::Value(Json::arrayValue);
        for (const auto& row : db->execSqlSync(
                 "SELECT id, title, char_length(content) AS length, created_at "
                 "  FROM post_revisions WHERE post_id = $1 ORDER BY id DESC", postId)) {
            Json::Value r;
            r["id"]         = row["id"].as<Json::Int64>();
            r["title"]      = row["title"].as<std::string>();
            r["length"]     = row["length"].as<int>();
            r["created_at"] = row["created_at"].as<std::string>();
            ret["revisions"].append(r);
        }
        callback(api::privateJson(ret));
    });
}

void InsightsController::revision(const HttpRequestPtr& req, api::Callback&& callback,
                                  int postId, int revisionId)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    workers::offload(workers::Pool::Auth, callback, [me = *me, postId, revisionId, callback] {
        const auto rows = app().getDbClient()->execSqlSync(
            "SELECT r.title, r.content, r.created_at FROM post_revisions r "
            "  JOIN posts p ON p.id = r.post_id "
            " WHERE r.id = $1::int AND r.post_id = $2 AND p.user_id = $3",
            revisionId, postId, me);
        if (rows.empty()) {
            callback(api::error(k404NotFound, "Revision not found"));
            return;
        }
        Json::Value ret;
        ret["id"]         = revisionId;
        ret["title"]      = rows[0]["title"].as<std::string>();
        ret["content"]    = rows[0]["content"].as<std::string>();
        ret["created_at"] = rows[0]["created_at"].as<std::string>();
        callback(api::privateJson(ret));
    });
}

void InsightsController::authorStats(const HttpRequestPtr& req, api::Callback&& callback)
{
    const auto me = api::viewer(req);
    if (!me) { callback(signInFirst()); return; }
    workers::offload(workers::Pool::Auth, callback, [me = *me, callback] {
        const auto db = app().getDbClient();
        Json::Value ret;
        const auto totals = db->execSqlSync(
            "SELECT (SELECT count(*) FROM posts WHERE user_id = $1 AND published_at IS NOT NULL) AS posts, "
            "       (SELECT COALESCE(sum(view_count), 0) FROM posts WHERE user_id = $1)::bigint AS views, "
            "       (SELECT count(*) FROM likes l JOIN posts p ON p.id = l.post_id WHERE p.user_id = $1) AS likes, "
            "       (SELECT count(*) FROM comments c JOIN posts p ON p.id = c.post_id "
            "         WHERE p.user_id = $1 AND c.user_id <> $1 "
            "           AND c.deleted_at IS NULL AND c.hidden_at IS NULL) AS comments, "
            "       (SELECT count(*) FROM bookmarks b JOIN posts p ON p.id = b.post_id WHERE p.user_id = $1) AS saves, "
            "       (SELECT count(*) FROM follows WHERE followee_id = $1) AS followers", me);
        for (const auto* key : {"posts", "views", "likes", "comments", "saves", "followers"})
            ret["totals"][key] = totals[0][key].as<Json::Int64>();

        ret["daily"] = Json::Value(Json::arrayValue);
        for (const auto& row : db->execSqlSync(
                 "SELECT d::date AS day, COALESCE(sum(v.views), 0)::bigint AS views "
                 "  FROM generate_series(CURRENT_DATE - 29, CURRENT_DATE, interval '1 day') d "
                 "  LEFT JOIN (post_daily_views v JOIN posts p ON p.id = v.post_id AND p.user_id = $1) "
                 "         ON v.day = d::date GROUP BY d ORDER BY d", me)) {
            Json::Value day;
            day["day"]   = row["day"].as<std::string>();
            day["views"] = row["views"].as<Json::Int64>();
            ret["daily"].append(day);
        }

        static const std::string kTop =
            post_meta::feedSelect() + "WHERE p.user_id = $1 AND" + post_meta::kPublicOnly +
            "ORDER BY p.view_count DESC, p.id DESC LIMIT 10";
        ret["top"] = Json::Value(Json::arrayValue);
        for (const auto& row : db->execSqlSync(kTop, me))
            ret["top"].append(post_meta::feedRowJson(row));
        callback(api::privateJson(ret));
    });
}

void InsightsController::activity(const HttpRequestPtr& req, api::Callback&& callback, int userId)
{
    workers::offload(workers::Pool::Auth, callback, [req, userId, callback] {
        const auto db = app().getDbClient();
        if (db->execSqlSync("SELECT 1 FROM users WHERE id = $1 AND deleted_at IS NULL",
                            userId).empty()) {
            callback(api::error(k404NotFound, "User not found"));
            return;
        }
        Json::Value ret;
        ret["days"] = Json::Value(Json::arrayValue);
        // Only what a visitor could count by hand: public posts, and visible
        // comments on them.
        for (const auto& row : db->execSqlSync(
                 "SELECT day, count(*) AS n FROM ("
                 "  SELECT published_at::date AS day FROM posts "
                 "   WHERE user_id = $1 AND hidden_at IS NULL AND published_at IS NOT NULL "
                 "  UNION ALL "
                 "  SELECT c.created_at::date FROM comments c JOIN posts p ON p.id = c.post_id "
                 "   WHERE c.user_id = $1 AND c.hidden_at IS NULL AND c.deleted_at IS NULL "
                 "     AND p.hidden_at IS NULL AND p.published_at IS NOT NULL) a "
                 " WHERE day > CURRENT_DATE - 371 GROUP BY day ORDER BY day", userId)) {
            Json::Value d;
            d["day"]   = row["day"].as<std::string>();
            d["count"] = row["n"].as<Json::Int64>();
            ret["days"].append(d);
        }
        callback(http_cache::jsonResponse(req, ret));
    });
}

void InsightsController::randomPost(const HttpRequestPtr&, api::Callback&& callback)
{
    workers::offload(workers::Pool::Auth, callback, [callback] {
        const auto rows = app().getDbClient()->execSqlSync(
            "SELECT id FROM posts WHERE hidden_at IS NULL AND published_at IS NOT NULL "
            " ORDER BY random() LIMIT 1");
        if (rows.empty()) {
            callback(api::error(k404NotFound, "Nothing published yet"));
            return;
        }
        Json::Value ret;
        ret["id"] = rows[0]["id"].as<int>();
        callback(api::privateJson(ret));
    });
}
