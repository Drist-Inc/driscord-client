#include "api/ProxyTunnel.h"
#include "api/ProxyLink.h"
#include "api/ProxyVersionCatalog.h"
#include "api/ProxyVersions.h"

#include <QFutureWatcher>

#include <QCoreApplication>
#include <QFileInfo>
#include <QNetworkProxy>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <utility>

std::shared_ptr<ProxyTunnel> ProxyTunnel::prepare(const driscord::media::CallProxy& link) {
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
    self->m_process = process;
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
        if (self->m_state == State::Starting) {
            self->m_state = State::Ready;
            emit self->ready();
        }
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
    connect(self, &ProxyTunnel::failed, self, &ProxyTunnel::stop);
    const auto launch = [self, reservation, process, executable, config, deadline] {
        if (self->m_state == State::Stopped)
            return;
        reservation->close();
        process->start(executable, {QStringLiteral("run"), QStringLiteral("-c"), QStringLiteral("stdin")});
        process->write(config);
        process->closeWriteChannel();
        deadline->start(5000);
    };
    self->m_version = version;
    self->m_launch = launch;
    return session;
#endif
}

void ProxyTunnel::start() {
    if (m_version == proxy_versions::releases().value(0).version)
        return launchWhenIdle();
    // Downloaded programs live outside the application bundle. Validate before executing.
    auto* watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (m_state == State::Stopped)
            return;
        if (watcher->result())
            launchWhenIdle();
        else
            emit failed();
    });
    watcher->setFuture(ProxyVersions::verifyDownloaded(m_version));
}

void ProxyTunnel::launchWhenIdle() {
    // All starts run on the GUI thread. A stopped process can still be exiting,
    // even after every route has released it. Wait without blocking the UI.
    static QPointer<QProcess> running;
    if (!m_launch)
        return;
    if (running && running->state() != QProcess::NotRunning) {
        connect(running, &QProcess::stateChanged, this, [this](QProcess::ProcessState state) {
            if (state == QProcess::NotRunning)
                launchWhenIdle();
        });
        return;
    }
    running = m_process;
    std::exchange(m_launch, {})();
}

void ProxyTunnel::stop() {
    if (m_state == State::Stopped)
        return;
    m_state = State::Stopped;
    m_launch = {};
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
    }
    for (auto* timer : findChildren<QTimer*>(Qt::FindDirectChildrenOnly)) timer->stop();
}
