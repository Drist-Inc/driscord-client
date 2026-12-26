#include "activities/authorization/ActivityAuthorization.h"

#include "activities/authorization/BrowserSessionAuthorization.h"

#include "utils/log.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrlQuery>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {
    constexpr qsizetype kUrlBytes = 32 * 1024;
    constexpr qsizetype kAllowedOrigins = 16;
    constexpr qsizetype kCompletionParameters = 16;

    bool secureAddress(const QUrl& url) {
        return url.isValid() && url.scheme() == QLatin1StringView("https") && !url.host().isEmpty() &&
               url.userInfo().isEmpty() && !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) &&
               url.toEncoded().size() <= kUrlBytes;
    }

    QString origin(const QUrl& url) {
        auto value = url.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
        value.setPort(url.port(443));
        return value.toString(QUrl::FullyEncoded);
    }

    bool sameCallbackAddress(const QUrl& url, const QUrl& redirect) {
        return secureAddress(url) && origin(url) == origin(redirect) &&
               url.path(QUrl::FullyEncoded) == redirect.path(QUrl::FullyEncoded);
    }

    bool fixedParametersMatch(const QUrlQuery& required, const QUrlQuery& actual) {
        for (const auto& item : required.queryItems(QUrl::FullyDecoded)) {
            if (actual.allQueryItemValues(item.first, QUrl::FullyDecoded) != QStringList{item.second})
                return false;
        }
        return true;
    }

    int parameterCount(const QUrlQuery& parameters, const QString& name) {
        return static_cast<int>(std::min(parameters.allQueryItemValues(name).size(), qsizetype{2}));
    }

    QString cancellationCode(ActivityAuthorization::CancelReason reason) {
        using Reason = ActivityAuthorization::CancelReason;
        switch (reason) {
            case Reason::UserCancelled:
                return QStringLiteral("authorization_cancelled");
            case Reason::WindowClosed:
                return QStringLiteral("authorization_window_closed");
            case Reason::OwnerHidden:
                return QStringLiteral("authorization_owner_hidden");
            case Reason::OwnerUnavailable:
                return QStringLiteral("authorization_owner_unavailable");
            case Reason::ViewChanged:
                return QStringLiteral("authorization_view_changed");
            case Reason::BridgeChanged:
                return QStringLiteral("authorization_bridge_changed");
            case Reason::NavigationChanged:
                return QStringLiteral("authorization_navigation_changed");
            case Reason::HostHidden:
                return QStringLiteral("authorization_host_hidden");
            case Reason::HostDestroyed:
                return QStringLiteral("authorization_host_destroyed");
            case Reason::Shutdown:
                return QStringLiteral("authorization_shutdown");
        }
        LOG_ERROR() << "Activity authorization: unknown cancellation reason " << static_cast<int>(reason);
        return QStringLiteral("authorization_cancel_unknown");
    }
} // namespace

ActivityAuthorization::ActivityAuthorization(QObject* parent)
    : QObject(parent)
    , m_browser(new BrowserSessionAuthorization(this)) {
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(std::chrono::minutes(15));
    connect(&m_timeout, &QTimer::timeout, this, [this] { finish({}, QStringLiteral("authorization_timeout")); });
}

