#include "app/InviteActivation.h"

#include "api/directory/directory.hpp"
#include "driscord/client_build_config.hpp"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMap>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <expected>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

#ifdef Q_OS_UNIX
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
    constexpr int kActivationTimeoutMs = 1500;
    constexpr int kRetryMs = 100;
    constexpr qsizetype kMessageBytes = 9;
    constexpr qsizetype kMaxInviteLength = 2048;

    QByteArray endpointHash(const QString& directory, const QString& profile, const QString& apiBaseUrl) {
        QByteArray identity = QDir::cleanPath(directory).toUtf8();
        identity.append('\0');
        identity.append(profile.toUtf8());
        identity.append('\0');
        identity.append(apiBaseUrl.toUtf8());
        return QCryptographicHash::hash(identity, QCryptographicHash::Sha256);
    }

    QString endpointName(const QByteArray& hash) {
        return QStringLiteral("driscord-invite-") + QString::fromLatin1(hash.toHex());
    }

    QString socketName(const QByteArray& hash) {
#ifdef Q_OS_UNIX
        // A relative name inherits TMPDIR, which can exceed sockaddr_un::sun_path.
        // The full SHA-256 digest fits even with the largest 32-bit user id.
        return QStringLiteral("/tmp/driscord-%1/di-%2")
            .arg(static_cast<qulonglong>(::geteuid()))
            .arg(QString::fromLatin1(hash.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)));
#else
        return endpointName(hash);
#endif
    }

    std::expected<void, QString> prepareSocketDirectory(const QString& serverName) {
#ifdef Q_OS_UNIX
        const QString directory = QFileInfo(serverName).absolutePath();
        const auto encoded = QFile::encodeName(directory);
        const bool created = (::mkdir(encoded.constData(), S_IRWXU) == 0);
        if (!created && errno != EEXIST) {
            const int error = errno;
            return std::unexpected(
                QStringLiteral("Cannot create activation directory %1, error %2").arg(directory).arg(error));
        }
        struct stat status;
        if (::lstat(encoded.constData(), &status) != 0) {
            const int error = errno;
            return std::unexpected(
                QStringLiteral("Cannot inspect activation directory %1, error %2").arg(directory).arg(error));
        }
        if (created && S_ISDIR(status.st_mode) && status.st_uid == ::geteuid() &&
            (status.st_mode & 07777) == (S_IRWXU | S_ISGID)) {
            // A setgid /tmp (for example a container fsGroup mount) propagates S_ISGID to new directories.
            if (::chmod(encoded.constData(), S_IRWXU) == 0 && ::lstat(encoded.constData(), &status) != 0) {
                const int error = errno;
                return std::unexpected(
                    QStringLiteral("Cannot inspect activation directory %1, error %2").arg(directory).arg(error));
            }
        }
        // macOS ignores permissions on the socket itself. Protect its directory,
        // and never follow a pre-existing symlink in the shared temporary root.
        if (!S_ISDIR(status.st_mode) || status.st_uid != ::geteuid() || (status.st_mode & 07777) != S_IRWXU)
            return std::unexpected(QStringLiteral("Unsafe activation directory %1, expected owner %2 and mode 0700")
                                       .arg(directory)
                                       .arg(static_cast<qulonglong>(::geteuid())));
#else
        Q_UNUSED(serverName);
#endif
        return {};
    }

    bool isOrigin(const QUrl& url) {
        const bool http = url.scheme() == QLatin1StringView("http") || url.scheme() == QLatin1StringView("https");
        return url.isValid() && http && !url.host().isEmpty() &&
               !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) &&
               (url.path().isEmpty() || url.path() == QLatin1StringView("/")) && !url.hasQuery() && !url.hasFragment();
    }

    bool isCode(const QString& code) {
        const auto bytes = code.toUtf8();
        return code.size() == kMessageBytes - 1 && bytes.size() == kMessageBytes - 1 &&
               driscord::directory::Directory::invite_code(bytes.toStdString()).has_value();
    }

    void allowOwnerToActivate(QLocalSocket* socket) {
#ifdef Q_OS_WIN
        // The protocol-launching process receives the browser's foreground
        // rights. Transfer them to the actual pipe owner before it shows its UI.
        ULONG processId = 0;
        if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket->socketDescriptor()), &processId))
            AllowSetForegroundWindow(processId);
