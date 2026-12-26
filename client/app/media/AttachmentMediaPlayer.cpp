#include "media/AttachmentMediaPlayer.h"
#include "api/ApiClient.h"
#include "config.hpp"
#include "third_party/libyuv/include/libyuv/scale.h"
#include "utils/log.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QIODevice>
#include <QImage>
#include <QPointer>
#include <QSaveFile>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <utility>
#ifdef Q_OS_WASM
#include <QFile>
#include <QMimeDatabase>
#include <cstdlib>
#include <emscripten.h>
#endif

namespace {
    namespace api = driscord::api;
    namespace config = driscord::message_config;
    using Source = driscord::messages::Messages::AttachmentSource;
    constexpr auto kSeekBlockBytes = 2 * config::kStreamBlockBytes;
    constexpr auto kSequentialBlockBytes = 4 * config::kStreamBlockBytes;
    constexpr std::size_t kRecentBlocks = 8;
    constexpr QSize kPosterSize(400, 225);

    QImage posterImage(QVideoFrame& frame) {
        auto format = frame.surfaceFormat();
        const auto size = frame.size().scaled(kPosterSize, Qt::KeepAspectRatio);
        const bool nv12 = frame.pixelFormat() == QVideoFrameFormat::Format_NV12;
        if ((!nv12 && frame.pixelFormat() != QVideoFrameFormat::Format_YUV420P) || size.isEmpty() ||
            size.width() >= frame.width() || format.viewport() != QRect(QPoint(), frame.size()) ||
            format.rotation() != QtVideo::Rotation::None || format.isMirrored() ||
            frame.rotation() != QtVideo::Rotation::None || frame.mirrored() || !frame.map(QVideoFrame::ReadOnly))
            return frame.toImage();

        // Downsample the planes first. Qt still converts the colors using the decoder's metadata,
        // but only allocates an RGB image the size of the poster.
        format.setFrameSize(size);
        format.setViewport(QRect(QPoint(), size));
        QVideoFrame scaled(format);
        int rc = -1;
        if (scaled.map(QVideoFrame::WriteOnly)) {
            if (nv12) {
                rc = libyuv::NV12Scale(frame.bits(0),
                                       frame.bytesPerLine(0),
                                       frame.bits(1),
                                       frame.bytesPerLine(1),
                                       frame.width(),
                                       frame.height(),
                                       scaled.bits(0),
                                       scaled.bytesPerLine(0),
                                       scaled.bits(1),
                                       scaled.bytesPerLine(1),
                                       size.width(),
                                       size.height(),
                                       libyuv::kFilterBox);
            } else {
                rc = libyuv::I420Scale(frame.bits(0),
                                       frame.bytesPerLine(0),
                                       frame.bits(1),
                                       frame.bytesPerLine(1),
                                       frame.bits(2),
                                       frame.bytesPerLine(2),
                                       frame.width(),
                                       frame.height(),
                                       scaled.bits(0),
                                       scaled.bytesPerLine(0),
                                       scaled.bits(1),
                                       scaled.bytesPerLine(1),
                                       scaled.bits(2),
                                       scaled.bytesPerLine(2),
                                       size.width(),
                                       size.height(),
                                       libyuv::kFilterBox);
            }
            scaled.unmap();
        }
        frame.unmap();
        if (rc == 0) {
            if (auto image = scaled.toImage(); !image.isNull())
                return image;
        }
        return frame.toImage();
    }

#ifdef Q_OS_WASM
    // clang-format off
    EM_JS(char*, createBrowserVideoUrl, (const char* data, int size, const char* mime), {
        try {
            // Blob cannot consume a view backed by the shared WASM heap.
            const bytes = HEAPU8.slice(data, data + size);
            const url = URL.createObjectURL(new Blob([bytes], {type: UTF8ToString(mime)}));
            const result = stringToNewUTF8(url);
            if (!result)
                URL.revokeObjectURL(url);
            return result;
        } catch {
            return 0;
        }
    });
    EM_JS(void, prepareBrowserVideo, (const char* source), {
        const url = UTF8ToString(source);
        const attachments = Module.driscordAttachmentVideos || (Module.driscordAttachmentVideos = new Map());
        for (const video of document.querySelectorAll('video')) {
            if (video.src !== url)
                continue;
            const position = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, 'currentTime');
            const state = {video, paused: false, seek: position.set.bind(video)};
            attachments.set(url, state);
            Object.defineProperty(video, 'currentTime', {
                configurable: true,
                get: position.get.bind(video),
                set(seconds) {
                    // Qt rewinds on the final pause. User seeks use the original setter.
                    if (seconds !== 0 || !video.ended)
                        state.seek(seconds);
                }
            });
            const play = video.play.bind(video);
            // Qt can call play() from its ready callback after a paused seek.
            video.play = () => state.paused ? Promise.resolve() : play();
            video.addEventListener('ended', event => {
                state.paused = true;
                // Keep the final frame. Qt resets this blob player to zero on end.
                event.stopImmediatePropagation();
            }, {capture: true});
            return;
        }
    });
    EM_JS(double, browserVideoPosition, (const char* source), {
        const state = Module.driscordAttachmentVideos?.get(UTF8ToString(source));
        return state ? state.video.currentTime * 1000 : -1;
    });
    EM_JS(int, seekBrowserVideo, (const char* source, double seconds), {
        const state = Module.driscordAttachmentVideos?.get(UTF8ToString(source));
        if (!state || !state.video.seekable.length || !Number.isFinite(state.video.duration))
            return 0;
        const {video} = state;
        const atEnd = seconds >= Math.floor(video.duration * 1000) / 1000;
        const resume = video.ended && !atEnd;
        state.paused = atEnd || (video.paused && !resume);
        state.seek(atEnd ? video.duration : seconds);
        if (resume)
            void video.play().catch(() => {});
        return 1;
    });
    EM_JS(int, playBrowserVideo, (const char* source), {
        const state = Module.driscordAttachmentVideos?.get(UTF8ToString(source));
        if (!state)
            return 0;
        state.paused = false;
        void state.video.play().catch(() => {});
        return 1;
    });

    EM_JS(void, releaseBrowserVideoUrl, (const char* source), {
        const url = UTF8ToString(source);
        const attachments = Module.driscordAttachmentVideos;
        const state = attachments?.get(url);
        if (state) {
            attachments.delete(url);
            const {video} = state;
            video.pause();
            video.removeAttribute('src');
            video.load();
            video.remove();
        }
        URL.revokeObjectURL(url);
    });
    EM_JS_DEPS(browser_video_url_runtime, "$UTF8ToString,$stringToNewUTF8");
