#include "storage/ProxyProfiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPromise>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>
#include <algorithm>

namespace {
    using Proxy = driscord::media::CallProxy;
    constexpr qint64 kMaxSize = 1024 * 1024;

    QVariantMap publicFields(const QVariantMap& row) {
        QVariantMap result;
        for (const auto* key : {"id", "name", "type", "protocol", "host", "port", "authenticate", "allTraffic"})
            if (row.contains(key))
                result.insert(key, row.value(key));
        return result;
    }
} // namespace

ProxyProfiles::ProxyProfiles(const QString& settingsGroup) {
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (root.isEmpty()) {
        m_readable = false;
        return;
    }
    m_path = QDir(root).filePath("proxies/" + settingsGroup.section('/', -1) + ".json");
    QFile file(m_path);
    if (!file.exists())
        return;
    m_readable = false;
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxSize)
        return;
    const auto doc = QJsonDocument::fromJson(file.read(kMaxSize + 1));
    if (!doc.isArray())
        return;
    QList<QVariantMap> entries;
    QSet<QString> ids;
    for (const auto& value : doc.array()) {
        const auto row = value.toObject().toVariantMap();
        const auto id = row.value("id").toString();
        const auto type = row.value("type").toString();
        if (id.isEmpty() || ids.contains(id) || (type != "link" && type != "socks5" && type != "http"))
            return;
        entries.append(row);
        ids.insert(id);
    }
    m_profiles = std::move(entries);
    m_readable = true;
}

QVariantList ProxyProfiles::entries() const {
    QVariantList result;
    for (const auto& row : m_profiles) result.append(publicFields(row));
    return result;
}

bool ProxyProfiles::contains(const QString& id) const {
    return std::ranges::any_of(m_profiles, [&](const auto& row) { return row.value("id").toString() == id; });
}

std::optional<Proxy> ProxyProfiles::credentials(const QString& id) const {
    for (const auto& row : m_profiles) {
        if (row.value("id").toString() != id)
            continue;
        Proxy proxy;
        const auto type = row.value("type").toString();
        proxy.type = type == "link" ? Proxy::Type::Link : (type == "http" ? Proxy::Type::Http : Proxy::Type::Socks5);
        proxy.host = row.value("host").toString().toStdString();
        proxy.port = row.value("port").toString().toUShort();
        proxy.link = row.value("link").toString().toStdString();
        proxy.username = row.value("username").toString().toStdString();
        proxy.password = row.value("password").toString().toStdString();
        return proxy;
    }
    return {};
}

std::optional<Proxy> ProxyProfiles::restore(const QVariantMap& stored) {
    // The active selection can reach QSettings before the asynchronous JSON write.
    // Never auto-connect with older credentials for the same profile ID.
    const auto id = stored.value("id").toString();
    const auto row =
        std::ranges::find_if(m_profiles, [&](const auto& item) { return item.value("id").toString() == id; });
    if (row == m_profiles.end())
        return {};
    if (row->value("revision") != stored.value("revision")) {
        // Do not offer the stale profile in the picker or reuse its credentials on repair.
        m_profiles.erase(row);
        return {};
    }
    return credentials(id);
}

bool ProxyProfiles::save(QVariantMap& entry, const Proxy& proxy) {
    auto id = entry.value("id").toString();
    if (id.isEmpty()) {
        id = QUuid::createUuid().toString(QUuid::Id128);
        entry.insert("id", id);
    }
    if (proxy.type == Proxy::Type::Link)
        entry.insert("protocol",
                     QString::fromStdString(proxy.link).startsWith("vless:", Qt::CaseInsensitive)
                         ? QStringLiteral("VLESS + REALITY")
                         : QStringLiteral("Hysteria 2"));
    auto name = entry.value("name").toString().simplified().left(80);
    if (name.isEmpty())
        name = proxy.type == Proxy::Type::Link ? entry.value("protocol").toString()
                                               : entry.value("host").toString() + ":" + entry.value("port").toString();
    entry.insert("name", name);
    auto row = publicFields(entry);
    if (proxy.type == Proxy::Type::Link)
        row.insert("link", QString::fromStdString(proxy.link));
    if (!proxy.username.empty()) {
        row.insert("username", QString::fromStdString(proxy.username));
        row.insert("password", QString::fromStdString(proxy.password));
    }

    auto profiles = m_profiles;
    const auto found =
        std::ranges::find_if(profiles, [&](const auto& item) { return item.value("id").toString() == id; });
    if (found != profiles.end()) {
        const auto revision = found->take("revision");
        if (*found == row && !m_writeFailed && revision.isValid()) {
            entry.insert("revision", revision);
            return true;
        }
    }
    // A random revision binds the two files without storing credentials or their digest in QSettings.
    const auto revision = QUuid::createUuid().toString(QUuid::Id128);
    entry.insert("revision", revision);
    row.insert("revision", revision);
    if (found != profiles.end())
        *found = std::move(row);
    else
        profiles.append(std::move(row));
    return commit(profiles);
}

bool ProxyProfiles::remove(const QString& id) {
    auto profiles = m_profiles;
    profiles.removeIf([&](const auto& row) { return row.value("id").toString() == id; });
    return commit(profiles);
}

bool ProxyProfiles::commit(const QList<QVariantMap>& profiles) {
    if (!m_readable)
        return false;
    QJsonArray rows;
    for (const auto& row : profiles) rows.append(QJsonObject::fromVariantMap(row));
    auto bytes = QJsonDocument(rows).toJson();
    if (bytes.size() > kMaxSize)
        return false;

    m_profiles = profiles;
    // Keep write order across rapid edits. Shutdown drains the queue even if the UI is already gone.
    static QThreadPool writes;
    writes.setMaxThreadCount(1);
    auto* watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, revision = ++m_revision] {
        watcher->deleteLater();
        if (revision == m_revision && m_writeFailed == watcher->result()) {
            m_writeFailed = !watcher->result();
            emit storageStatusChanged();
        }
    });
    QPromise<bool> result;
    watcher->setFuture(result.future());
    writes.start(QRunnable::create([path = m_path, bytes = std::move(bytes), result = std::move(result)]() mutable {
        result.start();
        QSaveFile file(path);
        bool ok = QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly);
#ifndef Q_OS_WIN
        ok = ok && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
        result.addResult(ok && file.write(bytes) == bytes.size() && file.commit());
        result.finish();
    }));
    return true;
}