#else
        Q_UNUSED(socket);
#endif
    }
} // namespace

std::optional<QString> InviteActivation::parseInvite(const QString& input, const QString& apiBaseUrl) {
    if (input.size() > kMaxInviteLength)
        return std::nullopt;
    const QString text = input.trimmed();
    const QUrl url(text, QUrl::StrictMode);
    if (url.scheme() != QLatin1StringView(driscord::kInviteScheme)) {
        const auto bytes = text.toUtf8().toStdString();
        const auto origin = apiBaseUrl.toUtf8().toStdString();
        const auto code = driscord::directory::Directory::invite_code(bytes, origin);
        if (!code)
            return std::nullopt;
        return QString::fromUtf8(code->data(), static_cast<qsizetype>(code->size()));
    }

    // Windows Shell adds a root slash to authority-only protocol URLs.
    const auto path = url.path(QUrl::FullyEncoded);
    if (!url.isValid() || url.host() != QLatin1StringView("invite") || url.port() != -1 ||
        url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) ||
        (!path.isEmpty() && path != QLatin1StringView("/")) || url.hasFragment())
        return std::nullopt;

    const auto items = QUrlQuery(url).queryItems(QUrl::FullyDecoded);
    if (items.size() != 2)
        return std::nullopt;
    QMap<QString, QString> values;
    for (const auto& [key, value] : items) {
        if ((key != QLatin1StringView("code") && key != QLatin1StringView("api")) || values.contains(key))
            return std::nullopt;
        values.insert(key, value);
    }
    const QUrl origin(values.value(QStringLiteral("api")), QUrl::StrictMode);
    const QUrl configured(apiBaseUrl, QUrl::StrictMode);
    const auto code = values.value(QStringLiteral("code"));
    if (!isOrigin(origin) || !isOrigin(configured) ||
        origin.adjusted(QUrl::RemovePath) != configured.adjusted(QUrl::RemovePath) || !isCode(code))
        return std::nullopt;
    return code;
}

InviteActivation::InviteActivation(const QString& applicationDirectory,
                                   const QString& profileName,
                                   const QString& apiBaseUrl,
                                   QObject* parent)
    : QObject(parent)
    , m_endpointHash(endpointHash(applicationDirectory, profileName, apiBaseUrl))
    , m_serverName(socketName(m_endpointHash))
    , m_lockFilePath(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                         .filePath(endpointName(m_endpointHash) + QStringLiteral(".lock")))
    , m_lock(std::make_unique<QLockFile>(m_lockFilePath))
    , m_server(new QLocalServer(this))
    , m_socket(new QLocalSocket(this))
    , m_deadline(new QTimer(this))
    , m_retry(new QTimer(this)) {
    m_lock->setStaleLockTime(0);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    m_socket->setReadBufferSize(4);
    m_deadline->setSingleShot(true);
    m_retry->setSingleShot(true);
    connect(m_server, &QLocalServer::newConnection, this, &InviteActivation::acceptConnections);
    connect(m_socket, &QLocalSocket::connected, this, [this] {
        if (m_state != State::Sending)
            return;
        allowOwnerToActivate(m_socket);
        if (m_socket->write(m_code.toLatin1() + '\n') < 0)
            connectionFailed();
    });
    connect(m_socket, &QLocalSocket::readyRead, this, &InviteActivation::readResponse);
    connect(m_socket, &QLocalSocket::errorOccurred, this, &InviteActivation::connectionFailed);
    connect(m_socket, &QLocalSocket::disconnected, this, &InviteActivation::connectionFailed);
    connect(m_deadline, &QTimer::timeout, this, &InviteActivation::timedOut);
    connect(m_retry, &QTimer::timeout, this, &InviteActivation::connectToOwner);
}

InviteActivation::~InviteActivation() { m_server->close(); }

QString InviteActivation::serverName() const { return m_serverName; }

QString InviteActivation::lockFilePath() const { return m_lockFilePath; }

void InviteActivation::start(const QString& code) {
    if (m_state != State::Idle)
        return;
    m_state = State::Starting;
    m_code = code;
    QTimer::singleShot(0, this, &InviteActivation::activate);
}

void InviteActivation::release() {
    m_state = State::Finished;
    m_deadline->stop();
    m_retry->stop();
    m_socket->abort();
    m_server->close();
    m_lock->unlock();
}