// clang-format on
#endif
} // namespace

class AttachmentStream : public QIODevice {
public:
    AttachmentStream(ApiClient* api, const Source& source);
    void cancel();
    std::unique_ptr<AttachmentStream> restartForSeek(qint64 position);
    bool hasInitialSeek() const { return m_initialSeek.has_value(); }
    void setInitialSeek(qint64 position) { m_initialSeek = position; }
    std::optional<qint64> takeInitialSeek() { return std::exchange(m_initialSeek, std::nullopt); }
    qint64 size() const override;
    bool seek(qint64 position) override;

protected:
    qint64 readData(char* data, qint64 maximum) override;
    qint64 writeData(const char*, qint64) override;

private:
    enum class State
    {
        Idle,
        Reading,
        Ready,
        Failed,
        Cancelled
    };
    struct Read {
        std::mutex mutex;
        std::condition_variable changed;
        State state = State::Idle;
        std::string bytes;
    };
    struct Block {
        qint64 offset = -1;
        std::string bytes;

        qint64 end() const { return offset + std::ssize(bytes); }
        bool contains(qint64 position) const { return position >= offset && position < end(); }
    };
    void request(qint64 offset, qint64 length);

    QPointer<ApiClient> m_api;
    const Source m_source;
    const std::shared_ptr<Read> m_read;
    std::shared_ptr<api::Transfer> m_transfer;
    Block m_firstBlock;
    std::array<Block, kRecentBlocks> m_recentBlocks;
    std::size_t m_nextBlock = 0;
    std::optional<qint64> m_initialSeek;
};

