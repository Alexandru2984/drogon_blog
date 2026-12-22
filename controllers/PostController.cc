#include "PostController.h"
#include "../models/Posts.h"
#include "../models/Users.h"
#include "../models/Likes.h"
#include "../helpers/AuditLog.h"
#include "../helpers/Db.h"
#include "../helpers/HttpCache.h"
#include "../helpers/Markdown.h"
#include "../helpers/Notifications.h"
#include "../helpers/PostExtras.h"
#include "../helpers/PostMeta.h"
#include "../helpers/Security.h"
#include "../helpers/ImageProcessor.h"
#include "../helpers/Workers.h"

#include <filesystem>
#include <system_error>
#include <drogon/orm/Mapper.h>
#include <drogon/orm/Exception.h>
#include <trantor/utils/Logger.h>

#include <algorithm>
#include <string>

using namespace drogon;
using namespace drogon::orm;

namespace {

constexpr int kDefaultPageSize = 20;
constexpr int kMaxPageSize     = 50;

// Title bound is generous (5 KiB) — enough for legitimate long headers
// without giving an adversary room to chain arbitrary markdown into it.
// Content bound matches the parser cap in helpers/Markdown.h so we
// reject at the API boundary with a clear 413 instead of returning an
// empty render later.
constexpr std::size_t kMaxTitleBytes   = std::size_t{5} * 1024;
constexpr std::size_t kMaxContentBytes = std::size_t{100} * 1024;

int clampLimit(const std::string& raw)
{
    if (raw.empty()) return kDefaultPageSize;
    try {
        int v = std::stoi(raw);
        if (v < 1) return kDefaultPageSize;
        return std::min(v, kMaxPageSize);
    } catch (...) { return kDefaultPageSize; }
}

int parseCursor(const std::string& raw)
{
    if (raw.empty()) return 0;
    try {
        int v = std::stoi(raw);
        return v > 0 ? v : 0;
    } catch (...) { return 0; }
}

std::int64_t cursorParam(const HttpRequestPtr& req)
{
    const auto before = req->getParameter("before");
    return parseCursor(before.empty() ? req->getParameter("cursor") : before);
}

HttpResponsePtr errorJson(HttpStatusCode code, const std::string& message)
{
    Json::Value ret;
    ret["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(ret);
    resp->setStatusCode(code);
    return resp;
}

} // namespace

void PostController::getAllPosts(const HttpRequestPtr &req,
                                std::function<void(const HttpResponsePtr &)> &&callback)
{
    // `before` is the id of the last post the client already has.
    const int limit  = clampLimit(req->getParameter("limit"));
    const auto cursor = cursorParam(req);

    static const std::string kSql =
        post_meta::feedSelect() + "WHERE" + post_meta::kPublicOnly + "AND" +
        post_meta::olderThan("$1") + post_meta::kNewestFirst + "LIMIT $2::int";

    drogon::app().getDbClient()->execSqlAsync(
        kSql,
        [callback, req, limit](const Result& r) {
            const auto page = post_meta::feedPageJson(r, limit);
            auto resp = http_cache::jsonResponse(req, page);
            // RFC 8288, for clients that page by header.
            if (!page["next_cursor"].isNull()) {
                resp->addHeader("Link",
                    "</posts?before=" + page["next_cursor"].asString() +
                    "&limit=" + std::to_string(limit) + ">; rel=\"next\"");
            }
            callback(resp);
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getAllPosts): " << e.base().what();
            callback(errorJson(k500InternalServerError, "Failed to fetch posts"));
        },
        cursor, limit);
}

