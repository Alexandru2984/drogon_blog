#include "SyncClient.h"

#include <drogon/drogon_test.h>

#include <cctype>
#include <string>

using namespace drogon;
using test_support::SyncClient;
using test_support::unique;

DROGON_TEST(Identity_IsCaseInsensitiveAndProtectsReservedNames)
{
    const std::string name = "Casey_" + unique();
    SyncClient c;
    REQUIRE(c.signUp(name));

    std::string upper = name;
    for (auto& ch : upper) ch = static_cast<char>(std::toupper(ch));

    SyncClient other;
    Json::Value reg;
    reg["username"] = upper;
    reg["email"]    = "other_" + unique() + "@example.test";
    reg["password"] = SyncClient::kPassword;
    CHECK(other.post("/auth/register", reg)->getStatusCode() == k409Conflict);

    Json::Value login;
    login["username"] = upper;
    login["password"] = SyncClient::kPassword;
    CHECK(other.post("/auth/login", login)->getStatusCode() == k200OK);

    for (const char* reserved : {"Admin", "deleted_user_7", "SUPPORT"}) {
        reg["username"] = reserved;
        CHECK(other.post("/auth/register", reg)->getStatusCode() == k400BadRequest);
    }
}

// Somebody holding the name the tombstone used to take must not be able to
// stop another person from deleting their account.
DROGON_TEST(Erasure_CannotBeBlockedByASquattedTombstoneName)
{
    SyncClient victim;
    REQUIRE(victim.signUp("leaver_" + unique()));
    const auto id = std::to_string(victim.id);
    app().getDbClient()->execSqlSync(
        "INSERT INTO users (username, email, password_hash) VALUES ($1, $2, 'x')",
        "deleted_user_" + id, "deleted+" + id + "@invalid.local");

    Json::Value body;
    body["password"] = SyncClient::kPassword;
    body["confirm"]  = victim.username;
    CHECK(victim.post("/account/delete", body)->getStatusCode() == k200OK);
}
