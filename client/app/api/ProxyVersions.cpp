#include "api/ProxyVersions.h"

#include "api/ProxyArchive.h"
#include "api/ProxyVersionCatalog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QPromise>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimeZone>
#include <filesystem>

namespace {
    constexpr auto kVersionKey = "network/singBoxVersion";
    constexpr qint64 kArchiveLimit = 48 * 1024 * 1024;

    QString bundled() { return proxy_versions::releases().value(0).version; }

    QString root() {
        const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        return base.isEmpty() ? QString{} : QDir(base).filePath("proxy-engines");
    }

    auto stamp(const QFileInfo& file) { return std::pair{file.size(), file.lastModified(QTimeZone::UTC)}; }

    bool install(const proxy_versions::Release& release, const QByteArray& data, bool repair) {
        const auto folder = root();
        if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != release.archiveSha256 ||
            folder.isEmpty() || QFileInfo(folder).isSymLink() || !QDir().mkpath(folder))
            return false;
        QTemporaryDir temp(folder + "/.download-XXXXXX");
        if (!temp.isValid())
            return false;
        const auto unpacked = temp.filePath("unpacked");
        if (!QDir().mkdir(unpacked) ||
            !proxy_archive::extract(data, release.filename, unpacked, release.executableSha256))
            return false;
        const auto target = QDir(folder).filePath(release.version);
        if (!QFileInfo::exists(target))
            return QDir().rename(unpacked, target);
        // Repair only the two known files. Never recursively replace a user's directory.
        if (QFileInfo(target).isSymLink() || !QFileInfo(target).isDir())
            return false;
        const auto name = QFileInfo(ProxyVersions::executable(release.version)).fileName();
        if (name.isEmpty() || (!repair && QFileInfo(QDir(target), name).exists()))
            return false;
        for (const auto& file : {QStringLiteral("LICENSE"), name}) {
            const QFileInfo dest(QDir(target), file);
            if (dest.isSymLink() || (dest.exists() && !dest.isFile()))
                return false;
            std::error_code error;
            std::filesystem::rename(QFileInfo(QDir(unpacked), file).filesystemFilePath(),
                                    dest.filesystemFilePath(),
                                    error);
            if (error)
                return false;
        }
        return true;
    }
} // namespace

ProxyVersions::ProxyVersions(QObject* parent, QNetworkAccessManager* network)
    : QObject(parent)
    , m_network(network) {}

QString ProxyVersions::executable(const QString& version) {
    for (const auto& release : proxy_versions::releases()) {
        if (release.version != version)
            continue;
        const auto base =
            version == bundled() ? QCoreApplication::applicationDirPath() + "/proxy" : root() + "/" + version;
        if (version != bundled() && (root().isEmpty() || QFileInfo(root()).isSymLink() || QFileInfo(base).isSymLink()))
            return {};
#ifdef Q_OS_WIN
        return base + "/sing-box.exe";
#else
        return base + "/sing-box";
#endif
    }
    return {};
}

QString ProxyVersions::selectedVersion() {
    const auto version = QSettings().value(kVersionKey).toString();
    if (!version.isEmpty() && !executable(version).isEmpty())
        return version;
    return bundled();
}

QFuture<bool> ProxyVersions::verifyDownloaded(const QString& version) {
    QPromise<bool> result;
    result.start();
    auto future = result.future();
    QThreadPool::globalInstance()->start([result = std::move(result), version]() mutable {
        const auto path = executable(version);
        QFile file(path);
        QCryptographicHash digest(QCryptographicHash::Sha256);
        bool verified = false;
        if (!path.isEmpty() && !QFileInfo(path).isSymLink() && file.open(QIODevice::ReadOnly) &&
            file.size() <= 100 * 1024 * 1024 && digest.addData(&file)) {
            for (const auto& release : proxy_versions::releases())
                if (release.version == version)
                    verified = digest.result().toHex() == release.executableSha256;
        }
        result.addResult(verified);
        result.finish();
    });
    return future;
}

bool ProxyVersions::repairNeeded() const {
    const auto version = current();
    if (version.isEmpty())
        return false;
    const QFileInfo file(executable(version));
    return version == m_corruptVersion || !file.isFile() || file.isSymLink() || !file.isExecutable();
}

void ProxyVersions::refresh() {
    const auto revision = ++m_revision;
    const auto version = current();
    emit changed();
    if (version == bundled() || !m_downloading.isEmpty() || !QFileInfo(executable(version)).isFile())
        return;
    auto* watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, revision, version] {
        watcher->deleteLater();
        if (revision != m_revision || current() != version)
            return;
        const bool corrupt = !watcher->result();
        if (corrupt != (m_corruptVersion == version)) {
            m_corruptVersion = corrupt ? version : QString{};
            emit changed();
        }
    });
    watcher->setFuture(verifyDownloaded(version));
}

