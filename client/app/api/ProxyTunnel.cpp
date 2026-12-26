#include "api/ProxyTunnel.h"
#include "api/ProxyLink.h"
#include "api/ProxyVersionCatalog.h"
#include "api/ProxyVersions.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>

#include <QCoreApplication>
#include <QFileInfo>
#include <QNetworkProxy>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

std::shared_ptr<ProxyTunnel> ProxyTunnel::start(const driscord::media::CallProxy& link) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_WASM)
    Q_UNUSED(link);
    return {};
#else
    const auto version = ProxyVersions::selectedVersion();
    const auto executable = ProxyVersions::executable(version);
    if (executable.isEmpty() || !QFileInfo(executable).isExecutable() || QFileInfo(executable).isSymLink())
        return {};
    auto reservation = std::make_shared<QTcpServer>();
    reservation->setProxy(QNetworkProxy::NoProxy);
    if (!reservation->listen(QHostAddress::LocalHost, 0))
        return {};
    const auto port = reservation->serverPort();
    const auto username = QUuid::createUuid().toString(QUuid::Id128);
    const auto password = QUuid::createUuid().toString(QUuid::Id128);
    const auto config = proxy_link::config(QString::fromStdString(link.link), port, username, password);
    if (config.isEmpty())
        return {};

    // A signaling socket can release the last reference from another thread.
    auto session = std::shared_ptr<ProxyTunnel>(new ProxyTunnel, [](ProxyTunnel* tunnel) { tunnel->deleteLater(); });
    auto* self = session.get();
    self->m_endpoint = {.type = driscord::media::CallProxy::Type::Socks5,
                        .host = "127.0.0.1",
                        .port = port,
                        .username = username.toStdString(),
                        .password = password.toStdString(),
                        .all_traffic = link.all_traffic};

    auto* process = new QProcess(QCoreApplication::instance());
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, process, &QProcess::kill);
    connect(self, &QObject::destroyed, process, [process] {
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
            return;
        }
        QObject::connect(process, &QProcess::finished, process, &QObject::deleteLater);
        process->kill();
    });
    auto* retry = new QTimer(self);
    auto* probe = new QTcpSocket(self);
    probe->setProxy(QNetworkProxy::NoProxy);
    auto* deadline = new QTimer(self);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, process, &QProcess::kill);
    connect(probe, &QTcpSocket::connected, self, [=] {
        retry->stop();
        deadline->stop();
        probe->abort();
        emit self->ready();
    });
    connect(retry, &QTimer::timeout, self, [=] {
        if (probe->state() == QAbstractSocket::UnconnectedState)
            probe->connectToHost(QHostAddress::LocalHost, port);
    });
    connect(process, &QProcess::started, self, [=] { retry->start(25); });
    connect(
        process,
        &QProcess::errorOccurred,
        self,
        [self](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                emit self->failed();
        },
        Qt::QueuedConnection);
    connect(process, &QProcess::finished, self, [=] {
        retry->stop();
        deadline->stop();
        probe->abort();
        emit self->failed();
    });
    const auto launch = [reservation, process, executable, config, deadline] {
        reservation->close();
        process->start(executable, {QStringLiteral("run"), QStringLiteral("-c"), QStringLiteral("stdin")});
        process->write(config);
        process->closeWriteChannel();
        deadline->start(5000);
    };
    const auto releases = proxy_versions::releases();
    if (version == releases.first().version) {
        launch();
    } else {
        // Downloaded programs live outside the application bundle. Validate before executing.
        auto* watcher = new QFutureWatcher<bool>(self);
        connect(watcher, &QFutureWatcher<bool>::finished, self, [self, watcher, launch] {
            watcher->deleteLater();
            if (watcher->result())
                launch();
            else
                emit self->failed();
        });
        QPromise<bool> result;
        watcher->setFuture(result.future());
        QThreadPool::globalInstance()->start([result = std::move(result), executable, version, releases]() mutable {
            result.start();
            QFile file(executable);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            bool ok = file.open(QIODevice::ReadOnly) && file.size() <= 100 * 1024 * 1024 && digest.addData(&file);
            for (const auto& release : releases)
                if (release.version == version)
                    ok = ok && digest.result().toHex() == release.executableSha256;
            result.addResult(ok);
            result.finish();
        });
    }
    return session;
#endif
}
