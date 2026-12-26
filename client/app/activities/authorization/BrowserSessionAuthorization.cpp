#include "activities/authorization/BrowserSessionAuthorization.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
    constexpr qint64 kLifetimeMs = 15 * 60 * 1000;
    constexpr qsizetype kGrantBytes = 32 * 1024;

    bool secureAddress(const QUrl& url) {
        return url.isValid() && url.scheme() == QLatin1StringView("https") && !url.host().isEmpty() &&
               url.userInfo().isEmpty() && !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) &&
               url.toEncoded().size() <= 8192;
    }

    bool readNames(const QJsonValue& value, QSet<QString>& names) {
        if (!value.isArray() || value.toArray().isEmpty() || value.toArray().size() > 32)
            return false;
        static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9_!#$%&'*+.^|~-]{1,128}\\z"));
        for (const auto& item : value.toArray()) {
            if (!item.isString() || !pattern.match(item.toString()).hasMatch() || names.contains(item.toString()))
                return false;
            names.insert(item.toString());
        }
        return true;
    }
} // namespace

BrowserSessionAuthorization::BrowserSessionAuthorization(QObject* parent)
    : QObject(parent) {
    m_timeout.setInterval(250);
    connect(&m_timeout, &QTimer::timeout, this, &BrowserSessionAuthorization::poll);
}

bool BrowserSessionAuthorization::supported() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS) || (defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID))
    return true;
#else
    return false;
#endif
}

bool BrowserSessionAuthorization::begin(const QJsonObject& descriptor, Completion completion) {
    if (m_phase != Phase::Idle || !completion || descriptor.value(QStringLiteral("version")) != QJsonValue(1) ||
        descriptor.value(QStringLiteral("mode")).toString() != QLatin1StringView("browser_session") ||
        QJsonDocument(descriptor).toJson(QJsonDocument::Compact).size() > kGrantBytes)
        return false;
    const auto expiry = descriptor.value(QStringLiteral("expires_at_ms"));
    const auto serverNow = descriptor.value(QStringLiteral("server_now_ms"));
    if (!expiry.isDouble() || !serverNow.isDouble() || serverNow.toInteger() <= 0 ||
        expiry.toInteger() <= serverNow.toInteger())
        return false;
    const auto policy = descriptor.value(QStringLiteral("cookiePolicy")).toObject();
    const QUrl cookieUrl(policy.value(QStringLiteral("url")).toString(), QUrl::StrictMode);
    if (!secureAddress(cookieUrl) || !policy.value(QStringLiteral("requireSecure")).isBool())
        return false;
    QSet<QString> names;
    QSet<QString> required;
    if (!readNames(policy.value(QStringLiteral("names")), names) ||
        !readNames(policy.value(QStringLiteral("requiredNames")), required))
        return false;
    for (const auto& name : required) {
        if (!names.contains(name))
            return false;
    }
    const auto domainsValue = policy.value(QStringLiteral("domains"));
    if (!domainsValue.isArray() || domainsValue.toArray().isEmpty() || domainsValue.toArray().size() > 16)
        return false;
    QSet<QString> domains;
    for (const auto& value : domainsValue.toArray()) {
        if (!value.isString())
            return false;
        const auto domain = value.toString();
        const auto host = domain.startsWith(QLatin1Char('.')) ? domain.mid(1) : domain;
        const QUrl address(QStringLiteral("https://") + host, QUrl::StrictMode);
        if (host.isEmpty() || host.size() > 253 || domain != domain.toLower() || !secureAddress(address) ||
            address.host() != host || !address.path().isEmpty() || address.hasQuery() || address.hasFragment() ||
            address.port(-1) != -1 || domains.contains(domain) ||
            (cookieUrl.host() != host && !cookieUrl.host().endsWith(QLatin1Char('.') + host)))
            return false;
        domains.insert(domain);
    }
    const auto pathValue = policy.value(QStringLiteral("path"));
    const auto path = pathValue.toString();
    if (!pathValue.isString() || !path.startsWith(QLatin1Char('/')) || path.size() > 1024 || path.contains(QChar::Null))
        return false;
    m_domains = std::move(domains);
    m_names = std::move(names);
    m_requiredNames = std::move(required);
    m_path = path;
    m_requireSecure = policy.value(QStringLiteral("requireSecure")).toBool();
    m_cookieUrl = cookieUrl;
    m_completion = std::move(completion);
    const auto lifetime = std::min(expiry.toInteger() - serverNow.toInteger(), kLifetimeMs);
    m_deadline = QDateTime::currentMSecsSinceEpoch() + lifetime;
    ++m_generation;
    m_phase = Phase::Open;
    m_timeout.start();
    return true;
}