AttachmentStream::AttachmentStream(ApiClient* api, const Source& source)
    : m_api(api)
    , m_source(source)
    , m_read(std::make_shared<Read>()) {
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
}

void AttachmentStream::cancel() {
    {
        const std::lock_guard lock(m_read->mutex);
        m_read->state = State::Cancelled;
    }
    m_read->changed.notify_all();
    if (m_transfer && m_transfer->abort)
        m_transfer->abort();
}

std::unique_ptr<AttachmentStream> AttachmentStream::restartForSeek(qint64 position) {
    const std::lock_guard lock(m_read->mutex);
    if (m_read->state != State::Reading || !m_api)
        return {};
    auto replacement = std::make_unique<AttachmentStream>(m_api.data(), m_source);
    // Stop the pending read under the same lock before transferring ownership of the cache.
    m_read->state = State::Cancelled;
    replacement->m_firstBlock = std::move(m_firstBlock);
    replacement->m_recentBlocks = std::move(m_recentBlocks);
    replacement->m_nextBlock = m_nextBlock;
    replacement->m_initialSeek = position;
    return replacement;
}

qint64 AttachmentStream::size() const { return m_source.attachment.size; }

bool AttachmentStream::seek(qint64 position) {
    return position >= 0 && position <= size() && QIODevice::seek(position);
}

qint64 AttachmentStream::writeData(const char*, qint64) { return -1; }

qint64 AttachmentStream::readData(char* data, qint64 maximum) {
    if (maximum <= 0 || pos() >= size())
        return 0;
    // QMediaPlayer reads on its decoder worker; the GUI must keep serving HTTP replies.
    if (QThread::currentThread() == thread())
        return -1;
    std::unique_lock lock(m_read->mutex);
    if (m_read->state == State::Cancelled || m_read->state == State::Failed)
        return -1;
    const auto position = pos();
    // An MP4 demuxer can read its index near the end before returning to the first samples.
    auto block = &m_firstBlock;
    if (position >= config::kStreamBlockBytes) {
        const auto cached = std::ranges::find_if(m_recentBlocks, [position](const Block& candidate) {
            return candidate.contains(position);
        });
        block = cached != m_recentBlocks.end() ? &*cached : &m_recentBlocks[m_nextBlock];
    }
    if (!block->contains(position)) {
        const auto offset = position / config::kStreamBlockBytes * config::kStreamBlockBytes;
        // Keep the header probe small, but read across neighboring audio and video chunks on a seek.
        const bool sequential =
            position == m_firstBlock.end() || std::ranges::any_of(m_recentBlocks, [position](const Block& candidate) {
                return position == candidate.end();
            });
        auto blockBytes = offset == 0 ? config::kStreamBlockBytes : kSeekBlockBytes;
        if (sequential)
            blockBytes = kSequentialBlockBytes;
        const auto length = std::min<qint64>(blockBytes, size() - offset);
        m_read->state = State::Reading;
        lock.unlock();
        QMetaObject::invokeMethod(this, [this, offset, length] { request(offset, length); }, Qt::QueuedConnection);
        lock.lock();
        if (!m_read->changed.wait_for(lock, std::chrono::milliseconds(config::kTransferIdleTimeoutMs), [this] {
                return m_read->state != State::Reading;
            })) {
            m_read->state = State::Failed;
            LOG_WARNING() << "Attachment range timed out at " << offset << " for " << length << " bytes";
        }
        if (m_read->state != State::Ready)
            return -1;
        *block = {.offset = offset, .bytes = std::move(m_read->bytes)};
        if (block != &m_firstBlock)
            m_nextBlock = (m_nextBlock + 1) % m_recentBlocks.size();
    }
    const auto start = position - block->offset;
    const auto count = std::min<qint64>(maximum, std::ssize(block->bytes) - start);
    std::memcpy(data, block->bytes.data() + start, static_cast<std::size_t>(count));
    return count;
}

