#include "media/CameraController.h"
#include "media/CameraFrames.h"
#include <QCamera>
#include <QCameraDevice>
#include <QCoreApplication>
#include <QDebug>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMetaObject>
#include <QPermissions>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "media/video/camera/state.hpp"

namespace {
    namespace media = driscord::media;

    void submitFrame(QVideoFrame frame, media::CameraCapture& capture) {
        const bool compressed = frame.pixelFormat() == QVideoFrameFormat::Format_Jpeg;
        if ((compressed || camera_frames::pixelFormat(frame.pixelFormat())) && frame.map(QVideoFrame::ReadOnly)) {
            if (const auto view = camera_frames::view(frame))
                (void) capture.submit_frame(*view);
            frame.unmap();
            return;
        }
        const QImage image = frame.toImage();
        QImage converted;
        if (const auto view = camera_frames::viewOfImage(image, converted))
            (void) capture.submit_frame(*view);
    }

    QCameraDevice
    deviceFor(const std::string& chosen, const QList<QCameraDevice>& inputs, const QCameraDevice& fallback) {
        std::vector<std::string> ids;
        ids.reserve(static_cast<size_t>(inputs.size()));
        std::optional<size_t> systemDefault;
        for (const auto& device : inputs) {
            if (device == fallback)
                systemDefault = ids.size();
            ids.push_back(device.id().toStdString());
        }
        const auto index = media::pick_camera_device(chosen, ids, systemDefault);
        return index ? inputs[static_cast<qsizetype>(*index)] : QCameraDevice();
    }

    QVariantList buildDeviceList(const QList<QCameraDevice>& inputs, const QCameraDevice& fallback) {
        QVariantList result;
        for (const auto& device : inputs) {
            const QVariantMap entry{
                {QStringLiteral("id"), QString::fromUtf8(device.id())},
                {QStringLiteral("name"), device.description()},
            };
            if (device == fallback)
                result.prepend(entry);
            else
                result.append(entry);
        }
        return result;
    }
} // namespace

struct CameraController::FrameState {
    std::atomic<uint64_t> generation{0};
    std::atomic<uint64_t> opening{0};
    std::mutex previewMutex;
    std::optional<QVideoFrame> preview;
    std::optional<GuidedCameraFrame> guidedPreview;
    uint64_t previewGeneration = 0;
    uint64_t previewOpening = 0;
    bool previewQueued = false;
};

CameraController::CameraController(media::CameraCapture& capture,
                                   Preview preview,
                                   GuidedPreview guidedPreview,
                                   SupportsGuidedPreview supportsGuidedPreview,
                                   QObject* parent)
    : QObject(parent)
    , m_capture(capture)
    , m_preview(std::move(preview))
    , m_guidedPreview(std::move(guidedPreview))
    , m_supportsGuidedPreview(std::move(supportsGuidedPreview))
    , m_frames(std::make_shared<FrameState>()) {
    connect(&m_effects, &CameraEffects::changed, this, [this] {
        m_frames->generation.fetch_add(1);
        if (m_effects.loading() || !m_effects.error().isEmpty())
            m_preview(QVideoFrame());
    });
    m_capture.set_source(this);
    // Defer Qt Multimedia backend initialization off the synchronous cold-start path;
    // refreshDevices() probes video inputs on QThreadPool and wires QMediaDevices on completion.
    QTimer::singleShot(0, this, &CameraController::refreshDevices);
}

