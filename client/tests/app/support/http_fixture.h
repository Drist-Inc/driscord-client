#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>

namespace test_support {

    struct HttpRequest {
        QByteArray method;
        QByteArray path;
        QMap<QByteArray, QByteArray> headers{};
        QByteArray body;
    };

    struct HttpResponse {
        int status = 200;
        QByteArray body = "{}";
        QByteArray contentType = "application/json";
        bool closeWithoutResponse = false;
        int delayMs = 0;
        bool hold = false;
        int unsentTail = 0;
        QMap<QByteArray, QByteArray> headers{};
    };

    class HttpFixture : public QObject {
    public:
        HttpFixture() {
            server_.listen(QHostAddress::LocalHost, 0);
            connect(&server_, &QTcpServer::newConnection, this, [this] {
                while (auto* socket = server_.nextPendingConnection()) {
                    socket->setParent(this);
                    auto* buffer = new QByteArray;
                    connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] { onData(socket, buffer); });
                    connect(socket, &QObject::destroyed, socket, [buffer] { delete buffer; });
                }
            });
        }

        bool listening() const { return server_.isListening(); }

        QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()); }

        void enqueue(HttpResponse response) { script_.append(response); }

        using Handler = std::function<HttpResponse(const HttpRequest&)>;
        void setHandler(Handler handler) { handler_ = std::move(handler); }

        const QList<HttpRequest>& requests() const { return requests_; }

    private:
        void onData(QTcpSocket* socket, QByteArray* buffer) {
            buffer->append(socket->readAll());
            const int headerEnd = buffer->indexOf("\r\n\r\n");
            if (headerEnd < 0) {
                return;
            }

            HttpRequest request;
            const auto lines = buffer->left(headerEnd).split('\r');
            const auto requestLine = lines.value(0).trimmed().split(' ');
            request.method = requestLine.value(0);
            request.path = requestLine.value(1);
            for (int i = 1; i < lines.size(); ++i) {
                const auto line = lines[i].trimmed();
                const int colon = line.indexOf(':');
                if (colon > 0) {
                    request.headers.insert(line.left(colon).toLower(), line.mid(colon + 1).trimmed());
                }
            }

            const int contentLength = request.headers.value("content-length", "0").toInt();
            const QByteArray body = buffer->mid(headerEnd + 4);
            if (body.size() < contentLength) {
                return;
            }
            request.body = body.left(contentLength);
            requests_.append(request);

            HttpResponse response;
            if (handler_) {
                response = handler_(request);
            } else if (!script_.isEmpty()) {
                response = script_.takeFirst();
            }
            if (response.hold) {
                return;
            }
            if (response.closeWithoutResponse) {
                socket->abort();
                return;
            }
            const auto respond = [socket, response] {
                QByteArray payload = "HTTP/1.1 " + QByteArray::number(response.status) + " Status\r\n" +
                                     "Content-Type: " + response.contentType + "\r\n";
                if (response.unsentTail == 0) {
                    payload += "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n";
                }
                for (auto it = response.headers.cbegin(); it != response.headers.cend(); ++it)
                    payload += it.key() + ": " + it.value() + "\r\n";
                payload += "Connection: close\r\n\r\n" + response.body;
                socket->write(payload);
                if (response.unsentTail == 0) {
                    socket->disconnectFromHost();
                }
            };
            if (response.delayMs > 0) {
                QTimer::singleShot(response.delayMs, socket, respond);
            } else {
                respond();
            }
        }

        QTcpServer server_;
        QList<HttpResponse> script_;
        Handler handler_;
        QList<HttpRequest> requests_;
    };

} // namespace test_support