// Every tag that is actually attached to something published, with how
// many posts carry it. Tags with no visible posts are omitted rather than
// listed with a zero: a tag whose only post was deleted or hidden is not a
// thing a reader can browse to, and offering it is a dead end.
void PostController::listTags(const HttpRequestPtr &req,
                              std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto dbClient = drogon::app().getDbClient();

    static const char* kSql =
        "SELECT t.slug, t.label, count(*) AS n "
        "FROM tags t "
        "JOIN post_tags pt ON pt.tag_id = t.id "
        "JOIN posts p ON p.id = pt.post_id "
        "WHERE p.hidden_at IS NULL AND p.published_at IS NOT NULL "
        "GROUP BY t.slug, t.label "
        "ORDER BY n DESC, t.label ASC "
        "LIMIT 200";

    dbClient->execSqlAsync(
        kSql,
        [callback, req](const Result& r) {
            Json::Value ret;
            ret["tags"] = Json::Value(Json::arrayValue);
            for (const auto& row : r) {
                Json::Value tag;
                tag["slug"]  = row["slug"].as<std::string>();
                tag["label"] = row["label"].as<std::string>();
                tag["count"] = row["n"].as<int64_t>();
                ret["tags"].append(tag);
            }
            // The whole list is the payload, so hash it: any tag appearing,
            // disappearing or changing count yields a different tag.
            callback(http_cache::jsonResponse(req, ret));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (listTags): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to fetch tags";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        });
}

void PostController::getPostsByTag(const HttpRequestPtr &req,
                                   std::function<void(const HttpResponsePtr &)> &&callback,
                                   const std::string &slug)
{
    // Normalise the incoming slug the same way tags are stored, so /tags/C++
    // and /tags/c resolve to the same thing instead of one of them 404ing.
    const std::string wanted = post_meta::slugify(slug);
    if (wanted.empty()) {
        callback(errorJson(k404NotFound, "Unknown tag"));
        return;
    }
    const int limit = clampLimit(req->getParameter("limit"));

    static const std::string kSql =
        post_meta::feedSelect() +
        "JOIN post_tags pt ON pt.post_id = p.id "
        "JOIN tags t ON t.id = pt.tag_id "
        "WHERE t.slug = $1 AND" + post_meta::kPublicOnly + "AND" +
        post_meta::olderThan("$2") + post_meta::kNewestFirst + "LIMIT $3::int";

    drogon::app().getDbClient()->execSqlAsync(
        kSql,
        [callback, req, wanted, limit](const Result& r) {
            auto page = post_meta::feedPageJson(r, limit);
            page["tag"]   = wanted;
            page["count"] = static_cast<int>(r.size());
            callback(http_cache::jsonResponse(req, page));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getPostsByTag): " << e.base().what();
            callback(errorJson(k500InternalServerError, "Failed to fetch posts"));
        },
        wanted, cursorParam(req), limit);
}

void PostController::getMyDrafts(const HttpRequestPtr &req,
                                 std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session ? session->getOptional<int>("user_id")
                             : std::optional<int>{};
    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    auto dbClient = drogon::app().getDbClient();

    // Ordered by updated_at, not id: the draft you were last working on is
    // the one you came back for.
    static const std::string kSql =
        std::string(
        "SELECT p.id, p.title, p.content, p.created_at, p.updated_at, "
        "       p.reading_minutes, p.excerpt, p.scheduled_at, ") + post_meta::kTagsJsonColumn + " "
        "FROM posts p "
        "WHERE p.user_id = $1 AND p.published_at IS NULL AND p.hidden_at IS NULL "
        "ORDER BY p.updated_at DESC "
        "LIMIT 100";

    dbClient->execSqlAsync(
        kSql,
        [callback](const Result& r) {
            Json::Value ret;
            ret["posts"] = Json::Value(Json::arrayValue);
            for (const auto& row : r) {
                Json::Value post;
                const auto id           = row["id"].as<int64_t>();
                post["id"]              = id;
                post["title"]           = row["title"].as<std::string>();
                post["content"]         = row["content"].as<std::string>();
                post["created_at"]      = row["created_at"].as<std::string>();
                post["updated_at"]      = row["updated_at"].as<std::string>();
                post["reading_minutes"] = row["reading_minutes"].as<int>();
                post["is_draft"]        = true;
                // A scheduled draft carries the time it will go live, so the
                // author's drafts list can show "scheduled for …" rather than
                // an indistinguishable plain draft.
                if (!row["scheduled_at"].isNull())
                    post["scheduled_at"] = row["scheduled_at"].as<std::string>();
                if (!row["excerpt"].isNull())
                    post["excerpt"] = row["excerpt"].as<std::string>();
                post["tags"] = post_meta::tagsFromJson(
                    row["tags_json"].as<std::string>());
                ret["posts"].append(post);
            }
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            // Never cached anywhere but this browser: a draft is private.
            resp->addHeader("Cache-Control", "private, no-store");
            callback(resp);
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getMyDrafts): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to fetch drafts";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        },
        userIdOpt.value());
}

// Render markdown to the same safe HTML publishing would produce, without
// writing anything. Authenticated and rate-limited: it runs the parser on
// caller-supplied input, so it is the one endpoint here that turns a request
// directly into CPU work.
void PostController::previewMarkdown(const HttpRequestPtr &req,
                                     std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session ? session->getOptional<int>("user_id")
                             : std::optional<int>{};
    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    // Generous enough for typing (the client debounces to roughly one call
    // per pause) and low enough that a script cannot use the editor as a
    // markdown-rendering service.
    if (auto rl = security::rateLimitOr429(
            "post_preview", "uid:" + std::to_string(userIdOpt.value()),
            30.0, 2.0)) {
        callback(rl);
        return;
    }

    auto json = req->getJsonObject();
    if (!json) {
        Json::Value ret;
        ret["error"] = "Invalid JSON";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }

    const std::string content = (*json)["content"].asString();
    if (content.size() > kMaxContentBytes) {
        Json::Value ret;
        ret["error"] = "Content too long";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k413RequestEntityTooLarge);
        callback(resp);
        return;
    }

    // Off the event loop: rendering is unbounded CPU on caller-supplied
    // input, and a large document would otherwise stall every other request
    // on this thread. Answers 503 with Retry-After if the pool is saturated.
    workers::offload(workers::Pool::Media, callback, [content, callback]() {
        Json::Value ret;
        ret["content_html"]    = markdown::renderToSafeHtml(content);
        ret["reading_minutes"] = post_meta::estimateReadingMinutes(content);
        ret["excerpt"]         = post_meta::makeExcerpt(content);
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        // A preview is a function of the request body and nothing else, but
        // it is also the author's unpublished work.
        resp->addHeader("Cache-Control", "private, no-store");
        callback(resp);
    });
}

// Other posts sharing tags with this one, most overlap first.
//
// Tags are the only signal available: there is no click history, no
// embedding, and inventing one from title similarity would produce
// confident nonsense. When a post has no tags the honest answer is an empty
// list rather than "here are the newest posts", which is not relatedness.
void PostController::getRelatedPosts(const HttpRequestPtr &req,
                                     std::function<void(const HttpResponsePtr &)> &&callback,
                                     int postId)
{
    static const std::string kSql =
        post_meta::feedSelect(", rel.shared") +
        "JOIN (SELECT theirs.post_id, count(*) AS shared "
        "        FROM post_tags mine "
        "        JOIN posts m ON m.id = mine.post_id "
        // Relatedness of a hidden or unpublished post must not be readable:
        // the overlap alone would describe something the caller cannot see.
        "                    AND m.hidden_at IS NULL AND m.published_at IS NOT NULL "
        "        JOIN post_tags theirs ON theirs.tag_id = mine.tag_id "
        "                             AND theirs.post_id <> mine.post_id "
        "       WHERE mine.post_id = $1 GROUP BY theirs.post_id) rel "
        "  ON rel.post_id = p.id "
        "WHERE" + post_meta::kPublicOnly +
        "ORDER BY rel.shared DESC, p.published_at DESC, p.id DESC LIMIT 5";

    drogon::app().getDbClient()->execSqlAsync(
        kSql,
        [callback, req](const Result& r) {
            Json::Value ret;
            ret["posts"] = Json::Value(Json::arrayValue);
            for (const auto& row : r) {
                auto post = post_meta::feedRowJson(row);
                post["shared_tags"] = row["shared"].as<Json::Int64>();
                ret["posts"].append(post);
            }
            callback(http_cache::jsonResponse(req, ret));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getRelatedPosts): " << e.base().what();
            callback(errorJson(k500InternalServerError, "Failed to fetch related posts"));
        },
        postId);
}

