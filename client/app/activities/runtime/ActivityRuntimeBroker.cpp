#include "activities/runtime/ActivityRuntimeBroker.h"

#include "update/minisign.hpp"
#include "update/trusted_keys.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QList>
#include <QMap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSysInfo>
#include <QThread>
#include <QTimer>

#include <expected>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

namespace {
    constexpr qsizetype kFrameBytes = 1024 * 1024;
    constexpr qsizetype kRequestBytes = 128 * 1024;
    constexpr qsizetype kPendingRequests = 32;
    constexpr qint64 kRequestTimeoutMs = 60'000;

    struct Installation {
        QString directory;
        QString entry;
    };

    bool underDirectory(const QString& path, const QString& directory) {
        return path.startsWith(directory + QLatin1Char('/'),
#ifdef Q_OS_WIN
                               Qt::CaseInsensitive
#else
                               Qt::CaseSensitive
#endif
        );
    }

    bool relativeFile(const QString& path) {
        static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_./-]{0,255}\\z"));
        return pattern.match(path).hasMatch() && QDir::cleanPath(path) == path && !QFileInfo(path).isAbsolute() &&
               !path.split(QLatin1Char('/')).contains(QStringLiteral(".."));
    }

    std::expected<Installation, QString>
    installation(const QString& root, const QString& appId, bool allowUnsigned, const std::atomic_bool& stopping) {
        static const QRegularExpression appName(QStringLiteral("^[a-z0-9][a-z0-9_-]{0,63}\\z"));
        if (!appName.match(appId).hasMatch())
            return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
        const auto rootPath = QFileInfo(root).canonicalFilePath();
        const auto directory = QFileInfo(QDir(rootPath).filePath(appId)).canonicalFilePath();
        if (rootPath.isEmpty() || directory.isEmpty() || !underDirectory(directory, rootPath))
            return std::unexpected(QStringLiteral("runtime_not_installed"));
        QFile manifest(QDir(directory).filePath(QStringLiteral("manifest.json")));
        if (!manifest.open(QIODevice::ReadOnly) || manifest.size() > 64 * 1024)
            return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
        const auto bytes = manifest.readAll();
        QFile signature(QDir(directory).filePath(QStringLiteral("manifest.json.minisig")));
        if (signature.exists()) {
            if (!signature.open(QIODevice::ReadOnly) || signature.size() > 8 * 1024)
                return std::unexpected(QStringLiteral("runtime_invalid_signature"));
            std::vector<driscord::update::minisign::PublicKey> keys;
            for (const auto key : driscord::update::kTrustedUpdateKeys) {
                if (const auto parsed = driscord::update::minisign::parse_public_key(key))
                    keys.push_back(*parsed);
            }
            const auto signedBytes = signature.readAll();
            if (!driscord::update::minisign::verify_detached(
                    std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
                    std::string_view(signedBytes.constData(), static_cast<std::size_t>(signedBytes.size())),
                    keys))
                return std::unexpected(QStringLiteral("runtime_invalid_signature"));
        } else if (!allowUnsigned) {
            return std::unexpected(QStringLiteral("runtime_signature_required"));
        }
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(bytes, &parseError);
        const auto descriptor = document.object();
        const auto platform = descriptor.value(QStringLiteral("platform"));
        if (!platform.isUndefined()) {
            auto architecture = QSysInfo::currentCpuArchitecture();
            if (architecture == QLatin1StringView("x86_64"))
                architecture = QStringLiteral("amd64");
            else if (architecture == QLatin1StringView("aarch64"))
                architecture = QStringLiteral("arm64");
#ifdef Q_OS_WIN
            const auto expectedPlatform = QStringLiteral("windows-") + architecture;
#elif defined(Q_OS_MACOS)
            const auto expectedPlatform = QStringLiteral("darwin-") + architecture;
#else
            const auto expectedPlatform = QStringLiteral("linux-") + architecture;
#endif
            if (!platform.isString() || platform.toString() != expectedPlatform)
                return std::unexpected(QStringLiteral("runtime_platform_mismatch"));
        }
        const auto files = descriptor.value(QStringLiteral("files")).toObject();
        const auto entry = descriptor.value(QStringLiteral("entry")).toString();
        if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
            descriptor.value(QStringLiteral("version")).toInt() != 1 ||
            descriptor.value(QStringLiteral("appId")).toString() != appId || !relativeFile(entry) || files.isEmpty() ||
            files.size() > 64 || !files.contains(entry))
            return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
        static const QRegularExpression hashPattern(QStringLiteral("^[0-9a-f]{64}\\z"));
        for (auto file = files.begin(); file != files.end(); ++file) {
            if (stopping.load())
                return std::unexpected(QStringLiteral("runtime_stopped"));
            if (!relativeFile(file.key()) || !file.value().isString() ||
                !hashPattern.match(file.value().toString()).hasMatch())
                return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
            const auto path = QFileInfo(QDir(directory).filePath(file.key())).canonicalFilePath();
            if (path.isEmpty() || !underDirectory(path, directory))
                return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
            QFile input(path);
            if (!input.open(QIODevice::ReadOnly))
                return std::unexpected(QStringLiteral("runtime_file_unavailable"));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            while (!input.atEnd()) {
                const auto chunk = input.read(1024 * 1024);
                if (chunk.isEmpty() && input.error() != QFile::NoError)
                    return std::unexpected(QStringLiteral("runtime_file_unavailable"));
                hash.addData(chunk);
                if (stopping.load())
                    return std::unexpected(QStringLiteral("runtime_stopped"));
            }
            if (QString::fromLatin1(hash.result().toHex()) != file.value().toString())
                return std::unexpected(QStringLiteral("runtime_hash_mismatch"));
        }
        QDirIterator installed(directory,
                               QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                               QDirIterator::Subdirectories);
        while (installed.hasNext()) {
            const QFileInfo item(installed.next());
            if (item.isSymLink())
                return std::unexpected(QStringLiteral("runtime_invalid_manifest"));
            if (!item.isFile())
                continue;
            const auto name = QDir(directory).relativeFilePath(item.absoluteFilePath());
            if (name != QLatin1StringView("manifest.json") && name != QLatin1StringView("manifest.json.minisig") &&
                !files.contains(name))
                return std::unexpected(QStringLiteral("runtime_unlisted_file"));
        }
        const auto executable = QDir(directory).filePath(entry);
        if (!QFileInfo(executable).isExecutable())
            return std::unexpected(QStringLiteral("runtime_file_unavailable"));
        return Installation{directory, executable};
    }

    QProcessEnvironment runtimeEnvironment() {
        const auto system = QProcessEnvironment::systemEnvironment();
        QProcessEnvironment environment;
        for (const auto* name : {"PATH",
                                 "SystemRoot",
                                 "WINDIR",
                                 "TEMP",
                                 "TMP",
                                 "HOME",
                                 "USERPROFILE",
                                 "APPDATA",
                                 "LOCALAPPDATA",
                                 "LANG",
                                 "LC_ALL",
                                 "LC_CTYPE"}) {
            const auto key = QString::fromLatin1(name);
            if (system.contains(key))
                environment.insert(key, system.value(key));
        }
        return environment;
    }

    bool validMethod(const QString& method) {
        static const QRegularExpression pattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_.-]{0,127}\\z"));
        return pattern.match(method).hasMatch();
    }
} // namespace

