#pragma once
#include "../../api/support/api_fixtures.hpp"

#include "session/AuthManager.h"
#include "support/api_harness.h"
#include "support/session_storage.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>

#include <cstdint>
#include <string>

namespace test_support {

    inline HttpResponse accountResponse(int userId = 42, const QString& username = QStringLiteral("alice")) {
        const QJsonObject body{
            {"id", userId},
            {"username", username},
            {"display_name", "Neo"},
            {"avatar_url", QStringLiteral("/users/%1/avatar?v=1").arg(userId)},
            {"email", username + "@example.test"},
            {"version", 1},
        };
        return {.body = QJsonDocument(body).toJson(QJsonDocument::Compact)};
    }

    struct AuthHarness : ApiHarness {
        AuthHarness() {
            http.setHandler([this](const HttpRequest& request) -> HttpResponse {
                if (request.method == "GET" && request.path.startsWith("/users/") && !request.path.endsWith("/avatar"))
                    return account;
                return script.isEmpty() ? HttpResponse{} : script.takeFirst();
            });
        }

        void enqueue(HttpResponse response) { script.append(std::move(response)); }

        HttpResponse account = accountResponse();
        QList<HttpResponse> script;
        AuthManager auth{&api, session_storage::port()};
    };

    inline driscord::account::StoredSession
    storedSession(const std::string& refreshToken, const std::string& username = "alice", std::int64_t userId = 42) {
        return {.refresh_token = refreshToken,
                .username = handlers::Username{username},
                .user_id = handlers::UserId{userId}};
    }

    inline QString storedRefreshToken() {
        const auto stored = session_storage::load();
        return stored ? QString::fromStdString(stored->refresh_token) : QString();
    }

    inline HttpResponse tokenResponse(const QString& access = QStringLiteral("acc-1"),
                                      const QString& refresh = QStringLiteral("ref-1"),
                                      int userId = 42) {
        const QJsonObject body{
            {"access_token", access},
            {"refresh_token", refresh},
            {"user_id", userId},
        };
        return {.body = QJsonDocument(body).toJson(QJsonDocument::Compact)};
    }

    inline QString fakeJwt(qint64 secsFromNow, const QString& tag = QStringLiteral("t")) {
        const QJsonObject payload{
            {"sub", "42"},
            {"type", "access"},
            {"exp", QDateTime::currentSecsSinceEpoch() + secsFromNow},
            {"tag", tag},
        };
        return QString::fromStdString(jwt(QJsonDocument(payload).toJson(QJsonDocument::Compact).toStdString()));
    }

} // namespace test_support
