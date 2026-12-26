#pragma once
#include "config.hpp"
#include <QColor>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class AvatarImages;
Q_MOC_INCLUDE("data/AvatarImageProvider.h")

class AvatarTintProvider : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AvatarTint)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(AvatarImages* images READ images CONSTANT)
public:
    explicit AvatarTintProvider(QObject* parent = nullptr,
                                QNetworkAccessManager* network = nullptr,
                                int transferTimeoutMs = driscord::client_config::kAvatarTimeoutMs,
                                AvatarImages* images = nullptr);

    AvatarImages* images() const;

    Q_INVOKABLE QColor colorFor(const QString& url) const;
    Q_INVOKABLE void prefetch(const QString& url);
    Q_INVOKABLE int colorIndex(const QString& name, int paletteSize) const;

signals:
    void colorReady(const QString& url, const QColor& color);

private:
    QNetworkAccessManager* m_nam;
    AvatarImages* m_images;
    int m_transferTimeoutMs;
    QHash<QString, QColor> m_cache;
    QSet<QString> m_inflight;
};