class ActivityRuntimeWorker final : public QObject {
    Q_OBJECT
public:
    explicit ActivityRuntimeWorker(std::shared_ptr<std::atomic_bool> stopping)
        : m_stopping(std::move(stopping)) {
        m_clock.start();
        m_deadlines.setInterval(1000);
        connect(&m_deadlines, &QTimer::timeout, this, [this] {
            const auto ids = m_pending.keys();
            for (const auto& id : ids) {
                if (m_pending.value(id).deadline <= m_clock.elapsed()) {
                    m_pending.remove(id);
                    m_order.removeAll(id);
                    emit reply(id, {}, QStringLiteral("runtime_timeout"));
                }
            }
            if (m_pending.isEmpty())
                m_deadlines.stop();
        });
    }

    void configure(const QString& directory, bool allowUnsigned) {
        stop();
        m_directory = directory.isEmpty()
                          ? QCoreApplication::applicationDirPath() + QStringLiteral("/activity-runtimes")
                          : directory;
        m_allowUnsigned = allowUnsigned;
    }

    void request(const QString& id, QJsonObject call, const QJsonObject& context) {
        if (m_stopping->load())
            return emit reply(id, {}, QStringLiteral("runtime_stopped"));
        const auto method = call.value(QStringLiteral("method")).toString();
        if (!validMethod(method) || !call.value(QStringLiteral("params")).isObject())
            return emit reply(id, {}, QStringLiteral("runtime_invalid_request"));
        if (m_pending.size() + m_deferred.size() >= kPendingRequests)
            return emit reply(id, {}, QStringLiteral("runtime_busy"));
        if (!m_context.isEmpty() && context != m_context)
            stop();
        if (m_phase == Phase::Idle) {
            if (processesRunning()) {
                m_deferred.append(Deferred{id, std::move(call), context});
                return;
            }
            if (method != QLatin1StringView("initialize"))
                return emit reply(id, {}, QStringLiteral("runtime_not_initialized"));
            const auto installed = installation(m_directory,
                                                context.value(QStringLiteral("appId")).toString(),
                                                m_allowUnsigned,
                                                *m_stopping);
            if (!installed)
                return emit reply(id, {}, installed.error());
            const auto stateDirectory = context.value(QStringLiteral("stateDirectory")).toString();
            if (stateDirectory.isEmpty() || !QDir().mkpath(stateDirectory) ||
                !QFile::setPermissions(stateDirectory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
                return emit reply(id, {}, QStringLiteral("runtime_storage_unavailable"));
            m_context = context;
            m_runtimeDirectory = installed->directory;
            start(*installed);
        }
        if (method == QLatin1StringView("initialize")) {
            auto params = call.value(QStringLiteral("params")).toObject();
            for (auto item = m_context.begin(); item != m_context.end(); ++item) {
                if (item.key() != QLatin1StringView("contextId"))
                    params.insert(item.key(), item.value());
            }
            params.insert(QStringLiteral("runtimeDirectory"), m_runtimeDirectory);
            call.insert(QStringLiteral("params"), params);
        }
        call.insert(QStringLiteral("id"), id);
        const auto bytes = QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n';
        if (bytes.size() > kRequestBytes)
            return emit reply(id, {}, QStringLiteral("runtime_request_too_large"));
        m_pending.insert(id, Pending{bytes, m_clock.elapsed() + kRequestTimeoutMs});
        m_order.append(id);
        if (!m_deadlines.isActive())
            m_deadlines.start();
        if (m_phase == Phase::Running)
            write(id);
    }

    void stop() {
        m_deadlines.stop();
        const auto pending = std::exchange(m_pending, {});
        const auto deferred = std::exchange(m_deferred, {});
        m_order.clear();
        m_context = {};
        m_runtimeDirectory.clear();
        m_buffer.clear();
        m_phase = Phase::Idle;
        if (auto* process = std::exchange(m_process, nullptr)) {
            if (process->state() == QProcess::Running) {
                process->write("{\"id\":\"__driscord_shutdown\",\"method\":\"shutdown\",\"params\":{}}\n");
                process->closeWriteChannel();
            }
            QTimer::singleShot(500, process, [process] {
                if (process->state() != QProcess::NotRunning)
                    process->terminate();
            });
            QTimer::singleShot(1500, process, [process] {
                if (process->state() != QProcess::NotRunning)
                    process->kill();
            });
        } else {
            emit stopped();
        }
        for (auto item = pending.begin(); item != pending.end(); ++item)
            emit reply(item.key(), {}, QStringLiteral("runtime_stopped"));
        for (const auto& item : deferred) emit reply(item.id, {}, QStringLiteral("runtime_stopped"));
    }

    void shutdown() {
        stop();
        m_phase = Phase::Closing;
        quitWhenStopped();
    }

signals:
    void stopped();
    void reply(const QString& id, const QJsonObject& result, const QString& errorCode);
    void runtimeEvent(const QString& contextId, const QString& name, const QJsonObject& params);

private:
    enum class Phase
    {
        Idle,
        Starting,
        Running,
        Closing
    };
    struct Pending {
        QByteArray bytes;
        qint64 deadline;
    };
    struct Deferred {
        QString id;
        QJsonObject call;
        QJsonObject context;
    };

    bool processesRunning() const {
        for (auto* process : findChildren<QProcess*>(QString{}, Qt::FindDirectChildrenOnly)) {
            if (process->state() != QProcess::NotRunning)
                return true;
        }
        return false;
    }

    void resumeDeferred() {
        if (m_phase == Phase::Closing || processesRunning())
            return;
        const auto deferred = std::exchange(m_deferred, {});
        for (const auto& item : deferred) request(item.id, item.call, item.context);
    }

    void quitWhenStopped() {
        if (m_phase != Phase::Closing)
            return;
        if (processesRunning())
            return;
        QThread::currentThread()->quit();
    }

    void fail(const QString& code) {
        const auto contextId = m_context.value(QStringLiteral("contextId")).toString();
        const auto ids = m_pending.keys();
        m_pending.clear();
        stop();
        for (const auto& id : ids) emit reply(id, {}, code);
        if (!contextId.isEmpty())
            emit runtimeEvent(contextId, QStringLiteral("runtime.closed"), QJsonObject{{QStringLiteral("code"), code}});
    }

    void start(const Installation& installed) {
        auto* process = new QProcess(this);
        m_process = process;
        m_phase = Phase::Starting;
        process->setProgram(installed.entry);
        process->setArguments({QStringLiteral("--stdio")});
        process->setWorkingDirectory(installed.directory);
        process->setProcessEnvironment(runtimeEnvironment());
        process->setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
            arguments->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
            arguments->startupInfo->wShowWindow = SW_HIDE;
        });
#endif
        connect(process, &QProcess::started, this, [this, process] {
            if (m_process != process)
                return;
            if (m_stopping->load())
                return stop();
            m_phase = Phase::Running;
            const auto ids = m_order;
            for (const auto& id : ids) write(id);
        });
        connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
            if (m_process == process)
                read();
        });
        connect(process, &QProcess::readyReadStandardError, process, [process] { process->readAllStandardError(); });
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError) {
            if (m_process == process)
                fail(QStringLiteral("runtime_process_failed"));
            if (process->state() == QProcess::NotRunning) {
                emit stopped();
                process->deleteLater();
                resumeDeferred();
                quitWhenStopped();
            }
        });
        connect(process, &QProcess::finished, this, [this, process](int, QProcess::ExitStatus) {
            if (m_process == process)
                fail(QStringLiteral("runtime_process_stopped"));
            emit stopped();
            process->deleteLater();
            resumeDeferred();
            quitWhenStopped();
        });
        process->start();
    }

    void write(const QString& id) {
        if (!m_process || !m_pending.contains(id))
            return;
        auto& pending = m_pending[id];
        if (pending.bytes.isEmpty())
            return;
        if (m_process->bytesToWrite() > 4 * kFrameBytes || m_process->write(pending.bytes) != pending.bytes.size())
            return fail(QStringLiteral("runtime_write_failed"));
        pending.bytes.clear();
    }

    void read() {
        if (!m_process)
            return;
        while (m_process && m_process->bytesAvailable() > 0) {
            m_buffer += m_process->read(64 * 1024);
            qsizetype newline;
            while ((newline = m_buffer.indexOf('\n')) >= 0) {
                if (newline > kFrameBytes)
                    return fail(QStringLiteral("runtime_output_too_large"));
                const auto line = m_buffer.left(newline);
                m_buffer.remove(0, newline + 1);
                if (!line.trimmed().isEmpty() && !frame(line))
                    return fail(QStringLiteral("runtime_invalid_response"));
                if (!m_process)
                    return;
            }
            if (m_buffer.size() > kFrameBytes)
                return fail(QStringLiteral("runtime_output_too_large"));
        }
    }

    bool frame(const QByteArray& bytes) {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(bytes, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject())
            return false;
        const auto value = document.object();
        if (value.value(QStringLiteral("id")).isString()) {
            const auto id = value.value(QStringLiteral("id")).toString();
            if (!m_pending.contains(id))
                return true;
            if (value.value(QStringLiteral("result")).isObject()) {
                m_pending.remove(id);
                m_order.removeAll(id);
                emit reply(id, value.value(QStringLiteral("result")).toObject(), {});
                return true;
            }
            if (value.value(QStringLiteral("error")).isObject()) {
                auto code = value.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
                if (!validMethod(code))
                    code = QStringLiteral("runtime_error");
                m_pending.remove(id);
                m_order.removeAll(id);
                emit reply(id, {}, code);
                return true;
            }
            return false;
        }
        const auto name = value.value(QStringLiteral("event")).toString();
        if (!validMethod(name) || !value.value(QStringLiteral("params")).isObject())
            return false;
        emit runtimeEvent(m_context.value(QStringLiteral("contextId")).toString(),
                          name,
                          value.value(QStringLiteral("params")).toObject());
        return true;
    }

    std::shared_ptr<std::atomic_bool> m_stopping;
    QString m_directory = QCoreApplication::applicationDirPath() + QStringLiteral("/activity-runtimes");
    bool m_allowUnsigned = false;
    Phase m_phase = Phase::Idle;
    QProcess* m_process = nullptr;
    QJsonObject m_context;
    QString m_runtimeDirectory;
    QMap<QString, Pending> m_pending;
    QStringList m_order;
    QList<Deferred> m_deferred;
    QByteArray m_buffer;
    QElapsedTimer m_clock;
    QTimer m_deadlines{this};
};

