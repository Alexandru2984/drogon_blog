#include "Community.h"

#include <algorithm>
#include <cctype>

namespace community {

namespace {

constexpr std::size_t kMaxMentions = 10;

bool nameChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-';
}

} // namespace

std::vector<std::string> parseMentions(const std::string& text)
{
    std::vector<std::string> names;
    for (std::size_t i = 0; i < text.size() && names.size() < kMaxMentions; ++i) {
        if (text[i] != '@' || (i > 0 && nameChar(text[i - 1]))) continue;
        std::size_t end = i + 1;
        while (end < text.size() && nameChar(text[end])) ++end;
        std::string name = text.substr(i + 1, end - i - 1);
        // "Thanks @ana-" — the dash is punctuation, not part of the name.
        while (!name.empty() && name.back() == '-') name.pop_back();
        if (name.size() < 3 || name.size() > 32) continue;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (std::find(names.begin(), names.end(), name) == names.end())
            names.push_back(std::move(name));
        i = end - 1;
    }
    return names;
}

std::vector<int> syncMentions(const drogon::orm::DbClientPtr& db,
                              int commentId, const std::string& text)
{
    // parseMentions only yields [a-z0-9_-], so a comma cannot occur in a name.
    std::string joined;
    for (const auto& name : parseMentions(text))
        joined += (joined.empty() ? "" : ",") + name;

    const auto added = db->execSqlSync(
        "WITH named AS (SELECT id FROM users WHERE deleted_at IS NULL "
        "                  AND lower(username) = ANY(string_to_array($2, ','))), "
        "gone AS (DELETE FROM comment_mentions WHERE comment_id = $1 "
        "            AND user_id NOT IN (SELECT id FROM named)) "
        "INSERT INTO comment_mentions (comment_id, user_id) "
        "SELECT $1, id FROM named ON CONFLICT DO NOTHING RETURNING user_id",
        commentId, joined);
    std::vector<int> ids;
    for (const auto& row : added) ids.push_back(row["user_id"].as<int>());
    return ids;
}

bool hasBlocked(const drogon::orm::DbClientPtr& db, int blocker, int blocked)
{
    return !db->execSqlSync(
        "SELECT 1 FROM user_blocks WHERE blocker_id = $1 AND blocked_id = $2",
        blocker, blocked).empty();
}

} // namespace community
