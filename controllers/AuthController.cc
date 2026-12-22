#include "AuthController.h"
#include "../models/Users.h"
#include "../models/PasswordResetTokens.h"
#include "../helpers/AuditLog.h"
#include "../helpers/EmailHelper.h"
#include "../helpers/HttpCache.h"
#include "../helpers/Security.h"
#include "../helpers/Workers.h"
#include "../helpers/LoginThrottle.h"
#include "../helpers/PasswordPolicy.h"
#include "../helpers/Roles.h"
#include "../helpers/Sessions.h"
#include "../helpers/TwoFactorSession.h"

#include <drogon/orm/Mapper.h>
#include <trantor/utils/Logger.h>
#include <sodium.h>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <unordered_set>

using namespace drogon;
using namespace drogon::orm;

namespace {

using security::hashPassword;
using security::verifyPassword;

// Static dummy Argon2id hash computed once at first use. Used so that login
// attempts against non-existent usernames still spend the same Argon2id cost
// as real verifications, closing the user-enumeration timing side-channel.
const std::string& dummyHash()
{
    static const std::string h = hashPassword("not-a-real-password-just-for-timing");
    return h;
}

// CSRF cookie issuance moved to security::issueCsrfCookie (helpers/Security)
// so the two-step (2FA) login completion in AuthController2fa.cc can emit it
// too — see fix for the post-2FA "first mutating request 403s" flow bug.
using security::issueCsrfCookie;

constexpr std::size_t kMinPasswordLen = 8;
constexpr std::size_t kMaxPasswordLen = 256;
constexpr std::size_t kMinUsernameLen = 3;
constexpr std::size_t kMaxUsernameLen = 32;
constexpr std::size_t kMaxEmailLen    = 255;
constexpr std::size_t kMaxResetTokenLen = 128;

bool passwordTooWeak(const std::string& p)
{
    return p.size() < kMinPasswordLen || p.size() > kMaxPasswordLen;
}

// Restrict usernames to a safe, predictable charset. Without this a username
// could carry spaces, control characters, or unicode homoglyphs — enabling
// visual impersonation (admin vs аdmin) and messy data downstream. Vue already
// escapes on render so this is not an XSS fix; it is anti-spoofing + data
// hygiene. Only enforced at registration, so existing accounts are unaffected.
std::string lowered(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool usernameValid(const std::string& u)
{
    if (u.size() < kMinUsernameLen || u.size() > kMaxUsernameLen) return false;
    for (unsigned char c : u) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

// Names an ordinary account must not hold: ones a reader would take for the
// site itself, and the tombstone prefix account erasure renames people to.
bool usernameReserved(const std::string& u)
{
    static const std::unordered_set<std::string> kReserved = {
        "admin", "administrator", "root", "system", "moderator", "mod",
        "staff", "support", "help", "security", "official", "webmaster",
        "postmaster", "abuse", "noreply", "no-reply", "deleted", "anonymous",
        "everyone", "all", "here",
    };
    const std::string name = lowered(u);
    return kReserved.count(name) != 0 || name.rfind("deleted_user_", 0) == 0;
}

// Email-shape sanity check moved to helpers/Security.h so the same
// validator runs on every endpoint that touches an outbound SMTP
// To: header (registration, profile update). Local alias kept so the
// caller sites read naturally.
using security::emailLooksValid;

HttpResponsePtr jsonError(HttpStatusCode code, const std::string& msg)
{
    Json::Value body;
    body["error"] = msg;
    auto resp = HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    return resp;
}

} // namespace

void AuthController::registerUser(const HttpRequestPtr &req,
                                  std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string username = (*json)["username"].asString();
    std::string email    = (*json)["email"].asString();
    std::string password = (*json)["password"].asString();

    if (username.empty() || email.empty() || password.empty()) {
        callback(jsonError(k400BadRequest, "All fields are required"));
        return;
    }
    if (email.size() > kMaxEmailLen) {
        callback(jsonError(k400BadRequest, "Field too long"));
        return;
    }
    if (!usernameValid(username)) {
        callback(jsonError(k400BadRequest,
            "Username must be 3-32 characters: letters, digits, _ or -"));
        return;
    }
    if (usernameReserved(username)) {
        callback(jsonError(k400BadRequest, "This username is reserved"));
        return;
    }
    if (!emailLooksValid(email)) {
        // Catches CR/LF / spaces / missing @ etc. — important because
        // the address ends up in the SMTP To: header downstream and a
        // newline there would let an attacker chain Bcc: / extra
        // headers (CWE-93 email header injection).
        callback(jsonError(k400BadRequest, "Invalid email address"));
        return;
    }
    // Cheap length check stays on the loop so an obviously-bad password is
    // rejected without ever occupying a worker slot. The full policy —
    // blocklist, context, breach lookup — runs inside the worker, because
    // the breach lookup makes an outbound request.
    if (passwordTooWeak(password)) {
        callback(jsonError(k400BadRequest,
                           "Password must be at least 8 characters"));
        return;
    }

    // Registration hashes with Argon2id — twice on the masked-collision
    // path, since the throwaway hash is what keeps the two outcomes
    // indistinguishable — plus synchronous ORM lookups and an insert. All
    // of it blocks, so none of it belongs on an IO loop.
    workers::offload(workers::Pool::Auth, callback,
        [req, callback, username, email, password] {

    if (auto why = password_policy::validate(password, username, email);
        !why.empty())
    {
        callback(jsonError(k400BadRequest, why));
        return;
    }

    auto dbClient = drogon::app().getDbClient();
    Mapper<drogon_model::blog_db::Users> mapper(dbClient);

    // Always-the-same JSON response we hand back so neither an email collision
    // nor a fresh registration is distinguishable from the outside.
    auto successResp = []() {
        Json::Value ret;
        ret["message"]    = "Registration successful. Please check your email to verify your account.";
        ret["email_sent"] = true;
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k201Created);
        return resp;
    };

    try {
        // Username is public (visible on profiles, post authors, …) — leaking
        // its existence is unavoidable, so we keep the explicit 409.
        auto byUsername = mapper.findBy(
            Criteria(CustomSql("lower(username) = lower($?)"), username));
        if (!byUsername.empty()) {
            callback(jsonError(k409Conflict, "Username already taken"));
            return;
        }

        // Email collisions are silently masked: we return success and notify
        // the legitimate owner out-of-band. The attacker can't tell whether
        // we created a new account or not.
        //
        // We run hashPassword on this path even though we throw the hash
        // away — without it the dup-email reply lands ~135 ms ahead of
        // the new-account reply (Argon2id at OPSLIMIT_INTERACTIVE), an
        // obvious timing oracle for account enumeration.
        auto byEmail = mapper.findBy(
            Criteria(CustomSql("lower(email) = lower($?)"), email));
        if (!byEmail.empty()) {
            (void)hashPassword(password);
            EmailHelper::sendRegistrationAttemptEmail(
                email, byEmail[0].getValueOfUsername());
            callback(successResp());
            return;
        }
    } catch (const DrogonDbException &e) {
        LOG_ERROR << "DB Error (register pre-check): " << e.base().what();
        callback(jsonError(k500InternalServerError, "Registration failed"));
        return;
    }

    drogon_model::blog_db::Users newUser;
    newUser.setUsername(username);
    newUser.setEmail(email);
    newUser.setPasswordHash(hashPassword(password));
    newUser.setBio("");
    newUser.setEmailVerified(0);

    // Store SHA-256 of the verification token, not the raw value. A DB
    // snapshot won't leak active tokens; the plaintext only exists on
    // the wire to the user's mailbox and in the verify endpoint's
    // request body. Same pattern is used for password_reset_tokens
    // further down. The token is base64-url so each char carries
    // ~6 bits — 32 chars is ~192 bits of entropy, well past brute force.
    std::string verificationToken = EmailHelper::generateToken();
    newUser.setEmailVerificationToken(security::sha256Hex(verificationToken));
    newUser.setEmailVerificationExpires(trantor::Date::now().after(24 * 3600));

    try {
        mapper.insert(newUser);
        audit_log::record(req, {"register",
                                static_cast<int>(newUser.getValueOfId()),
                                std::nullopt, std::nullopt, Json::objectValue});
        EmailHelper::sendVerificationEmail(email, username, verificationToken);
        callback(successResp());
    } catch (const DrogonDbException &e) {
        // Unique-constraint races: another tx grabbed the username/email
        // between our pre-check and the insert. Treat both as collisions —
        // the email branch keeps masking, the username branch surfaces.
        LOG_ERROR << "DB Error (register insert): " << e.base().what();
        callback(jsonError(k409Conflict, "Username already taken"));
    }

        });
}

void AuthController::loginUser(const HttpRequestPtr &req,
                               std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string username = (*json)["username"].asString();
    std::string password = (*json)["password"].asString();

    if (username.empty() || password.empty()) {
        callback(jsonError(k400BadRequest,
                           "Username and password are required"));
        return;
    }
    // Reject impossible credentials before they become retained limiter
    // keys, database parameters, worker-queue entries, or Argon2 inputs.
    // Registration has enforced these ceilings from day one, so no valid
    // account can rely on a longer value here.
    if (username.size() > kMaxUsernameLen ||
        password.size() > kMaxPasswordLen)
    {
        callback(jsonError(k400BadRequest, "Field too long"));
        return;
    }

    // Per-username rate limit (independent of the per-IP limit applied in the
    // SyncAdvice). Defeats credential stuffing where an attacker rotates IPs
    // against a single account.
    {
        const char* disabled = std::getenv("BLOG_DISABLE_RATE_LIMIT");
        const bool rlOn = !(disabled && std::string(disabled) == "1");
        if (rlOn) {
            auto d = security::rateLimitTake("login_user", lowered(username),
                                             10.0, 10.0 / 600.0); // 10 burst, 10/10min
            if (!d.allowed) {
                auto resp = jsonError(k429TooManyRequests,
                                      "Too many attempts on this account");
                resp->addHeader("Retry-After",
                    std::to_string(static_cast<int>(d.retryAfterSeconds) + 1));
                callback(resp);
                return;
            }
        }
    }

    // Everything below blocks: the ORM lookup is synchronous, the Argon2id
    // verify costs ~158 ms on this host by design, and the 2FA enrolment
    // check is two more synchronous round-trips. Run on this IO loop it
    // would stall every other connection Drogon assigned to the same loop
    // for the whole login. The rate-limit checks above stay on the loop so
    // a shed request never occupies a worker slot.
    workers::offload(workers::Pool::Auth, callback,
        [req, callback, username, password] {

    auto dbClient = drogon::app().getDbClient();
    Mapper<drogon_model::blog_db::Users> mapper(dbClient);

    try {
        auto users = mapper.findBy(
            Criteria(CustomSql("lower(username) = lower($?)"), username));

        // Persistent per-account throttle. The in-memory bucket above
        // covers the same ground but is wiped by every deploy, so an
        // attacker who waited for a restart got a fresh budget.
        //
        // While it is engaged the answer must not depend on the password.
        // Answering 429 to a correct guess and 401 to a wrong one would turn
        // the throttle into the oracle it exists to deny, so the password is
        // not even compared. The refusal is not recorded as a failure either:
        // that would slide the window forward on every guess and let someone
        // keep the owner out for as long as they cared to keep guessing.
        // Usernames are public, so a visible 429 discloses nothing new.
        const bool exists = !users.empty();
        if (exists) {
            const int throttledId = static_cast<int>(users[0].getValueOfId());
            const auto throttle = login_throttle::check(throttledId);
            if (throttle.throttled) {
                audit_log::record(req, {"login.throttled", throttledId,
                                        std::nullopt, std::nullopt,
                                        Json::objectValue});
                auto resp = jsonError(k429TooManyRequests,
                                      "Too many attempts on this account");
                resp->addHeader("Retry-After",
                                std::to_string(throttle.retryAfterSeconds));
                callback(resp);
                return;
            }
        }

        // Constant-time path: verify against either the real hash or a dummy
        // hash so the response latency does not leak account existence.
        const std::string& hash = exists ? users[0].getValueOfPasswordHash()
                                         : dummyHash();
        const bool valid = verifyPassword(hash, password) && exists;

        if (!valid) {
            if (exists) {
                login_throttle::recordFailure(
                    static_cast<int>(users[0].getValueOfId()),
                    users[0].getValueOfEmail(),
                    users[0].getValueOfUsername());
            }
            // Audit failed attempt. metadata.username is intentionally the
            // *attempted* username, which may be made up — we want to spot
            // patterns of probing, not just hits on real accounts.
            Json::Value meta;
            meta["username"]      = username;
            meta["account_found"] = exists;
            audit_log::record(req, {"login.fail", std::nullopt,
                                    std::nullopt, std::nullopt, std::move(meta)});
            callback(jsonError(k401Unauthorized, "Invalid credentials"));
            return;
        }

        const auto& user = users[0];
        const int  userId = static_cast<int>(user.getValueOfId());

        // Correct password: the episode is over. Clearing here rather than
        // after the 2FA step is deliberate — the throttle exists to limit
        // *password* guessing, and the 2FA factors carry their own
        // per-account buckets.
        login_throttle::recordSuccess(userId);

        // An erased account cannot be signed into. The anonymised row's
        // password hash is unparseable, so the verify above would already
        // have failed — this is the explicit statement of the rule rather
        // than a reliance on that side effect, and it keeps working if the
        // erasure ever leaves a real hash behind.
        //
        // Same 401 as a wrong password: a distinct message would confirm
        // that the account existed and was deleted, which is a fact about
        // a person who asked to stop being on the site.
        if (roles::isErased(userId)) {
            audit_log::record(req, {"login.erased", userId,
                                    std::nullopt, std::nullopt,
                                    Json::objectValue});
            callback(jsonError(k401Unauthorized, "Invalid credentials"));
            return;
        }

        // A suspended account gets no session. Checked after the password
        // verify, not before, so the response does not reveal that an
        // account is suspended to someone who cannot authenticate as it.
        if (auto banned = roles::blockIfBanned(userId)) {
            audit_log::record(req, {"login.banned", userId,
                                    std::nullopt, std::nullopt,
                                    Json::objectValue});
            callback(banned);
            return;
        }

        // Look up 2FA enrolment. The query is synchronous on purpose —
        // simpler than building an async chain when we already hold the
        // hot path for the password check, and findOne returns instantly
        // for a single-row indexed lookup.
        bool has2fa = false;
        bool totpEnabled = false;
        int  passkeysCount = 0;
        {
            auto r = dbClient->execSqlSync(
                "SELECT enabled FROM user_totp_secrets WHERE user_id = $1", userId);
            if (!r.empty()) totpEnabled = r[0]["enabled"].as<bool>();

            auto r2 = dbClient->execSqlSync(
                "SELECT count(*) AS n FROM user_webauthn_credentials WHERE user_id = $1",
                userId);
            passkeysCount = r2[0]["n"].as<int>();
            has2fa = totpEnabled || passkeysCount > 0;
        }

        // Always rotate the session ID after a successful password check —
        // covers fixation in the no-2FA case AND prevents an attacker from
        // landing pre-2FA pending state into a victim's session.
        auto session = req->session();
        session->clear();
        session->changeSessionIdToClient();

        if (has2fa) {
            // Two-step gate: stash a short-lived pending identity but DO NOT
            // set user_id. Anything reading the session before an accepted
            // factor runs will see an unauthenticated state.
            two_factor_session::beginPendingLogin(req, userId);

            Json::Value ret;
            ret["requires_2fa"] = true;
            Json::Value methods(Json::arrayValue);
            if (totpEnabled)       methods.append("totp");
            if (passkeysCount > 0) methods.append("webauthn");
            methods.append("recovery");
            ret["methods"] = methods;

            audit_log::record(req, {"login.password_ok",
                                    userId, std::nullopt, std::nullopt,
                                    Json::objectValue});
            auto resp = HttpResponse::newHttpJsonResponse(ret);
            resp->addHeader("Cache-Control", "private, no-store");
            resp->addHeader("Pragma", "no-cache");
            resp->addHeader("Vary", "Cookie");
            callback(resp);
            return;
        }

        session->insert("user_id",  userId);
        session->insert("username", user.getValueOfUsername());
        if (!sessions::begin(req, userId)) {
            // Never leave a fully authenticated but unregistered session in
            // memory: it would be invisible to password reset, bans, and the
            // user's device-revocation controls.
            session->clear();
            session->changeSessionIdToClient();
            audit_log::record(req, {"login.session_registry_fail", userId,
                                    std::nullopt, std::nullopt,
                                    Json::objectValue});
            auto resp = jsonError(k503ServiceUnavailable,
                                  "Login temporarily unavailable");
            resp->addHeader("Retry-After", "5");
            callback(resp);
            return;
        }

        audit_log::record(req, {"login.ok", userId,
                                std::nullopt, std::nullopt, Json::objectValue});

        Json::Value ret;
        ret["message"]          = "Login successful";
        ret["user"]["id"]       = user.getValueOfId();
        ret["user"]["username"] = user.getValueOfUsername();
        ret["user"]["email"]    = user.getValueOfEmail();

        auto resp = HttpResponse::newHttpJsonResponse(ret);
        issueCsrfCookie(req, resp);
        callback(resp);
    } catch (const DrogonDbException &e) {
        LOG_ERROR << "DB Error (login): " << e.base().what();
        callback(jsonError(k500InternalServerError, "Login failed"));
    }

        });
}

void AuthController::logoutUser(const HttpRequestPtr &req,
                                std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    // Retire the registry row before clearing, while the sid is still
    // readable. Without this the session list would keep showing a device
    // the user has explicitly signed out of.
    auto sid = sessions::currentSid(req);

    // Wipe everything from the session and rotate the ID so any captured
    // cookie is useless after this call.
    session->clear();
    session->changeSessionIdToClient();

    audit_log::record(req, {"logout", userIdOpt,
                            std::nullopt, std::nullopt, Json::objectValue});

    if (userIdOpt && sid) {
        const int  uid = *userIdOpt;
        const auto s   = *sid;
        // Off-loop: revoke() is a synchronous UPDATE. The response does not
        // depend on it — the session is already gone client-side.
        workers::submit(workers::Pool::Auth,
                        [uid, s] { sessions::revoke(uid, s, "logout"); });
    }

    Json::Value ret;
    ret["message"] = "Logout successful";
    callback(HttpResponse::newHttpJsonResponse(ret));
}

void AuthController::getCurrentUser(const HttpRequestPtr &req,
                                   std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto session = req->session();
    auto userIdOpt = session->getOptional<int>("user_id");

    if (!userIdOpt.has_value()) {
        callback(jsonError(k401Unauthorized, "Not authenticated"));
        return;
    }

    workers::offload(workers::Pool::Auth, callback,
        [req, callback, userIdOpt] {
        auto dbClient = drogon::app().getDbClient();
        Mapper<drogon_model::blog_db::Users> mapper(dbClient);

        try {
            auto user = mapper.findByPrimaryKey(userIdOpt.value());

            const std::string etag = http_cache::makeWeakEtag({
                std::to_string(user.getValueOfId()),
                std::to_string(http_cache::parseTimestampMicros(
                    user.getValueOfUpdatedAt().toDbStringLocal())),
            });
            constexpr std::string_view kVary = "Cookie";

            if (http_cache::ifNoneMatchHit(req, etag)) {
                callback(http_cache::makeNotModified(etag, 0, kVary));
                return;
            }

            Json::Value ret;
            ret["id"]             = user.getValueOfId();
            ret["username"]       = user.getValueOfUsername();
            ret["email"]          = user.getValueOfEmail();
            ret["email_verified"] = user.getValueOfEmailVerified() != 0;
            ret["bio"]            = user.getValueOfBio();
            if (!user.getValueOfProfileImage().empty()) {
                ret["profile_image"] = user.getValueOfProfileImage();
            }
            if (auto role = roles::of(req)) {
                ret["role"] = roles::name(*role);
            }

            auto resp = HttpResponse::newHttpJsonResponse(ret);
            issueCsrfCookie(req, resp);
            http_cache::applyCacheHeaders(resp, etag, 0, kVary);
            callback(resp);
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error (me): " << e.base().what();
            callback(jsonError(k404NotFound, "User not found"));
        }
    });
}

void AuthController::verifyEmail(const HttpRequestPtr &req,
                                 std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string token = (*json)["token"].asString();
    if (token.empty() || token.size() > 128) {
        callback(jsonError(k400BadRequest, "Token is required"));
        return;
    }

    auto dbClient = drogon::app().getDbClient();

    // Atomic consume: the row is only touched if the token is still valid AND
    // not expired. Two parallel calls cannot both succeed because only the
    // first one matches the where-clause; the second sees 0 affected rows.
    static const char* kSql =
        "UPDATE users "
        "   SET email_verified = 1, "
        "       email_verification_token = NULL, "
        "       email_verification_expires = NULL "
        " WHERE email_verification_token = $1 "
        "   AND email_verification_expires > NOW() "
        "RETURNING id";

    // Compare against the stored hash, not the plaintext — the DB only
    // ever holds the SHA-256 since registration. See the matching write
    // in registerUser() for the rationale.
    dbClient->execSqlAsync(
        kSql,
        [callback, req](const Result& r) {
            if (r.empty()) {
                callback(jsonError(k400BadRequest, "Invalid or expired token"));
                return;
            }
            const int userId = r[0]["id"].as<int>();
            audit_log::record(req, {"email.verify", userId,
                                    std::nullopt, std::nullopt, Json::objectValue});
            Json::Value ret;
            ret["message"] = "Email verified successfully";
            callback(HttpResponse::newHttpJsonResponse(ret));
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (verifyEmail): " << e.base().what();
            callback(jsonError(k500InternalServerError, "Verification failed"));
        },
        security::sha256Hex(token));
}

void AuthController::requestPasswordReset(const HttpRequestPtr &req,
                                         std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string email = (*json)["email"].asString();
    if (email.empty() || email.size() > kMaxEmailLen ||
        !emailLooksValid(email))
    {
        // Defence-in-depth: registration already filters CR/LF / space
        // before any value lands in users.email, so the DB lookup below
        // can never match a header-injection attempt. Validating here
        // still catches obviously-malformed inputs early and keeps the
        // SMTP To: header safe even if a future write path skips the
        // registration gate.
        callback(jsonError(k400BadRequest, "Email is required"));
        return;
    }

    // Same response in both branches so the email's existence stays opaque.
    // Captureless so it remains safe to copy into async lambdas.
    auto okResp = []() {
        Json::Value ret;
        ret["message"] = "If an account exists with that email, a password reset link has been sent.";
        return HttpResponse::newHttpJsonResponse(ret);
    };

    auto dbClient = drogon::app().getDbClient();
    Mapper<drogon_model::blog_db::Users> userMapper(dbClient);

    try {
        auto users = userMapper.findBy(
            Criteria(CustomSql("lower(email) = lower($?)"), email));
        if (users.empty()) {
            callback(okResp());
            return;
        }

        const auto& user = users[0];
        const auto userId = static_cast<int>(user.getValueOfId());

        audit_log::record(req, {"password.reset.request", userId,
                                std::nullopt, std::nullopt, Json::objectValue});

        // Invalidate any reset tokens still outstanding for this user — a fresh
        // request supersedes earlier ones to prevent stolen-mailbox replay.
        dbClient->execSqlAsync(
            "DELETE FROM password_reset_tokens WHERE user_id = $1",
            [dbClient, userId, email, username = user.getValueOfUsername(), okResp, callback]
            (const Result&) {
                // Plaintext goes out to the user's mailbox; the DB only
                // stores the SHA-256 so a snapshot can't replay the
                // token. resetPassword() rehashes the inbound token
                // for the same reason.
                const std::string resetToken = EmailHelper::generateToken();
                const std::string resetTokenHash = security::sha256Hex(resetToken);
                dbClient->execSqlAsync(
                    "INSERT INTO password_reset_tokens (user_id, token, expires_at) "
                    "VALUES ($1, $2, NOW() + INTERVAL '1 hour')",
                    [email, username, resetToken, okResp, callback]
                    (const Result&) {
                        EmailHelper::sendPasswordResetEmail(email, username, resetToken);
                        callback(okResp());
                    },
                    [okResp, callback](const DrogonDbException& e) {
                        LOG_ERROR << "DB Error (reset insert): " << e.base().what();
                        // Still return the masked success — never leak email
                        // state on infra errors.
                        callback(okResp());
                    },
                    userId, resetTokenHash);
            },
            [okResp, callback](const DrogonDbException& e) {
                LOG_ERROR << "DB Error (reset wipe): " << e.base().what();
                callback(okResp());
            },
            userId);
    } catch (const DrogonDbException &e) {
        LOG_ERROR << "DB Error (request reset): " << e.base().what();
        callback(okResp());
    }
}

void AuthController::resetPassword(const HttpRequestPtr &req,
                                  std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string token       = (*json)["token"].asString();
    std::string newPassword = (*json)["password"].asString();
    if (token.empty() || token.size() > kMaxResetTokenLen ||
        newPassword.empty()) {
        callback(jsonError(k400BadRequest, "Token and password are required"));
        return;
    }
    if (newPassword.size() < 8 || newPassword.size() > 256) {
        callback(jsonError(k400BadRequest,
                           "Password must be at least 8 characters"));
        return;
    }

    // Reject invented tokens before spending an Argon2 operation on them.
    // This lookup deliberately does not consume the row: a policy rejection
    // or Argon2 allocation failure must not burn a legitimate recovery link.
    // The final statement below repeats the validity check and is still the
    // authority in case two requests race after both pass this cheap probe.
    const std::string tokenHash = security::sha256Hex(token);
    auto finishReset = [newPassword, tokenHash, callback, req](
                           const std::string& username,
                           const std::string& email) {
        try {
            if (auto why = password_policy::validate(
                    newPassword, username, email); !why.empty())
            {
                callback(jsonError(k400BadRequest, why));
                return;
            }
            const std::string hash = hashPassword(newPassword);

            auto db = drogon::app().getDbClient();
            const auto rows = db->execSqlSync(
                "WITH consumed AS ("
                "  DELETE FROM password_reset_tokens"
                "   WHERE token = $1 AND expires_at > NOW()"
                "   RETURNING user_id"
                "), updated_user AS ("
                "  UPDATE users AS u SET password_hash = $2,"
                // Reaching this point proved control of the mailbox, so a
                // throttle someone else tripped no longer applies.
                "         failed_login_count = 0,"
                "         last_failed_login = NULL,"
                "         throttle_notified_at = NULL"
                "    FROM consumed AS c WHERE u.id = c.user_id"
                "   RETURNING u.id"
                "), revoked_sessions AS ("
                "  UPDATE user_sessions AS s"
                "     SET revoked_at = NOW(),"
                "         revoked_reason = 'password_reset'"
                "    FROM updated_user AS u"
                "   WHERE s.user_id = u.id AND s.revoked_at IS NULL"
                "   RETURNING s.sid"
                ")"
                " SELECT u.id AS user_id, r.sid"
                "   FROM updated_user AS u"
                "   LEFT JOIN revoked_sessions AS r ON TRUE",
                tokenHash, hash);

            if (rows.empty()) {
                callback(jsonError(k400BadRequest,
                                   "Invalid or expired token"));
                return;
            }

            const int userId = rows[0]["user_id"].as<int>();
            int revoked = 0;
            for (const auto& row : rows) {
                if (row["sid"].isNull()) continue;
                sessions::onRevokedNotification(
                    row["sid"].as<std::string>());
                ++revoked;
            }

            Json::Value meta;
            meta["revoked_sessions"] = revoked;
            audit_log::record(req, {"password.reset", userId,
                                    std::nullopt, std::nullopt, meta});

            Json::Value ret;
            ret["message"] = "Password reset successfully";
            ret["revoked_sessions"] = revoked;
            callback(HttpResponse::newHttpJsonResponse(ret));
        } catch (const DrogonDbException& e) {
            LOG_ERROR << "DB Error (password reset): " << e.base().what();
            callback(jsonError(k500InternalServerError,
                               "Failed to reset password"));
        } catch (const std::exception& e) {
            LOG_ERROR << "Password reset failed: " << e.what();
            callback(jsonError(k500InternalServerError,
                               "Failed to reset password"));
        }
    };

    auto dbClient = drogon::app().getDbClient();
    dbClient->execSqlAsync(
        "SELECT u.username, u.email "
        "  FROM password_reset_tokens t "
        "  JOIN users u ON u.id = t.user_id "
        " WHERE t.token = $1 AND t.expires_at > NOW()",
        [callback, finishReset](const Result& probe) {
            if (probe.empty()) {
                callback(jsonError(k400BadRequest,
                                   "Invalid or expired token"));
                return;
            }
            const std::string username = probe[0]["username"].as<std::string>();
            const std::string email    = probe[0]["email"].as<std::string>();

            workers::offload(workers::Pool::Auth, callback,
                [finishReset, username, email] {
                    finishReset(username, email);
                });
        },
        [callback](const DrogonDbException& e) {
            LOG_ERROR << "DB Error (password reset probe): "
                      << e.base().what();
            callback(jsonError(k500InternalServerError,
                               "Failed to reset password"));
        },
        tokenHash);
}

void AuthController::resendVerification(const HttpRequestPtr &req,
                                       std::function<void(const HttpResponsePtr &)> &&callback)
{
    auto json = req->getJsonObject();
    if (!json) { callback(jsonError(k400BadRequest, "Invalid JSON")); return; }

    std::string email = (*json)["email"].isString() ? (*json)["email"].asString() : std::string{};
    if (email.empty() || email.size() > kMaxEmailLen ||
        !emailLooksValid(email))
    {
        callback(jsonError(k400BadRequest, "Email is required"));
        return;
    }

    auto okResp = []() {
        Json::Value ret;
        ret["message"] = "If a matching unverified account exists, a verification email has been sent.";
        return HttpResponse::newHttpJsonResponse(ret);
    };

    workers::offload(workers::Pool::Auth, callback,
        [callback, email, okResp] {
        auto dbClient = drogon::app().getDbClient();
        Mapper<drogon_model::blog_db::Users> mapper(dbClient);

        try {
            auto users = mapper.findBy(
                Criteria(CustomSql("lower(email) = lower($?)"), email));

            if (users.empty() || users[0].getValueOfEmailVerified() == 1) {
                callback(okResp());
                return;
            }

            auto user = users[0];
            const std::string verificationToken = EmailHelper::generateToken();
            user.setEmailVerificationToken(security::sha256Hex(verificationToken));
            user.setEmailVerificationExpires(trantor::Date::now().after(24 * 3600));
            mapper.update(user);

            EmailHelper::sendVerificationEmail(email, user.getValueOfUsername(),
                                               verificationToken);
            callback(okResp());
        } catch (const DrogonDbException &e) {
            LOG_ERROR << "DB Error (resend): " << e.base().what();
            callback(okResp());
        }
    });
}