ActivityRuntimeBroker::ActivityRuntimeBroker(QObject* parent)
    : QObject(parent)
    , m_thread(new QThread)
    , m_worker(nullptr)
    , m_stopping(std::make_shared<std::atomic_bool>(false)) {
    m_worker = new ActivityRuntimeWorker(m_stopping);
    m_worker->moveToThread(m_thread);
    connect(m_worker, &ActivityRuntimeWorker::reply, this, &ActivityRuntimeBroker::reply);
    connect(m_worker, &ActivityRuntimeWorker::stopped, this, &ActivityRuntimeBroker::stopped);
    connect(m_worker, &ActivityRuntimeWorker::runtimeEvent, this, &ActivityRuntimeBroker::runtimeEvent);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    m_thread->start();
}

ActivityRuntimeBroker::~ActivityRuntimeBroker() {
    m_stopping->store(true);
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->shutdown(); }, Qt::QueuedConnection);
}

void ActivityRuntimeBroker::configure(const QString& directory, bool allowUnsigned) {
    QMetaObject::invokeMethod(
        m_worker,
        [worker = m_worker, directory, allowUnsigned] { worker->configure(directory, allowUnsigned); },
        Qt::QueuedConnection);
}

void ActivityRuntimeBroker::request(const QString& id, const QJsonObject& call, const QJsonObject& context) {
    QMetaObject::invokeMethod(
        m_worker,
        [worker = m_worker, id, call, context] { worker->request(id, call, context); },
        Qt::QueuedConnection);
}

void ActivityRuntimeBroker::stop() {
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->stop(); }, Qt::QueuedConnection);
}

#include "ActivityRuntimeBroker.moc"
