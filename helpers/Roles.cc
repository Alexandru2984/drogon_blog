#include "Roles.h"

#include <drogon/drogon.h>
#include <trantor/utils/Logger.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_set>

namespace roles {

namespace {

// Currently-suspended user ids.
//
// Checked before every content mutation, so a database round-trip here
// would tax the write path to cover an event that happens a handful of
// times a year. Bans are rare and the set is tiny; it is loaded at startup
// and kept current by the user_ban_changed event on blog_event.
std::shared_mutex          g_bannedMu;
std::unordered_set<int>    g_banned;

// Paths exempt from the write gate. Logging out and completing a
// two-step login must keep working for a suspended account: the first so
// they are not stuck in a broken client, the second because /auth/login
// already refuses them and the pending state would otherwise linger.
bool exemptPath(const std::string& path)
{
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.rfind("/auth/", 0) == 0;
}

// Opt-in: only accounts with a confirmed address may publish. Off by default
// because it depends on working outbound mail, and without that nobody could
// ever confirm.
bool verifiedEmailRequired([[maybe_unused]] const drogon::HttpRequestPtr& req)
{
#if defined(BLOG_TEST_BUILD)
    if (req->getHeader("X-Test-Require-Verified-Email") == "1") return true;
#endif
    static const bool on = [] {
        const char* v = std::getenv("BLOG_REQUIRE_VERIFIED_EMAIL");
        return v && std::string(v) == "1";
    }();
    return on;
}

// Whatever puts something in front of other people: posts, comments and
// private messages. Deleting, account settings and reports stay open, so
// nobody is locked out of their own data or of asking for help.
bool publishes(const drogon::HttpRequestPtr& req)
{
    if (req->getMethod() == drogon::Delete) return false;
    std::string path = req->getPath();
    std::transform(path.begin(), path.end(), path.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* prefix : {"/posts", "/comments", "/messages"}) {
        if (path.rfind(prefix, 0) == 0) return true;
    }
    return false;
}

drogon::HttpResponsePtr forbidden(const char* message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(drogon::k403Forbidden);
    return resp;
}

} // namespace

bool atLeast(Role have, Role need)
{
    return static_cast<int>(have) >= static_cast<int>(need);
}

Role parse(const std::string& s)
{
    if (s == "admin")     return Role::Admin;
    if (s == "moderator") return Role::Moderator;
    // Anything unrecognised falls back to the least privilege. The column
    // has a CHECK constraint so this should be unreachable, but a decode
    // that guessed *upward* on unexpected input would be the wrong kind of
    // surprise.
    return Role::User;
}

const char* name(Role r)
{
    switch (r) {
        case Role::Admin:     return "admin";
        case Role::Moderator: return "moderator";
        default:              return "user";
    }
}

std::optional<Role> of(const drogon::HttpRequestPtr& req)
{
    auto session = req->session();
    if (!session) return std::nullopt;
    auto userId = session->getOptional<int>("user_id");
    if (!userId) return std::nullopt;

    try {
        auto db = drogon::app().getDbClient();
        // Read the role from the database on each check rather than
        // caching it in the session. A session lives up to 14 days, so a
        // cached role would mean revoking someone's moderator rights does
        // not take effect until they happen to sign out — exactly when it
        // matters least.
        const auto r = db->execSqlSync(
            "SELECT role FROM users WHERE id = $1", *userId);
        if (r.empty()) return std::nullopt;
        return parse(r[0]["role"].as<std::string>());
    } catch (const std::exception& e) {
        LOG_ERROR << "role lookup failed: " << e.what();
        // Fail closed: an unreadable role is not a moderator.
        return Role::User;
    }
}

drogon::HttpResponsePtr require(const drogon::HttpRequestPtr& req, Role need)
{
    auto have = of(req);

    if (!have) {
        Json::Value body;
        body["error"] = "Not authenticated";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
        resp->setStatusCode(drogon::k401Unauthorized);
        return resp;
    }
    if (atLeast(*have, need)) return nullptr;

    // 404, not 403. A 403 tells an ordinary user that the endpoint exists
    // and is worth probing; a 404 makes the whole moderation surface
    // indistinguishable from routes that were never there.
    Json::Value body;
    body["error"] = "Not found";
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(drogon::k404NotFound);
    return resp;
}

BanState banStateOf(int userId)
{
    BanState st;
    try {
        auto db = drogon::app().getDbClient();
        const auto r = db->execSqlSync(
            "SELECT banned_until, ban_reason, "
            "       (banned_until IS NOT NULL AND banned_until > NOW()) AS active "
            "  FROM users WHERE id = $1",
            userId);
        if (r.empty()) return st;
        st.banned = !r[0]["active"].isNull() && r[0]["active"].as<bool>();
        if (st.banned) {
            st.until  = r[0]["banned_until"].as<std::string>();
            st.reason = r[0]["ban_reason"].isNull()
                            ? std::string{} : r[0]["ban_reason"].as<std::string>();
        }
    } catch (const std::exception& e) {
        LOG_ERROR << "ban lookup failed: " << e.what();
        // Fail open on a database error: a hiccup should not lock the
        // whole site out of posting. The ban still applies on the next
        // request that reads successfully.
    }
    return st;
}

drogon::HttpResponsePtr blockIfBanned(int userId)
{
    const auto st = banStateOf(userId);
    if (!st.banned) return nullptr;

    Json::Value body;
    // Say why and until when. A ban the user cannot understand reads as a
    // broken site, and generates support noise rather than reflection.
    body["error"]  = "Your account is suspended";
    body["until"]  = st.until;
    body["reason"] = st.reason;
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(drogon::k403Forbidden);
    return resp;
}


bool isBanned(int userId)
{
    {
        std::shared_lock<std::shared_mutex> lk(g_bannedMu);
        if (g_banned.count(userId) == 0) return false;
    }

    // Fast path matched an in-memory ban. Re-verify against PostgreSQL so a
    // temporary suspension (banned_until <= NOW()) lifts automatically as soon
    // as its deadline passes, even without an explicit UPDATE / NOTIFY event.
    try {
        auto db = drogon::app().getDbClient();
        if (!db) return true;
        const auto r = db->execSqlSync(
            "SELECT (banned_until IS NOT NULL AND banned_until > NOW()) AS active "
            "  FROM users WHERE id = $1",
            userId);
        const bool stillBanned =
            !r.empty() && !r[0]["active"].isNull() && r[0]["active"].as<bool>();
        if (!stillBanned) {
            std::unique_lock<std::shared_mutex> lk(g_bannedMu);
            g_banned.erase(userId);
            return false;
        }
    } catch (const std::exception& e) {
        LOG_ERROR << "ban expiry check failed: " << e.what();
    }
    return true;
}

bool isErased(int userId)
{
    try {
        auto db = drogon::app().getDbClient();
        const auto r = db->execSqlSync(
            "SELECT deleted_at IS NOT NULL AS erased FROM users WHERE id = $1",
            userId);
        // A row that is not there is, for every purpose a caller has, gone.
        if (r.empty()) return true;
        return r[0]["erased"].as<bool>();
    } catch (const std::exception& e) {
        LOG_ERROR << "erasure lookup failed: " << e.what();
        // Fail closed, unlike the ban check above. The two failures are not
        // symmetric: treating a live account as erased hides a profile for
        // as long as the database is unwell, while treating an erased one
        // as live serves data the person asked to have deleted.
        return true;
    }
}

void onBanChangedNotification(int userId, bool banned)
{
    std::unique_lock<std::shared_mutex> lk(g_bannedMu);
    if (banned) g_banned.insert(userId);
    else        g_banned.erase(userId);
}

void install()
{
    // Deferred onto the loop: Drogon builds its DB client pool inside
    // run(), so getDbClient() at install time asserts on an empty map.
    // Same shape as sessions::install().
    drogon::app().getLoop()->queueInLoop([] {
        try {
            auto db = drogon::app().getDbClient();
            if (!db) return;
            const auto r = db->execSqlSync(
                "SELECT id FROM users "
                " WHERE banned_until IS NOT NULL AND banned_until > NOW()");
            std::unique_lock<std::shared_mutex> lk(g_bannedMu);
            for (const auto& row : r) g_banned.insert(row["id"].as<int>());
            if (!r.empty()) {
                LOG_INFO << "roles: " << r.size() << " suspended account(s) loaded";
            }
        } catch (const std::exception& e) {
            LOG_ERROR << "roles: could not load bans: " << e.what();
        }
    });

    // Intercepting form of the pre-routing advice, because this one has to
    // be able to answer the request. Pre-routing rather than a sync advice
    // for the same reason as the session check: Drogon resolves the
    // session *after* sync advices run, so a sync advice would always see
    // a null session and never fire.
    drogon::app().registerPreRoutingAdvice(
        [](const drogon::HttpRequestPtr& req,
           drogon::AdviceCallback&&      respond,
           drogon::AdviceChainCallback&& proceed) {
            const auto method = req->getMethod();
            if (method == drogon::Get || method == drogon::Head ||
                method == drogon::Options || exemptPath(req->getPath()))
            {
                proceed();
                return;
            }

            auto session = req->session();
            if (!session) { proceed(); return; }
            auto userId = session->getOptional<int>("user_id");
            if (!userId) { proceed(); return; }

            // Reading is still allowed — this only gates writes. A ban is
            // "you cannot contribute", not "you cannot see the site".
            if (isBanned(*userId)) {
                respond(forbidden("Your account is suspended"));
                return;
            }
            if (!verifiedEmailRequired(req) || !publishes(req)) {
                proceed();
                return;
            }

            auto answer = std::make_shared<drogon::AdviceCallback>(std::move(respond));
            auto next   = std::make_shared<drogon::AdviceChainCallback>(std::move(proceed));
            drogon::app().getDbClient()->execSqlAsync(
                "SELECT 1 FROM users WHERE id = $1 AND email_verified = 1",
                [answer, next](const drogon::orm::Result& r) {
                    if (r.empty()) (*answer)(forbidden("Confirm your email address first"));
                    else           (*next)();
                },
                [answer](const drogon::orm::DrogonDbException& e) {
                    LOG_ERROR << "verified-email check failed: " << e.base().what();
                    auto resp = forbidden("Internal server error");
                    resp->setStatusCode(drogon::k500InternalServerError);
                    (*answer)(resp);
                },
                *userId);
        });
}

} // namespace roles