void CameraController::ensureCaptureSession() {
    if (m_session)
        return;
    m_sink = std::make_unique<QVideoSink>();
    m_session = std::make_unique<QMediaCaptureSession>();
    m_session->setVideoSink(m_sink.get());
    connect(
        m_sink.get(),
        &QVideoSink::videoFrameChanged,
        this,
        [this](const QVideoFrame& frame) {
            if (!frame.isValid())
                return;
            const auto state = m_frames;
            const auto generation = state->generation.load();
            const auto opening = state->opening.load();
            const bool canUseGpuPreview = m_guidedPreview && m_supportsGuidedPreview && m_supportsGuidedPreview();
            m_capture.offer_frame([copy = QVideoFrame(frame),
                                   processCpu = m_effects.frameJob(),
                                   processGpu =
                                       canUseGpuPreview ? m_effects.gpuPreviewJob() : CameraEffects::GpuPreviewJob{},
                                   guard = QPointer<CameraController>(this),
                                   state,
                                   generation,
                                   opening](media::CameraCapture& capture) mutable {
                if (state->generation.load() != generation || !capture.opening(opening))
                    return;

                auto schedulePreviewFlush = [state, guard] {
                    QMetaObject::invokeMethod(
                        QCoreApplication::instance(),
                        [state, guard] {
                            std::optional<QVideoFrame> latest;
                            std::optional<GuidedCameraFrame> latestGuided;
                            uint64_t generation;
                            uint64_t opening;
                            {
                                std::scoped_lock lock(state->previewMutex);
                                latest = std::exchange(state->preview, std::nullopt);
                                latestGuided = std::exchange(state->guidedPreview, std::nullopt);
                                generation = state->previewGeneration;
                                opening = state->previewOpening;
                                state->previewQueued = false;
                            }
                            if (guard && state->generation.load() == generation && guard->m_capture.opening(opening)) {
                                if (latestGuided && guard->m_guidedPreview)
                                    guard->m_guidedPreview(*latestGuided);
                                else if (latest)
                                    guard->m_preview(*latest);
                            }
                        },
                        Qt::QueuedConnection);
                };

                // Single segmentation + EMA pass per frame:
                // - Preview-only (!capture.active()) with QRhi R16F support -> GPU guided shader path.
                // - Active call (capture.active()) or software/no-R16F -> CPU direct-slot zero-copy path.
                if (!capture.active() && processGpu) {
                    processGpu(
                        std::move(copy),
                        [state, generation, opening, &capture, schedulePreviewFlush](const GuidedCameraFrame& guided) {
                            if (state->generation.load() != generation || !capture.opening(opening))
                                return;
                            bool schedule;
                            {
                                std::scoped_lock lock(state->previewMutex);
                                state->preview.reset();
                                state->guidedPreview = guided;
                                state->previewGeneration = generation;
                                state->previewOpening = opening;
                                schedule = !state->previewQueued;
                                state->previewQueued = true;
                            }
                            if (schedule)
                                schedulePreviewFlush();
                        });
                    return;
                }

                processCpu(std::move(copy),
                           [state, generation, opening, &capture, schedulePreviewFlush](const QVideoFrame& ready) {
                               if (state->generation.load() != generation || !capture.opening(opening))
                                   return;
                               submitFrame(ready, capture);
                               bool schedule;
                               {
                                   std::scoped_lock lock(state->previewMutex);
                                   state->guidedPreview.reset();
                                   state->preview = ready;
                                   state->previewGeneration = generation;
                                   state->previewOpening = opening;
                                   schedule = !state->previewQueued;
                                   state->previewQueued = true;
                               }
                               if (schedule)
                                   schedulePreviewFlush();
                           });
            });
        },
        Qt::DirectConnection);
}

CameraController::~CameraController() {
    m_capture.set_source(nullptr);
    if (m_sink)
        disconnect(m_sink.get(), nullptr, this, nullptr);
    closeCamera();
}

void CameraController::open(uint64_t opening, const std::string& device_id) {
    QMetaObject::invokeMethod(
        this,
        [this, opening, id = QString::fromStdString(device_id)] { openCamera(opening, id); },
        Qt::QueuedConnection);
}

void CameraController::close() {
    m_frames->generation.fetch_add(1);
    QMetaObject::invokeMethod(this, [this] { closeCamera(); }, Qt::QueuedConnection);
}

QVariantList CameraController::devices() const { return m_cachedDevices; }

QString CameraController::device() const {
    return QString::fromUtf8(deviceFor(m_capture.device(), m_cachedInputs, m_cachedDefault).id());
}

void CameraController::refreshDevices() {
    if (m_refreshInFlight) {
        m_refreshAgain = true;
        return;
    }
    m_refreshInFlight = true;
    QThreadPool::globalInstance()->start([self = QPointer<CameraController>(this)] {
        auto inputs = QMediaDevices::videoInputs();
        auto fallback = QMediaDevices::defaultVideoInput();
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, inputs = std::move(inputs), fallback = std::move(fallback)]() mutable {
                    if (self)
                        self->finishRefresh(std::move(inputs), std::move(fallback));
                },
                Qt::QueuedConnection);
    });
}

