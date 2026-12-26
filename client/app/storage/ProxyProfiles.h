#pragma once

#include "../../core/media/call_proxy.hpp"
#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Only the public projection is exposed to QML. Credentials never enter QSettings.
class ProxyProfiles final : public QObject {
    Q_OBJECT
public:
    explicit ProxyProfiles(const QString& settingsGroup);
    QVariantList entries() const;
    bool writeFailed() const { return m_writeFailed; }
    bool readable() const { return m_readable; }
    bool contains(const QString& id) const;
    std::optional<driscord::media::CallProxy> credentials(const QString& id) const;
    std::optional<driscord::media::CallProxy> restore(const QVariantMap& stored);
    bool save(QVariantMap& entry, const driscord::media::CallProxy& proxy);
    bool remove(const QString& id);

signals:
    void storageStatusChanged();

private:
    bool commit(const QList<QVariantMap>& profiles);
    QString m_path;
    QList<QVariantMap> m_profiles;
    bool m_readable = true;
    bool m_writeFailed = false;
    quint64 m_revision = 0;
};
