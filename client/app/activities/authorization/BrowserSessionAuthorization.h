#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <functional>

// Cookies enter from the authorization browser's isolated CEF context only.
// They never pass through the Qt meta-object system or JavaScript bridge.
class BrowserSessionAuthorization final : public QObject {
public:
    using Completion = std::function<void(QJsonArray, QString)>;

    explicit BrowserSessionAuthorization(QObject* parent);
    bool begin(const QJsonObject& descriptor, Completion completion);
    void acceptCookies(const QJsonArray& cookies);
    void cancel();
    QUrl cookieUrl() const;
    static bool supported();

private:
    friend class BrowserSessionAuthorizationTest;
    enum class Phase
    {
        Idle,
        Open,
        Completing,
    };

    void poll();
    QJsonArray selectedCookies(const QJsonArray& input) const;
    void finish(QJsonArray cookies, const QString& error);

    QSet<QString> m_domains;
    QSet<QString> m_names;
    QSet<QString> m_requiredNames;
    QString m_path;
    bool m_requireSecure = true;
    QUrl m_cookieUrl;
    QTimer m_timeout{this};
    Completion m_completion;
    qint64 m_deadline = 0;
    Phase m_phase = Phase::Idle;
    quint64 m_generation = 0;
};
