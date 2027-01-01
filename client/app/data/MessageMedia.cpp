#include "data/MessageMedia.h"

#include "api/ApiClient.h"
#include "app/Notices.h"
#include "config.hpp"
#include "data/AttachmentCache.h"
#include "data/MessageTimeline.h"
#include "media/AttachmentMediaPlayer.h"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QPointer>
#include <QTemporaryFile>
#include <QThreadPool>

#include <algorithm>
#include <utility>

#ifdef Q_OS_WASM
#include <emscripten.h>
#endif

namespace {
    namespace message_config = driscord::message_config;

    QString trMsg(const char* source) { return QCoreApplication::translate("Messages", source); }

    QString text(const std::string& value) { return QString::fromStdString(value); }

    bool picture(const QString& path) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        return suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg") || suffix == QStringLiteral("png") ||
               suffix == QStringLiteral("gif");
    }

    int uploadStateValue(driscord::messages::Messages::UploadState state) {
        using Core = driscord::messages::Messages;
        switch (state) {
            case Core::UploadState::Uploading:
                return 0;
            case Core::UploadState::Ready:
                return 1;
            case Core::UploadState::Failed:
                return 2;
        }
        LOG_ERROR() << "[messages] an unknown upload state" << static_cast<int>(state);
        return 2;
    }

    template<class Fn>
    void post(Fn fn) {
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(app, std::move(fn), Qt::QueuedConnection);
    }

#ifdef Q_OS_WASM
    using AttachmentPick = std::function<void(const char*, const char*, int)>;
    QHash<unsigned, AttachmentPick> attachmentPicks;
    unsigned nextAttachmentPick = 0;

    // clang-format off
    EM_JS(void, openChatAttachmentPicker, (unsigned id, int available, int maximum), {
        const input = document.createElement('input');
        input.type = 'file';
        input.multiple = available > 1;
        input.hidden = true;
        const events = new AbortController();
        const active = Module.driscordAttachmentPicks || (Module.driscordAttachmentPicks = Object.create(null));
        const cleanup = () => {
            events.abort();
            input.remove();
            delete active[id];
        };
        const finish = () => {
            cleanup();
            _driscord_attachment_picked(id, 0, 0, 0);
        };
        const report = (name, buffer, size) => {
            const filename = stringToNewUTF8(name);
            const data = buffer ? _malloc(buffer.byteLength) : 0;
            try {
                if (data) HEAPU8.set(new Uint8Array(buffer), data);
                _driscord_attachment_picked(id, filename, data, buffer && !data ? -1 : size);
            } finally {
                if (data) _free(data);
                _free(filename);
            }
        };
        active[id] = cleanup;
        const options = { once: true, signal: events.signal };
        input.addEventListener('cancel', finish, options);
        input.addEventListener('change', async () => {
            const files = Array.from(input.files).slice(0, available);
            input.remove();
            for (const file of files) {
                if (events.signal.aborted) return;
                if (file.size === 0 || file.size > maximum) {
                    report(file.name, null, Math.min(file.size, maximum + 1));
                    continue;
                }
                const bytes = await file.arrayBuffer().catch(() => null);
                if (events.signal.aborted) return;
                report(file.name, bytes, bytes ? bytes.byteLength : -1);
            }
            if (!events.signal.aborted) finish();
        }, options);
        document.body.append(input);
        try { input.click(); }
        catch { finish(); }
    });
    EM_JS(void, cancelChatAttachmentPicker, (unsigned id), {
        Module.driscordAttachmentPicks?.[id]?.();
    });
    EM_JS(int, saveChatAttachmentInBrowser, (const char* name, const char* data, int size), {
        const link = document.createElement('a');
        let url;
        try {
            // Blob cannot take a view of the shared WebAssembly heap.
            const bytes = HEAPU8.slice(data, data + size);
            url = URL.createObjectURL(new Blob([bytes], {type: 'application/octet-stream'}));
            link.href = url;
            link.download = UTF8ToString(name);
            link.hidden = true;
            document.body.append(link);
            link.click();
            return 1;
        } catch {
            return 0;
        } finally {
            link.remove();
            if (url) setTimeout(() => URL.revokeObjectURL(url), 1000);
        }
    });
    EM_JS_DEPS(chat_attachment_picker_runtime, "$stringToNewUTF8,malloc,free");
    EM_JS_DEPS(chat_attachment_download_runtime, "$UTF8ToString");
    // clang-format on

    bool saveBrowserFile(const QString& path, const QString& name) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const auto size = file.size();
        if (size < 0 || size > message_config::kFileBytes)
            return false;
        const auto bytes = file.read(size);
        if (file.error() != QFileDevice::NoError || bytes.size() != size)
            return false;
        return saveChatAttachmentInBrowser(name.toUtf8().constData(), bytes.constData(), static_cast<int>(size));
    }
