#pragma once

#include <drogon/HttpClient.h>
#include <drogon/drogon.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>

// Blocking HTTP client with a cookie jar, for tests that walk through several
// requests in order. Test bodies run on the main thread while the server runs
// on its own loops, so waiting here cannot stall the code under test.
namespace test_support {

inline std::string baseUrl()
{
    const char* port = std::getenv("TEST_PORT");
    return std::string("http://127.0.0.1:") + (port && *port ? port : "18092");
}

inline std::string unique()
{
    static std::atomic<unsigned> seq{0};
    return std::to_string(std::chrono::steady_clock::now()
                              .time_since_epoch().count() % 1000000000000LL) +
           std::to_string(++seq);
}

class SyncClient
{
  public:
    SyncClient() : http_(drogon::HttpClient::newHttpClient(baseUrl())) {}

    drogon::HttpResponsePtr send(const drogon::HttpRequestPtr& req)
    {
        if (!session_.empty()) req->addCookie("JSESSIONID", session_);
        if (!csrf_.empty()) {
            req->addCookie("csrf_token", csrf_);
            req->addHeader("X-CSRF-Token", csrf_);
        }
        const auto [result, resp] = http_->sendRequest(req, 20.0);
        if (result != drogon::ReqResult::Ok || !resp) {
            auto failed = drogon::HttpResponse::newHttpResponse();
            failed->setStatusCode(drogon::kUnknown);
            return failed;
        }
        for (const auto& c : resp->getCookies()) {
            if (c.second.key() == "JSESSIONID") session_ = c.second.value();
            if (c.second.key() == "csrf_token") csrf_ = c.second.value();
        }
        return resp;
    }

    // `path` may carry a query string.
    drogon::HttpResponsePtr call(drogon::HttpMethod method,
                                 const std::string& path,
                                 const Json::Value& body = Json::nullValue)
    {
        auto req = body.isNull() ? drogon::HttpRequest::newHttpRequest()
                                 : drogon::HttpRequest::newHttpJsonRequest(body);
        req->setMethod(method);
        setTarget(req, path);
        return send(req);
    }

    drogon::HttpResponsePtr get(const std::string& path)
    { return call(drogon::Get, path); }
    drogon::HttpResponsePtr post(const std::string& path,
                                 const Json::Value& body = Json::objectValue)
    { return call(drogon::Post, path, body); }
    drogon::HttpResponsePtr put(const std::string& path, const Json::Value& body)
    { return call(drogon::Put, path, body); }
    drogon::HttpResponsePtr del(const std::string& path)
    { return call(drogon::Delete, path); }

    // Registers and signs in. Returns false if either step fails.
    bool signUp(const std::string& name)
    {
        username = name;
        Json::Value reg;
        reg["username"] = name;
        reg["email"]    = name + "@example.test";
        reg["password"] = kPassword;
        if (post("/auth/register", reg)->getStatusCode() != drogon::k201Created)
            return false;
        Json::Value login;
        login["username"] = name;
        login["password"] = kPassword;
        const auto resp = post("/auth/login", login);
        if (resp->getStatusCode() != drogon::k200OK) return false;
        id = (*resp->getJsonObject())["user"]["id"].asInt();
        return true;
    }

    // Publishes a post and returns its id, or 0.
    int publish(const std::string& title, const std::string& content,
                bool draft = false)
    {
        Json::Value body;
        body["title"]   = title;
        body["content"] = content;
        body["draft"]   = draft;
        const auto resp = post("/posts", body);
        if (resp->getStatusCode() != drogon::k201Created) return 0;
        return (*resp->getJsonObject())["post"]["id"].asInt();
    }

    static constexpr const char* kPassword = "sync-client-password-1";
    std::string username;
    int         id = 0;

  private:
    static void setTarget(const drogon::HttpRequestPtr& req,
                          const std::string& target)
    {
        const auto mark = target.find('?');
        req->setPath(target.substr(0, mark));
        if (mark == std::string::npos) return;
        std::size_t at = mark + 1;
        while (at <= target.size()) {
            const auto end = std::min(target.find('&', at), target.size());
            const auto pair = target.substr(at, end - at);
            const auto eq = pair.find('=');
            req->setParameter(pair.substr(0, eq),
                              eq == std::string::npos ? "" : pair.substr(eq + 1));
            at = end + 1;
        }
    }

    drogon::HttpClientPtr http_;
    std::string           session_;
    std::string           csrf_;
};

} // namespace test_support
