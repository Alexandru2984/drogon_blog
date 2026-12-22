#include "PublicPages.h"
#include "PostMeta.h"
#include "Text.h"

#include <drogon/drogon.h>
#include <json/json.h>
#include <trantor/utils/Logger.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace public_pages {

namespace {

// XML/HTML entity-escape. Defensive against angle brackets and quote chars
// that could otherwise break out of an attribute / text node.
std::string xmlEscape(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : text::withoutXmlControls(s)) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out.push_back(c);
        }
    }
    return out;
}

// CDATA can't contain "]]>". Replace the closing brace with a split that
// keeps the visual sequence intact for the consumer (rare in real content
// but trivial to defuse).
std::string cdataSafe(const std::string& raw)
{
    const std::string s = text::withoutXmlControls(raw);
    std::string out;
    out.reserve(s.size() + 8);
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i + 2 < s.size() && s[i] == ']' && s[i+1] == ']' && s[i+2] == '>') {
            out += "]]]]><![CDATA[>";
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// Serialise JSON-LD cleanly for inline <script type="application/ld+json">
// blocks: escaping `<`, `>`, and `&` prevents closing the script tag or
// breaking HTML parsing without altering decoded JSON strings.
std::string jsonScriptSafe(const Json::Value& v)
{
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    const std::string raw = Json::writeString(w, v);
    std::string out;
    out.reserve(raw.size() + 16);
    for (char c : raw) {
        if (c == '<')      out += "\\u003c";
        else if (c == '>') out += "\\u003e";
        else if (c == '&') out += "\\u0026";
        else               out.push_back(c);
    }
    return out;
}

// PG `2026-05-20 10:33:41.123456` -> ISO `2026-05-20T10:33:41Z`. Atom and
// crawlers want RFC 3339; this is the cheapest conversion that still
// produces valid timestamps.
std::string toIso8601(const std::string& pgTs)
{
    std::string out = pgTs;
    auto space = out.find(' ');
    if (space != std::string::npos) out[space] = 'T';
    auto dot = out.find('.');
    if (dot != std::string::npos) out.resize(dot);
    out += 'Z';
    return out;
}

// Every query behind these pages carries this. `hidden_at IS NULL` alone only
// covers moderation; without the second half a public page or feed becomes an
// unauthenticated export of saved drafts.
#define VISIBLE_POST "p.hidden_at IS NULL AND p.published_at IS NOT NULL"

constexpr const char* kSite     = "Micu's Blog";
constexpr int         kPageSize = 50;

std::string col(const drogon::orm::Row& row, const char* name)
{
    return row[name].isNull() ? std::string{} : row[name].as<std::string>();
}

void plain(const std::function<void(const drogon::HttpResponsePtr&)>& cb,
           drogon::HttpStatusCode code, const char* text)
{
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(code);
    resp->setContentTypeCode(drogon::CT_TEXT_PLAIN);
    resp->setBody(text);
    cb(resp);
}

// A positive id that fits the column, or 0.
int parseId(const std::string& s)
{
    if (s.empty() || s.size() > 10 ||
        !std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
        return 0;
    const auto n = std::stoll(s);
    return n <= std::numeric_limits<int>::max() ? static_cast<int>(n) : 0;
}

// Posts carry no language, and a wrong one makes a screen reader mispronounce
// the whole article. Romanian gives itself away by its letters; for anything
// else the attribute is left out.
const char* langAttribute(const std::string& s)
{
    std::size_t marks = 0;
    for (const std::string_view letter : {"ă", "â", "î", "ș", "ț", "ş", "ţ"}) {
        for (auto at = s.find(letter); at != std::string::npos; at = s.find(letter, at + 2))
            ++marks;
    }
    return marks * 100 > s.size() ? " lang=\"ro\"" : "";
}

// First picture of the article as an absolute address, still escaped the way
// cmark wrote it into the attribute. Empty when there is none.
std::string firstImage(const std::string& html, const std::string& origin)
{
    static constexpr std::string_view kTag = "<img src=\"";
    const auto at = html.find(kTag);
    if (at == std::string::npos) return {};
    const auto from = at + kTag.size();
    const auto src  = html.substr(from, html.find('"', from) - from);
    if (src.rfind("https://", 0) == 0 || src.rfind("http://", 0) == 0) return src;
    if (src.size() > 1 && src[0] == '/' && src[1] != '/') return xmlEscape(origin) + src;
    return {};
}

// Links out of a post were written by a member, not by the site: say so, or
// the blog becomes a place to farm search ranking from.
std::string markOutboundLinks(const std::string& html, const std::string& origin)
{
    static constexpr std::string_view kLink = "<a href=\"";
    std::string out;
    out.reserve(html.size() + 256);
    std::size_t done = 0;
    for (auto at = html.find(kLink); at != std::string::npos; at = html.find(kLink, at + 1)) {
        const auto href = at + kLink.size();
        const bool own  = html.compare(href, origin.size(), origin) == 0 &&
                          (html[href + origin.size()] == '/' || html[href + origin.size()] == '"');
        if (own || html.compare(href, 4, "http") != 0) continue;
        out.append(html, done, at - done).append("<a rel=\"nofollow ugc\" href=\"");
        done = href;
    }
    return out.append(html, done, std::string::npos);
}

struct Page {
    std::string title;        // without the name of the site
    std::string description;
    std::string path;         // canonical, from the root
    std::string feed = "/feed.xml";
    std::string image;        // absolute and already escaped; empty: the icon
    std::string appPath = "/"; // the same thing inside the app
    std::string head;         // more ready-made tags
    std::string body;         // ready-made HTML
    std::string footer;       // likewise
    Json::Value ld = Json::objectValue;
    bool        article = false;
};

drogon::HttpResponsePtr render(const std::string& origin, Page page)
{
    const std::string url   = xmlEscape(origin + page.path);
    const std::string title = xmlEscape(page.title);
    const std::string desc  = xmlEscape(page.description);
    page.ld["@context"] = "https://schema.org";
    page.ld["url"]      = origin + page.path;

    std::ostringstream h;
    h << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n"
      << "  <meta charset=\"utf-8\">\n"
      << "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
      << "  <meta name=\"color-scheme\" content=\"light dark\">\n"
      << "  <title>" << title << " — " << kSite << "</title>\n"
      << "  <link rel=\"canonical\" href=\"" << url << "\">\n"
      << "  <link rel=\"alternate\" type=\"application/atom+xml\" title=\"" << kSite
      <<      " — Atom Feed\" href=\"" << xmlEscape(origin + page.feed) << "\">\n"
      << "  <meta name=\"description\" content=\"" << desc << "\">\n"
      << "  <meta property=\"og:type\" content=\"" << (page.article ? "article" : "website") << "\">\n"
      << "  <meta property=\"og:site_name\" content=\"" << kSite << "\">\n"
      << "  <meta property=\"og:title\" content=\"" << title << "\">\n"
      << "  <meta property=\"og:description\" content=\"" << desc << "\">\n"
      << "  <meta property=\"og:url\" content=\"" << url << "\">\n"
      << "  <meta property=\"og:image\" content=\""
      <<      (page.image.empty() ? xmlEscape(origin) + "/icons/icon-512.png" : page.image) << "\">\n"
      << "  <meta name=\"twitter:card\" content=\""
      <<      (page.image.empty() ? "summary" : "summary_large_image") << "\">\n"
      << "  <meta name=\"twitter:title\" content=\"" << title << "\">\n"
      << "  <meta name=\"twitter:description\" content=\"" << desc << "\">\n"
      << page.head
      << "  <script type=\"application/ld+json\">" << jsonScriptSafe(page.ld) << "</script>\n"
      << "  <link rel=\"stylesheet\" href=\"/article.css?v=20261222\">\n"
      << "</head>\n<body>\n"
      << "  <a class=\"skip-link\" href=\"#main\">Skip to "
      <<      (page.article ? "article" : "content") << "</a>\n"
      << "  <header class=\"site-head\"><a href=\"/\">" << kSite << "</a>"
      << "<nav><a href=\"/preview/archive\">All articles</a>"
      << "<a class=\"discussion-link\" href=\"" << xmlEscape(origin + page.appPath) << "\">"
      <<      (page.article ? "Join the discussion" : "Open in the app") << " ↗</a></nav></header>\n"
      << "  <main id=\"main\">\n" << page.body;
    if (!page.footer.empty()) h << "    <footer>" << page.footer << "</footer>\n";
    h << "  </main>\n</body></html>\n";

    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setContentTypeCode(drogon::CT_TEXT_HTML);
    resp->setBody(h.str());
    return resp;
}

std::string byline(const std::string& authorId, const std::string& author,
                   const std::string& publishedIso)
{
    return "<p class=\"byline\">by <a rel=\"author\" href=\"/preview/authors/" + authorId + "\">" +
           xmlEscape(author) + "</a> · <time datetime=\"" + xmlEscape(publishedIso) + "\">" +
           xmlEscape(publishedIso.substr(0, 10)) + "</time></p>\n";
}

// One of the pages that list posts. `source` continues "FROM posts p JOIN
// users u" and reads the key as $1::text; `describe` fills in the title and
// the rest from the first row. Nothing published means no page: an empty one
// would only invite accounts made to have a page.
struct Listing {
    std::string key;
    const char* columns;
    const char* source;
    const char* order;
    std::function<void(const drogon::orm::Row&, Page&)> describe;
};

void list(const std::string& origin, const drogon::HttpRequestPtr& req,
          std::function<void(const drogon::HttpResponsePtr&)> cb, Listing what)
{
    const auto asked  = req->getParameter("page");
    const int  number = asked.empty() ? 1 : parseId(asked);
    if (number < 1 || number > 10000) { plain(cb, drogon::k404NotFound, "Page not found"); return; }

    const std::string sql =
        std::string("SELECT p.id, p.title, left(p.content, 3000) AS content, "
                    "       p.published_at, u.id AS author_id, u.username AS author, "
                    "       count(*) OVER () AS total, ") + what.columns +
        "  FROM posts p JOIN users u ON u.id = p.user_id " + what.source +
        "   AND " VISIBLE_POST " ORDER BY " + what.order + " LIMIT $2::int OFFSET $3::int";

    drogon::app().getDbClient()->execSqlAsync(sql,
        [origin, cb, number, describe = std::move(what.describe)](const drogon::orm::Result& r) {
            if (r.empty()) { plain(cb, drogon::k404NotFound, "Nothing published here"); return; }
            Page page;
            page.ld["@type"] = "CollectionPage";
            describe(r[0], page);
            page.ld["name"] = page.title;

            std::ostringstream b;
            b << "    <h1>" << xmlEscape(page.title) << "</h1>\n" << page.body
              << "    <ul class=\"post-list\">\n";
            for (const auto& row : r) {
                const auto title = col(row, "title");
                b << "      <li" << langAttribute(title + col(row, "content"))
                  << "><h2><a href=\"/preview/posts/" << col(row, "id") << "\">"
                  << xmlEscape(title) << "</a></h2>\n        "
                  << byline(col(row, "author_id"), col(row, "author"),
                            toIso8601(col(row, "published_at")))
                  << "        <p>" << xmlEscape(post_meta::makeExcerpt(col(row, "content")))
                  << "</p></li>\n";
            }
            b << "    </ul>\n";

            const auto total = r[0]["total"].as<std::int64_t>();
            const auto link  = [&](int n, const char* rel, const char* label) {
                b << "<a rel=\"" << rel << "\" href=\"" << xmlEscape(page.path)
                  << (n > 1 ? "?page=" + std::to_string(n) : "") << "\">" << label << "</a>";
            };
            if (total > kPageSize) {
                b << "    <nav class=\"pages\">";
                if (number > 1) link(number - 1, "prev", "← Newer");
                if (std::int64_t{number} * kPageSize < total) link(number + 1, "next", "Older →");
                b << "</nav>\n";
            }
            page.body = b.str();
            if (number > 1) page.path += "?page=" + std::to_string(number);
            cb(render(origin, std::move(page)));
        },
        [cb](const drogon::orm::DrogonDbException& e) {
            LOG_ERROR << "public listing DB error: " << e.base().what();
            plain(cb, drogon::k500InternalServerError, "page generation failed");
        },
        what.key, kPageSize, (number - 1) * kPageSize);
}

} // namespace

void install(const std::string& siteOrigin)
{
    using namespace drogon;
    const std::string origin = siteOrigin.empty()
        ? std::string("https://blog.micutu.com") : siteOrigin;

    // -------- GET /feed.xml --------
    app().registerHandler("/feed.xml",
        [origin](const HttpRequestPtr& req,
                 std::function<void(const HttpResponsePtr&)>&& cb) {
            // Everything, or one tag (?tag=slug), or one author (?author=id).
            const std::string tag    = post_meta::slugify(req->getParameter("tag"));
            const std::string wanted = req->getParameter("author");
            const int         author = parseId(wanted);
            if (!wanted.empty() && !author) { plain(cb, k400BadRequest, "bad author"); return; }
            const std::string query = !tag.empty() ? "?tag=" + tag
                                    : author       ? "?author=" + std::to_string(author)
                                                   : std::string{};
            auto db = app().getDbClient();
            static const char* kSql =
                "SELECT p.id, p.title, p.content_html, "
                "       p.updated_at, p.published_at, u.username AS author, "
                "       (SELECT label FROM tags WHERE slug = $1::text) AS tag "
                "  FROM posts p "
                "  LEFT JOIN users u ON u.id = p.user_id "
                " WHERE " VISIBLE_POST " "
                "   AND ($1::text = '' OR EXISTS ("
                "        SELECT 1 FROM post_tags pt JOIN tags t ON t.id = pt.tag_id "
                "         WHERE pt.post_id = p.id AND t.slug = $1::text)) "
                "   AND ($2::int = 0 OR p.user_id = $2::int) "
                " ORDER BY p.published_at DESC, p.id DESC LIMIT 30";

            db->execSqlAsync(kSql,
                [origin, cb, query, tag, author](const orm::Result& r) {
                    std::string feedTitle = kSite;
                    if (!r.empty() && !tag.empty()) feedTitle += " — " + col(r[0], "tag");
                    else if (!r.empty() && author)  feedTitle += " — " + col(r[0], "author");
                    std::ostringstream out;
                    out << R"(<?xml version="1.0" encoding="utf-8"?>)" "\n"
                        << R"(<feed xmlns="http://www.w3.org/2005/Atom">)" "\n"
                        << "  <title>" << xmlEscape(feedTitle) << "</title>\n"
                        << "  <link href=\"" << xmlEscape(origin) << "\"/>\n"
                        << "  <link href=\"" << xmlEscape(origin + "/feed.xml" + query)
                        <<       "\" rel=\"self\"/>\n"
                        << "  <id>" << xmlEscape(origin + "/" + query) << "</id>\n";

                    // Editing an older entry also updates the feed.
                    std::string newest = "1970-01-01 00:00:00";
                    for (const auto& row : r)
                        newest = std::max(newest, row["updated_at"].as<std::string>());
                    out << "  <updated>" << xmlEscape(toIso8601(newest))
                        << "</updated>\n";

                    for (const auto& row : r) {
                        const auto id      = row["id"].as<int64_t>();
                        const auto title   = row["title"].as<std::string>();
                        const auto created = row["published_at"].as<std::string>();
                        const auto updated = row["updated_at"].as<std::string>();
                        const std::string content = row["content_html"].isNull()
                            ? std::string{} : row["content_html"].as<std::string>();
                        const std::string author = row["author"].isNull()
                            ? std::string("anonymous")
                            : row["author"].as<std::string>();

                        out << "  <entry>\n"
                            << "    <title>" << xmlEscape(title) << "</title>\n"
                            << "    <link href=\"" << xmlEscape(origin)
                            <<       "/preview/posts/" << id << "\"/>\n"
                            << "    <id>" << xmlEscape(origin)
                            <<       "/posts/" << id << "</id>\n"
                            << "    <published>"
                            << xmlEscape(toIso8601(created)) << "</published>\n"
                            << "    <updated>"
                            << xmlEscape(toIso8601(updated)) << "</updated>\n"
                            << "    <author><name>" << xmlEscape(author)
                            <<       "</name></author>\n"
                            << "    <content type=\"html\"><![CDATA["
                            << cdataSafe(content) << "]]></content>\n"
                            << "  </entry>\n";
                    }
                    out << "</feed>\n";

                    auto resp = HttpResponse::newHttpResponse();
                    resp->setStatusCode(k200OK);
                    resp->setBody(out.str());
                    resp->setContentTypeString("application/atom+xml; charset=utf-8");
                    cb(resp);
                },
                [cb](const orm::DrogonDbException& e) {
                    LOG_ERROR << "feed.xml DB error: " << e.base().what();
                    auto resp = HttpResponse::newHttpResponse();
                    resp->setStatusCode(k500InternalServerError);
                    resp->setBody("feed generation failed");
                    cb(resp);
                },
                tag, author);
        },
        {Get});

    // -------- GET /sitemap.xml --------
    // The SPA routes on the hash fragment, which crawlers do not follow —
    // everything after `#` is stripped before a request is ever made. So
    // the only crawlable address for a post is /preview/posts/{id}, and
    // without a sitemap there is nothing linking to those at all: the
    // entire archive is invisible to search engines no matter how long it
    // has been up.
    app().registerHandler("/sitemap.xml",
        [origin](const HttpRequestPtr&,
                 std::function<void(const HttpResponsePtr&)>&& cb) {
            auto db = app().getDbClient();
            static const char* kSql =
                // Draft ids are private too: listing one here would give away
                // that it exists. Tags, authors and series appear only once
                // something of theirs is published. The format allows 50000
                // addresses in one file.
                "WITH visible AS (SELECT p.id, p.user_id, p.series_id, p.updated_at "
                "                   FROM posts p WHERE " VISIBLE_POST ") "
                "SELECT 'posts/' || id AS path, updated_at FROM visible "
                "UNION ALL "
                "SELECT 'archive', max(updated_at) FROM visible HAVING count(*) > 0 "
                "UNION ALL "
                "SELECT 'authors/' || user_id, max(updated_at) FROM visible GROUP BY user_id "
                "UNION ALL "
                "SELECT 'series/' || series_id, max(updated_at) FROM visible "
                " WHERE series_id IS NOT NULL GROUP BY series_id "
                "UNION ALL "
                "SELECT 'tags/' || t.slug, max(v.updated_at) FROM visible v "
                "  JOIN post_tags pt ON pt.post_id = v.id JOIN tags t ON t.id = pt.tag_id "
                " GROUP BY t.slug "
                " ORDER BY updated_at DESC LIMIT 49000";

            db->execSqlAsync(kSql,
                [origin, cb](const orm::Result& r) {
                    std::ostringstream out;
                    out << R"(<?xml version="1.0" encoding="UTF-8"?>)" "\n"
                        << R"(<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">)"
                        << "\n";

                    out << "  <url><loc>" << xmlEscape(origin)
                        << "/</loc><changefreq>daily</changefreq>"
                        << "<priority>1.0</priority></url>\n";

                    for (const auto& row : r) {
                        out << "  <url>"
                            << "<loc>" << xmlEscape(origin + "/preview/" + col(row, "path"))
                            << "</loc>"
                            << "<lastmod>"
                            <<     xmlEscape(toIso8601(
                                       row["updated_at"].as<std::string>()))
                            << "</lastmod>"
                            << "<changefreq>weekly</changefreq>"
                            << "</url>\n";
                    }
                    out << "</urlset>\n";

                    auto resp = HttpResponse::newHttpResponse();
                    resp->setStatusCode(k200OK);
                    resp->setBody(out.str());
                    resp->setContentTypeString("application/xml; charset=utf-8");
                    // Crawlers refetch this often and it changes at most
                    // as fast as posts are written.
                    resp->addHeader("Cache-Control", "public, max-age=3600");
                    cb(resp);
                },
                [cb](const orm::DrogonDbException& e) {
                    LOG_ERROR << "sitemap DB error: " << e.base().what();
                    auto resp = HttpResponse::newHttpResponse();
                    resp->setStatusCode(k500InternalServerError);
                    resp->setBody("sitemap generation failed");
                    cb(resp);
                });
        },
        {Get});

    // -------- GET /.well-known/security.txt (RFC 9116) --------
    // Gives someone who finds a vulnerability a documented way to report
    // it. Without one, a finder's options are a public tweet, a
    // contact form that may not be read, or nothing — and "nothing" is
    // what usually happens.
    app().registerHandler("/.well-known/security.txt",
        [origin](const HttpRequestPtr&,
                 std::function<void(const HttpResponsePtr&)>&& cb) {
            const char* contact = std::getenv("BLOG_SECURITY_CONTACT");
            const std::string mail =
                (contact && *contact) ? contact : "security@micutu.com";

            // Expires is mandatory in RFC 9116 and must be in the future,
            // so it is computed rather than hardcoded — a stale file is
            // treated as invalid by the tools that read it, and a
            // hardcoded date silently becomes stale.
            const auto expiry = trantor::Date::now().after(365 * 24 * 3600);

            std::ostringstream out;
            out << "Contact: mailto:" << mail << "\n"
                << "Expires: " << expiry.toCustomFormattedString(
                                      "%Y-%m-%dT%H:%M:%S", false) << "Z\n"
                << "Preferred-Languages: en, ro\n"
                << "Canonical: " << origin << "/.well-known/security.txt\n"
                << "Policy: https://github.com/Alexandru2984/drogon_blog/blob/main/SECURITY.md\n";

            auto resp = HttpResponse::newHttpResponse();
            resp->setStatusCode(k200OK);
            resp->setBody(out.str());
            resp->setContentTypeString("text/plain; charset=utf-8");
            resp->addHeader("Cache-Control", "public, max-age=86400");
            cb(resp);
        },
        {Get});

    // -------- Pages for search engines and shared links --------
    // The app routes on the hash fragment, which is never sent to a server,
    // so nothing under `/#/` can be crawled or previewed. These are the same
    // things as plain HTML, linked to each other so that a crawler which
    // finds one finds all of them. No automatic redirect into the app: that
    // would hide the page from the crawler again.
    app().registerHandler("/preview/posts/{id}",
        [origin](const HttpRequestPtr&,
                 std::function<void(const HttpResponsePtr&)>&& cb,
                 const std::string& idStr) {
            const int postId = parseId(idStr);
            if (!postId) { plain(cb, k400BadRequest, "bad id"); return; }

            static const char* kSql =
                "SELECT p.title, p.content, p.content_html, "
                "       p.updated_at, p.published_at, "
                "       u.id AS author_id, u.username AS author, "
                "       s.id AS series_id, s.title AS series, "
                "       (SELECT json_agg(json_build_object('slug', t.slug, 'label', t.label) "
                "                        ORDER BY t.label) "
                "          FROM post_tags pt JOIN tags t ON t.id = pt.tag_id "
                "         WHERE pt.post_id = p.id) AS tags "
                "  FROM posts p "
                "  JOIN users u ON u.id = p.user_id "
                "  LEFT JOIN series s ON s.id = p.series_id "
                " WHERE " VISIBLE_POST " AND p.id = $1";

            app().getDbClient()->execSqlAsync(kSql,
                [origin, postId, cb](const orm::Result& r) {
                    if (r.empty()) { plain(cb, k404NotFound, "Post not found"); return; }
                    const auto& row          = r[0];
                    const auto  content      = col(row, "content");
                    const auto  html         = col(row, "content_html");
                    const auto  author       = col(row, "author");
                    const auto  authorId     = col(row, "author_id");
                    const auto  publishedIso = toIso8601(col(row, "published_at"));
                    const auto  updatedIso   = toIso8601(col(row, "updated_at"));

                    Page page;
                    page.article     = true;
                    page.title       = col(row, "title");
                    page.description = post_meta::makeExcerpt(content);
                    page.path        = "/preview/posts/" + std::to_string(postId);
                    page.appPath     = "/#/posts/" + std::to_string(postId);
                    page.image       = firstImage(html, origin);

                    auto& ld = page.ld;
                    ld["@type"]            = "BlogPosting";
                    ld["headline"]         = page.title;
                    ld["description"]      = page.description;
                    ld["mainEntityOfPage"] = origin + page.path;
                    ld["datePublished"]    = publishedIso;
                    ld["dateModified"]     = updatedIso;
                    ld["author"]["@type"]  = "Person";
                    ld["author"]["name"]   = author;
                    ld["author"]["url"]    = origin + "/preview/authors/" + authorId;

                    std::ostringstream head, body, links;
                    head << "  <meta property=\"article:published_time\" content=\""
                         << xmlEscape(publishedIso) << "\">\n"
                         << "  <meta property=\"article:modified_time\" content=\""
                         << xmlEscape(updatedIso) << "\">\n"
                         << "  <meta property=\"article:author\" content=\""
                         << xmlEscape(author) << "\">\n";

                    body << "    <article" << langAttribute(page.title + content) << ">\n"
                         << "      <h1>" << xmlEscape(page.title) << "</h1>\n      "
                         << byline(authorId, author, publishedIso);
                    if (!html.empty()) {
                        body << "      <div class=\"article-body\">"
                             << markOutboundLinks(html, xmlEscape(origin)) << "</div>\n";
                    } else {
                        body << "      <p class=\"plain-source\">" << xmlEscape(content) << "</p>\n";
                    }
                    body << "    </article>\n";

                    if (!row["series"].isNull()) {
                        links << "<p>Part of the series <a href=\"/preview/series/"
                              << col(row, "series_id") << "\">" << xmlEscape(col(row, "series"))
                              << "</a></p>";
                    }
                    const auto tags = post_meta::tagsFromJson(col(row, "tags"));
                    if (!tags.empty()) {
                        links << "<p class=\"tags\">";
                        for (const auto& t : tags) {
                            const auto label = t["label"].asString();
                            head << "  <meta property=\"article:tag\" content=\""
                                 << xmlEscape(label) << "\">\n";
                            links << "<a rel=\"tag\" href=\"/preview/tags/"
                                  << xmlEscape(t["slug"].asString()) << "\">#"
                                  << xmlEscape(label) << "</a> ";
                            ld["keywords"].append(label);
                        }
                        links << "</p>";
                    }
                    links << "<p>Keep the conversation going.</p><a class=\"discussion-link\" href=\""
                          << xmlEscape(origin + page.appPath)
                          << "\">Comment, save and share this article →</a>";
                    page.head   = head.str();
                    page.body   = body.str();
                    page.footer = links.str();
                    cb(render(origin, std::move(page)));
                },
                [cb](const orm::DrogonDbException& e) {
                    LOG_ERROR << "preview DB error: " << e.base().what();
                    plain(cb, k500InternalServerError, "preview generation failed");
                },
                postId);
        },
        {Get});

    app().registerHandler("/preview/archive",
        [origin](const HttpRequestPtr& req,
                 std::function<void(const HttpResponsePtr&)>&& cb) {
            list(origin, req, std::move(cb),
                 {"", "0 AS unused", "WHERE $1::text = ''", "p.published_at DESC, p.id DESC",
                  [](const orm::Row&, Page& page) {
                      page.title       = "All articles";
                      page.description = "Everything published on Micu's Blog, newest first.";
                      page.path        = "/preview/archive";
                  }});
        },
        {Get});

    app().registerHandler("/preview/tags/{slug}",
        [origin](const HttpRequestPtr& req,
                 std::function<void(const HttpResponsePtr&)>&& cb,
                 const std::string& raw) {
            const auto slug = post_meta::slugify(raw);
            list(origin, req, std::move(cb),
                 {slug, "t.label",
                  "JOIN post_tags pt ON pt.post_id = p.id JOIN tags t ON t.id = pt.tag_id "
                  "WHERE t.slug = $1::text", "p.published_at DESC, p.id DESC",
                  [slug](const orm::Row& row, Page& page) {
                      const auto label = col(row, "label");
                      page.title       = "#" + label;
                      page.description = "Articles about " + label + " on Micu's Blog.";
                      page.path        = "/preview/tags/" + slug;
                      page.appPath     = "/#/tags/" + slug;
                      page.feed        = "/feed.xml?tag=" + slug;
                  }});
        },
        {Get});

    app().registerHandler("/preview/authors/{id}",
        [origin](const HttpRequestPtr& req,
                 std::function<void(const HttpResponsePtr&)>&& cb,
                 const std::string& raw) {
            const auto id = std::to_string(parseId(raw));
            list(origin, req, std::move(cb),
                 {id, "u.bio, u.website", "WHERE p.user_id = $1::text::int",
                  "p.published_at DESC, p.id DESC",
                  [id, origin](const orm::Row& row, Page& page) {
                      const auto bio  = col(row, "bio");
                      const auto site = col(row, "website");
                      page.title       = col(row, "author");
                      page.description = bio.empty()
                          ? "Articles by " + page.title + " on Micu's Blog."
                          : post_meta::makeExcerpt(bio);
                      page.path        = "/preview/authors/" + id;
                      page.appPath     = "/#/profile/" + id;
                      page.feed        = "/feed.xml?author=" + id;
                      if (!bio.empty()) {
                          page.body = std::string("    <p class=\"plain-source\"") +
                                      langAttribute(bio) + ">" + xmlEscape(bio) + "</p>\n";
                      }
                      if (!site.empty()) {
                          page.body += "    <p><a rel=\"nofollow ugc\" href=\"" + xmlEscape(site) +
                                       "\">" + xmlEscape(site) + "</a></p>\n";
                      }
                      page.ld["@type"]               = "ProfilePage";
                      page.ld["mainEntity"]["@type"] = "Person";
                      page.ld["mainEntity"]["name"]  = page.title;
                      page.ld["mainEntity"]["url"]   = origin + page.path;
                  }});
        },
        {Get});

    app().registerHandler("/preview/series/{id}",
        [origin](const HttpRequestPtr& req,
                 std::function<void(const HttpResponsePtr&)>&& cb,
                 const std::string& raw) {
            const auto id = std::to_string(parseId(raw));
            list(origin, req, std::move(cb),
                 {id, "s.title AS series",
                  "JOIN series s ON s.id = p.series_id WHERE s.id = $1::text::int",
                  "p.series_position, p.id",
                  [id](const orm::Row& row, Page& page) {
                      page.title       = col(row, "series");
                      page.description = "A series of articles by " + col(row, "author") + ".";
                      page.path        = "/preview/series/" + id;
                      page.appPath     = "/#/series/" + id;
                  }});
        },
        {Get});
}

} // namespace public_pages