#endif
} // namespace

#ifdef Q_OS_WASM
extern "C" EMSCRIPTEN_KEEPALIVE void
driscord_attachment_picked(unsigned id, const char* name, const char* bytes, int size) {
    const auto completion = name ? attachmentPicks.value(id) : attachmentPicks.take(id);
    if (completion)
        completion(name, bytes, size);
}
#endif

MessageMedia::MessageMedia(ApiClient* api, Notices* notices, AttachmentCache* cache, QObject* parent)
    : QObject(parent)
    , m_api(api)
    , m_notices(notices)
    , m_cache(cache)
    , m_uploads(new RecordModel({"id", "name", "sizeText", "state", "progress", "problem", "thumbnail"}, this)) {
    if (auto* clipboard = QGuiApplication::clipboard())
        connect(clipboard, &QClipboard::dataChanged, this, &MessageMedia::cancelCopy);
}

MessageMedia::~MessageMedia() {
    end(false);
    auto pasted = std::exchange(m_pasted, {});
    auto copied = std::exchange(m_copied, {});
    if (auto* pool = QThreadPool::globalInstance(); pool && (pasted || copied)) {
        pool->start([pasted = std::move(pasted), copied = std::move(copied)]() mutable {
            pasted.reset();
            copied.reset();
        });
    }
}

RecordModel* MessageMedia::uploads() const { return m_uploads; }

std::size_t MessageMedia::pendingPastes() const {
    return std::ranges::count_if(m_pendingPastes, [this](const PendingPaste& paste) {
        return paste.location == m_location && paste.threadRoot == m_threadRoot;
    });
}

std::size_t MessageMedia::availableUploads(const Core& core) const {
    const auto used = core.uploads().size() + pendingPastes();
    return used < Core::kMaxUploads ? Core::kMaxUploads - used : 0;
}

void MessageMedia::syncLocation(const Core& core) {
    const auto location = core.location();
    const auto threadRoot = core.thread_root();
    if (location == m_location && threadRoot == m_threadRoot)
        return;
    m_location = location;
    m_threadRoot = threadRoot;
    cancelCopy();
    cancelAttachmentPicker();
#ifdef Q_OS_WASM
    m_browserDownloads.clear();
#endif
    if (!m_pendingPastes.isEmpty())
        showUploads(core);
}

void MessageMedia::cancelCopy() {
    ++m_copyMediaRequest;
    m_copyMediaId = -1;
}

void MessageMedia::cancelAttachmentPicker() {
#ifdef Q_OS_WASM
    if (!m_attachmentPicker)
        return;
    const auto id = std::exchange(m_attachmentPicker, 0U);
    attachmentPicks.remove(id);
    cancelChatAttachmentPicker(id);
#endif
}

