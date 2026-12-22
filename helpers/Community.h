#pragma once

#include <drogon/orm/DbClient.h>

#include <string>
#include <vector>

namespace community {

// Distinct names written as @name, in order, at most ten. An address such as
// ana@example.com is not a mention.
std::vector<std::string> parseMentions(const std::string& text);

// Replaces the mentions stored for a comment with those in `text` and returns
// the ids that were not mentioned before.
std::vector<int> syncMentions(const drogon::orm::DbClientPtr& db,
                              int commentId, const std::string& text);

// Has `blocker` blocked `blocked`?
bool hasBlocked(const drogon::orm::DbClientPtr& db, int blocker, int blocked);

} // namespace community