void AttachmentStream::request(qint64 offset, qint64 length) {
    {
        const std::lock_guard lock(m_read->mutex);
        if (m_read->state != State::Reading)
            return;
    }
    const auto done = [read = m_read, offset, length](std::expected<api::Binary, api::Failure> answer) {
        {
            const std::lock_guard lock(read->mutex);
            if (read->state != State::Reading)
                return;
            if (answer && std::ssize(answer->bytes) == length) {
                read->bytes = std::move(answer->bytes);
                read->state = State::Ready;
            } else {
                read->state = State::Failed;
                LOG_WARNING() << "Attachment range failed at " << offset << " for " << length << " bytes, HTTP status "
                              << (answer ? 0 : answer.error().status.value_or(0)) << ", code "
                              << (answer ? "invalid_range_length" : answer.error().code);
            }
        }
        read->changed.notify_all();
    };
    if (!m_api) {
        done(std::unexpected(api::Failure{}));
        return;
    }
    m_transfer = std::make_shared<api::Transfer>();
    std::visit(
        [&](const auto& operation) {
            api::call(*m_api,
                      operation,
                      done,
                      {.bearer_token = std::nullopt,
                       .transfer = m_transfer,
                       .byte_range = api::ByteRange{offset, length, size()}});
        },
        m_source.request);
}

AttachmentMediaPlayer::AttachmentMediaPlayer(QObject* parent)
    : QMediaPlayer(parent) {
    connect(this, &QMediaPlayer::videoOutputChanged, this, &AttachmentMediaPlayer::observeVideoSink);
    connect(this, &QMediaPlayer::sourceChanged, this, &AttachmentMediaPlayer::resetPresentationPosition);
    connect(this, &QMediaPlayer::hasVideoChanged, this, [this](bool available) {
        if (!available)
            resetPresentationPosition();
        else
            emit presentationPositionChanged();
    });
    connect(this, &QMediaPlayer::positionChanged, this, [this] {
#ifdef Q_OS_WASM
        if (!m_browserVideoSource.isEmpty()) {
            emit presentationPositionChanged();
            return;
        }
#endif

        if (!hasVideo())
            emit presentationPositionChanged();
    });
    connect(this, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if (!m_stream || sourceDevice() != m_stream.get() || !m_stream->hasInitialSeek())
            return;
        if (status == QMediaPlayer::InvalidMedia) {
            m_stream->takeInitialSeek();
            resetPresentationPosition();
        } else if (status == QMediaPlayer::LoadedMedia) {
            const auto target = m_stream->takeInitialSeek();
            setPosition(*target);
        }
    });
}
AttachmentMediaPlayer::~AttachmentMediaPlayer() { clearSource(); }

qint64 AttachmentMediaPlayer::presentationPosition() const {
#ifdef Q_OS_WASM
    if (!m_browserVideoSource.isEmpty()) {
        const auto browserPosition = browserVideoPosition(m_browserVideoSource.toEncoded().constData());
        return browserPosition >= 0 ? static_cast<qint64>(browserPosition) : position();
    }
#endif

    // A seek updates QMediaPlayer's position before its target frame reaches the sink.
    return hasVideo() || (m_stream && m_stream->hasInitialSeek()) ? m_presentedPosition : position();
}

void AttachmentMediaPlayer::playFromControl() {
#ifdef Q_OS_WASM
    if (!m_browserVideoSource.isEmpty() && playBrowserVideo(m_browserVideoSource.toEncoded().constData()))
        return;
#endif
    play();
}