void PostController::searchPosts(const HttpRequestPtr &req,
                                std::function<void(const HttpResponsePtr &)> &&callback)
{
    const std::string q = req->getParameter("q");
    if (q.empty() || q.size() > 256) {
        Json::Value ret;
        ret["error"] = "Missing or oversized query parameter `q`";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }

    // websearch_to_tsquery tolerates raw user input (quoted phrases, OR, -negate)
    // without throwing on punctuation. ts_headline returns highlighted snippets;
    // ts_rank orders by relevance, falling back to recency as a tiebreaker.
    //
    // The content is HTML-escaped BEFORE ts_headline. ts_headline's
    // tokenizer strips a hard-coded set of HTML-ish tags (script,
    // iframe, …) but happily preserves attributes on others — e.g.
    // `<img src=x onerror=alert(1)>` survives intact and becomes
    // stored XSS the moment the SPA v-htmls the snippet. Escaping
    // up front converts every angle-bracket in the source to a text
    // entity, so the only real HTML left in the output is the
    // <mark> wrapping ts_headline inserts itself.
    static const char* kSql =
        "WITH q AS (SELECT websearch_to_tsquery('blog', $1) AS query) "
        "SELECT p.id, p.title, "
        "       ts_headline('blog', coalesce("
        // The rendered text without its tags, so a snippet does not show
        // Markdown marks. cmark has already escaped what the author typed;
        // the outer replace covers a tag the pattern could not close.
        "         replace(regexp_replace(p.content_html, '<[^>]*>', ' ', 'g'), "
        "                 '<', '&lt;'), "
        // Rows from before rendering was stored.
        "         replace(replace(replace(replace(replace(p.content, "
        "             '&', '&amp;'), "
        "             '<', '&lt;'), "
        "             '>', '&gt;'), "
        "             '\"', '&quot;'), "
        "             '''', '&#39;')), "
        "         q.query, "
        "         'MaxFragments=2,MaxWords=24,MinWords=8,"
        "ShortWord=2,StartSel=<mark>,StopSel=</mark>') AS snippet, "
        "       p.created_at, p.updated_at, "
        "       u.id AS author_id, u.username AS author_username, "
        "       u.profile_image AS author_profile_image, "
        "       ts_rank(p.search, q.query) AS rank "
        "FROM posts p "
        "CROSS JOIN q "
        "LEFT JOIN users u ON u.id = p.user_id "
        // published_at IS NOT NULL is not optional here. `search` is a
        // generated tsvector over every row in `posts`, drafts included, and
        // this endpoint answers anonymous callers — without the filter a
        // dictionary walk against /posts/search returns the title, author and
        // a ts_headline fragment of the body of every unpublished draft in
        // the database. Every other read path in this file already carries
        // the pair; this one was written from the tsvector outwards and
        // inherited only the hidden_at half.
        "WHERE p.hidden_at IS NULL AND p.published_at IS NOT NULL "
        "  AND p.search @@ q.query "
        "ORDER BY rank DESC, p.created_at DESC "
        "LIMIT 50";

    auto dbClient = drogon::app().getDbClient();
    dbClient->execSqlAsync(
        kSql,
        [callback, req, q](const Result& r) {
            Json::Value ret;
            ret["query"] = q;
            ret["count"] = static_cast<Json::UInt>(r.size());
            ret["posts"] = Json::Value(Json::arrayValue);

            for (const auto& row : r) {
                Json::Value post;
                post["id"]         = row["id"].as<int64_t>();
                post["title"]      = row["title"].as<std::string>();
                post["snippet"]    = row["snippet"].as<std::string>();
                post["created_at"] = row["created_at"].as<std::string>();
                post["updated_at"] = row["updated_at"].as<std::string>();
                post["rank"]       = row["rank"].as<double>();

                if (!row["author_id"].isNull()) {
                    post["author"]["id"]       = row["author_id"].as<int64_t>();
                    post["author"]["username"] = row["author_username"].as<std::string>();
                    if (!row["author_profile_image"].isNull()) {
                        auto img = row["author_profile_image"].as<std::string>();
                        if (!img.empty()) post["author"]["profile_image"] = img;
                    }
                }
                ret["posts"].append(post);
            }
            callback(http_cache::jsonResponse(req, ret));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (searchPosts): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Search failed";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        },
        q);
}

void PostController::getPost(const HttpRequestPtr &req,
                            std::function<void(const HttpResponsePtr &)> &&callback,
                            int postId)
{
    auto dbClient = drogon::app().getDbClient();

    // A draft is visible to its author and to nobody else. Passing the
    // viewer into the query rather than fetching and then filtering keeps
    // "does this post exist" and "may you see it" the same question, so
    // there is no branch where the row is loaded and the check is forgotten.
    auto session = req->session();
    const int viewerId = session ? session->getOptional<int>("user_id").value_or(0) : 0;

    // Tags and the viewer's bookmark state ride along with the row instead
    // of being fetched afterwards. That is one round trip rather than three,
    // and — because this callback runs on a database loop thread — it is the
    // only safe shape: see post_meta::kTagsJsonColumn.
    static const std::string kSql =
        std::string(
        "SELECT p.id, p.title, p.content, p.content_html, p.created_at, p.updated_at, "
        "       p.published_at, p.scheduled_at, p.reading_minutes, p.excerpt, p.view_count, p.user_id, "
        "       u.id AS author_id, u.username AS author_username, "
        "       u.profile_image AS author_profile_image, ") + post_meta::kTagsJsonColumn + ", "
        // Whether *this* viewer saved it, so the bookmark control can render
        // its own state rather than guessing. $2 is 0 for an anonymous
        // reader, who matches no bookmark row.
        "       EXISTS (SELECT 1 FROM bookmarks bk "
        "                WHERE bk.user_id = $2::int AND bk.post_id = p.id) AS bookmarked, "
        + post_extras::kPollColumn + " AS poll_json, "
        + post_extras::kSeriesColumn + " AS series_json "
        "FROM posts p "
        "LEFT JOIN users u ON u.id = p.user_id "
        // A hidden post is a 404, not a 403: confirming it exists would
        // tell whoever got it moderated exactly that it worked. An
        // unpublished one is a 404 to everyone but its author, for the
        // same reason — a draft's existence is not public information.
        "WHERE p.hidden_at IS NULL AND p.id = $1 "
        "  AND (p.published_at IS NOT NULL OR p.user_id = $2::int)";

    dbClient->execSqlAsync(
        kSql,
        [callback, req, postId, viewerId](const Result& r) {
            if (r.empty()) {
                Json::Value ret;
                ret["error"] = "Post not found";
                auto resp = HttpResponse::newHttpJsonResponse(ret);
                resp->setStatusCode(k404NotFound);
                callback(resp);
                return;
            }
            const auto& row = r[0];

            // ETag derives from (id, updated_at). Anything that bumps
            // updated_at (UPDATE trigger fires on every row write) gives
            // the resource a new tag; comments/likes don't.
            const std::string updatedAt = row["updated_at"].as<std::string>();

            // Everything past the view count, which the counting statement
            // below may still change. Taking a copy of the row's fields here
            // rather than capturing `row` keeps the continuation valid after
            // the Result goes out of scope.
            auto respond = [callback, req, postId, updatedAt,
                            id            = row["id"].as<int64_t>(),
                            title         = row["title"].as<std::string>(),
                            content       = row["content"].as<std::string>(),
                            contentHtml   = row["content_html"].isNull()
                                              ? std::string{}
                                              : row["content_html"].as<std::string>(),
                            hasHtml       = !row["content_html"].isNull(),
                            createdAt     = row["created_at"].as<std::string>(),
                            publishedAt   = row["published_at"].isNull()
                                              ? std::string{}
                                              : row["published_at"].as<std::string>(),
                            scheduledAt   = row["scheduled_at"].isNull()
                                              ? std::string{}
                                              : row["scheduled_at"].as<std::string>(),
                            isDraft       = row["published_at"].isNull(),
                            readingMin    = row["reading_minutes"].as<int>(),
                            excerpt       = row["excerpt"].isNull()
                                              ? std::string{}
                                              : row["excerpt"].as<std::string>(),
                            hasExcerpt    = !row["excerpt"].isNull(),
                            tags          = post_meta::tagsFromJson(
                                              row["tags_json"].as<std::string>()),
                            bookmarked    = row["bookmarked"].as<bool>(),
                            poll          = row["poll_json"].isNull()
                                              ? Json::Value{}
                                              : post_meta::jsonFromText(
                                                    row["poll_json"].as<std::string>()),
                            series        = row["series_json"].isNull()
                                              ? Json::Value{}
                                              : post_meta::jsonFromText(
                                                    row["series_json"].as<std::string>()),
                            authorId      = row["author_id"].isNull()
                                              ? int64_t{0}
                                              : row["author_id"].as<int64_t>(),
                            authorName    = row["author_id"].isNull()
                                              ? std::string{}
                                              : row["author_username"].as<std::string>(),
                            authorImage   = row["author_profile_image"].isNull()
                                              ? std::string{}
                                              : row["author_profile_image"].as<std::string>()
                           ](long long views) {
                Json::Value ret;
                ret["id"]         = id;
                ret["title"]      = title;
                ret["content"]    = content;
                if (hasHtml) ret["content_html"] = contentHtml;
                ret["created_at"] = createdAt;
                ret["updated_at"] = updatedAt;
                ret["published_at"] = isDraft ? Json::nullValue
                                              : Json::Value(publishedAt);
                if (!scheduledAt.empty()) {
                    ret["scheduled_at"] = scheduledAt;
                } else {
                    ret["scheduled_at"] = Json::nullValue;
                }
                ret["is_draft"]        = isDraft;
                ret["reading_minutes"] = readingMin;
                ret["view_count"]      = static_cast<Json::Int64>(views);
                if (hasExcerpt) ret["excerpt"] = excerpt;
                ret["tags"]       = tags;
                ret["bookmarked"] = bookmarked;
                if (!poll.isNull())   ret["poll"]   = poll;
                if (!series.isNull()) ret["series"] = series;

                if (authorId > 0) {
                    ret["author"]["id"]       = authorId;
                    ret["author"]["username"] = authorName;
                    if (!authorImage.empty())
                        ret["author"]["profile_image"] = authorImage;
                }
                // Vary: bookmarked, and a draft's visibility, depend on who
                // is asking.
                auto resp = http_cache::jsonResponse(req, ret, "Cookie");
                // removeHeader first: addHeader keeps an existing value.
                if (isDraft) {
                    resp->removeHeader("Cache-Control");
                    resp->addHeader("Cache-Control", "private, no-store");
                }
                callback(resp);
            };

            // Count the read before building the response, so the number we
            // report is the one that includes this visit — a reader who
            // refreshes and sees the count unchanged assumes it is broken.
            // Author's own views do not count: an author reloading a draft
            // would otherwise inflate their own numbers.
            const bool isAuthor = viewerId > 0 &&
                                  row["user_id"].as<int>() == viewerId;
            const long long views = row["view_count"].as<long long>();
            if (isAuthor) {
                respond(views);
                return;
            }
            post_meta::recordViewAsync(
                drogon::app().getDbClient(), postId,
                post_meta::viewerKey(req, viewerId), views, respond);
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getPost): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Post not found";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k404NotFound);
            callback(resp);
        },
        postId, viewerId);
}

