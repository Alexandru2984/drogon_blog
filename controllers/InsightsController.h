#pragma once

#include "../helpers/Api.h"

#include <drogon/HttpController.h>

// Poll votes, series, earlier versions of a post, and the numbers behind the
// author dashboard and the profile activity chart.
class InsightsController : public drogon::HttpController<InsightsController>
{
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(InsightsController::vote,         "/posts/{1}/poll/vote",      drogon::Post);
    ADD_METHOD_TO(InsightsController::series,       "/series/{1}",               drogon::Get);
    ADD_METHOD_TO(InsightsController::mySeries,     "/account/series",           drogon::Get);
    ADD_METHOD_TO(InsightsController::revisions,    "/posts/{1}/revisions",      drogon::Get);
    ADD_METHOD_TO(InsightsController::revision,     "/posts/{1}/revisions/{2}",  drogon::Get);
    ADD_METHOD_TO(InsightsController::authorStats,  "/account/stats",            drogon::Get);
    ADD_METHOD_TO(InsightsController::activity,     "/users/{1}/activity",       drogon::Get);
    ADD_METHOD_TO(InsightsController::randomPost,   "/posts/random",             drogon::Get);
    METHOD_LIST_END

    void vote(const drogon::HttpRequestPtr& req, api::Callback&& callback, int postId);
    void series(const drogon::HttpRequestPtr& req, api::Callback&& callback, int seriesId);
    void mySeries(const drogon::HttpRequestPtr& req, api::Callback&& callback);
    void revisions(const drogon::HttpRequestPtr& req, api::Callback&& callback, int postId);
    void revision(const drogon::HttpRequestPtr& req, api::Callback&& callback, int postId, int revisionId);
    void authorStats(const drogon::HttpRequestPtr& req, api::Callback&& callback);
    void activity(const drogon::HttpRequestPtr& req, api::Callback&& callback, int userId);
    void randomPost(const drogon::HttpRequestPtr& req, api::Callback&& callback);
};
