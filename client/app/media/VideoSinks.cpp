#include "media/VideoSinks.h"

#include "media/VideoFrameTarget.h"
#include <QHash>
#include <QList>
#include <QMutexLocker>
#include <QPointer>
#include <QThread>
#include <QVarLengthArray>
#include <QVideoSink>
#include <algorithm>
#include <iterator>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

namespace {
    // clang-format off
    EM_JS(int, browserPictureInPictureAvailable, (), {
        return globalThis.driscordMedia?.pictureInPictureSupported?.() ? 1 : 0;
    });
    EM_JS(int, openBrowserPictureInPicture, (const char* id), {
        return globalThis.driscordMedia?.openPictureInPicture?.(UTF8ToString(id)) ? 1 : 0;
    });
    EM_JS_DEPS(video_sinks_pip, "$UTF8ToString");
    // clang-format on
} // namespace
#endif

namespace {
    struct RegisteredSink {
        QObject* object = nullptr;
        VideoFrameTarget* direct = nullptr;
        QVideoSink* videoSink = nullptr;
    };

    RegisteredSink resolveTarget(QObject* target) noexcept {
        if (auto* direct = qobject_cast<VideoFrameTarget*>(target))
            return {.object = target, .direct = direct, .videoSink = nullptr};
        if (auto* sink = qobject_cast<QVideoSink*>(target))
            return {.object = target, .direct = nullptr, .videoSink = sink};
        return {};
    }

    void deliverToTarget(const RegisteredSink& target, const QVideoFrame& frame) {
        if (target.direct)
            target.direct->setVideoFrame(frame);
        else if (target.videoSink)
            target.videoSink->setVideoFrame(frame);
    }

    bool deliverGuidedToTarget(const RegisteredSink& target, const GuidedCameraFrame& frame) {
        if (frame.effect == GuidedCameraFrame::Effect::Off) {
            deliverToTarget(target, frame.foreground);
            return true;
        }
        // Privacy guard: never deliver raw uncomposited foreground to a non-guided sink.
        if (target.direct != nullptr && target.direct->supportsGuidedCamera()) {
            target.direct->setGuidedCameraFrame(frame);
            return true;
        }
        return false;
    }

    QVideoFrame
    wrapPending(const std::variant<driscord::media::VideoFrameView, QVideoFrame, GuidedCameraFrame>& pending) {
        if (const auto* view = std::get_if<driscord::media::VideoFrameView>(&pending))
            return std::visit([](const auto& pixels) { return VideoSinks::wrap(pixels); }, *view);
        if (const auto* guided = std::get_if<GuidedCameraFrame>(&pending))
            return guided->foreground;
        return std::get<QVideoFrame>(pending);
    }
} // namespace

struct VideoSinks::Frames {
    struct Stream {
        QList<RegisteredSink> sinks;
        std::optional<PendingFrame> pending;
    };

    QHash<QString, Stream> streams;
    QHash<QString, QVideoFrame> held;
    bool deliveryScheduled = false;

    [[nodiscard]] bool isHeld(const QString& id) const { return !held.isEmpty() && held.contains(id); }
};

VideoSinks::VideoSinks(QObject* parent)
    : QObject(parent)
    , m_frames(std::make_unique<Frames>()) {}

VideoSinks::~VideoSinks() { m_selfCameraGuided->store(false, std::memory_order_release); }

bool VideoSinks::webPictureInPictureAvailable() const {
#ifdef __EMSCRIPTEN__
    return browserPictureInPictureAvailable();
#else
    return false;
#endif
}

bool VideoSinks::openWebPictureInPicture(const QString& id) {
#ifdef __EMSCRIPTEN__
    // Keep the request synchronous with the click that grants browser activation.
    return !id.isEmpty() && openBrowserPictureInPicture(id.toUtf8().constData());
#else
    Q_UNUSED(id);
    return false;
#endif
}

void VideoSinks::registerSink(const QString& id, QObject* sink) {
    if (id.isEmpty() || sink == nullptr)
        return;

    const RegisteredSink resolved = resolveTarget(sink);
    if (resolved.object == nullptr)
        return;

    QVideoFrame held;
    QObject::connect(sink, &QObject::destroyed, this, &VideoSinks::onSinkDestroyed, Qt::UniqueConnection);
    if (resolved.direct != nullptr && id == kSelfCamera) {
        resolved.direct->setGuidedSupportListener([self = QPointer<VideoSinks>(this)] {
            if (self)
                self->refreshSelfCameraGuided();
        });
    }
    {
        QMutexLocker lock(&m_mutex);
        auto& sinks = m_frames->streams[id].sinks;
        const bool exists =
            std::ranges::any_of(sinks, [sink](const RegisteredSink& entry) { return entry.object == sink; });
        if (!exists)
            sinks.append(resolved);
        if (!m_frames->held.isEmpty())
            held = m_frames->held.value(id);
        if (id == kSelfCamera)
            updateSelfCameraGuidedLocked();
    }

    if (held.isValid())
        deliverToTarget(resolved, held);
}