void AttachmentMediaPlayer::seekTo(qint64 position) {
    if (m_stream && m_stream->hasInitialSeek()) {
        m_stream->setInitialSeek(position);
        return;
    }
    if (hasVideo() && isPlaying() && m_stream && position != this->position()) {
        if (auto replacement = m_stream->restartForSeek(position)) {
            // An interrupted AVIO read fails the old demuxer. Start a fresh one
            // with the same cached bytes so the target does not wait on that read.
            auto previous = std::exchange(m_stream, std::move(replacement));
            previous->cancel();
            setSourceDevice(m_stream.get(), source());
            play();
            return;
        }
    }
#ifdef Q_OS_WASM
    if (!m_browserVideoSource.isEmpty()) {
        if (seekBrowserVideo(m_browserVideoSource.toEncoded().constData(), position / 1000.0))
            emit presentationPositionChanged();
        return;
    }
#endif

    const bool resume = hasVideo() && mediaStatus() == QMediaPlayer::EndOfMedia &&
                        playbackState() == QMediaPlayer::StoppedState && position < duration();

    setPosition(position);
    if (resume)
        play();
}

void AttachmentMediaPlayer::observeVideoSink() {
    const auto generation = ++m_presentationGeneration;
    disconnect(m_presentationConnection);
#ifdef Q_OS_WASM
    if (!m_browserVideoSource.isEmpty())
        return;
#endif

    const QPointer<QVideoSink> sink = videoSink();
    if (!sink)
        return;
    m_presentationConnection = connect(
        sink.data(),
        &QVideoSink::videoFrameChanged,
        this,
        [this, sink, generation](const QVideoFrame& frame) {
            if (generation != m_presentationGeneration || !sink || videoSink() != sink.data() || !hasVideo() ||
                !frame.isValid() || frame.startTime() < 0)
                return;
            const auto position = frame.startTime() / 1000;
            if (m_presentedPosition == position)
                return;
            m_presentedPosition = position;
            emit presentationPositionChanged();
        },
        Qt::QueuedConnection);
}

void AttachmentMediaPlayer::resetPresentationPosition() {
    if (!m_stream || !m_stream->hasInitialSeek())
        m_presentedPosition = 0;
    observeVideoSink();
    emit presentationPositionChanged();
}

bool AttachmentMediaPlayer::openBrowserVideo(const QUrl& fileUrl) {
#ifdef Q_OS_WASM
    if (!fileUrl.isLocalFile() || !videoSink() || !m_browserVideoSource.isEmpty())
        return false;
    QFile file(fileUrl.toLocalFile());
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto size = file.size();
    if (size <= 0 || size > config::kFileBytes)
        return false;
    const auto bytes = file.read(size);
    if (bytes.size() != size || file.error() != QFileDevice::NoError)
        return false;
    const auto mime = QMimeDatabase{}.mimeTypeForData(bytes).name().toUtf8();
    const std::unique_ptr<char, decltype(&std::free)> url(
        createBrowserVideoUrl(bytes.constData(), static_cast<int>(bytes.size()), mime.constData()),
        &std::free);
    if (!url)
        return false;
    m_browserVideoSource = QUrl::fromEncoded(url.get());
    setSource(m_browserVideoSource);
    prepareBrowserVideo(m_browserVideoSource.toEncoded().constData());
    play();
    return true;
#else
    Q_UNUSED(fileUrl);
    return false;
#endif
}

void AttachmentMediaPlayer::stopSourceInternal() {
    // Wake a blocked read before Qt joins its loader/demuxer during setSource().
    if (m_stream)
        m_stream->cancel();
#ifdef Q_OS_WASM
    const auto browserSource = std::exchange(m_browserVideoSource, {});
    if (!browserSource.isEmpty())
        pause();
#endif
    setSource({});
#ifdef Q_OS_WASM
    if (!browserSource.isEmpty())
        releaseBrowserVideoUrl(browserSource.toEncoded().constData());
#endif
    m_stream.reset();
    if (m_posterSink) {
        setVideoSink(nullptr);
        m_posterSink->deleteLater();
        m_posterSink = nullptr;
    }
    resetPresentationPosition();
}

