#include "activities/ActivityBrowserPolicy.h"

#include "config.hpp"
#include "media/media_config.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace {
    QString videoSelectionSource() {
        return QStringLiteral(R"JS((() => {
            for (const video of document.querySelectorAll('video')) {
                if (video.seeking || video.readyState < 2 || !(video.videoWidth > 0) || !(video.videoHeight > 0))
                    continue;
                if (typeof video.checkVisibility === 'function' && !video.checkVisibility({
                    opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true}))
                    continue;
                const bounds = video.getBoundingClientRect();
                const style = getComputedStyle(video);
                if (bounds.width > 0 && bounds.height > 0 && bounds.x + bounds.width > 0
                    && bounds.y + bounds.height > 0 && bounds.x < innerWidth && bounds.y < innerHeight
                    && style.display !== 'none' && style.visibility !== 'hidden'
                    && style.visibility !== 'collapse' && Number(style.opacity) > 0)
                    return {video, bounds, style};
            }
            return null;
        })())JS");
    }

    QString jpegCaptureSource(int maxWidth, int maxHeight, int quality) {
        return QStringLiteral(R"JS((() => {
            if (!video || video.dataset.driscordPreview === 'unavailable') return '';
            const scale = Math.min(1, %1 / video.videoWidth, %2 / video.videoHeight);
            const canvas = globalThis.driscordPreviewCanvas
                || (globalThis.driscordPreviewCanvas = document.createElement('canvas'));
            canvas.width = Math.max(1, Math.floor(video.videoWidth * scale));
            canvas.height = Math.max(1, Math.floor(video.videoHeight * scale));
            try {
                canvas.getContext('2d').drawImage(video, 0, 0, canvas.width, canvas.height);
                return canvas.toDataURL('image/jpeg', %3);
            } catch (_) { return ''; }
        })())JS")
            .arg(maxWidth)
            .arg(maxHeight)
            .arg(quality / 100.0);
    }

    QUrl originOf(const QUrl& url) {
        QUrl origin;
        origin.setScheme(url.scheme());
        origin.setHost(url.host());
        const auto port = url.port();
        const bool defaultPort = (url.scheme() == QLatin1StringView("https") && port == 443) ||
                                 (url.scheme() == QLatin1StringView("http") && port == 80);
        origin.setPort(defaultPort ? -1 : port);
        return origin;
    }

    bool cleanUrl(const QUrl& url) {
        return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasQuery() &&
               !url.hasFragment();
    }

    bool loopback(const QString& host) {
        return host == QLatin1StringView("127.0.0.1") || host == QLatin1StringView("::1") ||
               host == QLatin1StringView("localhost");
    }
} // namespace

bool trustedActivityLaunch(const handlers::ActivityLaunch& launch, const QUrl& apiOrigin, bool allowLocal) {
    const QUrl url(QString::fromStdString(launch.url), QUrl::StrictMode);
    const QUrl origin(QString::fromStdString(launch.origin), QUrl::StrictMode);
    if (launch.activity_id.empty() || launch.app_id.empty() ||
        launch.sdk_version != driscord::activity_config::kSdkVersion || !cleanUrl(url) || !cleanUrl(origin) ||
        origin.hasQuery() || !origin.path().remove(QLatin1Char('/')).isEmpty() || originOf(url) != originOf(origin) ||
        QString::fromStdString(launch.origin) != originOf(url).toString(QUrl::FullyEncoded))
        return false;
#ifdef Q_OS_WASM
    const auto allowed = QStringLiteral(DRISCORD_WEB_ACTIVITY_ORIGINS).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (!allowed.contains(origin.toString(QUrl::FullyEncoded)) || originOf(url) == originOf(apiOrigin))
        return false;
#endif
    if (url.scheme() == QLatin1StringView("https"))
        return true;
#ifdef Q_OS_WASM
    // Both origins must be the same loopback host, and the Activity port must
    // have matched the build's explicit frame-src allowlist above.
    return allowLocal && url.scheme() == QLatin1StringView("http") && loopback(url.host()) &&
           apiOrigin.scheme() == QLatin1StringView("http") && url.host() == apiOrigin.host();
#else
    return allowLocal && url.scheme() == QLatin1StringView("http") && loopback(url.host()) &&
           apiOrigin.scheme() == QLatin1StringView("http") && loopback(apiOrigin.host()) &&
           originOf(url) == originOf(apiOrigin);
#endif
}

bool activityNavigationAllowed(const QUrl& target, const handlers::ActivityLaunch& launch, bool mainFrame) {
    if (!target.isValid() || !target.userInfo().isEmpty())
        return false;
    const QUrl registered(QString::fromStdString(launch.url), QUrl::StrictMode);
    if (mainFrame)
        return target == registered;
    if (target == QUrl(QStringLiteral("about:blank")))
        return true;
    return target.scheme() == QLatin1StringView("https") ||
           (registered.scheme() == QLatin1StringView("http") && originOf(target) == originOf(registered));
}

bool activityFullscreenAllowed(const QUrl& origin, const handlers::ActivityLaunch& launch) {
    return cleanUrl(origin) && origin.path().remove(QLatin1Char('/')).isEmpty() &&
           originOf(origin) == QUrl(QString::fromStdString(launch.origin), QUrl::StrictMode);
}

bool activityFullscreenResponseAllowed(const QString& permissionsPolicy) {
    qsizetype first = 0;
    qsizetype last = permissionsPolicy.size();
    while (first < last &&
           (permissionsPolicy.at(first) == QLatin1Char(' ') || permissionsPolicy.at(first) == QLatin1Char('\t')))
        ++first;
    while (last > first &&
           (permissionsPolicy.at(last - 1) == QLatin1Char(' ') || permissionsPolicy.at(last - 1) == QLatin1Char('\t')))
        --last;
    return permissionsPolicy.mid(first, last - first) == QLatin1StringView("fullscreen=(self)");
}