void VideoSinks::unregisterSink(const QString& id, QObject* sink) {
    std::optional<PendingFrame> discarded;
    RegisteredSink removed{};
    QMutexLocker lock(&m_mutex);
    if (const auto found = m_frames->streams.find(id); found != m_frames->streams.end()) {
        for (const auto& entry : found->sinks) {
            if (entry.object == sink) {
                removed = entry;
                break;
            }
        }
        found->sinks.removeIf([sink](const RegisteredSink& entry) { return entry.object == sink; });
        if (found->sinks.isEmpty()) {
            discarded.swap(found->pending);
            m_frames->streams.erase(found);
        }
        if (id == kSelfCamera)
            updateSelfCameraGuidedLocked();
    }

    lock.unlock();
    if (removed.direct != nullptr && id == kSelfCamera)
        removed.direct->setGuidedSupportListener({});
    if (removed.object != nullptr)
        deliverToTarget(removed, QVideoFrame());
    else if (sink != nullptr)
        deliverToTarget(resolveTarget(sink), QVideoFrame());
}

bool VideoSinks::hasSink(const QString& id) {
    QMutexLocker lock(&m_mutex);
    return m_frames->streams.contains(id);
}

void VideoSinks::onSinkDestroyed(QObject* sink) {
    QVarLengthArray<PendingFrame, 1> discarded;
    QMutexLocker lock(&m_mutex);
    for (auto it = m_frames->streams.begin(); it != m_frames->streams.end();) {
        it->sinks.removeIf([sink](const RegisteredSink& entry) { return entry.object == sink; });
        if (it->sinks.isEmpty() && it->pending)
            discarded.append(std::move(*it->pending));
        it = it->sinks.isEmpty() ? m_frames->streams.erase(it) : std::next(it);
    }
    updateSelfCameraGuidedLocked();
}

void VideoSinks::updateSelfCameraGuidedLocked() {
    const auto stream = m_frames->streams.constFind(kSelfCamera);
    const bool supported = stream != m_frames->streams.cend() && !stream->sinks.isEmpty() &&
                           !m_frames->isHeld(kSelfCamera) &&
                           std::ranges::all_of(stream->sinks, [](const RegisteredSink& entry) {
                               return entry.direct != nullptr && entry.direct->supportsGuidedCamera();
                           });
    m_selfCameraGuided->store(supported, std::memory_order_release);
}

void VideoSinks::refreshSelfCameraGuided() {
    QMutexLocker lock(&m_mutex);
    updateSelfCameraGuidedLocked();
}

std::shared_ptr<const std::atomic<bool>> VideoSinks::selfCameraGuidedFlag() const noexcept {
    return m_selfCameraGuided;
}

template<typename View>
void VideoSinks::showView(const QString& id, const View& view) {
    if (QThread::currentThread() == thread()) {
        std::optional<PendingFrame> discarded;
        RegisteredSink singleTarget{};
        QVarLengthArray<std::pair<QPointer<QObject>, RegisteredSink>, 4> multiTargets;
        {
            QMutexLocker lock(&m_mutex);
            const auto stream = m_frames->streams.find(id);
            if (stream == m_frames->streams.end() || m_frames->isHeld(id))
                return;
            discarded.swap(stream->pending);
            if (stream->sinks.size() == 1) {
                singleTarget = stream->sinks.first();
            } else {
                for (const auto& entry : stream->sinks) multiTargets.append({QPointer<QObject>(entry.object), entry});
            }
        }
        const QVideoFrame wrapped = wrap(view);
        if (singleTarget.object != nullptr) {
            deliverToTarget(singleTarget, wrapped);
            return;
        }
        for (const auto& [guard, target] : multiTargets) {
            if (!guard)
                continue;
            {
                QMutexLocker check(&m_mutex);
                const auto current = m_frames->streams.constFind(id);
                const bool stillRegistered =
                    current != m_frames->streams.cend() &&
                    std::ranges::any_of(current->sinks, [obj = guard.data()](const RegisteredSink& entry) {
                        return entry.object == obj;
                    });
                if (!stillRegistered)
                    continue;
            }
            deliverToTarget(target, wrapped);
        }
        return;
    }

    const bool owned = [&view]() {
        if constexpr (requires { view.keep_alive; })
            return static_cast<bool>(view.keep_alive);
        else
            return static_cast<bool>(view.frame);
    }();
    if (owned) {
        enqueue(id, driscord::media::VideoFrameView{view});
        return;
    }
    {
        QMutexLocker lock(&m_mutex);
        if (!m_frames->streams.contains(id) || m_frames->isHeld(id))
            return;
    }
    enqueue(id, wrap(view));
}

