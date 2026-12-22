#pragma once

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>

#include <functional>
#include <optional>
#include <string>

// The few lines every JSON handler needs.
namespace api {

using Callback = std::function<void(const drogon::HttpResponsePtr&)>;

inline drogon::HttpResponsePtr error(drogon::HttpStatusCode code,
                                     const std::string& message)
{
    Json::Value body;
    body["error"] = message;
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    return resp;
}

// For anything tied to the signed-in account: never stored by a cache.
inline drogon::HttpResponsePtr privateJson(
    const Json::Value& body,
    drogon::HttpStatusCode code = drogon::k200OK)
{
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(code);
    resp->addHeader("Cache-Control", "private, no-store");
    return resp;
}

inline std::optional<int> viewer(const drogon::HttpRequestPtr& req)
{
    const auto session = req->session();
    return session ? session->getOptional<int>("user_id") : std::nullopt;
}

} // namespace api