void MessageMedia::showUploads(const Core& core) {
    for (auto it = m_uploadExtras.begin(); it != m_uploadExtras.end();) {
        if (!core.has_upload(it.key()))
            it = m_uploadExtras.erase(it);
        else
            ++it;
    }
    QVariantList records;
    for (const auto& upload : core.uploads()) {
        const auto extra = m_uploadExtras.value(upload.id);
        records.append(QVariantMap{
            {"id", static_cast<int>(upload.id)},
            {"name", text(upload.name)},
            {"sizeText", MessageTimeline::sizeText(upload.size)},
            {"state", uploadStateValue(upload.state)},
            {"progress", upload.size > 0 ? static_cast<double>(upload.sent) / static_cast<double>(upload.size) : 0.0},
            {"problem",
             upload.state != Core::UploadState::Failed ? QString()
             : extra.problem.isEmpty()                 ? trMsg("Upload failed")
                                                       : extra.problem},
            {"thumbnail", extra.thumbnail},
        });
    }
    for (const auto& paste : m_pendingPastes) {
        if (paste.location != m_location || paste.threadRoot != m_threadRoot)
            continue;
        records.append(QVariantMap{
            {"id", -static_cast<int>(paste.id)},
            {"name", paste.name},
            {"sizeText", QString()},
            {"state", uploadStateValue(Core::UploadState::Uploading)},
            {"progress", 0.0},
            {"problem", QString()},
            {"thumbnail", QString()},
        });
    }
    m_uploads->setRecords(records);
}

void MessageMedia::recordUploadFailure(const Core& core, const QString& problem, const QString& notice) {
    for (const auto& upload : core.uploads()) {
        auto& extra = m_uploadExtras[upload.id];
        if (upload.state == Core::UploadState::Failed && extra.problem.isEmpty())
            extra.problem = problem;
    }
    showUploads(core);
    m_notices->show(notice);
}

void MessageMedia::attach(Core& core, const QUrl& file) {
    const auto info = document_files::info(file);
    if (!info) {
        m_notices->show(trMsg("Could not open the selected file"));
        return;
    }
    attachFile(core, info->path, info->name, info->size, file.isLocalFile() ? QUrl::fromLocalFile(info->path) : file);
}

void MessageMedia::detach(Core& core, int uploadId) {
    if (uploadId >= 0)
        return core.detach(static_cast<std::uint64_t>(uploadId));
    const auto pasteId = static_cast<std::uint64_t>(-static_cast<std::int64_t>(uploadId));
    if (m_pendingPastes.removeIf([pasteId](const PendingPaste& paste) { return paste.id == pasteId; }))
        showUploads(core);
}

void MessageMedia::attachFile(Core& core,
                              const QString& path,
                              const QString& name,
                              qint64 size,
                              const QUrl& preview,
                              std::shared_ptr<QTemporaryFile> file) {
    if (!availableUploads(core))
        return;
    const auto before = core.uploads().size();
    core.attach(path.toStdString(), name.toStdString(), size);
    if (core.uploads().size() == before)
        return;
    auto& extra = m_uploadExtras[core.uploads().back().id];
    extra.file = std::move(file);
    if (picture(name))
        extra.thumbnail = preview.toString();
    showUploads(core);
}

