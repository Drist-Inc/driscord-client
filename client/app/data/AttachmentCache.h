#pragma once
#include "api/gen/schemas.hpp"
#include <QByteArray>
#include <QCache>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include <string>

class QTimer;

// The files of message attachments and saved GIFs on disk: one folder kept
// under a size limit, the least recently used first. A file handed to QML
// stays while it is shown; one evicted anyway is fetched again.
class AttachmentCache : public QObject {
    Q_OBJECT
public:
    using Refetch = std::function<void(handlers::AttachmentId attachment, bool preview)>;
    using RefetchGif = std::function<void(handlers::GifId gif, bool preview)>;

    AttachmentCache(QString dir, qint64 limit, Refetch refetch, RefetchGif refetchGif, QObject* parent = nullptr);

    QString attachmentPath(handlers::AttachmentId attachment, bool preview) const;
    QString gifPath(handlers::GifId gif, bool preview) const;
    QString videoPosterPath(handlers::AttachmentId attachment) const;
    // A missing file yields an empty URL. Leaving the conversation yields nullopt.
    // Destroy the context to withdraw one request without affecting other viewers.
    using PosterResult = std::function<void(std::optional<QString>)>;
    void checkVideoPoster(handlers::AttachmentId attachment, QObject* context, PosterResult done);
    bool storeVideoPoster(handlers::AttachmentId attachment, const QByteArray& jpeg);
    void storeVideoPosterAsync(handlers::AttachmentId attachment, QByteArray jpeg);
    void markVideoPosterStored(handlers::AttachmentId attachment);
    // The file URL QML shows a held file by, marking it used; empty while it is not held.
    QString handOut(const std::string& held);
    // Nothing is shown any more: every file may go.
    void forgetShown();
    // Trims once the current work is done.
    void trimSoon();
    void trim();
    void stop();

private:
    void evicted(const QStringList& paths);
    struct PosterCheck;
    void readPoster(handlers::AttachmentId attachment, const std::shared_ptr<PosterCheck>& check);

    const QString m_dir;
    const qint64 m_limit;
    const Refetch m_refetch;
    const RefetchGif m_refetchGif;
    QTimer* m_trim;
    bool m_trimming = false;
    bool m_trimPending = false;
    QSet<QString> m_handed;
    // Retain only fingerprints of recently decoded JPEGs, never the frames.
    QCache<qint64, QByteArray> m_verifiedPosters{128};
    QHash<qint64, std::shared_ptr<PosterCheck>> m_posterChecks;
};