void PostController::createPost(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    // Per-user create cap: 10 burst, 10/min — bounds post spam / DB bloat.
    if (auto rl = security::rateLimitOr429(
            "post_create", "uid:" + std::to_string(userIdOpt.value()),
            10.0, 10.0 / 60.0)) {
        callback(rl);
        return;
    }

    auto json = req->getJsonObject();
    if (!json) {
        auto resp = HttpResponse::newHttpJsonResponse(
            Json::Value("error: Invalid JSON"));
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }

    if (!(*json)["title"].isString() || !(*json)["content"].isString()) {
        Json::Value ret;
        ret["error"] = "Title and content are required";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }

    std::string title = (*json)["title"].asString();
    std::string content = (*json)["content"].asString();

    if (title.empty() || content.empty()) {
        Json::Value ret;
        ret["error"] = "Title and content are required";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }
    if (title.size() > kMaxTitleBytes || content.size() > kMaxContentBytes) {
        Json::Value ret;
        ret["error"] = "Title or content too long";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k413RequestEntityTooLarge);
        callback(resp);
        return;
    }

    post_extras::Input extras;
    try {
        extras = post_extras::parse(*json);
    } catch (const post_extras::Rejected& e) {
        callback(errorJson(e.status, e.what()));
        return;
    }
    const auto tags = post_meta::parseTags((*json)["tags"]);
    const bool asDraft = (*json)["draft"].isBool() && (*json)["draft"].asBool();
    const std::string publishAtRaw = (*json)["publish_at"].isString()
        ? (*json)["publish_at"].asString() : std::string{};
    const int userId = userIdOpt.value();

    workers::offload(workers::Pool::Auth, callback,
        [callback, userId, title = std::move(title), content = std::move(content),
         tags, asDraft, publishAtRaw, extras = std::move(extras)] {
        auto dbClient = drogon::app().getDbClient();

        // Render markdown once at write-time and store both the raw source (so
        // we can re-render if rendering policy changes) and the resulting safe
        // HTML (so reads stay cheap).
        const std::string contentHtml = markdown::renderToSafeHtml(content);

        // Derived once here rather than per read, for the same reason: both are
        // pure functions of the content.
        const int         readingMinutes = post_meta::estimateReadingMinutes(content);
        const std::string excerpt        = post_meta::makeExcerpt(content);

        try {
            // Validate the schedule time against the database clock (the same one
            // the scheduler compares against), before writing anything. A bad
            // format is a 400, not a 500, and a time in the past is rejected
            // rather than silently publishing now.
            std::optional<std::string> scheduledAt;
            if (!publishAtRaw.empty()) {
                bool future = false;
                try {
                    future = dbClient->execSqlSync(
                        "SELECT $1::timestamptz > now() AS future",
                        publishAtRaw)[0]["future"].as<bool>();
                } catch (const DrogonDbException&) {
                    Json::Value ret;
                    ret["error"] = "Invalid publish_at timestamp";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                if (!future) {
                    Json::Value ret;
                    ret["error"] = "publish_at must be in the future";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                scheduledAt = publishAtRaw;
            }

            Result ins(nullptr);
            db::inTransaction(dbClient, [&](const DbClientPtr& tx) {
                ins = tx->execSqlSync(
                    "INSERT INTO posts (user_id, title, content, content_html, "
                    "                   reading_minutes, excerpt, published_at, scheduled_at) "
                    "VALUES ($1, $2, $3, $4, $5::int, $6, "
                    "        CASE WHEN $7::bool OR $8::timestamptz IS NOT NULL "
                    "             THEN NULL ELSE now() END, "
                    "        $8::timestamptz) "
                    "RETURNING id, created_at, published_at, scheduled_at",
                    userId, title, content, contentHtml,
                    readingMinutes, excerpt, asDraft, scheduledAt);
                post_meta::syncPostTags(tx, ins[0]["id"].as<int>(), tags);
                post_extras::save(tx, ins[0]["id"].as<int>(), userId, extras);
            });
            const int  newId         = ins[0]["id"].as<int>();
            const bool isDraftResult = ins[0]["published_at"].isNull();
            const bool scheduled     = !ins[0]["scheduled_at"].isNull();

            if (!isDraftResult) {
                notifications::emitNewPostToFollowers(dbClient, userId, newId);
            }

            Json::Value ret;
            ret["message"] = scheduled     ? "Post scheduled"
                           : isDraftResult ? "Draft saved"
                                           : "Post created successfully";
            ret["post"]["id"]              = newId;
            ret["post"]["title"]           = title;
            ret["post"]["content"]         = content;
            ret["post"]["content_html"]    = contentHtml;
            ret["post"]["reading_minutes"] = readingMinutes;
            ret["post"]["excerpt"]         = excerpt;
            ret["post"]["is_draft"]        = isDraftResult;
            if (scheduled)
                ret["post"]["scheduled_at"] = ins[0]["scheduled_at"].as<std::string>();
            ret["post"]["tags"]            = post_meta::tagsForPost(dbClient, newId);

            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k201Created);
            callback(resp);
        } catch (const post_extras::Rejected& e) {
            callback(errorJson(e.status, e.what()));
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error: " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to create post";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        }
    });
}