bool MessageMedia::attachClipboard(Core& core,
                                   bool canAttach,
                                   bool composerAllows,
                                   std::function<void(const QUrl&)> onSaved) {
    if (!canAttach || !composerAllows)
        return false;
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* data = clipboard ? clipboard->mimeData() : nullptr;
    if (!data)
        return false;
    const auto urls = data->hasUrls() ? data->urls() : QList<QUrl>{};
    if (!urls.isEmpty() &&
        std::ranges::all_of(urls, [](const QUrl& url) { return document_files::path(url).has_value(); })) {
        for (const auto& url : urls) attach(core, url);
        return true;
    }
    // Snipping Tool publishes the registered Windows PNG format. Take a snapshot
    // while the clipboard is valid and decode it off the GUI thread.
    QString pngFormat;
#ifdef Q_OS_WIN
    const auto windowsPng = QStringLiteral("application/x-qt-windows-mime;value=\"PNG\"");
    if (data->hasFormat(windowsPng))
        pngFormat = windowsPng;
#endif
    if (pngFormat.isEmpty() && data->hasFormat(QStringLiteral("image/png")))
        pngFormat = QStringLiteral("image/png");
    if (pngFormat.isEmpty() && !data->hasImage())
        return false;
    if (!availableUploads(core))
        return true;
    auto png = pngFormat.isEmpty() ? QByteArray{} : data->data(pngFormat);
    QImage image;
    if (!png.startsWith("\x89PNG\r\n\x1a\n")) {
        png.clear();
        image = qvariant_cast<QImage>(data->imageData());
    }
    if ((png.isEmpty() && image.isNull()) || !m_pasted || !m_pasted->isValid()) {
        m_notices->show(trMsg("Could not attach the pasted image"));
        return true;
    }
    const auto name = QStringLiteral("image-%1.png").arg(++m_pastedCount);
    const auto path = m_pasted->filePath(name);
    const auto pasteId = ++m_nextPasteId;
    const auto location = m_location;
    const auto threadRoot = m_threadRoot;
    m_pendingPastes.append(PendingPaste{
        .id = pasteId,
        .name = name,
        .location = location,
        .threadRoot = threadRoot,
    });
    showUploads(core);
    QThreadPool::globalInstance()->start([self = QPointer<MessageMedia>(this),
                                          onSaved = std::move(onSaved),
                                          pasted = m_pasted,
                                          image = std::move(image),
                                          png = std::move(png),
                                          path,
                                          pasteId,
                                          location,
                                          threadRoot]() mutable {
        if (!png.isEmpty())
            image = QImage::fromData(png, "PNG");
        const bool saved = !image.isNull() && image.save(path, "PNG");
        post([self, onSaved = std::move(onSaved), pasted, path, pasteId, location, threadRoot, saved] {
            if (!self || self->m_ended)
                return;
            const auto erased =
                self->m_pendingPastes.removeIf([pasteId](const PendingPaste& entry) { return entry.id == pasteId; });
            if (erased == 0)
                return;
            if (!saved) {
                if (onSaved)
                    onSaved({});
                self->m_notices->show(trMsg("Could not attach the pasted image"));
                return;
            }
            if (self->m_location != location || self->m_threadRoot != threadRoot) {
                if (onSaved)
                    onSaved({});
                return;
            }
            if (onSaved)
                onSaved(QUrl::fromLocalFile(path));
        });
    });
    return true;
}

void MessageMedia::pickBrowserAttachments(Core& core, std::function<bool()> canPick) {
#ifdef Q_OS_WASM
    const auto available = availableUploads(core);
    if (!available || m_attachmentPicker || !canPick())
        return;
    do {
        ++nextAttachmentPick;
    } while (nextAttachmentPick == 0 || attachmentPicks.contains(nextAttachmentPick));
    m_attachmentPicker = nextAttachmentPick;
    attachmentPicks.insert(
        m_attachmentPicker,
        [this, &core, canPick = std::move(canPick)](const char* name, const char* bytes, int size) {
            if (!name) {
                m_attachmentPicker = 0;
                return;
            }
            if (m_ended || !canPick() || !availableUploads(core))
                return;
            const auto filename = QString::fromUtf8(name);
            if (size == 0 || size > message_config::kFileBytes) {
                attachFile(core, {}, filename, size, {});
                return;
            }
            auto file = std::make_shared<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("driscord-chat-XXXXXX")));
            if (!bytes || size < 0 || !file->open() || file->write(bytes, size) != size || !file->flush()) {
                m_notices->show(trMsg("Could not open the selected file"));
                return;
            }
            file->close();
            // Keep the selected file while the upload or its composer thumbnail can still use it.
            const auto path = file->fileName();
            attachFile(core, path, filename, size, QUrl::fromLocalFile(path), std::move(file));
        });
    openChatAttachmentPicker(m_attachmentPicker, static_cast<int>(available), message_config::kFileBytes);
#else
    Q_UNUSED(core);
    Q_UNUSED(canPick);
#endif
}

void MessageMedia::copyMedia(Core& core, qlonglong attachmentId) {
    cancelCopy();
    if (m_ended || core.ended())
        return;
    const handlers::AttachmentId attachment{attachmentId};
    if (!m_copied || !m_copied->isValid() || !core.attachment_source(attachment))
        return;

    m_copyMediaId = attachmentId;
    if (!core.file(attachment, false).empty())
        copyMediaFile(core, attachment);
    else
        core.fetch(attachment, false);
}