void VideoSinks::show(const QString& id, const driscord::media::DecodedVideoFrameView& f) { showView(id, f); }

void VideoSinks::show(const QString& id, const driscord::media::BgraVideoFrameView& f) { showView(id, f); }

void VideoSinks::show(const QString& id, const driscord::media::GpuVideoFrameView& f) { showView(id, f); }

void VideoSinks::show(const QString& id, const driscord::media::VideoFrameView& frame) {
    if (QThread::currentThread() == thread()) {
        std::visit([this, &id](const auto& view) { showView(id, view); }, frame);
        return;
    }

    const bool owned = std::visit(
        [](const auto& view) {
            if constexpr (requires { view.keep_alive; })
                return static_cast<bool>(view.keep_alive);
            else
                return static_cast<bool>(view.frame);
        },
        frame);
    if (owned) {
        enqueue(id, frame);
        return;
    }

    {
        QMutexLocker lock(&m_mutex);
        if (!m_frames->streams.contains(id) || m_frames->isHeld(id))
            return;
    }
    enqueue(id, std::visit([](const auto& view) { return wrap(view); }, frame));
}

void VideoSinks::show(const QString& id, const QVideoFrame& frame) {
    if (QThread::currentThread() == thread())
        deliver(id, frame, false, true);
    else
        enqueue(id, frame);
}

void VideoSinks::show(const QString& id, const GuidedCameraFrame& frame) {
    if (QThread::currentThread() == thread())
        deliverGuided(id, frame, true);
    else
        enqueue(id, frame);
}

bool VideoSinks::supportsGuidedCamera(const QString& id) const noexcept {
    return id == kSelfCamera && m_selfCameraGuided->load(std::memory_order_acquire);
}

void VideoSinks::enqueue(const QString& id, PendingFrame frame) {
    std::optional<PendingFrame> replaced;
    QMutexLocker lock(&m_mutex);
    const auto stream = m_frames->streams.find(id);
    if (stream == m_frames->streams.end() || m_frames->isHeld(id))
        return;
    replaced.swap(stream->pending);
    stream->pending = std::move(frame);
    if (m_frames->deliveryScheduled)
        return;
    m_frames->deliveryScheduled = true;
    QMetaObject::invokeMethod(this, &VideoSinks::deliverPending, Qt::QueuedConnection);
}

void VideoSinks::deliverPending() {
    struct DirectItem {
        RegisteredSink target;
        PendingFrame frame;
    };
    std::optional<DirectItem> directFirst;
    QVarLengthArray<QString, 4> remaining;
    QVarLengthArray<PendingFrame, 2> discarded;

    {
        QMutexLocker lock(&m_mutex);
        m_frames->deliveryScheduled = false;
        for (auto it = m_frames->streams.begin(); it != m_frames->streams.end(); ++it) {
            if (!it->pending)
                continue;
            if (m_frames->isHeld(it.key())) {
                discarded.append(std::move(*it->pending));
                it->pending.reset();
                continue;
            }
            if (!directFirst && it->sinks.size() == 1) {
                directFirst.emplace(DirectItem{.target = it->sinks.first(), .frame = std::move(*it->pending)});
                it->pending.reset();
            } else {
                remaining.append(it.key());
            }
        }
    }

    discarded.clear();
    if (directFirst) {
        if (const auto* guided = std::get_if<GuidedCameraFrame>(&directFirst->frame)) {
            if (!deliverGuidedToTarget(directFirst->target, *guided))
                m_selfCameraGuided->store(false, std::memory_order_release);
        } else {
            const QVideoFrame wrapped = wrapPending(directFirst->frame);
            deliverToTarget(directFirst->target, wrapped);
        }
    }

    for (const auto& id : remaining) {
        std::optional<PendingFrame> frame;
        {
            QMutexLocker lock(&m_mutex);
            if (const auto stream = m_frames->streams.find(id); stream != m_frames->streams.end())
                frame.swap(stream->pending);
        }
        if (!frame)
            continue;
        if (const auto* guided = std::get_if<GuidedCameraFrame>(&*frame))
            deliverGuided(id, *guided, false);
        else
            deliver(id, wrapPending(*frame), false, false);
    }
}

