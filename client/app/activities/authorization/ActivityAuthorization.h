#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class BrowserSessionAuthorization;

class ActivityAuthorization final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Activities own their authorization browser")
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QUrl startUrl READ startUrl NOTIFY activeChanged)
    Q_PROPERTY(bool externalBrowser READ externalBrowser NOTIFY activeChanged)
public:
    enum class CancelReason
    {
        UserCancelled,
        WindowClosed,
        OwnerHidden,
        OwnerUnavailable,
        ViewChanged,
        BridgeChanged,
        NavigationChanged,
        HostHidden,
        HostDestroyed,
        Shutdown,
    };
    Q_ENUM(CancelReason)

    explicit ActivityAuthorization(QObject* parent);

    bool begin(const QJsonObject& descriptor);
    bool active() const;
    QUrl startUrl() const;
    bool externalBrowser() const;
    // C++ only. Credentials are consumed by Activities' private API request.
    QJsonArray takeBrowserSessionCookies();
    QUrl browserSessionCookieUrl() const;
    quint64 browserSessionGeneration() const;
    void submitBrowserSessionCookies(quint64 generation, const QJsonArray& cookies);
    Q_INVOKABLE bool allowsNavigation(const QUrl& url) const;
    Q_INVOKABLE bool isCallback(const QUrl& url) const;
    Q_INVOKABLE QString displayHost(const QUrl& url) const;
    Q_INVOKABLE void complete(const QUrl& url);
    Q_INVOKABLE void cancel(CancelReason reason);

signals:
    void activeChanged();
    void finished(const QString& callbackUrl, const QString& errorCode);

private:
    enum class Phase
    {
        Idle,
        Open,
        Completing,
        BrowserSession,
    };

    bool matchesCallback(const QUrl& url) const;
    void reportCallbackShape(const QUrl& url) const;
    void finish(const QString& callbackUrl, const QString& errorCode);

    QUrl m_startUrl;
    QUrl m_redirectUri;
    QString m_state;
    QSet<QString> m_allowedOrigins;
    QSet<QString> m_completionParameters;
    QTimer m_timeout{this};
    BrowserSessionAuthorization* m_browser;
    QJsonArray m_browserCookies;
    Phase m_phase = Phase::Idle;
    quint64 m_generation = 0;
};