void PostController::uploadPostImage(const HttpRequestPtr &req,
                                    std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");
    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    // 30 burst, 30/10min — a post may legitimately embed several images, but
    // image processing (libvips) is CPU-heavy so we still bound abuse per user.
    if (auto rl = security::rateLimitOr429(
            "post_image", "uid:" + std::to_string(userIdOpt.value()),
            30.0, 30.0 / 600.0)) {
        callback(rl);
        return;
    }

    MultiPartParser fileUpload;
    if (fileUpload.parse(req) != 0) {
        Json::Value ret;
        ret["error"] = "Invalid file upload";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }
    const auto &files = fileUpload.getFiles();
    if (files.size() != 1) {
        Json::Value ret;
        ret["error"] = "Exactly one image file is required";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }
    auto &file = files[0];

    // First land in uploads/tmp, then re-encode into uploads/posts. The
    // filename is stamped server-side with a 96-bit random suffix — the
    // user-supplied name is never trusted for path construction. The image
    // pipeline always emits JPEG, so the served extension is fixed.
    const std::string postsDir = "./uploads/posts/";
    const std::string tmpDir   = "./uploads/tmp/";
    std::error_code ec;
    std::filesystem::create_directories(postsDir, ec);
    std::filesystem::create_directories(tmpDir,   ec);
    if (ec) {
        LOG_ERROR << "Failed to create post-image dirs: " << ec.message();
        Json::Value ret;
        ret["error"] = "Failed to save upload";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k500InternalServerError);
        callback(resp);
        return;
    }

    const std::string stem = "post_" + std::to_string(userIdOpt.value())
                           + "_" + security::randomToken(12);
    const std::string tmpPath    = tmpDir   + stem + ".upload";
    const std::string finalPath  = postsDir + stem + ".jpg";
    const std::string publicPath = "/uploads/posts/" + stem + ".jpg";

    file.saveAs(tmpPath);

    // Decode + downscale + re-encode runs on the media pool, not here.
    // libvips holds the calling thread for the whole pipeline, and this
    // handler is executing on one of Drogon's IO loops — every other
    // connection assigned to that loop would wait out the resize. The tmp
    // file is already on disk, so the job needs nothing but paths.
    const bool queued = workers::offload(workers::Pool::Media, callback,
        [req, callback, tmpPath, finalPath, publicPath, userIdOpt] {
            // Validate (magic-byte sniff), downscale preserving aspect,
            // strip EXIF.
            const auto result = image::processPostImage(tmpPath, finalPath);

            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);        // best effort

            if (!result.ok) {
                Json::Value ret;
                ret["error"] = result.error;
                auto resp = HttpResponse::newHttpJsonResponse(ret);
                resp->setStatusCode(static_cast<HttpStatusCode>(result.status));
                callback(resp);
                return;
            }

            audit_log::record(req, {"post.image.upload", userIdOpt,
                                    std::nullopt, std::nullopt,
                                    Json::objectValue});

            // The SPA embeds this as Markdown: ![alt](url). cmark renders it
            // in SAFE mode (no raw HTML) and the CSP img-src 'self' confines
            // display to this origin, so a re-encoded same-origin JPEG
            // carries no active content.
            Json::Value ret;
            ret["url"] = publicPath;
            callback(HttpResponse::newHttpJsonResponse(ret));
        });

    // Saturated pool: offload() has already answered 503, but the job that
    // would have cleaned up never ran, so the tmp file is ours to remove.
    // Skipping this turns every shed upload into a permanent orphan under
    // uploads/tmp.
    if (!queued) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
    }
}

