#include "PostExtras.h"

#include "Text.h"

#include <algorithm>

using namespace drogon;
using namespace drogon::orm;

namespace post_extras {

namespace {

constexpr std::size_t kMaxQuestion = 200;
constexpr std::size_t kMaxOption   = 100;
constexpr std::size_t kMinOptions  = 2;
constexpr std::size_t kMaxOptions  = 8;
constexpr std::size_t kMaxSeries   = 80;

// Trimmed text of 1..max characters, or a 400.
std::string line(const Json::Value& v, std::size_t max, const char* what)
{
    if (!v.isString())
        throw Rejected(k400BadRequest, std::string(what) + " must be text");
    std::string s = v.asString();
    const auto first = s.find_first_not_of(" \t\r\n");
    s = first == std::string::npos
        ? "" : s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
    if (s.empty() || text::truncateChars(s, max) != s)
        throw Rejected(k400BadRequest, std::string(what) + " must have 1 to " +
                                           std::to_string(max) + " characters");
    return s;
}

void savePoll(const DbClientPtr& tx, int postId, const std::optional<Poll>& poll)
{
    const auto current = tx->execSqlSync(
        "SELECT pl.id, pl.question, COALESCE((SELECT string_agg(o.label, E'\\n' "
        "           ORDER BY o.position) FROM poll_options o WHERE o.poll_id = pl.id), '') AS options, "
        "       EXISTS (SELECT 1 FROM poll_votes v WHERE v.poll_id = pl.id) AS voted "
        "  FROM polls pl WHERE pl.post_id = $1 FOR UPDATE", postId);

    if (poll && !current.empty()) {
        std::string wanted;
        for (const auto& option : poll->options)
            wanted += (wanted.empty() ? "" : "\n") + option;
        const bool same =
            current[0]["question"].as<std::string>() == poll->question &&
            current[0]["options"].as<std::string>() == wanted;
        // Rewording an option after people chose it would put words in their
        // mouths. Moving the deadline changes nobody's answer.
        if (!same && current[0]["voted"].as<bool>())
            throw Rejected(k409Conflict,
                "People have already voted, so the poll can no longer be changed");
        if (same) {
            tx->execSqlSync("UPDATE polls SET closes_at = $2::timestamptz WHERE post_id = $1",
                            postId, poll->closesAt);
            return;
        }
    }
    tx->execSqlSync("DELETE FROM polls WHERE post_id = $1", postId);
    if (!poll) return;

    const int id = tx->execSqlSync(
        "INSERT INTO polls (post_id, question, closes_at) "
        "VALUES ($1, $2, $3::timestamptz) RETURNING id",
        postId, poll->question, poll->closesAt)[0]["id"].as<int>();
    int position = 0;
    for (const auto& option : poll->options)
        tx->execSqlSync(
            "INSERT INTO poll_options (poll_id, position, label) VALUES ($1, $2::int, $3)",
            id, position++, option);
}

void saveSeries(const DbClientPtr& tx, int postId, int userId,
                const std::string& title)
{
    const auto before = tx->execSqlSync(
        "SELECT COALESCE(series_id, 0) AS id FROM posts WHERE id = $1", postId);
    const int old = before[0]["id"].as<int>();
    int id = 0;
    if (!title.empty()) {
        id = tx->execSqlSync(
            "INSERT INTO series (user_id, title) VALUES ($1, $2) "
            "ON CONFLICT (user_id, lower(title)) DO UPDATE SET title = series.title "
            "RETURNING id", userId, title)[0]["id"].as<int>();
    }
    if (id == old) return;
    tx->execSqlSync(
        "UPDATE posts SET series_id = NULLIF($2::int, 0), "
        "       series_position = CASE WHEN $2::int = 0 THEN NULL ELSE "
        "           (SELECT COALESCE(max(o.series_position), 0) + 1 "
        "              FROM posts o WHERE o.series_id = $2::int) END "
        " WHERE id = $1", postId, id);
    // A series nobody is part of any more is only clutter in the editor.
    tx->execSqlSync(
        "DELETE FROM series s WHERE s.id = $1 "
        "   AND NOT EXISTS (SELECT 1 FROM posts p WHERE p.series_id = s.id)", old);
}

} // namespace

Input parse(const Json::Value& body)
{
    Input in;
    if (body.isMember("series")) {
        in.hasSeries = true;
        const auto& s = body["series"];
        if (!s.isNull() && !(s.isString() && s.asString().empty()))
            in.series = line(s, kMaxSeries, "Series title");
    }
    if (!body.isMember("poll")) return in;
    in.hasPoll = true;
    const auto& p = body["poll"];
    if (p.isNull()) return in;
    if (!p.isObject() || !p["options"].isArray())
        throw Rejected(k400BadRequest, "Invalid poll");

    Poll poll;
    poll.question = line(p["question"], kMaxQuestion, "Poll question");
    for (const auto& o : p["options"]) {
        auto option = line(o, kMaxOption, "Poll option");
        if (option.find('\n') != std::string::npos ||
            std::find(poll.options.begin(), poll.options.end(), option) != poll.options.end())
            throw Rejected(k400BadRequest, "Poll options must be different, one line each");
        poll.options.push_back(std::move(option));
    }
    if (poll.options.size() < kMinOptions || poll.options.size() > kMaxOptions)
        throw Rejected(k400BadRequest, "A poll needs 2 to 8 options");
    if (p["closes_at"].isString() && !p["closes_at"].asString().empty())
        poll.closesAt = p["closes_at"].asString();
    in.poll = std::move(poll);
    return in;
}

void save(const DbClientPtr& tx, int postId, int userId, const Input& in)
{
    if (in.hasPoll) {
        if (in.poll && in.poll->closesAt) {
            bool finite = false;
            try {
                finite = tx->execSqlSync("SELECT isfinite($1::timestamptz) AS ok",
                                         *in.poll->closesAt)[0]["ok"].as<bool>();
            } catch (const DrogonDbException&) {
            }
            if (!finite)
                throw Rejected(k400BadRequest, "Invalid poll closing time");
        }
        savePoll(tx, postId, in.poll);
    }
    if (in.hasSeries) saveSeries(tx, postId, userId, in.series);
}

const char kPollColumn[] =
    "(SELECT json_build_object("
    "   'id', pl.id, 'question', pl.question, 'closes_at', pl.closes_at, "
    "   'closed', COALESCE(pl.closes_at <= now(), false), "
    "   'my_vote', (SELECT v.option_id FROM poll_votes v "
    "                WHERE v.poll_id = pl.id AND v.user_id = $2::int), "
    "   'total', (SELECT count(*) FROM poll_votes v WHERE v.poll_id = pl.id), "
    "   'options', (SELECT json_agg(json_build_object('id', o.id, 'label', o.label, "
    "        'votes', (SELECT count(*) FROM poll_votes v WHERE v.option_id = o.id)) "
    "        ORDER BY o.position) FROM poll_options o WHERE o.poll_id = pl.id))::text "
    "  FROM polls pl WHERE pl.post_id = p.id)";

const char kSeriesColumn[] =
    "(SELECT json_build_object('id', s.id, 'title', s.title, "
    "   'posts', (SELECT json_agg(json_build_object('id', sp.id, 'title', sp.title) "
    "                             ORDER BY sp.series_position, sp.id) "
    "               FROM posts sp WHERE sp.series_id = s.id AND sp.hidden_at IS NULL "
    "                AND (sp.published_at IS NOT NULL OR sp.id = p.id)))::text "
    "  FROM series s WHERE s.id = p.series_id)";

} // namespace post_extras