void CameraController::finishRefresh(QList<QCameraDevice> inputs, QCameraDevice fallback) {
    m_refreshInFlight = false;
    if (!m_devices) {
        m_devices = std::make_unique<QMediaDevices>();
        connect(m_devices.get(), &QMediaDevices::videoInputsChanged, this, &CameraController::refreshDevices);
    }
    auto list = buildDeviceList(inputs, fallback);
    const bool changed = list != m_cachedDevices || fallback != m_cachedDefault;
    m_cachedInputs = std::move(inputs);
    m_cachedDefault = std::move(fallback);
    m_cachedDevices = std::move(list);
    m_devicesLoaded = true;
    if (m_camera && !m_cachedInputs.contains(m_camera->cameraDevice()))
        m_capture.source_failed(m_frames->opening.load(), media::CameraFailure::Device);
    if (changed)
        emit devicesChanged();
    if (const auto pending = std::exchange(m_pendingOpen, std::nullopt))
        openGranted(pending->opening, pending->id);
    if (std::exchange(m_refreshAgain, false))
        refreshDevices();
}
CameraEffects& CameraController::effects() { return m_effects; }
const CameraEffects& CameraController::effects() const { return m_effects; }

void CameraController::openCamera(uint64_t opening, const QString& id) {
    if (!m_capture.opening(opening))
        return;
    closeCamera();
#if QT_CONFIG(permissions)
    const QCameraPermission permission;
    switch (qApp->checkPermission(permission)) {
        case Qt::PermissionStatus::Undetermined:
            qApp->requestPermission(permission, this, [this, opening, id](const QPermission& answer) {
                if (!m_capture.opening(opening))
                    return;
                if (answer.status() != Qt::PermissionStatus::Granted)
                    m_capture.source_failed(opening, media::CameraFailure::Permission);
                else
                    openGranted(opening, id);
            });
            return;
        case Qt::PermissionStatus::Denied:
            m_capture.source_failed(opening, media::CameraFailure::Permission);
            return;
        case Qt::PermissionStatus::Granted:
            break;
    }
#endif
    openGranted(opening, id);
}

void CameraController::openGranted(uint64_t opening, const QString& id) {
    if (!m_capture.opening(opening) || m_camera)
        return;
    if (!m_devicesLoaded) {
        m_pendingOpen = PendingOpen{
            .opening = opening,
            .id = id,
        };
        refreshDevices();
        return;
    }
    const auto device = deviceFor(id.toStdString(), m_cachedInputs, m_cachedDefault);
    if (device.isNull()) {
        m_capture.source_failed(opening, media::CameraFailure::NoCamera);
        return;
    }
    m_camera = std::make_unique<QCamera>(device);
    m_frames->opening.store(opening);
    if (const auto format = camera_frames::pickFormat(device.videoFormats()); !format.isNull()) {
        qInfo().noquote() << "[camera]" << device.description() << format.resolution()
                          << QVideoFrameFormat::pixelFormatToString(format.pixelFormat()) << format.maxFrameRate()
                          << "fps";
        m_camera->setCameraFormat(format);
    }
    connect(m_camera.get(), &QCamera::errorOccurred, this, [this, opening](QCamera::Error error, const QString& text) {
        if (error == QCamera::NoError)
            return;
        qWarning().noquote() << "[camera]" << text;
        m_capture.source_failed(opening, media::CameraFailure::Device);
    });
    ensureCaptureSession();
    m_session->setCamera(m_camera.get());
    m_camera->start();
}

void CameraController::closeCamera() {
    m_pendingOpen.reset();
    m_frames->generation.fetch_add(1);
    m_effects.resetTemporalState();
    {
        std::scoped_lock lock(m_frames->previewMutex);
        m_frames->preview.reset();
        m_frames->guidedPreview.reset();
    }
    if (m_camera) {
        m_camera->stop();
        if (m_session)
            m_session->setCamera(nullptr);
        m_camera.reset();
    }
    m_preview(QVideoFrame());
}
