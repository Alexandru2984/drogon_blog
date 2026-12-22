#pragma once

#include <drogon/HttpRequest.h>
#include <drogon/orm/DbClient.h>
#include <json/json.h>

#include <functional>
#include <string>
#include <vector>

// Post metadata: tags, reading time, excerpts and view counting.
//
// These four are grouped because they share one property — each is derived
// from a post at write time and read back many times, so each is computed
// once and stored rather than recomputed per request.
namespace post_meta {

// ------------------------------------------------------------------ tags

struct Tag {
    std::string slug;    // normalised, unique
    std::string label;   // what the author typed, for display
};

// Fold a user-supplied tag to its canonical slug: lowercase, spaces and
// underscores to hyphens, everything outside [a-z0-9-] dropped, runs of
// hyphens collapsed, trimmed, truncated to 39 characters.
//
// Returns "" for input that has no usable characters at all ("!!!", "  "),
// which the caller must treat as "skip this tag" rather than as an error —
// rejecting the whole post because one tag was punctuation is a worse
// outcome than silently dropping it.
std::string slugify(const std::string& raw);

// Parse the `tags` field of a post payload. Accepts a JSON array of strings
// or a single comma-separated string, because both are things a client will
// plausibly send and rejecting one of them is a pointless failure mode.
//
// Deduplicates by slug, preserves author order, drops empties, and caps the
// result at kMaxTagsPerPost. Never throws.
std::vector<Tag> parseTags(const Json::Value& value);

inline constexpr std::size_t kMaxTagsPerPost = 8;

// Replace a post's tag set. Creates any tag that does not exist yet
// (keeping the first author's spelling as the label) and removes
// associations that are no longer present. Runs inside a transaction
// supplied by the caller when there is one.
//
// Returns false and logs on DB error; the caller decides whether a failed
// tag sync should fail the whole write. It should not: a post that saved
// but lost its tags is recoverable by editing, a post that refused to save
// is lost.
void syncPostTags(const drogon::orm::DbClientPtr& db,
                  int postId,
                  const std::vector<Tag>& tags);

// Tags of one post, as a JSON array of {slug, label}.
Json::Value tagsForPost(const drogon::orm::DbClientPtr& db, int postId);

// (tagsForPosts, a synchronous batch lookup keyed by post id, used to live
// here. Every caller was a handler that had already gone async, which is
// exactly where a synchronous query deadlocks — see kTagsJsonColumn. It was
// removed rather than documented harder: leaving a correct-looking helper
// whose only safe caller does not exist is an invitation to reintroduce the
// outage. Select kTagsJsonColumn instead.)

// A SELECT-list fragment yielding the tags of the post aliased `p` as a
// JSON array of {slug, label}, ordered by label, under the column name
// `tags_json`. Feed it to tagsFromJson().
//
// This exists so a listing query fetches its tags in the same round trip
// instead of following up with a second statement. That is not only one
// fewer query — a follow-up is actively unsafe from inside an execSqlAsync
// result callback. Drogon runs those callbacks on the DbClient's own loop
// threads (min(number_of_connections, hardware_concurrency) of them, and
// every connection is pinned to one of them). A synchronous query issued
// from there blocks that loop thread while it waits for a connection whose
// I/O that same thread is responsible for driving, so under concurrency all
// the loops park on each other and every query stops: with `"timeout": -1`
// nothing ever times out and the process serves nothing until it is
// restarted. A 20-connection load test reproduces it in under a second.
//
// The subquery uses its own aliases (ptj/tj) so it can be dropped into a
// query that already joins post_tags/tags without shadowing them.
extern const char kTagsJsonColumn[];

// Parses JSON text built by a query; null if it does not parse.
Json::Value jsonFromText(const std::string& text);

// Parse a kTagsJsonColumn value into a JSON array. Never throws; anything
// unparseable or non-array comes back as an empty array, matching how
// tagsForPosts degrades when its query fails.
Json::Value tagsFromJson(const std::string& text);

// Serialise one "feed row" into the JSON shape every listing shares: id,
// title, content, content_html (when present), created_at, updated_at,
// reading_minutes, view_count, excerpt (when present), tags (from
// kTagsJsonColumn), and the author block. The row must have been selected
// with kFeedSelect()/kPostColumns() column names. Callers that carry extra
// per-endpoint fields (published_at, bookmarked, shared_tags) add them to the
// returned object. Single source of truth so the listings cannot drift into
// emitting different post shapes.
Json::Value feedRowJson(const drogon::orm::Row& row);

// SELECT list and FROM clause behind feedRowJson, shared by every listing.
// Listings carry an excerpt, never the article: fifty full bodies per
// anonymous request is a cheap way to make the server do a lot of work, and
// no list view shows them. `extra` adds columns ("..., x AS y").
std::string feedSelect(const std::string& extra = "");

// The only rows the public may see.
inline constexpr char kPublicOnly[] =
    " p.hidden_at IS NULL AND p.published_at IS NOT NULL ";

// Newest publication first. Ordering by id instead buried a draft that was
// written early and published late underneath everything published meanwhile.
inline constexpr char kNewestFirst[] = " ORDER BY p.published_at DESC, p.id DESC ";

// Keyset condition for "older than post $param" under kNewestFirst; 0 means
// the first page. If that post has since been deleted, falls back to its id.
std::string olderThan(const std::string& param);

// {"posts": [...], "next_cursor": id|null} for a page of `limit` rows.
Json::Value feedPageJson(const drogon::orm::Result& rows, int limit);

// Whether a post is currently unpublished. Read back from the database
// rather than tracked in the caller, so an edit that did not touch the
// draft flag still reports the true state.
bool isDraft(const drogon::orm::DbClientPtr& db, int postId);

// ---------------------------------------------------------- reading time

// Minutes to read, at 200 words per minute — the middle of the range the
// readability literature reports for adult silent reading of prose, and the
// figure Medium popularised, so it matches what readers expect a "5 min
// read" to mean. Always at least 1: "0 min read" reads as an error.
int estimateReadingMinutes(const std::string& markdown);

// A plain-text summary for feed cards, meta description tags and RSS.
// Strips the markdown syntax that would otherwise show up as literal
// punctuation in a preview (fences, heading hashes, link brackets, emphasis
// markers) and cuts on a word boundary.
std::string makeExcerpt(const std::string& markdown, std::size_t maxChars = 200);

// ----------------------------------------------------------------- views

// A stable-per-day identity for view deduplication.
//
// Signed in: "u:<id>". Anonymous: "a:" plus a truncated keyed hash of the
// client IP and User-Agent. The key is per-deployment and the day is part
// of the primary key, so the value cannot be used to follow a reader across
// days or to recover the address — it exists only to stop one person's
// refresh from counting twice.
std::string viewerKey(const drogon::HttpRequestPtr& req, int userIdOrZero);

// Record a view and return the post's new total. Insert-if-absent and the
// counter bump happen in one statement so the denormalised total cannot
// drift from the dedup table. A repeat view the same day is a no-op that
// still returns the current count.
//
// Best-effort: on DB error this returns the fallback and logs. A view
// counter is not worth failing a page render over.
long long recordView(const drogon::orm::DbClientPtr& db,
                     int postId,
                     const std::string& viewer,
                     long long fallback);

// recordView() for a caller that is inside an execSqlAsync result callback,
// where a synchronous query would deadlock the database loop threads (see
// kTagsJsonColumn). Same statement, same best-effort contract: `cb` is
// always invoked exactly once, with the fallback if the write failed.
void recordViewAsync(const drogon::orm::DbClientPtr& db,
                     int postId,
                     const std::string& viewer,
                     long long fallback,
                     std::function<void(long long)>&& cb);

} // namespace post_meta
