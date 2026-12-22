#pragma once

#include "../helpers/Api.h"

#include <drogon/HttpController.h>

// Comment likes, blocking, and which notifications an account wants.
class CommunityController : public drogon::HttpController<CommunityController>
{
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(CommunityController::likeComment,   "/comments/{1}/like", drogon::Post);
    ADD_METHOD_TO(CommunityController::unlikeComment, "/comments/{1}/like", drogon::Delete);
    ADD_METHOD_TO(CommunityController::block,         "/users/{1}/block",   drogon::Post);
    ADD_METHOD_TO(CommunityController::unblock,       "/users/{1}/block",   drogon::Delete);
    ADD_METHOD_TO(CommunityController::listBlocks,    "/account/blocks",    drogon::Get);
    ADD_METHOD_TO(CommunityController::getNotificationPrefs, "/account/notification-prefs", drogon::Get);
    ADD_METHOD_TO(CommunityController::setNotificationPrefs, "/account/notification-prefs", drogon::Put);
    METHOD_LIST_END

    void likeComment(const drogon::HttpRequestPtr& req, api::Callback&& callback, int commentId);
    void unlikeComment(const drogon::HttpRequestPtr& req, api::Callback&& callback, int commentId);
    void block(const drogon::HttpRequestPtr& req, api::Callback&& callback, int userId);
    void unblock(const drogon::HttpRequestPtr& req, api::Callback&& callback, int userId);
    void listBlocks(const drogon::HttpRequestPtr& req, api::Callback&& callback);
    void getNotificationPrefs(const drogon::HttpRequestPtr& req, api::Callback&& callback);
    void setNotificationPrefs(const drogon::HttpRequestPtr& req, api::Callback&& callback);
};
