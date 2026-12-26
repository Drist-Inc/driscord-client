#include "activities/ActivityPageRequests.h"

#include "session/AuthManager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUuid>

#include <utility>

namespace {
    namespace activity = driscord::activities;

    QString text(const std::string& value) { return QString::fromStdString(value); }

    QString sessionTr(const char* sourceText) { return QCoreApplication::translate("ActivitySession", sourceText); }

    QJsonObject hostMessage(const QString& type) {
        return {{QStringLiteral("source"), QStringLiteral("driscord-activity-host")}, {QStringLiteral("type"), type}};
    }

    QString jsonText(const QJsonObject& value) {
        return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
    }
} // namespace

ActivityPageRequests::ActivityPageRequests(activity::ActivityService& service,
                                           AuthManager* auth,
                                           const QUrl& apiOrigin,
                                           Callbacks callbacks,
                                           QObject* parent)
    : QObject(parent)
    , m_service(service)
    , m_auth(auth)
    , m_apiOrigin(apiOrigin)
    , m_callbacks(std::move(callbacks))
    , m_authorization(new ActivityAuthorization(this))
    , m_runtime(new ActivityRuntimeBroker(this)) {
    connect(
        m_authorization,
        &ActivityAuthorization::finished,
        this,
        [this](const QString& callbackUrl, const QString& errorCode) {
            const auto cookies = m_authorization->takeBrowserSessionCookies();
            const auto cleared = clearAuthorizationState(true);
            const bool current = !cleared.requestId.isEmpty() && cleared.generation == m_callbacks.bridgeGeneration() &&
                                 cleared.navigation == m_callbacks.navigation() &&
                                 m_callbacks.bridgeCurrent(cleared.generation) && m_callbacks.interactiveView();
            if (!current)
                return;
            if (!errorCode.isEmpty())
                return m_callbacks.publishError(errorCode,
                                                sessionTr("Authorization was cancelled or could not be completed."),
                                                cleared.requestId.toStdString());
            if (!cleared.completion.isEmpty()) {
                if (cleared.completion.contains(QStringLiteral("resourcePath")))
                    return completeAuthorizationResource(cleared.requestId, cleared.completion, callbackUrl, cookies);
                auto call = cleared.completion;
                auto params = call.value(QStringLiteral("params")).toObject();
                params.insert(QStringLiteral("callbackUrl"), callbackUrl);
                call.insert(QStringLiteral("params"), params);
                return requestRuntime(cleared.requestId, call, RuntimeReply::Authorization);
            }
            auto message = hostMessage(QStringLiteral("authorization"));
            message.insert(QStringLiteral("requestId"), cleared.requestId);
            message.insert(QStringLiteral("callbackUrl"), callbackUrl);
            m_callbacks.publish(message);
        });

    connect(m_runtime,
            &ActivityRuntimeBroker::reply,
            this,
            [this](const QString& id, const QJsonObject& result, const QString& errorCode) {
                const auto pending = m_runtimePending.take(id);
                if (pending.requestId.isEmpty() || pending.navigation != m_callbacks.navigation() ||
                    !m_callbacks.bridgeCurrent(pending.generation))
                    return;
                if (!errorCode.isEmpty())
                    return m_callbacks.publishError(
                        errorCode,
                        sessionTr("The installed activity runtime could not complete this request."),
                        pending.requestId.toStdString());
                auto message =
                    hostMessage(pending.reply == RuntimeReply::Authorization ? QStringLiteral("authorization")
                                                                             : QStringLiteral("runtime-response"));
                message.insert(QStringLiteral("requestId"), pending.requestId);
                message.insert(QStringLiteral("result"), result);
                m_callbacks.publish(message);
            });

    connect(m_runtime, &ActivityRuntimeBroker::stopped, this, &ActivityPageRequests::runtimeStopped);

    connect(m_runtime,
            &ActivityRuntimeBroker::runtimeEvent,
            this,
            [this](const QString& contextId, const QString& name, const QJsonObject& params) {
                if (contextId != m_runtimeContextId || !m_callbacks.hasBridge() ||
                    !m_callbacks.bridgeCurrent(m_callbacks.bridgeGeneration()))
                    return;
                auto message = hostMessage(QStringLiteral("runtime-event"));
                message.insert(QStringLiteral("event"), name);
                message.insert(QStringLiteral("params"), params);
                m_callbacks.publish(message);
            });
}