QVariantList ProxyVersions::versions() const {
    const auto selected = current();
    const auto unavailable = repairNeeded();
    QVariantList result;
    for (const auto& release : proxy_versions::releases()) {
        const auto v = release.version;
        const QFileInfo file(executable(v));
        const bool installed = file.isFile() && !file.isSymLink();
        result.append(
            QVariantMap{{"version", v},
                        {"bundled", v == bundled()},
                        {"unavailable", (v == selected && unavailable) || (installed && !file.isExecutable())},
                        {"installed", installed}});
    }
    return result;
}

void ProxyVersions::select(const QString& version) {
    if (!m_downloading.isEmpty())
        return;
    const QFileInfo file(executable(version));
    if (!file.isFile() || file.isSymLink() || !file.isExecutable())
        return finish(tr("Download this version before selecting it."));
    const bool switching = current() != version;
    QSettings().setValue(kVersionKey, version);
    finish();
    if (switching) {
        if (version != bundled() && m_installed.value(version) != stamp(file))
            refresh();
        emit selected();
    }
}

void ProxyVersions::remove(const QString& version) {
    if (!m_downloading.isEmpty() || version == current() || version == bundled())
        return;
    const auto path = executable(version);
    if (path.isEmpty() || QFileInfo(path).isSymLink() || !QFile::remove(path))
        return finish(tr("Could not remove this version."));
    m_installed.remove(version);
    const auto directory = QFileInfo(path).absoluteDir();
    if (m_corruptVersion == version)
        m_corruptVersion.clear();
    QFile::remove(directory.filePath("LICENSE"));
    QDir().rmdir(directory.absolutePath());
    finish();
}

void ProxyVersions::setProgress(int percent) {
    if (m_progress == percent)
        return;
    m_progress = percent;
    emit progressChanged();
}

void ProxyVersions::finish(QString error) {
    if (m_network)
        m_network->setProxy(QNetworkProxy::DefaultProxy);
    m_downloading.clear();
    setProgress(-1);
    m_archive.clear();
    m_error = std::move(error);
    emit changed();
}

void ProxyVersions::cancel() {
    if (auto* reply = m_reply.data()) {
        m_reply.clear();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        finish();
    }
}

void ProxyVersions::download(const QString& version) { startDownload(version, false); }

void ProxyVersions::repair() {
    if (repairNeeded())
        startDownload(current(), true);
}

void ProxyVersions::startDownload(const QString& version, bool repair) {
    if (!m_downloading.isEmpty() || version == bundled())
        return;
    for (const auto& release : proxy_versions::releases()) {
        if (release.version != version)
            continue;
        const auto path = executable(version);
        if (path.isEmpty() || (!repair && QFileInfo::exists(path)))
            return;
        if (!m_network)
            m_network = new QNetworkAccessManager(this);
        const QUrl url("https://github.com/SagerNet/sing-box/releases/download/v" + version + "/" + release.filename);
        QNetworkRequest request(url);
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        // The user explicitly confirms a system-routed repair when the selected tunnel cannot start.
        // Keep the normal manager on the application proxy for all other requests.
        ++m_revision;
        if (repair) {
            const auto proxies = QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(url));
            m_network->setProxy(proxies.value(0, QNetworkProxy(QNetworkProxy::NoProxy)));
        }
        auto* reply = m_network->get(request);
        reply->setReadBufferSize(512 * 1024);
        m_reply = reply;
        m_downloading = version;
        m_error.clear();
        connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            if (total > 0)
                setProgress(int(qMin<qint64>(99, received * 100 / total)));
        });
        connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
            m_archive += reply->readAll();
            if (m_archive.size() > kArchiveLimit)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, release, repair] {
            reply->deleteLater();
            m_reply.clear();
            if (reply->error() != QNetworkReply::NoError ||
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 || m_archive.isEmpty() ||
                m_archive.size() > kArchiveLimit)
                return finish(tr("Could not download sing-box."));
            auto* watcher = new QFutureWatcher<bool>(this);
            connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, repair] {
                watcher->deleteLater();
                if (!watcher->result())
                    return finish(tr("Could not verify or install sing-box."));
                m_installed.insert(m_downloading, stamp(QFileInfo(executable(m_downloading))));
                const bool reactivate = current() == m_downloading;
                if (repair || m_corruptVersion == m_downloading)
                    m_corruptVersion.clear();
                finish();
                if (reactivate)
                    emit selected();
            });
            QPromise<bool> result;
            result.start();
            watcher->setFuture(result.future());
            QThreadPool::globalInstance()->start(
                [release, repair, bytes = std::move(m_archive), result = std::move(result)]() mutable {
                    result.addResult(install(release, bytes, repair));
                    result.finish();
                });
            setProgress(100);
        });
        emit changed();
        return;
    }
}