void InviteActivation::activate() {
    if (!m_code.isEmpty() && !isCode(m_code)) {
        m_state = State::Finished;
        emit finished(Result::Unavailable);
        return;
    }
    switch (acquireEndpoint()) {
        case Ownership::Acquired:
            becameOwner();
            return;
        case Ownership::Occupied:
            m_state = State::Sending;
            m_deadline->start(kActivationTimeoutMs);
            connectToOwner();
            return;
        case Ownership::Failed:
            m_state = State::Finished;
            emit finished(Result::Unavailable);
            return;
    }
}

InviteActivation::Ownership InviteActivation::acquireEndpoint() {
    if (const auto prepared = prepareSocketDirectory(m_serverName); !prepared) {
        qWarning().noquote() << "[invite]" << prepared.error();
        return Ownership::Failed;
    }
    if (!QDir().mkpath(QFileInfo(m_lockFilePath).absolutePath()))
        return Ownership::Failed;
    if (!m_lock->tryLock(0))
        return m_lock->error() == QLockFile::LockFailedError ? Ownership::Occupied : Ownership::Failed;

    // Only the lock owner may replace an endpoint left by a crashed client.
    QLocalServer::removeServer(m_serverName);
    if (m_server->listen(m_serverName))
        return Ownership::Acquired;
    m_lock->unlock();
    return Ownership::Failed;
}

void InviteActivation::becameOwner() {
    m_state = State::Owner;
    m_deadline->stop();
    m_retry->stop();
    m_socket->abort();
    emit finished(Result::Launch);
}

void InviteActivation::connectToOwner() {
    if (m_state != State::Sending)
        return;
    m_response.clear();
    m_socket->connectToServer(m_serverName, QIODevice::ReadWrite);
}

void InviteActivation::connectionFailed() {
    if (m_state != State::Sending || m_retry->isActive())
        return;
    // Disconnect can follow readyRead in either order on a local socket.
    if (m_socket->bytesAvailable() > 0) {
        readResponse();
        if (m_state != State::Sending)
            return;
    }
    switch (acquireEndpoint()) {
        case Ownership::Acquired:
            becameOwner();
            return;
        case Ownership::Occupied:
            m_retry->start(kRetryMs);
            m_socket->abort();
            return;
        case Ownership::Failed:
            finishSending(Result::Unavailable);
            return;
    }
}

void InviteActivation::readResponse() {
    if (m_state != State::Sending)
        return;
    m_response.append(m_socket->readAll());
    if (!QByteArray("OK\n").startsWith(m_response)) {
        finishSending(Result::Unavailable);
        return;
    }
    if (m_response == "OK\n")
        finishSending(Result::Delivered);
}

void InviteActivation::timedOut() {
    if (m_state != State::Sending)
        return;
    switch (acquireEndpoint()) {
        case Ownership::Acquired:
            becameOwner();
            return;
        case Ownership::Occupied:
        case Ownership::Failed:
            finishSending(Result::Unavailable);
            return;
    }
}

void InviteActivation::finishSending(Result result) {
    m_state = State::Finished;
    m_deadline->stop();
    m_retry->stop();
    m_socket->abort();
    emit finished(result);
}

void InviteActivation::acceptConnections() {
    while (auto* socket = m_server->nextPendingConnection()) {
        socket->setParent(m_server);
        socket->setReadBufferSize(kMessageBytes + 1);
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        const auto buffer = std::make_shared<QByteArray>();
        const auto read = [this, socket, buffer] {
            buffer->append(socket->readAll());
            const bool showOnly = *buffer == "\n";
            if (!showOnly && buffer->size() < kMessageBytes)
                return;
            if (showOnly) {
                emit showRequested();
            } else {
                const QString code = QString::fromLatin1(buffer->first(kMessageBytes - 1));
                if (buffer->size() != kMessageBytes || buffer->back() != '\n' || !isCode(code)) {
                    socket->abort();
                    return;
                }
                emit inviteReceived(code);
            }
            socket->write("OK\n");
            socket->disconnectFromServer();
        };
        connect(socket, &QLocalSocket::readyRead, socket, read);
        QTimer::singleShot(kActivationTimeoutMs, socket, [socket] { socket->abort(); });
        read();
    }
}