void MessageMedia::copyMediaFile(const Core& core, handlers::AttachmentId attachment) {
    m_copyMediaId = -1;
    const auto source = core.attachment_source(attachment);
    const auto held = core.file(attachment, false);
    if (!source || held.empty())
        return;

    const auto request = m_copyMediaRequest;
    const auto copiedDir = m_copied;
    if (!copiedDir || !copiedDir->isValid())
        return;
    const auto folder = copiedDir->filePath(QString::number(request));
    const auto name = QFileInfo(text(source->attachment.filename)).fileName();
    const auto destination = QDir(folder).filePath(name.isEmpty() ? QStringLiteral("media") : name);
    const bool image = source->attachment.kind == handlers::AttachmentKind::Image ||
                       source->attachment.kind == handlers::AttachmentKind::Gif;
    QThreadPool::globalInstance()->start(
        [self = QPointer<MessageMedia>(this), copiedDir, source = text(held), folder, destination, image, request] {
            const bool copied = QDir().mkpath(folder) && document_files::copy(source, destination).has_value();
            QImage picture;
            if (copied && image) {
                QImageReader reader(destination);
                reader.setAutoTransform(true);
                picture = reader.read();
            }
            post([self, destination, picture = std::move(picture), copied, request] {
                if (!self || self->m_ended || self->m_copyMediaRequest != request)
                    return;
                if (!copied) {
                    self->m_notices->show(trMsg("Could not copy the media"));
                    return;
                }

                auto* mime = new QMimeData;
                mime->setUrls({QUrl::fromLocalFile(destination)});
                if (!picture.isNull())
                    mime->setImageData(picture);
                if (auto* clipboard = QGuiApplication::clipboard())
                    clipboard->setMimeData(mime);
                else
                    delete mime;
            });
        });
}

void MessageMedia::onAttachmentFiled(Core& core, handlers::AttachmentId attachment, bool preview) {
#ifdef Q_OS_WASM
    if (!preview && !core.progress(attachment, false)) {
        const auto name = m_browserDownloads.take(attachment.value);
        if (!name.isEmpty()) {
            const auto path = text(core.file(attachment, false));
            if (!path.isEmpty() && !saveBrowserFile(path, name))
                m_notices->show(trMsg("Could not save the file"));
        }
    }
#endif
    if (!preview && m_copyMediaId == attachment.value && !core.progress(attachment, false)) {
        if (!core.file(attachment, false).empty())
            copyMediaFile(core, attachment);
        else
            m_copyMediaId = -1;
    }
    if (!core.progress(attachment, preview) && !core.file(attachment, preview).empty())
        m_cache->trimSoon();
}

void MessageMedia::cancelAttachment(Core& core, qlonglong attachmentId, bool preview) {
#ifdef Q_OS_WASM
    if (!preview)
        m_browserDownloads.remove(attachmentId);
#endif
    if (!preview && m_copyMediaId == attachmentId)
        return;
    core.cancel(handlers::AttachmentId{attachmentId}, preview);
}

void MessageMedia::fetch(Core& core, qlonglong attachmentId, bool preview) {
    const handlers::AttachmentId attachment{attachmentId};
#ifdef Q_OS_WASM
    if (preview) {
        const auto source = core.attachment_source(attachment);
        if (source && source->attachment.kind == handlers::AttachmentKind::Video)
            return core.fetch(attachment, true, false);
    }
#endif
    core.fetch(attachment, preview);
}

void MessageMedia::stream(const Core& core, qlonglong attachmentId, AttachmentMediaPlayer* player) {
    if (player) {
        if (const auto source = core.attachment_source(handlers::AttachmentId{attachmentId}))
            player->stream(m_api, *source);
    }
}