void VideoSinks::deliverGuided(const QString& id, const GuidedCameraFrame& frame, bool discardPending) {
    Q_ASSERT(QThread::currentThread() == thread());
    std::optional<PendingFrame> discarded;
    RegisteredSink singleTarget{};
    QVarLengthArray<std::pair<QPointer<QObject>, RegisteredSink>, 4> multiTargets;
    {
        QMutexLocker lock(&m_mutex);
        const auto stream = m_frames->streams.find(id);
        if (stream == m_frames->streams.end() || m_frames->isHeld(id))
            return;
        if (discardPending)
            discarded.swap(stream->pending);
        if (stream->sinks.size() == 1) {
            singleTarget = stream->sinks.first();
        } else {
            for (const auto& entry : stream->sinks) multiTargets.append({QPointer<QObject>(entry.object), entry});
        }
    }
    if (singleTarget.object != nullptr) {
        if (!deliverGuidedToTarget(singleTarget, frame) && id == kSelfCamera)
            m_selfCameraGuided->store(false, std::memory_order_release);
        return;
    }
    for (const auto& [guard, target] : multiTargets) {
        if (!guard)
            continue;
        {
            QMutexLocker check(&m_mutex);
            const auto current = m_frames->streams.constFind(id);
            const bool stillRegistered =
                current != m_frames->streams.cend() &&
                std::ranges::any_of(current->sinks,
                                    [obj = guard.data()](const RegisteredSink& entry) { return entry.object == obj; });
            if (!stillRegistered)
                continue;
        }
        if (!deliverGuidedToTarget(target, frame) && id == kSelfCamera)
            m_selfCameraGuided->store(false, std::memory_order_release);
    }
}

void VideoSinks::deliver(const QString& id, const QVideoFrame& frame, bool local, bool discardPending) {
    Q_ASSERT(QThread::currentThread() == thread());
    std::optional<PendingFrame> discarded;
    RegisteredSink singleTarget{};
    QVarLengthArray<std::pair<QPointer<QObject>, RegisteredSink>, 4> multiTargets;
    {
        QMutexLocker lock(&m_mutex);
        const auto stream = m_frames->streams.find(id);
        // One activity sink can have several viewers choosing different fallback producers.
        // A retained local source wins until its capture lease is released.
        if (stream == m_frames->streams.end() || (!local && m_frames->isHeld(id)))
            return;
        if (discardPending)
            discarded.swap(stream->pending);
        if (stream->sinks.size() == 1) {
            singleTarget = stream->sinks.first();
        } else {
            for (const auto& entry : stream->sinks) multiTargets.append({QPointer<QObject>(entry.object), entry});
        }
    }
    if (singleTarget.object != nullptr) {
        deliverToTarget(singleTarget, frame);
        return;
    }
    // UI delivery can synchronously release a preview lease or destroy another sink.
    for (const auto& [guard, target] : multiTargets) {
        if (!guard)
            continue;
        {
            QMutexLocker check(&m_mutex);
            const auto current = m_frames->streams.constFind(id);
            const bool stillRegistered =
                current != m_frames->streams.cend() &&
                std::ranges::any_of(current->sinks,
                                    [obj = guard.data()](const RegisteredSink& entry) { return entry.object == obj; });
            if (!stillRegistered)
                continue;
        }
        deliverToTarget(target, frame);
    }
}

void VideoSinks::hold(const QString& id, const driscord::media::BgraVideoFrameView& frame) {
    auto wrapped = wrap(frame);
    QMutexLocker lock(&m_mutex);
    auto& held = m_frames->held[id];
    auto previous = std::exchange(held, wrapped);
    if (id == kSelfCamera)
        updateSelfCameraGuidedLocked();
    lock.unlock();
    deliver(id, wrapped, true, true);
}
void VideoSinks::forget(const QString& id) {
    QMutexLocker lock(&m_mutex);
    const auto previous = m_frames->held.take(id);
    if (id == kSelfCamera)
        updateSelfCameraGuidedLocked();
    lock.unlock();
}

void VideoSinks::clear(const QString& id) {
    forget(id);
    show(id, QVideoFrame());
}

void VideoSinks::reset() {
    QMutexLocker lock(&m_mutex);
    Frames previous;
    m_frames->streams.swap(previous.streams);
    m_frames->held.swap(previous.held);
    m_selfCameraGuided->store(false, std::memory_order_release);
    lock.unlock();
}