ActivityAuthorization* ActivityPageRequests::authorization() const { return m_authorization; }

ActivityPageRequests::ClearedAuthorization ActivityPageRequests::clearAuthorizationState(bool invalidatePolicy) {
    ClearedAuthorization cleared{
        .requestId = std::exchange(m_authorizationRequestId, {}),
        .navigation = std::exchange(m_authorizationNavigation, {}),
        .generation = std::exchange(m_authorizationGeneration, 0),
        .completion = std::exchange(m_authorizationCompletion, {}),
    };
    if (invalidatePolicy)
        ++m_authorizationPolicyGeneration;
    return cleared;
}

void ActivityPageRequests::configureRuntime(const QString& directory, bool allowUnsigned) {
    const auto host = m_apiOrigin.host();
    const bool loopback = host == QLatin1StringView("localhost") || host == QLatin1StringView("127.0.0.1") ||
                          host == QLatin1StringView("::1");
    m_runtime->configure(directory, allowUnsigned && loopback && !directory.isEmpty());
}

void ActivityPageRequests::syncRuntimeContext() {
    if (m_service.launch() && !m_runtimeContextId.isEmpty() &&
        runtimeContext().value(QStringLiteral("contextId")).toString() != m_runtimeContextId)
        stopRuntime();
}

QJsonObject ActivityPageRequests::runtimeContext() const {
    if (!m_service.launch())
        return {};
    const auto& launch = *m_service.launch();
    const auto origin = m_apiOrigin.toString(QUrl::RemovePath);
    const auto account = QString::number(m_auth->userId());
    const auto originHash =
        QString::fromLatin1(QCryptographicHash::hash(origin.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto stateDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
                                QStringLiteral("/activity-runtimes/state/") + originHash + QLatin1Char('/') + account +
                                QLatin1Char('/') + text(launch.app_id);
    QJsonObject context{{QStringLiteral("userId"), m_auth->userId()},
                        {QStringLiteral("apiOrigin"), origin},
                        {QStringLiteral("activityId"), text(launch.activity_id)},
                        {QStringLiteral("appId"), text(launch.app_id)},
                        {QStringLiteral("stateDirectory"), stateDirectory}};
    const auto id =
        QCryptographicHash::hash(QJsonDocument(context).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
            .toHex();
    context.insert(QStringLiteral("contextId"), QString::fromLatin1(id));
    return context;
}

void ActivityPageRequests::openAuthorization(std::uint64_t generation,
                                             const std::string& requestId,
                                             const QJsonObject& descriptor) {
    if (!m_callbacks.interactiveView() || !m_callbacks.connected() || m_callbacks.navigation().isEmpty())
        return m_callbacks.publishError(QStringLiteral("not_ready"),
                                        sessionTr("Open the activity before signing in."),
                                        requestId);
    if (m_authorization->active() || !m_authorizationRequestId.isEmpty())
        return m_callbacks.publishError(QStringLiteral("authorization_busy"),
                                        sessionTr("An authorization window is already open."),
                                        requestId);

    const auto reference = descriptor.value(QStringLiteral("policyRef"));
    if ((!reference.isUndefined() &&
         (descriptor.size() != 1 || !reference.isString() || reference.toString().isEmpty() ||
          reference.toString().size() > 512 || reference.toString().contains(QChar::Null))) ||
        (reference.isUndefined() &&
         descriptor.value(QStringLiteral("mode")).toString() == QLatin1StringView("browser_session")))
        return m_callbacks.publishError(QStringLiteral("invalid_authorization"),
                                        sessionTr("The authorization request is invalid."),
                                        requestId);

    m_authorizationRequestId = text(requestId);
    m_authorizationNavigation = m_callbacks.navigation();
    m_authorizationGeneration = generation;
    m_authorizationCompletion = {};
    ++m_authorizationPolicyGeneration;
    if (!reference.isUndefined())
        requestAuthorizationPolicy(reference.toString());
    else
        beginAuthorization(descriptor, false);
}

void ActivityPageRequests::completeAuthorizationResource(const QString& requestId,
                                                         const QJsonObject& completion,
                                                         const QString& callbackUrl,
                                                         const QJsonArray& cookies) {
    auto params = completion.value(QStringLiteral("params")).toObject();
    if (completion.value(QStringLiteral("browserSession")).toBool()) {
        if (cookies.isEmpty())
            return m_callbacks.publishError(QStringLiteral("invalid_authorization"),
                                            sessionTr("The browser login did not return a session."),
                                            requestId.toStdString());
        params.insert(QStringLiteral("cookies"), cookies);
    } else {
        params.insert(QStringLiteral("callbackUrl"), callbackUrl);
    }

    const auto payload = driscord::api::parse<rfl::Generic>(jsonText(params).toStdString());
    if (!payload)
        return m_callbacks.publishError(QStringLiteral("invalid_authorization"),
                                        sessionTr("The authorization completion is invalid."),
                                        requestId.toStdString());

    const auto generation = m_callbacks.bridgeGeneration();
    const auto navigation = m_callbacks.navigation();
    const auto sent = m_service.request_resource(
        generation,
        {.resource_path = completion.value(QStringLiteral("resourcePath")).toString().toStdString(),
         .payload = *payload},
        [self = QPointer<ActivityPageRequests>(this), generation, navigation, requestId](auto result) {
            if (!self || !self->m_callbacks.hasBridge() || !self->m_callbacks.bridgeCurrent(generation) ||
                self->m_callbacks.navigation() != navigation)
                return;
            if (!result)
                return self->m_callbacks.publishError(text(result.error()),
                                                      sessionTr("The authorization could not be completed."),
                                                      requestId.toStdString());
            auto message = hostMessage(QStringLiteral("authorization"));
            message.insert(QStringLiteral("requestId"), requestId);
            message.insert(QStringLiteral("result"),
                           QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*result))).object());
            self->m_callbacks.publish(message);
        });
    if (!sent)
        m_callbacks.publishError(text(sent.error()),
                                 sessionTr("The authorization could not be completed."),
                                 requestId.toStdString());
}

