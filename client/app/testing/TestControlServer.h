#pragma once

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTcpServer>
#include <expected>
#include <functional>
#include <optional>

class Application;
class AudioEngine;
class QQuickWindow;
class QTcpSocket;
class UiResponsivenessMonitor;

class TestControlServer final : public QObject {
    Q_OBJECT
public:
    explicit TestControlServer(Application* application, QQuickWindow* window = nullptr, QObject* parent = nullptr);
    ~TestControlServer() override;

    [[nodiscard]] static std::optional<quint16> parsePort(const QString& text);

    std::expected<quint16, QString> start(quint16 port, const QString& token = {});
    void stop();

    void setWindow(QQuickWindow* window);
    void setUiMonitor(UiResponsivenessMonitor* monitor);
    void setCaptureRefreshRunnerForTest(std::function<void()> runner);

    [[nodiscard]] bool isListening() const;
    [[nodiscard]] quint16 serverPort() const;
    [[nodiscard]] QHostAddress serverAddress() const;
    [[nodiscard]] int pendingAsyncCount() const;

signals:
    void stopped();

private:
    struct HttpRequest {
        QByteArray method;
        QString path;
        QHash<QString, QString> query;
        QHash<QByteArray, QByteArray> headers;
        QByteArray body;
    };

    struct Connection {
        QByteArray buffer;
        qsizetype headerEnd = -1;
        qsizetype contentLength = 0;
        bool headersParsed = false;
        bool handled = false;
    };

    void onNewConnection();
    void onSocketReadyRead(QTcpSocket* socket);
    void onSocketDisconnected(QTcpSocket* socket);

    void dispatch(QTcpSocket* socket, const HttpRequest& request);
    [[nodiscard]] bool authorize(const HttpRequest& request) const;
    [[nodiscard]] QQuickWindow* targetWindow() const;
    [[nodiscard]] AudioEngine* audioEngine() const;

    void handleHealth(QTcpSocket* socket) const;
    void handleState(QTcpSocket* socket) const;
    void handleUiTree(QTcpSocket* socket, const HttpRequest& request) const;
    void handleUiClick(QTcpSocket* socket, const QJsonObject& body) const;
    void handleUiType(QTcpSocket* socket, const QJsonObject& body) const;
    void handleUiScreenshot(QTcpSocket* socket) const;
    void handleStatsMedia(QTcpSocket* socket) const;
    void handleStatsUi(QTcpSocket* socket) const;
    void handleStatsUiReset(QTcpSocket* socket) const;

    void handleLogin(QTcpSocket* socket, const QJsonObject& body) const;
    void handleLogout(QTcpSocket* socket) const;
    void handleSelectServer(QTcpSocket* socket, const QJsonObject& body) const;
    void handleCreateServer(QTcpSocket* socket, const QJsonObject& body) const;
    void handleJoinVoice(QTcpSocket* socket, const QJsonObject& body) const;
    void handleLeaveVoice(QTcpSocket* socket) const;
    void handleSetVoice(QTcpSocket* socket, const QJsonObject& body) const;
    void handlePlaySoundboard(QTcpSocket* socket, const QJsonObject& body) const;
    void handleStartStream(QTcpSocket* socket, const QJsonObject& body);
    void handleStopStream(QTcpSocket* socket) const;
    void handleWatchStream(QTcpSocket* socket, const QJsonObject& body) const;
    void handleSetCamera(QTcpSocket* socket, const QJsonObject& body) const;
    void handleSendMessage(QTcpSocket* socket, const QJsonObject& body);
    void handleEditMessage(QTcpSocket* socket, const QJsonObject& body) const;
    void handleDeleteMessage(QTcpSocket* socket, const QJsonObject& body) const;
    void handleCreateInvite(QTcpSocket* socket, const QJsonObject& body) const;
    void handleJoinInvite(QTcpSocket* socket, const QJsonObject& body) const;
    void handleOpenSpace(QTcpSocket* socket, const QJsonObject& body) const;
    void handleSpaceMove(QTcpSocket* socket, const QJsonObject& body) const;
    void handleOpenActivity(QTcpSocket* socket, const QJsonObject& body) const;
    void handleSetAppearance(QTcpSocket* socket, const QJsonObject& body) const;

    void finishStartStream(QPointer<QTcpSocket> socket,
                           const QString& source,
                           int width,
                           int height,
                           int fps,
                           bool audio,
                           const QString& audioTargetId) const;

    static void sendJson(QTcpSocket* socket, int statusCode, const QJsonObject& payload);
    static void sendError(QTcpSocket* socket, int statusCode, const QString& code, const QString& detail = {});
    static void sendResponse(QTcpSocket* socket, int statusCode, const QByteArray& contentType, const QByteArray& body);

    QTcpServer m_server;
    QPointer<Application> m_application;
    QPointer<QQuickWindow> m_window;
    QPointer<UiResponsivenessMonitor> m_uiMonitor;
    QByteArray m_token;
    QHash<QTcpSocket*, Connection> m_connections;
    std::function<void()> m_captureRefreshRunner;
    quint64 m_generation = 0;
    int m_pendingAsync = 0;
};