QJsonArray BrowserSessionAuthorization::selectedCookies(const QJsonArray& input) const {
    QJsonArray selected;
    QSet<QString> names;
    for (const auto& value : input) {
        if (!value.isObject())
            return {};
        const auto item = value.toObject();
        const auto name = item.value(QStringLiteral("name")).toString();
        const auto domain = item.value(QStringLiteral("domain")).toString();
        if (!m_names.contains(name) || !m_domains.contains(domain))
            continue;
        if (names.contains(name))
            return {};
        const auto secret = item.value(QStringLiteral("value")).toString();
        const auto expires = item.value(QStringLiteral("expires"));
        if (!item.value(QStringLiteral("value")).isString() || secret.isEmpty() || secret.size() > 8192 ||
            !std::ranges::all_of(
                secret,
                [](QChar c) { return c.unicode() >= 0x21 && c.unicode() <= 0x7e && c != QLatin1Char(';'); }) ||
            item.value(QStringLiteral("path")).toString() != m_path || !item.value(QStringLiteral("secure")).isBool() ||
            (m_requireSecure && item.value(QStringLiteral("secure")) != QJsonValue(true)) ||
            !item.value(QStringLiteral("httpOnly")).isBool() || !expires.isDouble() ||
            !std::isfinite(expires.toDouble()) ||
            (expires.toDouble() != -1 && expires.toDouble() <= QDateTime::currentSecsSinceEpoch())) {
            if (m_requiredNames.contains(name))
                return {};
            continue;
        }
        names.insert(name);
        selected.append(QJsonObject{{QStringLiteral("name"), name},
                                    {QStringLiteral("value"), secret},
                                    {QStringLiteral("domain"), domain},
                                    {QStringLiteral("path"), m_path},
                                    {QStringLiteral("expires"), expires},
                                    {QStringLiteral("secure"), item.value(QStringLiteral("secure"))},
                                    {QStringLiteral("httpOnly"), item.value(QStringLiteral("httpOnly"))}});
    }
    for (const auto& required : m_requiredNames) {
        if (!names.contains(required))
            return {};
    }
    if (selected.size() > 32 || QJsonDocument(selected).toJson(QJsonDocument::Compact).size() > kGrantBytes - 1024)
        return {};
    return selected;
}

QUrl BrowserSessionAuthorization::cookieUrl() const { return m_phase == Phase::Open ? m_cookieUrl : QUrl{}; }

void BrowserSessionAuthorization::acceptCookies(const QJsonArray& candidates) {
    if (m_phase != Phase::Open)
        return;
    if (QDateTime::currentMSecsSinceEpoch() >= m_deadline)
        return finish({}, QStringLiteral("authorization_timeout"));
    auto cookies = selectedCookies(candidates);
    if (cookies.isEmpty())
        return;
    m_phase = Phase::Completing;
    m_timeout.stop();
    const auto generation = m_generation;
    QTimer::singleShot(0, this, [this, generation, cookies = std::move(cookies)]() mutable {
        if (m_generation == generation && m_phase == Phase::Completing)
            finish(std::move(cookies), {});
    });
}

void BrowserSessionAuthorization::cancel() {
    if (m_phase != Phase::Idle)
        finish({}, QStringLiteral("authorization_cancelled"));
}

void BrowserSessionAuthorization::poll() {
    if (m_phase == Phase::Open && QDateTime::currentMSecsSinceEpoch() >= m_deadline)
        finish({}, QStringLiteral("authorization_timeout"));
}

void BrowserSessionAuthorization::finish(QJsonArray cookies, const QString& error) {
    if (m_phase == Phase::Idle)
        return;
    ++m_generation;
    m_phase = Phase::Idle;
    m_timeout.stop();
    m_domains.clear();
    m_names.clear();
    m_requiredNames.clear();
    m_path.clear();
    m_cookieUrl.clear();
    auto completion = std::exchange(m_completion, {});
    if (completion)
        completion(std::move(cookies), error);
}