bool MessageMedia::requestVideoPoster(const Core& core, qlonglong attachmentId, AttachmentMediaPlayer* player) {
    const handlers::AttachmentId attachment{attachmentId};
    const auto source = core.attachment_source(attachment);
    if (!player || !source || source->attachment.size <= 0)
        return false;
    m_cache->checkVideoPoster(
        attachment,
        player->beginPosterLookup(),
        [self = QPointer<MessageMedia>(this), &core, attachment, player](const std::optional<QString>& url) {
            if (!self || !url) {
                emit player->posterReady({}, false);
                return;
            }
            const auto current = core.attachment_source(attachment);
            if (!current || current->attachment.size <= 0) {
                emit player->posterReady({}, false);
            } else if (!url->isEmpty()) {
                emit player->posterReady(QUrl(*url), true);
            } else {
                player->stream(self->m_api, *current, true, self->m_cache->videoPosterPath(attachment));
            }
        });
    return true;
}

bool MessageMedia::storeVideoPoster(const Core& core, qlonglong attachmentId, const QString& dataUrl) {
    const handlers::AttachmentId attachment{attachmentId};
    if (!core.attachment_source(attachment))
        return false;
    if (m_cache && dataUrl == QUrl::fromLocalFile(m_cache->videoPosterPath(attachment)).toString()) {
        m_cache->markVideoPosterStored(attachment);
        return true;
    }
    constexpr QLatin1StringView prefix("data:image/jpeg;base64,");
    constexpr qsizetype maxEncodedBytes = 700'000;
    if (!dataUrl.startsWith(prefix) || dataUrl.size() > prefix.size() + maxEncodedBytes)
        return false;
    const QByteArray encoded = dataUrl.sliced(prefix.size()).toLatin1();
    const QByteArray jpeg = QByteArray::fromBase64(encoded);
    if (jpeg.isEmpty() || jpeg.toBase64() != encoded)
        return false;
    m_cache->storeVideoPosterAsync(attachment, jpeg);
    return true;
}

void MessageMedia::saveAs(Core& core, qlonglong attachmentId, const QUrl& target) {
    const auto selected = document_files::path(target);
    if (!selected)
        return;
    const handlers::AttachmentId attachment{attachmentId};
    const QString path = *selected;
    const auto held = core.file(attachment, false);
    if (held.empty()) {
        core.save(attachment, path.toStdString());
        return;
    }
    QThreadPool::globalInstance()->start(
        [self = QPointer<MessageMedia>(this), source = text(held), destination = path] {
            if (!document_files::copy(source, destination))
                post([self] {
                    if (self && !self->m_ended)
                        self->m_notices->show(trMsg("Could not save the file"));
                });
        });
}

void MessageMedia::downloadBrowserAttachment(Core& core, qlonglong attachmentId, const QString& name) {
#ifdef Q_OS_WASM
    if (m_ended || core.ended() || m_browserDownloads.contains(attachmentId))
        return;
    const handlers::AttachmentId attachment{attachmentId};
    auto filename = name;
    filename.replace(u'/', u'_').replace(u'\\', u'_');
    if (filename.isEmpty())
        filename = QStringLiteral("attachment");
    const auto held = text(core.file(attachment, false));
    if (!held.isEmpty() && QFileInfo(held).isFile()) {
        if (!saveBrowserFile(held, filename))
            m_notices->show(trMsg("Could not save the file"));
        return;
    }
    m_browserDownloads.insert(attachmentId, std::move(filename));
    core.fetch(attachment, false);
    if (!core.progress(attachment, false))
        m_browserDownloads.remove(attachmentId);
#else
    Q_UNUSED(core);
    Q_UNUSED(attachmentId);
    Q_UNUSED(name);
#endif
}

void MessageMedia::end(bool clearModel) {
    m_ended = true;
    cancelAttachmentPicker();
    cancelCopy();
#ifdef Q_OS_WASM
    m_browserDownloads.clear();
#endif
    m_uploadExtras.clear();
    m_pendingPastes.clear();
    if (clearModel && m_uploads)
        m_uploads->setRecords({});
}
