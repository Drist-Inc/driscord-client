#include "calls/QtSignalingSocket.h"
#include "integration/soak_runner.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <memory>
#include <string>

namespace {

    std::expected<void, std::string>
    delete_room_qt(const std::string& url, const test_util::LiveKitCredentials& credentials, const std::string& room) {
        QUrl target(QString::fromStdString(url));
        target.setScheme(target.scheme() == QLatin1String("wss") ? QStringLiteral("https") : QStringLiteral("http"));
        target.setPath(QStringLiteral("/twirp/livekit.RoomService/DeleteRoom"));
        QNetworkRequest request(target);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization",
                             "Bearer " +
                                 QByteArray::fromStdString(test_util::livekit_token(credentials,
                                                                                    room,
                                                                                    "soak-admin",
                                                                                    test_util::LiveKitRole::Admin,
                                                                                    std::chrono::minutes(5))));
        QNetworkAccessManager manager;
        std::unique_ptr<QNetworkReply> reply(manager.post(
            request,
            QJsonDocument(QJsonObject{{"room", QString::fromStdString(room)}}).toJson(QJsonDocument::Compact)));
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(10'000);
        loop.exec();
        if (!reply->isFinished()) {
            reply->abort();
            return std::unexpected("DeleteRoom timed out");
        }
        if (reply->error() != QNetworkReply::NoError) {
            return std::unexpected("DeleteRoom: " + reply->errorString().toStdString());
        }
        return {};
    }

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    SignalingThread signaling;

    test_util::SoakTransport transport;
    transport.make_socket = [&signaling]() -> std::unique_ptr<SignalingSocket> {
        return std::make_unique<QtSignalingSocket>(signaling);
    };
    transport.delete_room = delete_room_qt;
    transport.supports_tls = true;
    transport.default_report_dir = DRISCORD_SOAK_REPORT_DIR;

    const auto outcome = test_util::run_livekit_soak(transport);
    switch (outcome.status) {
        case test_util::SoakStatus::Passed:
            return 0;
        case test_util::SoakStatus::Skipped:
            std::printf("SKIPPED: %s\n", outcome.message.c_str());
            return 0;
        case test_util::SoakStatus::Failed:
            if (!outcome.message.empty()) {
                std::fprintf(stderr, "FAILED: %s\n", outcome.message.c_str());
            }
            for (const auto& failure : outcome.failures) {
                std::fprintf(stderr, "FAILED: %s\n", failure.c_str());
            }
            return 1;
    }
    return 1;
}