void PostController::updatePost(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback,
                               int postId)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    if (auto rl = security::rateLimitOr429(
            "post_update", "uid:" + std::to_string(userIdOpt.value()),
            20.0, 20.0 / 60.0)) {
        callback(rl);
        return;
    }

    auto json = req->getJsonObject();
    if (!json) {
        auto resp = HttpResponse::newHttpJsonResponse(
            Json::Value("error: Invalid JSON"));
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
    }

    const int userId = userIdOpt.value();
    workers::offload(workers::Pool::Auth, callback,
        [callback, json, postId, userId] {
        auto dbClient = drogon::app().getDbClient();
        Mapper<drogon_model::blog_db::Posts> mapper(dbClient);

        try {
            auto post = mapper.findByPrimaryKey(postId);

            // Check if user owns the post
            if (post.getValueOfUserId() != userId) {
                Json::Value ret;
                ret["error"] = "Unauthorized";
                auto resp = HttpResponse::newHttpJsonResponse(ret);
                resp->setStatusCode(k403Forbidden);
                callback(resp);
                return;
            }

            // Validate optional publish_at before mutating the row.
            const bool hasPublishAt = json->isMember("publish_at");
            const std::string publishAtRaw =
                (hasPublishAt && (*json)["publish_at"].isString())
                    ? (*json)["publish_at"].asString()
                    : std::string{};
            std::optional<std::string> scheduledAt;
            if (!publishAtRaw.empty()) {
                bool future = false;
                try {
                    future = dbClient->execSqlSync(
                        "SELECT $1::timestamptz > now() AS future",
                        publishAtRaw)[0]["future"].as<bool>();
                } catch (const DrogonDbException&) {
                    Json::Value ret;
                    ret["error"] = "Invalid publish_at timestamp";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                if (!future) {
                    Json::Value ret;
                    ret["error"] = "publish_at must be in the future";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                scheduledAt = publishAtRaw;
            }

            bool modelChanged = false;

            if (json->isMember("title")) {
                if (!(*json)["title"].isString()) {
                    Json::Value ret;
                    ret["error"] = "Title must be a string";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                const std::string newTitle = (*json)["title"].asString();
                if (newTitle.empty()) {
                    Json::Value ret;
                    ret["error"] = "Title cannot be empty";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                if (newTitle.size() > kMaxTitleBytes) {
                    Json::Value ret;
                    ret["error"] = "Title too long";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k413RequestEntityTooLarge);
                    callback(resp);
                    return;
                }
                post.setTitle(newTitle);
                modelChanged = true;
            }
            if (json->isMember("content")) {
                if (!(*json)["content"].isString()) {
                    Json::Value ret;
                    ret["error"] = "Content must be a string";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                const std::string newContent = (*json)["content"].asString();
                if (newContent.empty()) {
                    Json::Value ret;
                    ret["error"] = "Content cannot be empty";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k400BadRequest);
                    callback(resp);
                    return;
                }
                if (newContent.size() > kMaxContentBytes) {
                    Json::Value ret;
                    ret["error"] = "Content too long";
                    auto resp = HttpResponse::newHttpJsonResponse(ret);
                    resp->setStatusCode(k413RequestEntityTooLarge);
                    callback(resp);
                    return;
                }
                post.setContent(newContent);
                post.setContentHtml(markdown::renderToSafeHtml(newContent));
                modelChanged = true;
            }

            bool isDraft   = false;
            bool published = false;
            // One transaction: a failure part-way must not leave the new text
            // under the old tags, or a draft published without its edit.
            const auto extras = post_extras::parse(*json);
            db::inTransaction(dbClient, [&](const DbClientPtr& tx) {
                const auto state = tx->execSqlSync(
                    "SELECT published_at IS NULL AS draft, "
                    "       hidden_at IS NOT NULL AS hidden "
                    "  FROM posts WHERE id = $1 FOR UPDATE", postId);
                if (state.empty()) throw UnexpectedRows("post is gone");
                isDraft = state[0]["draft"].as<bool>();
                const bool hidden = state[0]["hidden"].as<bool>();

                if (modelChanged) {
                    // Keep what is about to be replaced, unless nothing in it
                    // differs. Twenty versions is plenty to undo a mistake.
                    tx->execSqlSync(
                        "INSERT INTO post_revisions (post_id, title, content) "
                        "SELECT id, title, content FROM posts "
                        " WHERE id = $1 AND (title, content) IS DISTINCT FROM ($2, $3)",
                        postId, post.getValueOfTitle(), post.getValueOfContent());
                    tx->execSqlSync(
                        "DELETE FROM post_revisions WHERE post_id = $1 AND id NOT IN "
                        "  (SELECT id FROM post_revisions WHERE post_id = $1 "
                        "    ORDER BY id DESC LIMIT 20)", postId);
                    Mapper<drogon_model::blog_db::Posts>(tx).update(post);
                }
                post_extras::save(tx, postId, userId, extras);
                if (json->isMember("content")) {
                    const std::string& c = post.getValueOfContent();
                    tx->execSqlSync(
                        "UPDATE posts SET reading_minutes = $2::int, excerpt = $3 "
                        " WHERE id = $1",
                        postId, post_meta::estimateReadingMinutes(c),
                        post_meta::makeExcerpt(c));
                }
                if (json->isMember("tags")) {
                    post_meta::syncPostTags(
                        tx, postId, post_meta::parseTags((*json)["tags"]));
                }

                if (scheduledAt.has_value()) {
                    tx->execSqlSync(
                        "UPDATE posts SET published_at = NULL, "
                        "                 scheduled_at = $2::timestamptz "
                        " WHERE id = $1",
                        postId, *scheduledAt);
                    isDraft = true;
                    return;
                }
                // An empty publish_at cancels a schedule.
                if (hasPublishAt) {
                    tx->execSqlSync(
                        "UPDATE posts SET scheduled_at = NULL WHERE id = $1",
                        postId);
                }
                if (!(*json)["draft"].isBool()) return;
                const bool wantDraft = (*json)["draft"].asBool();
                if (wantDraft && !isDraft) {
                    tx->execSqlSync(
                        "UPDATE posts SET published_at = NULL, scheduled_at = NULL "
                        " WHERE id = $1", postId);
                    isDraft = true;
                } else if (!wantDraft && isDraft) {
                    tx->execSqlSync(
                        "UPDATE posts SET published_at = now(), scheduled_at = NULL "
                        " WHERE id = $1", postId);
                    isDraft = false;
                    // Followers are not told about a post a moderator hid.
                    published = !hidden;
                }
            });
            if (published)
                notifications::emitNewPostToFollowers(dbClient, userId, postId);

            const auto stateRow = dbClient->execSqlSync(
                "SELECT published_at, scheduled_at FROM posts WHERE id = $1",
                postId);
            std::string curScheduledAt;
            if (!stateRow.empty() && !stateRow[0]["scheduled_at"].isNull()) {
                curScheduledAt = stateRow[0]["scheduled_at"].as<std::string>();
            }

            Json::Value ret;
            ret["message"] = "Post updated successfully";
            ret["post"]["id"]           = post.getValueOfId();
            ret["post"]["title"]        = post.getValueOfTitle();
            ret["post"]["content"]      = post.getValueOfContent();
            ret["post"]["content_html"] = post.getValueOfContentHtml();
            ret["post"]["is_draft"]     = isDraft;
            if (!curScheduledAt.empty()) {
                ret["post"]["scheduled_at"] = curScheduledAt;
            } else {
                ret["post"]["scheduled_at"] = Json::nullValue;
            }
            ret["post"]["tags"]         = post_meta::tagsForPost(dbClient, postId);

            auto resp = HttpResponse::newHttpJsonResponse(ret);
            callback(resp);
        } catch (const post_extras::Rejected& e) {
            callback(errorJson(e.status, e.what()));
        } catch (const UnexpectedRows &) {
            Json::Value ret;
            ret["error"] = "Post not found";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k404NotFound);
            callback(resp);
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error: " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to update post";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        }
    });
}

void PostController::deletePost(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback,
                               int postId)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    const int userId = userIdOpt.value();
    workers::offload(workers::Pool::Auth, callback,
        [req, callback, postId, userId, userIdOpt] {
        auto dbClient = drogon::app().getDbClient();
        Mapper<drogon_model::blog_db::Posts> mapper(dbClient);

        try {
            auto post = mapper.findByPrimaryKey(postId);

            // Check if user owns the post
            if (post.getValueOfUserId() != userId) {
                Json::Value ret;
                ret["error"] = "Unauthorized";
                auto resp = HttpResponse::newHttpJsonResponse(ret);
                resp->setStatusCode(k403Forbidden);
                callback(resp);
                return;
            }

            mapper.deleteByPrimaryKey(postId);

            Json::Value meta;
            meta["title"] = post.getValueOfTitle();
            audit_log::record(req, {"post.delete", userIdOpt,
                                    std::string{"post"},
                                    static_cast<std::int64_t>(postId),
                                    std::move(meta)});

            Json::Value ret;
            ret["message"] = "Post deleted successfully";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            callback(resp);
        } catch (const UnexpectedRows &) {
            Json::Value ret;
            ret["error"] = "Post not found";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k404NotFound);
            callback(resp);
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error: " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to delete post";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        }
    });
}

