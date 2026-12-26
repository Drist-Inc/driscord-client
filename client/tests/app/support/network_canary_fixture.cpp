#include "support/network_canary_fixture.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cstdint>

namespace test_support {

    namespace {

        constexpr std::array<std::uint8_t, 68> kOneByOneTransparentPng = {
            0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00,
            0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00,
            0x00, 0x00, 0x0b, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x60, 0x00, 0x02, 0x00, 0x00, 0x05, 0x00,
            0x01, 0x7a, 0x5e, 0xab, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
        };

        constexpr QByteArrayView kBarrierPrefix = "/__canary_barrier__/";
        constexpr qsizetype kMaxHeaderBytes = 64 * 1024;

    } // namespace

    NetworkCanaryFixture::NetworkCanaryFixture(QObject* parent)
        : QObject(parent) {
        server_.listen(QHostAddress::LocalHost, 0);
        connect(&server_, &QTcpServer::newConnection, this, &NetworkCanaryFixture::acceptConnections);
    }

    NetworkCanaryFixture::~NetworkCanaryFixture() {
        server_.close();
        closeSockets();
    }

    void NetworkCanaryFixture::setNetworkAccessManager(QNetworkAccessManager* manager) {
        networkAccessManager_ = manager;
    }

    bool NetworkCanaryFixture::listening() const { return server_.isListening(); }

    QString NetworkCanaryFixture::baseUrl() const {
        if (!server_.isListening())
            return {};
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }

    int NetworkCanaryFixture::requestCount() const { return static_cast<int>(requests_.size()); }

    QStringList NetworkCanaryFixture::requestedPaths() const {
        QStringList paths;
        paths.reserve(requests_.size());
        for (const QVariant& entry : requests_) paths.append(entry.toMap().value(QStringLiteral("path")).toString());
        return paths;
    }

    QVariantList NetworkCanaryFixture::requests() const { return requests_; }

    void NetworkCanaryFixture::reset() {
        closeSockets();

        const bool hadRequests = !requests_.isEmpty();
        requests_.clear();
        if (hadRequests)
            emit requestCountChanged();
    }

    bool NetworkCanaryFixture::waitForRequests(int expectedCount, int timeoutMs) {
        if (requestCount() >= expectedCount)
            return true;
        if (timeoutMs <= 0)
            return false;

        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);

        const auto conn = connect(this, &NetworkCanaryFixture::requestCountChanged, &loop, [&] {
            if (requestCount() >= expectedCount)
                loop.quit();
        });
        connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

