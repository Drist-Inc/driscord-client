#pragma once

#include "activities/authorization/ActivityAuthorization.h"
#include "activities/runtime/ActivityRuntimeBroker.h"
#include "api/activities/service.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QUrl>

#include <cstdint>
#include <functional>
#include <string>

class AuthManager;

class ActivityPageRequests final : public QObject {
    Q_OBJECT
public:
    enum class RuntimeReply
    {
        Request,
        Authorization,
    };

    struct Callbacks {
        std::function<bool(std::uint64_t)> bridgeCurrent;
        std::function<std::uint64_t()> bridgeGeneration;
        std::function<QString()> navigation;
        std::function<bool()> interactiveView;
        std::function<bool()> connected;
        std::function<bool()> hasBridge;
        std::function<void(const QJsonObject&)> publish;
        std::function<void(const QString&, const QString&, const std::string&)> publishError;
    };

    ActivityPageRequests(driscord::activities::ActivityService& service,
                         AuthManager* auth,
                         const QUrl& apiOrigin,
                         Callbacks callbacks,
                         QObject* parent = nullptr);

    ActivityAuthorization* authorization() const;
    void configureRuntime(const QString& directory, bool allowUnsigned);
    void syncRuntimeContext();
    void openAuthorization(std::uint64_t generation, const std::string& requestId, const QJsonObject& descriptor);
    void cancelAuthorization(ActivityAuthorization::CancelReason reason);
    void cancelNavigation(ActivityAuthorization::CancelReason reason);
    void requestRuntime(const QString& requestId, const QJsonObject& call, RuntimeReply reply);
    void stopRuntime();

signals:
    void runtimeStopped();

private:
    struct RuntimePending {
        QString requestId;
        QString navigation;
        std::uint64_t generation = 0;
        RuntimeReply reply = RuntimeReply::Request;
    };

    struct ClearedAuthorization {
        QString requestId;
        QString navigation;
        std::uint64_t generation = 0;
        QJsonObject completion;
    };

    ClearedAuthorization clearAuthorizationState(bool invalidatePolicy = true);
    QJsonObject runtimeContext() const;
    void completeAuthorizationResource(const QString& requestId,
                                       const QJsonObject& completion,
                                       const QString& callbackUrl,
                                       const QJsonArray& cookies = {});
    void requestAuthorizationPolicy(const QString& reference);
    void beginAuthorization(const QJsonObject& descriptor, bool trustedPolicy);
    void failAuthorization(const QString& code, const QString& message);

    driscord::activities::ActivityService& m_service;
    AuthManager* m_auth;
    const QUrl m_apiOrigin;
    Callbacks m_callbacks;
    ActivityAuthorization* m_authorization;
    ActivityRuntimeBroker* m_runtime;
    QString m_runtimeContextId;
    QHash<QString, RuntimePending> m_runtimePending;
    QString m_authorizationRequestId;
    QString m_authorizationNavigation;
    std::uint64_t m_authorizationGeneration = 0;
    quint64 m_authorizationPolicyGeneration = 0;
    QJsonObject m_authorizationCompletion;
};