void ActivityPageRequests::requestAuthorizationPolicy(const QString& reference) {
    const auto payload =
        driscord::api::parse<rfl::Generic>(jsonText({{QStringLiteral("reference"), reference}}).toStdString());
    if (!payload)
        return failAuthorization(QStringLiteral("invalid_authorization"),
                                 sessionTr("The authorization request is invalid."));

    const auto generation = m_authorizationGeneration;
    const auto navigation = m_authorizationNavigation;
    const auto requestId = m_authorizationRequestId;
    const auto policyGeneration = m_authorizationPolicyGeneration;
    const auto sent = m_service.request_resource(
        generation,
        {.resource_path = "authorization/policy", .payload = *payload},
        [self = QPointer<ActivityPageRequests>(this), generation, navigation, requestId, policyGeneration](
            auto result) {
            if (!self || self->m_authorizationPolicyGeneration != policyGeneration ||
                self->m_authorizationRequestId != requestId || self->m_callbacks.navigation() != navigation ||
                !self->m_callbacks.interactiveView() || !self->m_callbacks.bridgeCurrent(generation))
                return;
            if (!result)
                return self->failAuthorization(text(result.error()),
                                               sessionTr("The authorization policy could not be loaded."));
            const auto policy = QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*result)));
            if (!policy.isObject())
                return self->failAuthorization(QStringLiteral("invalid_authorization"),
                                               sessionTr("The authorization policy is invalid."));
            self->beginAuthorization(policy.object(), true);
        });
    if (!sent)
        failAuthorization(text(sent.error()), sessionTr("The authorization policy could not be loaded."));
}

