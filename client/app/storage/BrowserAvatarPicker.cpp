#include "storage/BrowserAvatarPicker.h"

#include "storage/DocumentFiles.h"
#include <QTemporaryFile>

#ifdef Q_OS_WASM
#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QImageReader>
#include <emscripten.h>
#include <functional>

namespace {
    enum class PickResult : int
    {
        Cancelled,
        Selected,
        TooLarge,
        Unreadable,
    };

    constexpr int kProfileImageBytes = 5 * 1024 * 1024;
    using Completion = std::function<void(PickResult, const char*, const char*, int)>;
    QHash<unsigned, Completion> pendingPicks;
    QHash<QString, std::weak_ptr<QTemporaryFile>> pickedFiles;
    unsigned nextRequest = 0;

    // clang-format off
    EM_JS(void, openBrowserAvatarPicker, (unsigned request, int maximum), {
        const input = document.createElement('input');
        input.type = 'file';
        input.accept = '.png,.jpg,.jpeg,.gif,.webp';
        input.hidden = true;

        const events = new AbortController();
        const reader = new FileReader();
        const cleanup = () => {
            events.abort();
            input.remove();
            delete Module.driscordAvatarPicks[request];
        };
        const finish = (status, name, bytes) => {
            cleanup();
            const namePtr = name ? stringToNewUTF8(name) : 0;
            let dataPtr = 0;
            try {
                if (bytes) {
                    dataPtr = _malloc(bytes.byteLength);
                    if (dataPtr) HEAPU8.set(new Uint8Array(bytes), dataPtr);
                    else status = 3;
                }
                _driscord_web_avatar_pick_result(request, status, namePtr, dataPtr, dataPtr ? bytes.byteLength : 0);
            } finally {
                if (dataPtr) _free(dataPtr);
                if (namePtr) _free(namePtr);
            }
        };
        Module.driscordAvatarPicks ??= Object.create(null);
        Module.driscordAvatarPicks[request] = () => {
            cleanup();
            if (reader.readyState === FileReader.LOADING) reader.abort();
        };
        const options = { once: true, signal: events.signal };
        input.addEventListener('cancel', () => finish(0, null, null), options);
        input.addEventListener('change', () => {
            const file = input.files[0];
            input.remove();
            if (!file) return finish(0, null, null);
            if (file.size > maximum) return finish(2, file.name, null);
            if (file.size === 0) return finish(3, file.name, null);
            reader.addEventListener('load', () => finish(1, file.name, reader.result), options);
            reader.addEventListener('error', () => finish(3, file.name, null), options);
            reader.readAsArrayBuffer(file);
        }, options);
        document.body.append(input);
        try { input.click(); }
        catch { finish(3, null, null); }
    });
    EM_JS(void, cancelBrowserAvatarPicker, (unsigned request), {
        Module.driscordAvatarPicks?.[request]?.();
    });
    EM_JS_DEPS(browser_avatar_picker_runtime, "$stringToNewUTF8,malloc,free");
    // clang-format on
} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void
driscord_web_avatar_pick_result(unsigned request, int status, const char* name, const char* bytes, int size) {
    const auto completion = pendingPicks.take(request);
    if (completion)
        completion(static_cast<PickResult>(status), name, bytes, size);
}
#endif

BrowserAvatarPicker::BrowserAvatarPicker(QObject* parent)
    : QObject(parent) {}

BrowserAvatarPicker::~BrowserAvatarPicker() { discard(); }

void BrowserAvatarPicker::open() {
#ifdef Q_OS_WASM
    if (pending())
        return;
    m_error.clear();
    do {
        ++nextRequest;
    } while (nextRequest == 0 || pendingPicks.contains(nextRequest));
    m_request = nextRequest;
    pendingPicks.insert(m_request, [this](PickResult result, const char* name, const char* bytes, int size) {
        m_request = 0;
        if (result == PickResult::TooLarge || size > kProfileImageBytes) {
            m_error =
                QCoreApplication::translate("Notices", "The file is too large for the server. Choose a smaller file.");
        } else if (result != PickResult::Cancelled) {
            auto file =
                std::make_shared<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("driscord-avatar-XXXXXX")));
            if (result == PickResult::Selected && bytes && size > 0 && file->open() &&
                file->write(bytes, size) == size && file->flush() && QImageReader(file->fileName()).canRead()) {
                file->close();
                if (m_file)
                    pickedFiles.remove(m_file->fileName());
                m_file = std::move(file);
                const QString path = m_file->fileName();
                pickedFiles.insert(path, m_file);
                emit selected(QUrl::fromLocalFile(path));
            } else {
                m_error = QCoreApplication::translate("Profile", "Could not read the image %1")
                              .arg(name ? QString::fromUtf8(name) : QString());
            }
        }
        emit changed();
    });
    emit changed();
    openBrowserAvatarPicker(m_request, kProfileImageBytes);
#endif
}

void BrowserAvatarPicker::clear() {
    discard();
    m_error.clear();
    emit changed();
}

void BrowserAvatarPicker::discard() {
#ifdef Q_OS_WASM
    if (pending()) {
        pendingPicks.remove(m_request);
        cancelBrowserAvatarPicker(m_request);
        m_request = 0;
    }
    if (m_file) {
        pickedFiles.remove(m_file->fileName());
        m_file.reset();
    }
#endif
}

BrowserAvatarPicker::FileLease BrowserAvatarPicker::retain(const QUrl& image) {
#ifdef Q_OS_WASM
    if (const auto path = document_files::path(image); path)
        return pickedFiles.value(*path).lock();
#else
    Q_UNUSED(image);
#endif
    return {};
}
