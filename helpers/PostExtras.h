#pragma once

#include <drogon/HttpTypes.h>
#include <drogon/orm/DbClient.h>
#include <json/json.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// The optional parts of a post: a poll, and its place in a series.
namespace post_extras {

// A request that cannot be honoured, with the status and message to answer.
struct Rejected : std::runtime_error
{
    Rejected(drogon::HttpStatusCode code, const std::string& message)
        : std::runtime_error(message), status(code) {}
    drogon::HttpStatusCode status;
};

struct Poll
{
    std::string                question;
    std::vector<std::string>   options;
    std::optional<std::string> closesAt;
};

// An absent field leaves what is stored alone; null (or "" for the series)
// removes it.
struct Input
{
    bool                hasPoll = false;
    std::optional<Poll> poll;
    bool                hasSeries = false;
    std::string         series;
};

// Reads "poll" and "series" from a request body. Throws Rejected.
Input parse(const Json::Value& body);

// Applies them, inside the transaction that saves the post. Throws Rejected.
void save(const drogon::orm::DbClientPtr& tx, int postId, int userId,
          const Input& input);

// SELECT expressions for a post aliased `p`, viewed by user $2::int. JSON
// text, or NULL when the post has no poll or series.
extern const char kPollColumn[];
extern const char kSeriesColumn[];

} // namespace post_extras