bool ActivityAuthorization::begin(const QJsonObject& descriptor) {
    if (active())
        return false;
    m_browserCookies = {};
    const auto mode = descriptor.value(QStringLiteral("mode")).toString();
    if (mode == QLatin1StringView("browser_session")) {
        const QUrl start(descriptor.value(QStringLiteral("url")).toString(), QUrl::StrictMode);
        const QUrl cookieUrl(
            descriptor.value(QStringLiteral("cookiePolicy")).toObject().value(QStringLiteral("url")).toString(),
            QUrl::StrictMode);
        const auto origins = descriptor.value(QStringLiteral("allowedOrigins"));
        if (!secureAddress(start) || !secureAddress(cookieUrl) || !origins.isArray() || origins.toArray().isEmpty() ||
            origins.toArray().size() > kAllowedOrigins)
            return false;
        QSet<QString> allowed;
        for (const auto& item : origins.toArray()) {
            const QUrl address(item.toString(), QUrl::StrictMode);
            if (!item.isString() || !secureAddress(address) ||
                (!address.path().isEmpty() && address.path() != QLatin1StringView("/")) || address.hasQuery() ||
                address.hasFragment() || allowed.contains(origin(address)))
                return false;
            allowed.insert(origin(address));
        }
        if (!allowed.contains(origin(start)) || !allowed.contains(origin(cookieUrl)))
            return false;
        const auto generation = m_generation + 1;
        if (!m_browser->begin(descriptor, [this, generation](QJsonArray cookies, const QString& error) {
                if (m_phase != Phase::BrowserSession || m_generation != generation)
                    return;
                m_browserCookies = std::move(cookies);
                finish({}, error);
            }))
            return false;
        m_generation = generation;
        m_startUrl = start;
        m_allowedOrigins = std::move(allowed);
        m_phase = Phase::BrowserSession;
        emit activeChanged();
        return true;
    }
    if ((!mode.isEmpty() && mode != QLatin1StringView("oauth")) ||
        !descriptor.value(QStringLiteral("url")).isString() ||
        !descriptor.value(QStringLiteral("redirectUri")).isString() ||
        !descriptor.value(QStringLiteral("state")).isString())
        return false;
    const QUrl start(descriptor.value(QStringLiteral("url")).toString(), QUrl::StrictMode);
    const QUrl redirect(descriptor.value(QStringLiteral("redirectUri")).toString(), QUrl::StrictMode);
    const auto state = descriptor.value(QStringLiteral("state")).toString();
    if (!secureAddress(start) || !secureAddress(redirect) || state.size() < 16 || state.size() > 512 ||
        state.contains(QChar::Null))
        return false;

    QSet<QString> allowed{origin(start), origin(redirect)};
    const auto origins = descriptor.value(QStringLiteral("allowedOrigins"));
    if (!origins.isUndefined() && !origins.isArray())
        return false;
    if (origins.toArray().size() > kAllowedOrigins)
        return false;
    for (const auto& item : origins.toArray()) {
        if (!item.isString())
            return false;
        const QUrl address(item.toString(), QUrl::StrictMode);
        if (!secureAddress(address) || (address.path() != QString{} && address.path() != QLatin1StringView("/")) ||
            address.hasQuery() || address.hasFragment())
            return false;
        allowed.insert(origin(address));
    }
    if (allowed.size() > kAllowedOrigins)
        return false;
    QSet<QString> completionParameters;
    const auto parameters = descriptor.value(QStringLiteral("completionParameters"));
    if (!parameters.isUndefined()) {
        if (!parameters.isArray() || parameters.toArray().isEmpty() ||
            parameters.toArray().size() > kCompletionParameters)
            return false;
        static const QRegularExpression namePattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_.-]{0,127}\\z"));
        for (const auto& item : parameters.toArray()) {
            if (!item.isString())
                return false;
            const auto name = item.toString();
            if (!namePattern.match(name).hasMatch() || completionParameters.contains(name))
                return false;
            completionParameters.insert(name);
        }
    }
    m_startUrl = start;
    m_redirectUri = redirect;
    m_state = state;
    m_allowedOrigins = std::move(allowed);
    m_completionParameters = std::move(completionParameters);
    ++m_generation;
    m_phase = Phase::Open;
    m_timeout.start();
    emit activeChanged();
    return true;
}

bool ActivityAuthorization::active() const { return m_phase != Phase::Idle; }
QUrl ActivityAuthorization::startUrl() const { return m_startUrl; }
bool ActivityAuthorization::externalBrowser() const { return false; }
QJsonArray ActivityAuthorization::takeBrowserSessionCookies() { return std::exchange(m_browserCookies, {}); }
QUrl ActivityAuthorization::browserSessionCookieUrl() const {
    return m_phase == Phase::BrowserSession ? m_browser->cookieUrl() : QUrl{};
}
quint64 ActivityAuthorization::browserSessionGeneration() const {
    return m_phase == Phase::BrowserSession ? m_generation : 0;
}
void ActivityAuthorization::submitBrowserSessionCookies(quint64 generation, const QJsonArray& cookies) {
    if (m_phase == Phase::BrowserSession && m_generation == generation)
        m_browser->acceptCookies(cookies);
}

bool ActivityAuthorization::allowsNavigation(const QUrl& url) const {
    if ((m_phase != Phase::Open && m_phase != Phase::BrowserSession) || !secureAddress(url) ||
        !m_allowedOrigins.contains(origin(url)))
        return false;
    if (m_phase == Phase::BrowserSession)
        return true;
    return !sameCallbackAddress(url, m_redirectUri) || matchesCallback(url);
}

bool ActivityAuthorization::isCallback(const QUrl& url) const {
    reportCallbackShape(url);
    if (!matchesCallback(url))
        return false;
    if (m_completionParameters.isEmpty())
        return true;
    const QUrlQuery query(url);
    const QUrlQuery fragment(url.fragment(QUrl::FullyEncoded));
    for (const auto& name : m_completionParameters) {
        if (query.hasQueryItem(name) || fragment.hasQueryItem(name))
            return true;
    }
    return false;
}