QObject* AttachmentMediaPlayer::beginPosterLookup() {
    clearSource();
    m_posterLookup = std::make_unique<QObject>();
    return m_posterLookup.get();
}

void AttachmentMediaPlayer::clearSource() {
    m_posterLookup.reset();
    ++m_posterGeneration;
    stopSourceInternal();
}

void AttachmentMediaPlayer::stream(ApiClient* api, const Source& source, bool poster, QString posterSavePath) {
    clearSource();
    if (source.attachment.size <= 0)
        return;
    if (poster)
        preparePoster(std::move(posterSavePath));
    m_stream = std::make_unique<AttachmentStream>(api, source);
    // An inert filename helps demuxing; credentials only go in HTTP headers.
    setSourceDevice(m_stream.get(), QUrl::fromLocalFile(QString::fromStdString(source.attachment.filename)));
    play();
}

void AttachmentMediaPlayer::preparePoster(QString posterSavePath) {
    const auto generation = ++m_posterGeneration;
    m_posterSink = new QVideoSink(this);
    setVideoSink(m_posterSink);
    const auto discard = [this, sink = m_posterSink, generation] {
        if (m_posterSink == sink && m_posterGeneration == generation)
            finishPoster({});
    };
    connect(this, &QMediaPlayer::errorOccurred, m_posterSink, discard, Qt::QueuedConnection);
    QTimer::singleShot(10000, m_posterSink, discard);
    connect(
        m_posterSink,
        &QVideoSink::videoFrameChanged,
        m_posterSink,
        [this, sink = m_posterSink, generation, savePath = std::move(posterSavePath)](const QVideoFrame& frame) {
            if (m_posterSink != sink || m_posterGeneration != generation || !frame.isValid())
                return;
            // Hardware-backed frames may require the UI/render context for readback; CPU frames convert off-thread.
            QImage readyImage;
            QVideoFrame cpuFrame;
            if (frame.handleType() != QVideoFrame::NoHandle) {
                readyImage = frame.toImage();
                if (readyImage.isNull())
                    return;
            } else {
                cpuFrame = frame;
            }
            stopSourceInternal();
            QThreadPool::globalInstance()->start([self = QPointer<AttachmentMediaPlayer>(this),
                                                  generation,
                                                  savePath,
                                                  image = std::move(readyImage),
                                                  cpuFrame = std::move(cpuFrame)]() mutable {
                if (image.isNull())
                    image = posterImage(cpuFrame);
                QUrl result;
                if (!image.isNull()) {
                    if (image.width() > kPosterSize.width() || image.height() > kPosterSize.height())
                        image = image.scaled(kPosterSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    QBuffer encoded;
                    encoded.open(QIODevice::WriteOnly);
                    if (image.save(&encoded, "JPEG", 75)) {
                        const QByteArray& jpeg = encoded.data();
                        if (!savePath.isEmpty()) {
                            if (QDir().mkpath(QFileInfo(savePath).absolutePath())) {
                                QSaveFile file(savePath);
                                file.setDirectWriteFallback(false);
                                if (file.open(QIODevice::WriteOnly) && file.write(jpeg) == jpeg.size() &&
                                    file.commit()) {
                                    result = QUrl::fromLocalFile(savePath);
                                }
                            }
                        } else {
                            result = QUrl::fromEncoded("data:image/jpeg;base64," + jpeg.toBase64());
                        }
                    }
                }
                if (auto* app = QCoreApplication::instance())
                    QMetaObject::invokeMethod(
                        app,
                        [self, generation, result = std::move(result)] {
                            if (self && self->m_posterGeneration == generation)
                                emit self->posterReady(result, false);
                        },
                        Qt::QueuedConnection);
            });
        },
        Qt::QueuedConnection);
}

void AttachmentMediaPlayer::finishPoster(const QUrl& source) {
    clearSource();
    emit posterReady(source, false);
}
