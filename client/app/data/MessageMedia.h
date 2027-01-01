#pragma once

#include "api/gen/schemas.hpp"
#include "api/messages/messages.hpp"
#include "data/RecordModel.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

class ApiClient;
class AttachmentCache;
class AttachmentMediaPlayer;
class Notices;
class QTemporaryFile;

class MessageMedia : public QObject {
    Q_OBJECT
public:
    using Core = driscord::messages::Messages;

    MessageMedia(ApiClient* api, Notices* notices, AttachmentCache* cache, QObject* parent = nullptr);
    ~MessageMedia() override;

    RecordModel* uploads() const;
    std::size_t pendingPastes() const;

    void syncLocation(const Core& core);
    void cancelCopy();
    void cancelAttachmentPicker();

    void showUploads(const Core& core);
    void recordUploadFailure(const Core& core, const QString& problem, const QString& notice);

    void attach(Core& core, const QUrl& file);
    void detach(Core& core, int uploadId);
    bool attachClipboard(Core& core, bool canAttach, bool composerAllows, std::function<void(const QUrl&)> onSaved);
    void pickBrowserAttachments(Core& core, std::function<bool()> canPick);

    void copyMedia(Core& core, qlonglong attachmentId);
    void onAttachmentFiled(Core& core, handlers::AttachmentId attachment, bool preview);
    void cancelAttachment(Core& core, qlonglong attachmentId, bool preview);

    void fetch(Core& core, qlonglong attachmentId, bool preview);
    void stream(const Core& core, qlonglong attachmentId, AttachmentMediaPlayer* player);
    bool requestVideoPoster(const Core& core, qlonglong attachmentId, AttachmentMediaPlayer* player);
    bool storeVideoPoster(const Core& core, qlonglong attachmentId, const QString& dataUrl);
    void saveAs(Core& core, qlonglong attachmentId, const QUrl& target);
    void downloadBrowserAttachment(Core& core, qlonglong attachmentId, const QString& name);

    void end(bool clearModel);

private:
    struct UploadExtra {
        QString thumbnail;
        QString problem;
        std::shared_ptr<QTemporaryFile> file;
    };

    struct PendingPaste {
        std::uint64_t id = 0;
        QString name;
        handlers::MessageLocation location;
        std::optional<handlers::MessageId> threadRoot;
    };

    std::size_t availableUploads(const Core& core) const;
    void attachFile(Core& core,
                    const QString& path,
                    const QString& name,
                    qint64 size,
                    const QUrl& preview,
                    std::shared_ptr<QTemporaryFile> file = {});
    void copyMediaFile(const Core& core, handlers::AttachmentId attachment);

    ApiClient* m_api;
    Notices* m_notices;
    AttachmentCache* m_cache;
    RecordModel* m_uploads;
    QHash<std::uint64_t, UploadExtra> m_uploadExtras;
    QList<PendingPaste> m_pendingPastes;
    std::uint64_t m_nextPasteId = 0;
    std::shared_ptr<QTemporaryDir> m_pasted = std::make_shared<QTemporaryDir>();
    std::shared_ptr<QTemporaryDir> m_copied = std::make_shared<QTemporaryDir>();
    handlers::MessageLocation m_location;
    std::optional<handlers::MessageId> m_threadRoot;
    qlonglong m_copyMediaId = -1;
    std::uint64_t m_copyMediaRequest = 0;
    int m_pastedCount = 0;
    unsigned m_attachmentPicker = 0;
#ifdef Q_OS_WASM
    QHash<qlonglong, QString> m_browserDownloads;
#endif
    bool m_ended = false;
};