void ActivityAuthorization::reportCallbackShape(const QUrl& url) const {
    if (m_phase != Phase::Open || !secureAddress(url) ||
        url.path(QUrl::FullyEncoded) != m_redirectUri.path(QUrl::FullyEncoded))
        return;
    const QUrlQuery query(url);
    const QUrlQuery fragment(url.fragment(QUrl::FullyEncoded));
    auto states = query.allQueryItemValues(QStringLiteral("state"), QUrl::FullyDecoded);
    states.append(fragment.allQueryItemValues(QStringLiteral("state"), QUrl::FullyDecoded));
    bool completionPresent = false;
    for (const auto& name : m_completionParameters) {
        if (query.hasQueryItem(name) || fragment.hasQueryItem(name)) {
            completionPresent = true;
            break;
        }
    }
    // Callback values are credentials. Log only fixed keys and bounded counts,
    // including rejected candidates that never reach private resource completion.
    const QJsonObject shape{
        {QStringLiteral("address_match"), sameCallbackAddress(url, m_redirectUri)},
        {QStringLiteral("state_match"), states == QStringList{m_state}},
        {QStringLiteral("fixed_parameters_match"),
         fixedParametersMatch(QUrlQuery(m_redirectUri), query) &&
             fixedParametersMatch(QUrlQuery(m_redirectUri.fragment(QUrl::FullyEncoded)), fragment)},
        {QStringLiteral("completion_filter_configured"), !m_completionParameters.isEmpty()},
        {QStringLiteral("completion_present"), completionPresent},
        {QStringLiteral("query_state_count"), parameterCount(query, QStringLiteral("state"))},
        {QStringLiteral("fragment_state_count"), parameterCount(fragment, QStringLiteral("state"))},
        {QStringLiteral("query_access_token_count"), parameterCount(query, QStringLiteral("access_token"))},
        {QStringLiteral("fragment_access_token_count"), parameterCount(fragment, QStringLiteral("access_token"))},
        {QStringLiteral("query_error_count"), parameterCount(query, QStringLiteral("error"))},
        {QStringLiteral("fragment_error_count"), parameterCount(fragment, QStringLiteral("error"))},
        {QStringLiteral("query_code_count"), parameterCount(query, QStringLiteral("code"))},
        {QStringLiteral("fragment_code_count"), parameterCount(fragment, QStringLiteral("code"))},
        {QStringLiteral("query_payload_count"), parameterCount(query, QStringLiteral("payload"))},
        {QStringLiteral("fragment_payload_count"), parameterCount(fragment, QStringLiteral("payload"))},
        {QStringLiteral("query_silent_token_count"), parameterCount(query, QStringLiteral("silent_token"))},
        {QStringLiteral("fragment_silent_token_count"), parameterCount(fragment, QStringLiteral("silent_token"))},
        {QStringLiteral("query_uuid_count"), parameterCount(query, QStringLiteral("uuid"))},
        {QStringLiteral("fragment_uuid_count"), parameterCount(fragment, QStringLiteral("uuid"))},
    };
    LOG_INFO() << "[activity authorization] callback_shape "
               << QJsonDocument(shape).toJson(QJsonDocument::Compact).toStdString();
}

bool ActivityAuthorization::matchesCallback(const QUrl& url) const {
    if (m_phase != Phase::Open || !sameCallbackAddress(url, m_redirectUri))
        return false;
    const QUrlQuery query(url);
    const QUrlQuery fragment(url.fragment(QUrl::FullyEncoded));
    auto states = query.allQueryItemValues(QStringLiteral("state"), QUrl::FullyDecoded);
    states.append(fragment.allQueryItemValues(QStringLiteral("state"), QUrl::FullyDecoded));
    return states == QStringList{m_state} && fixedParametersMatch(QUrlQuery(m_redirectUri), query) &&
           fixedParametersMatch(QUrlQuery(m_redirectUri.fragment(QUrl::FullyEncoded)), fragment);
}

QString ActivityAuthorization::displayHost(const QUrl& url) const {
    if (!secureAddress(url))
        return {};
    return url.host() + (url.port(443) == 443 ? QString{} : QLatin1Char(':') + QString::number(url.port()));
}

void ActivityAuthorization::complete(const QUrl& url) {
    if (!isCallback(url))
        return;
    m_timeout.stop();
    m_phase = Phase::Completing;
    const auto generation = m_generation;
    // CEF invokes complete from its navigation callback. Finishing in that
    // stack would let the Loader destroy the emitting browser.
    QTimer::singleShot(0, this, [this, generation, callbackUrl = url.toString(QUrl::FullyEncoded)] {
        if (m_phase == Phase::Completing && m_generation == generation)
            finish(callbackUrl, {});
    });
}

void ActivityAuthorization::cancel(CancelReason reason) {
    if (!active())
        return;
    const auto code = cancellationCode(reason);
    LOG_INFO() << "[activity authorization] cancelled reason=" << code.toStdString();
    if (m_phase == Phase::BrowserSession) {
        ++m_generation;
        m_browser->cancel();
    }
    m_browserCookies = {};
    finish({}, code);
}

void ActivityAuthorization::finish(const QString& callbackUrl, const QString& errorCode) {
    if (!active())
        return;
    m_timeout.stop();
    ++m_generation;
    m_phase = Phase::Idle;
    m_startUrl = QUrl{};
    m_redirectUri = QUrl{};
    m_state.clear();
    m_allowedOrigins.clear();
    m_completionParameters.clear();
    emit activeChanged();
    emit finished(callbackUrl, errorCode);
}
