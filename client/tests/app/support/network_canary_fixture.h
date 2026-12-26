#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QVariantList>
#include <QVariantMap>

class QNetworkAccessManager;
class QTcpSocket;

namespace test_support {

    class NetworkCanaryFixture final : public QObject {
        Q_OBJECT
        Q_PROPERTY(bool listening READ listening CONSTANT)
        Q_PROPERTY(QString baseUrl READ baseUrl CONSTANT)
        Q_PROPERTY(int requestCount READ requestCount NOTIFY requestCountChanged)

    public:
        explicit NetworkCanaryFixture(QObject* parent = nullptr);
        ~NetworkCanaryFixture() override;

        void setNetworkAccessManager(QNetworkAccessManager* manager);

        bool listening() const;
        QString baseUrl() const;
        int requestCount() const;

        Q_INVOKABLE QStringList requestedPaths() const;
        Q_INVOKABLE QVariantList requests() const;
        Q_INVOKABLE void reset();
        Q_INVOKABLE bool waitForRequests(int expectedCount, int timeoutMs = 3000);
        Q_INVOKABLE bool flushNetworkBarrier(int timeoutMs = 3000);

    signals:
        void requestCountChanged();
        void requestReceived(const QString& path);

    private:
        struct SocketState {
            QByteArray buffer;
            bool handled = false;
        };

        void acceptConnections();
        void closeSockets();
        void handleSocketData(QTcpSocket* socket);
        void handleSocketDisconnected(QTcpSocket* socket);
        void processRequest(QTcpSocket* socket,
                            const QByteArray& method,
                            const QByteArray& path,
                            const QVariantMap& headers);
        void writePngResponse(QTcpSocket* socket) const;

        QTcpServer server_;
        QPointer<QNetworkAccessManager> networkAccessManager_;
        QHash<QTcpSocket*, SocketState> sockets_;
        QVariantList requests_;
        int barrierSequence_ = 0;
    };

} // namespace test_support