void PostController::getUserPosts(const HttpRequestPtr &req,
                                 std::function<void(const HttpResponsePtr &)> &&callback,
                                 int userId)
{
    const int limit = clampLimit(req->getParameter("limit"));

    static const std::string kSql =
        post_meta::feedSelect() + "WHERE p.user_id = $1 AND" +
        post_meta::kPublicOnly + "AND" + post_meta::olderThan("$2") +
        post_meta::kNewestFirst + "LIMIT $3::int";

    drogon::app().getDbClient()->execSqlAsync(
        kSql,
        [callback, req, limit](const Result& r) {
            callback(http_cache::jsonResponse(
                req, post_meta::feedPageJson(r, limit)));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (getUserPosts): " << e.base().what();
            callback(errorJson(k500InternalServerError, "Failed to fetch posts"));
        },
        userId, cursorParam(req), limit);
}

void PostController::likePost(const HttpRequestPtr &req,
                             std::function<void(const HttpResponsePtr &)> &&callback,
                             int postId)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    // Liking is a cheap write that notifies someone, so it gets the same
    // treatment as follow: a per-account ceiling well above human use.
    if (auto rl = security::rateLimitOr429(
            "post_like", "uid:" + std::to_string(userIdOpt.value()),
            60.0, 1.0)) {
        callback(rl);
        return;
    }

    // Two synchronous queries; helpers/Workers.h has the argument for why
    // they must not sit on an event loop.
    const int userId = userIdOpt.value();
    workers::offload(workers::Pool::Auth, callback, [userId, postId, callback] {
    auto dbClient = drogon::app().getDbClient();

    // ON CONFLICT DO NOTHING + RETURNING id avoids the SELECT-then-INSERT
    // TOCTOU race that the ORM mapper would hit when two concurrent
    // /like requests both pass the "already exists?" check and then race
    // to insert. The UNIQUE(post_id, user_id) constraint serialises them
    // at the DB layer; ON CONFLICT lets us turn the second insert into
    // a clean 409 instead of letting libpq throw and degrading to a 500.
    try {
        // Resolve the target first, scoped to what the caller is allowed to
        // see. This used to run after the insert, purely to find the author
        // to notify, and unscoped — so a like landed on any id at all,
        // including someone else's unpublished draft, and the resulting
        // notification told them a stranger had found it. Doing the lookup
        // up front costs nothing (it is the same round trip, moved) and
        // turns an invisible post into a 404 instead of a silent write.
        auto owner = dbClient->execSqlSync(
            "SELECT user_id FROM posts "
            " WHERE id = $1 AND hidden_at IS NULL AND published_at IS NOT NULL",
            postId);
        if (owner.empty()) {
            Json::Value ret;
            ret["error"] = "Post not found";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k404NotFound);
            callback(resp);
            return;
        }

        auto r = dbClient->execSqlSync(
            "INSERT INTO likes (post_id, user_id) "
            "VALUES ($1, $2) "
            "ON CONFLICT (post_id, user_id) DO NOTHING "
            "RETURNING id",
            postId, userId);
        if (r.empty()) {
            Json::Value ret;
            ret["error"] = "Post already liked";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k409Conflict);
            callback(resp);
            return;
        }
        // Tell the author. Only on the transition — the ON CONFLICT branch
        // above already returned, so reaching here means a like was really
        // created and not re-sent.
        notifications::emit(dbClient, owner[0]["user_id"].as<int>(),
                            userId, notifications::Kind::Like, postId);

        Json::Value ret;
        ret["message"] = "Post liked successfully";
        callback(HttpResponse::newHttpJsonResponse(ret));
    } catch (const DrogonDbException &e) {
        LOG_ERROR << "DB Error (likePost): " << e.base().what();
        Json::Value ret;
        ret["error"] = "Failed to like post";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k500InternalServerError);
        callback(resp);
    }
    });
}