void ActivityPageRequests::beginAuthorization(const QJsonObject& descriptor, bool trustedPolicy) {
    const auto completionValue = descriptor.value(QStringLiteral("runtimeCompletion"));
    const auto resourceValue = descriptor.value(QStringLiteral("resourceCompletion"));
    const bool browserSession =
        descriptor.value(QStringLiteral("mode")).toString() == QLatin1StringView("browser_session");
    if ((trustedPolicy && (!browserSession || descriptor.value(QStringLiteral("version")) != QJsonValue(1) ||
                           !completionValue.isUndefined() || !resourceValue.isObject())) ||
        (!trustedPolicy && browserSession) || (!completionValue.isUndefined() && !resourceValue.isUndefined()))
        return failAuthorization(QStringLiteral("invalid_authorization"),
                                 sessionTr("The authorization request is invalid."));

    if (!completionValue.isUndefined()) {
        const auto completion = completionValue.toObject();
        const auto params = completion.value(QStringLiteral("params"));
        static const QRegularExpression methodPattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_.-]{0,127}\\z"));
        if (!completionValue.isObject() || !completion.value(QStringLiteral("method")).isString() ||
            !methodPattern.match(completion.value(QStringLiteral("method")).toString()).hasMatch() ||
            !params.isObject() || params.toObject().contains(QStringLiteral("callbackUrl")))
            return failAuthorization(QStringLiteral("invalid_authorization"),
                                     sessionTr("The private authorization completion is invalid."));
        m_authorizationCompletion = {{QStringLiteral("method"), completion.value(QStringLiteral("method"))},
                                     {QStringLiteral("params"), params}};
    } else if (!resourceValue.isUndefined()) {
        const auto completion = resourceValue.toObject();
        const auto path = completion.value(QStringLiteral("resourcePath"));
        const auto params = completion.value(QStringLiteral("params"));
        static const QRegularExpression pathPattern(QStringLiteral("^[A-Za-z0-9_-]+(?:/[A-Za-z0-9_-]+)*\\z"));
        if (!resourceValue.isObject() || !path.isString() || path.toString().size() > 256 ||
            !pathPattern.match(path.toString()).hasMatch() || !params.isObject() ||
            params.toObject().contains(QStringLiteral("callbackUrl")) ||
            params.toObject().contains(QStringLiteral("cookies")))
            return failAuthorization(QStringLiteral("invalid_authorization"),
                                     sessionTr("The private authorization resource is invalid."));
        m_authorizationCompletion = {{QStringLiteral("resourcePath"), path}, {QStringLiteral("params"), params}};
        if (browserSession)
            m_authorizationCompletion.insert(QStringLiteral("browserSession"), true);
    }

    if (!m_authorization->begin(descriptor))
        failAuthorization(QStringLiteral("invalid_authorization"), sessionTr("The authorization request is invalid."));
}

void ActivityPageRequests::failAuthorization(const QString& code, const QString& message) {
    const auto cleared = clearAuthorizationState(true);
    if (!cleared.requestId.isEmpty())
        m_callbacks.publishError(code, message, cleared.requestId.toStdString());
}

void ActivityPageRequests::cancelAuthorization(ActivityAuthorization::CancelReason reason) {
    ++m_authorizationPolicyGeneration;
    if (m_authorization->active())
        m_authorization->cancel(reason);
    else if (!m_authorizationRequestId.isEmpty())
        failAuthorization(QStringLiteral("authorization_cancelled"), sessionTr("Authorization was cancelled."));
}

void ActivityPageRequests::cancelNavigation(ActivityAuthorization::CancelReason reason) {
    m_runtimePending.clear();
    cancelAuthorization(reason);
}

void ActivityPageRequests::requestRuntime(const QString& requestId, const QJsonObject& call, RuntimeReply reply) {
    const auto generation = m_callbacks.bridgeGeneration();
    const auto navigation = m_callbacks.navigation();
    if (!m_callbacks.hasBridge() || !m_callbacks.bridgeCurrent(generation) || navigation.isEmpty())
        return;
    if (m_service.participation() != activity::ActivityService::Participation::Participant)
        return m_callbacks.publishError(QStringLiteral("runtime_not_participating"),
                                        sessionTr("Join the activity before using its runtime."),
                                        requestId.toStdString());
    if (m_runtimePending.size() >= 32)
        return m_callbacks.publishError(QStringLiteral("runtime_busy"),
                                        sessionTr("The activity runtime has too many pending requests."),
                                        requestId.toStdString());

    const auto context = runtimeContext();
    const auto contextId = context.value(QStringLiteral("contextId")).toString();
    if (!m_runtimeContextId.isEmpty() && m_runtimeContextId != contextId)
        stopRuntime();
    m_runtimeContextId = contextId;
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_runtimePending.insert(id, RuntimePending{requestId, navigation, generation, reply});
    m_runtime->request(id, call, context);
}

void ActivityPageRequests::stopRuntime() {
    m_runtimePending.clear();
    m_runtimeContextId.clear();
    m_runtime->stop();
}
