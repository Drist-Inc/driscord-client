#include "api/ProxyVersions.h"

#include "api/ProxyArchive.h"
#include "api/ProxyVersionCatalog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QPromise>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>

namespace {
    constexpr auto kVersionKey = "network/singBoxVersion";
    constexpr qint64 kArchiveLimit = 48 * 1024 * 1024;

    QString bundled() { return proxy_versions::releases().value(0).version; }

    QString root() {
        const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        return base.isEmpty() ? QString{} : QDir(base).filePath("proxy-engines");
    }

    bool install(const proxy_versions::Release& release, const QByteArray& data) {
        const auto folder = root();
        if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != release.archiveSha256 ||
            folder.isEmpty() || QFileInfo(folder).isSymLink() || !QDir().mkpath(folder))
            return false;
        QTemporaryDir temp(folder + "/.download-XXXXXX");
        if (!temp.isValid())
            return false;
        QFile file(temp.filePath("archive"));
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush())
            return false;
        file.close();
        const auto unpacked = temp.filePath("unpacked");
        if (!QDir().mkdir(unpacked) ||
            !proxy_archive::extract(file.fileName(), release.filename, unpacked, release.executableSha256))
            return false;
        return QDir().rename(unpacked, QDir(folder).filePath(release.version));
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

QVariantList ProxyVersions::versions() const {
    QVariantList result;
    for (const auto& release : proxy_versions::releases()) {
        const auto v = release.version;
        QFileInfo file(executable(v));
        result.append(QVariantMap{{"version", v},
                                  {"bundled", v == bundled()},
                                  {"installed", file.isFile() && !file.isSymLink() && file.isExecutable()}});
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
    if (switching)
        emit selected();
}

void ProxyVersions::remove(const QString& version) {
    if (!m_downloading.isEmpty() || version == current() || version == bundled())
        return;
    const auto path = executable(version);
    if (path.isEmpty() || QFileInfo(path).isSymLink() || !QFile::remove(path))
        return finish(tr("Could not remove this version."));
    const auto directory = QFileInfo(path).absoluteDir();
    QFile::remove(directory.filePath("LICENSE"));
    QDir().rmdir(directory.absolutePath());
    finish();
}

void ProxyVersions::finish(QString error) {
    m_downloading.clear();
    m_progress = -1;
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

void ProxyVersions::download(const QString& version) {
    if (!m_downloading.isEmpty() || version == bundled())
        return;
    for (const auto& release : proxy_versions::releases()) {
        if (release.version != version)
            continue;
        const auto path = executable(version);
        if (path.isEmpty() || QFileInfo::exists(path))
            return;
        if (!m_network)
            m_network = new QNetworkAccessManager(this);
        const QUrl url("https://github.com/SagerNet/sing-box/releases/download/v" + version + "/" + release.filename);
        QNetworkRequest request(url);
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        auto* reply = m_network->get(request);
        reply->setReadBufferSize(512 * 1024);
        m_reply = reply;
        m_downloading = version;
        m_error.clear();
        connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            if (total > 0) {
                m_progress = int(qMin<qint64>(99, received * 100 / total));
                emit changed();
            }
        });
        connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
            m_archive += reply->readAll();
            if (m_archive.size() > kArchiveLimit)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, release] {
            reply->deleteLater();
            m_reply.clear();
            if (reply->error() != QNetworkReply::NoError ||
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 || m_archive.isEmpty() ||
                m_archive.size() > kArchiveLimit)
                return finish(tr("Could not download sing-box."));
            auto* watcher = new QFutureWatcher<bool>(this);
            connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher] {
                watcher->deleteLater();
                finish(watcher->result() ? QString() : tr("Could not verify or install sing-box."));
            });
            QPromise<bool> result;
            watcher->setFuture(result.future());
            QThreadPool::globalInstance()->start(
                [release, bytes = std::move(m_archive), result = std::move(result)]() mutable {
                    result.start();
                    result.addResult(install(release, bytes));
                    result.finish();
                });
            m_progress = 100;
            emit changed();
        });
        emit changed();
        return;
    }
}