void PostController::unlikePost(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback,
                               int postId)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        Json::Value ret;
        ret["error"] = "Not authenticated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k401Unauthorized);
        callback(resp);
        return;
    }

    const int userId = userIdOpt.value();
    workers::offload(workers::Pool::Auth, callback, [userId, postId, callback] {
        auto dbClient = drogon::app().getDbClient();
        try {
            // One statement instead of the mapper's find-then-delete. That
            // pair was two round trips on an event loop, and it raced: two
            // concurrent unlikes could both see the row and the second would
            // delete a primary key that no longer existed. DELETE … RETURNING
            // settles existence and removal together, in the database.
            const auto r = dbClient->execSqlSync(
                "DELETE FROM likes WHERE post_id = $1 AND user_id = $2 "
                "RETURNING id",
                postId, userId);

            if (r.empty()) {
                Json::Value ret;
                ret["error"] = "Like not found";
                auto resp = HttpResponse::newHttpJsonResponse(ret);
                resp->setStatusCode(k404NotFound);
                callback(resp);
                return;
            }

            Json::Value ret;
            ret["message"] = "Post unliked successfully";
            callback(HttpResponse::newHttpJsonResponse(ret));
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error (unlikePost): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to unlike post";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        }
    });
}

void PostController::getLikesCount(const HttpRequestPtr &req,
                                  std::function<void(const HttpResponsePtr &)> &&callback,
                                  int postId)
{
    auto session = req->session();
    const int viewerId = session ? session->getOptional<int>("user_id").value_or(0) : 0;

    auto dbClient = drogon::app().getDbClient();
    static const std::string kSql =
        "SELECT count(l.*) AS n, "
        "       bool_or(l.user_id = $2::int) AS liked "
        "  FROM likes l "
        "  JOIN posts p ON p.id = l.post_id "
        " WHERE l.post_id = $1 "
        "   AND p.hidden_at IS NULL "
        "   AND (p.published_at IS NOT NULL OR p.user_id = $2::int)";

    dbClient->execSqlAsync(
        kSql,
        [callback, req, postId](const Result& r) {
            const long long count = r.empty() ? 0 : r[0]["n"].as<long long>();
            const bool liked = !r.empty() && !r[0]["liked"].isNull() && r[0]["liked"].as<bool>();

            Json::Value ret;
            ret["post_id"] = postId;
            ret["likes_count"] = static_cast<Json::Int64>(count);
            ret["liked"] = liked;

            callback(http_cache::jsonResponse(req, ret, "Cookie"));
        },
        [callback](const DrogonDbException &e) {
            LOG_ERROR << "DB Error (getLikesCount): " << e.base().what();
            Json::Value ret;
            ret["error"] = "Failed to get likes count";
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->setStatusCode(k500InternalServerError);
            callback(resp);
        },
        postId, viewerId);
}