        timer.start(timeoutMs);
        loop.exec();
        disconnect(conn);
        return requestCount() >= expectedCount;
    }

    bool NetworkCanaryFixture::flushNetworkBarrier(int timeoutMs) {
        if (!listening() || timeoutMs <= 0)
            return false;

        QDeadlineTimer deadline(timeoutMs);
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents(QEventLoop::AllEvents,
                                        static_cast<int>(std::min<qint64>(deadline.remainingTime(), 50)));

        QNetworkAccessManager fallbackManager;
        QNetworkAccessManager* manager = networkAccessManager_ ? networkAccessManager_.data() : &fallbackManager;

        QNetworkRequest request(
            QUrl(QStringLiteral("%1/__canary_barrier__/%2").arg(baseUrl()).arg(++barrierSequence_)));
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("driscord-network-canary-barrier"));

        QPointer<QNetworkReply> reply = manager->get(request);
        if (!reply)
            return false;

        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        bool timedOut = false;

        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        connect(&timer, &QTimer::timeout, &loop, [&] {
            timedOut = true;
            loop.quit();
        });

        const qint64 remainingForReply = deadline.remainingTime();
        if (remainingForReply <= 0) {
            reply->abort();
            reply->deleteLater();
            return false;
        }
        timer.start(static_cast<int>(remainingForReply));
        loop.exec();

        const bool ok = !timedOut && reply && reply->error() == QNetworkReply::NoError;
        if (reply) {
            if (!reply->isFinished())
                reply->abort();
            reply->deleteLater();
        }

        QCoreApplication::sendPostedEvents();
        const qint64 postRemaining = deadline.remainingTime();
        if (postRemaining > 0) {
            QCoreApplication::processEvents(QEventLoop::AllEvents,
                                            static_cast<int>(std::min<qint64>(postRemaining, 50)));
        }

        const auto hasUnhandledSocket = [this] {
            return std::ranges::any_of(sockets_, [](const SocketState& state) { return !state.handled; });
        };
        const qint64 drainRemaining = deadline.remainingTime();
        if (hasUnhandledSocket() && drainRemaining > 0) {
            QEventLoop drainLoop;
            QTimer drainTimer;
            drainTimer.setSingleShot(true);
            const auto checkDone = [&] {
                if (!hasUnhandledSocket())
                    drainLoop.quit();
            };
            const auto reqConn = connect(this, &NetworkCanaryFixture::requestCountChanged, &drainLoop, checkDone);
            connect(&drainTimer, &QTimer::timeout, &drainLoop, &QEventLoop::quit);
            drainTimer.start(static_cast<int>(std::min<qint64>(drainRemaining, 200)));
            drainLoop.exec();
            disconnect(reqConn);
        }
        return ok;
    }

    void NetworkCanaryFixture::closeSockets() {
        const auto activeSockets = sockets_.keys();
        sockets_.clear();
        for (QTcpSocket* socket : activeSockets) {
            if (socket) {
                socket->disconnect(this);
                socket->abort();
                socket->deleteLater();
            }
        }
    }

    void NetworkCanaryFixture::acceptConnections() {
        while (QTcpSocket* socket = server_.nextPendingConnection()) {
            socket->setParent(this);
            sockets_.insert(socket, SocketState{});
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { handleSocketData(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] { handleSocketDisconnected(socket); });
        }
    }

    void NetworkCanaryFixture::handleSocketData(QTcpSocket* socket) {
        const auto it = sockets_.find(socket);
        if (it == sockets_.end() || it->handled)
            return;

        it->buffer.append(socket->readAll());
        const qsizetype headerEnd = it->buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            if (it->buffer.size() <= kMaxHeaderBytes)
                return;
        }

        const QByteArray head = headerEnd >= 0 ? it->buffer.left(headerEnd) : it->buffer.left(kMaxHeaderBytes);
        const QList<QByteArray> lines = head.split('\n');
        const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
        const QByteArray method = requestLine.value(0);
        const QByteArray path = requestLine.value(1);

        QVariantMap headers;
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon > 0) {
                headers.insert(QString::fromLatin1(line.left(colon).trimmed().toLower()),
                               QString::fromLatin1(line.mid(colon + 1).trimmed()));
            }
        }

        it->handled = true;
        processRequest(socket, method, path, headers);
    }

    void NetworkCanaryFixture::handleSocketDisconnected(QTcpSocket* socket) {
        const auto it = sockets_.find(socket);
        if (it != sockets_.end()) {
            if (!it->handled && !it->buffer.isEmpty()) {
                const QList<QByteArray> requestLine = it->buffer.split('\n').value(0).trimmed().split(' ');
                const QByteArray method = requestLine.value(0);
                const QByteArray path = requestLine.value(1);
                if (!path.startsWith(kBarrierPrefix)) {
                    QVariantMap record;
                    record.insert(QStringLiteral("method"), QString::fromLatin1(method));
                    record.insert(QStringLiteral("path"),
                                  path.isEmpty() ? QStringLiteral("<malformed>") : QString::fromUtf8(path));
                    record.insert(QStringLiteral("headers"), QVariantMap{});
                    requests_.append(record);
                    emit requestReceived(record.value(QStringLiteral("path")).toString());
                    emit requestCountChanged();
                }
            }
            sockets_.erase(it);
        }
        socket->deleteLater();
    }

    void NetworkCanaryFixture::processRequest(QTcpSocket* socket,
                                              const QByteArray& method,
                                              const QByteArray& path,
                                              const QVariantMap& headers) {
        if (!path.startsWith(kBarrierPrefix)) {
            QVariantMap record;
            record.insert(QStringLiteral("method"), QString::fromLatin1(method));
            record.insert(QStringLiteral("path"), QString::fromUtf8(path));
            record.insert(QStringLiteral("headers"), headers);
            requests_.append(record);
            emit requestReceived(QString::fromUtf8(path));
            emit requestCountChanged();
        }

        writePngResponse(socket);
    }

    void NetworkCanaryFixture::writePngResponse(QTcpSocket* socket) const {
        QByteArray response;
        response.reserve(256);
        response.append("HTTP/1.1 200 OK\r\n");
        response.append("Content-Type: image/png\r\n");
        response.append("Content-Length: ");
        response.append(QByteArray::number(static_cast<qsizetype>(kOneByOneTransparentPng.size())));
        response.append("\r\n");
        response.append("Cache-Control: no-store\r\n");
        response.append("Connection: close\r\n\r\n");
        response.append(reinterpret_cast<const char*>(kOneByOneTransparentPng.data()),
                        static_cast<qsizetype>(kOneByOneTransparentPng.size()));

        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
    }

} // namespace test_support