QString activityParticipantAvatar(const QString& avatar, handlers::UserId userId, const QUrl& apiOrigin) {
    const QUrl url(avatar, QUrl::StrictMode);
    if (!url.isValid() || !url.userInfo().isEmpty() || url.hasFragment() || userId.value <= 0 ||
        (url.scheme() != QLatin1StringView("http") && url.scheme() != QLatin1StringView("https")) ||
        originOf(url) != originOf(apiOrigin))
        return {};
    auto base = apiOrigin.path();
    if (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    const auto path = base + QStringLiteral("/users/%1/avatar").arg(userId.value);
    if (url.path() == path) {
        static const QRegularExpression version(QStringLiteral("^v=[0-9]+$"));
        if (url.hasQuery() && !version.match(url.query(QUrl::FullyEncoded)).hasMatch())
            return {};
    } else {
        static const QRegularExpression revision(QStringLiteral("^[0-9a-f]{64}$"));
        if (!url.path().startsWith(path + QLatin1Char('/')) || url.hasQuery() ||
            !revision.match(url.path().mid(path.size() + 1)).hasMatch())
            return {};
    }
    return url.toString(QUrl::FullyEncoded);
}

QString activityIconUrl(const QString& icon, const QUrl& apiOrigin) {
    if (icon.isEmpty())
        return {};
    const QUrl source(icon, QUrl::StrictMode);
    if (!source.isValid())
        return {};
    const auto url = apiOrigin.resolved(source);
    if (!url.isValid() || !url.userInfo().isEmpty() || url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) ||
        (url.scheme() != QLatin1StringView("https") && url.scheme() != QLatin1StringView("http")) ||
        originOf(url) != originOf(apiOrigin))
        return {};
    return url.toString(QUrl::FullyEncoded);
}

QString activityDiagnosticText(QString value) {
    value = value.left(driscord::activity_config::kDiagnosticInputCharacters);
    static const QRegularExpression bearer(QStringLiteral("\\bBearer\\s+[^\\s,;\\\"']+"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression jwt(QStringLiteral("\\beyJ[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+){0,2}"));
    static const QRegularExpression secret(
        QStringLiteral(
            R"(((?:access[_-]?token|refresh[_-]?token|authorization|password)["']?\s*[:=]\s*)(?:"[^"]*(?:"|$)|'[^']*(?:'|$)|[^\s,;]+))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression urls(QStringLiteral("(?:https?|wss?)://[^\\s\\\"'<>]+"));
    value.replace(bearer, QStringLiteral("Bearer [redacted]"));
    value.replace(jwt, QStringLiteral("[redacted]"));
    value.replace(secret, QStringLiteral("\\1[redacted]"));
    auto matches = urls.globalMatch(value);
    QList<QRegularExpressionMatch> found;
    while (matches.hasNext()) found.append(matches.next());
    for (auto at = found.crbegin(); at != found.crend(); ++at) {
        QUrl url(at->captured(), QUrl::StrictMode);
        if (!url.isValid()) {
            value.replace(at->capturedStart(), at->capturedLength(), QStringLiteral("[url]"));
            continue;
        }
        url.setUserInfo(QString{});
        url.setQuery(QString{});
        url.setFragment(QString{});
        value.replace(at->capturedStart(), at->capturedLength(), url.toString(QUrl::FullyEncoded));
    }
    for (auto& character : value) {
        if (!character.isPrint())
            character = QLatin1Char(' ');
    }
    return value.left(driscord::activity_config::kDiagnosticCharacters);
}

QString activityPreviewCaptureSource(int maxWidth, int maxHeight, int quality) {
    return QStringLiteral(R"JS((() => {
        const player = %1;
        const video = player ? player.video : null;
        return %2;
    })())JS")
        .arg(videoSelectionSource(), jpegCaptureSource(maxWidth, maxHeight, quality));
}

QString
activityCefMediaCaptureSource(const QString& navigation, const QString& request, qint64 revision, bool previewWanted) {
    using namespace driscord::media;
    const auto envelope = QJsonDocument(QJsonObject{{QStringLiteral("kind"), QStringLiteral("media-frame")},
                                                    {QStringLiteral("navigation"), navigation},
                                                    {QStringLiteral("request"), request},
                                                    {QStringLiteral("revision"), QString::number(revision)}})
                              .toJson(QJsonDocument::Compact);
    return QStringLiteral(R"JS((() => {
        if (window !== window.top || typeof window.cefQuery !== 'function') return;
        const result = %1;
        result.rect = [0, 0, 0, 0];
        result.viewport = [innerWidth, innerHeight];
        const player = %3;
        const video = player ? player.video : null;
        if (player) {
            const {bounds, style} = player;
            let width = bounds.width, height = bounds.height;
            if (style.objectFit === 'contain' || style.objectFit === 'scale-down') {
                const scale = Math.min(style.objectFit === 'scale-down' ? 1 : Infinity,
                                       bounds.width / video.videoWidth, bounds.height / video.videoHeight);
                width = video.videoWidth * scale;
                height = video.videoHeight * scale;
            }
            result.rect = [bounds.x + (bounds.width - width) / 2,
                           bounds.y + (bounds.height - height) / 2, width, height];
        }
        result.image = %2;
        window.cefQuery({request: JSON.stringify(result), onSuccess() {}, onFailure() {}});
    })())JS")
        .arg(QString::fromUtf8(envelope),
             previewWanted
                 ? jpegCaptureSource(kRemotePreviewMaxWidth, kRemotePreviewMaxHeight, kRemotePreviewJpegQuality)
                 : QStringLiteral("''"),
             videoSelectionSource());
}
