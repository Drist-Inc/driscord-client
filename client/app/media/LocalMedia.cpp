#include "media/LocalMedia.h"
#include "media/VideoSinks.h"
#include "media/media_config.hpp"
#include "storage/VideoSettingsStore.h"
#include "utils/log.hpp"
#include <QDebug>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPointer>
#include <QScreen>
#include <QVideoFrame>
#include <algorithm>
#include <utility>

#include "media/context.hpp"

namespace {
    namespace media = driscord::media;

    std::vector<media::ScreenMode> screenModes() {
        const auto screens = QGuiApplication::screens();
        std::vector<media::ScreenMode> modes;
        modes.reserve(screens.size());
        for (const auto* screen : screens) {
            const auto size = screen->geometry().size() * screen->devicePixelRatio();
            modes.push_back({size.width(), size.height(), screen->refreshRate()});
        }
        return modes;
    }

    QVariantList videoEncoderList(const std::vector<media::VideoEncoderInfo>& encoders) {
        QVariantList result;
        for (const auto& encoder : encoders) {
            result.push_back(QVariantMap{
                {"value", QString::fromStdString(encoder.id)},
                {"text",
                 encoder.id == "auto"       ? LocalMedia::tr("Automatic (GPU first)")
                 : encoder.id == "software" ? LocalMedia::tr("CPU (software)")
                 : encoder.available ? QString::fromStdString(encoder.name)
                                     : LocalMedia::tr("%1 (unavailable)").arg(QString::fromStdString(encoder.name))},
                {"available", encoder.available},
                {"unavailableReason", QString::fromStdString(encoder.unavailable_reason)},
            });
        }
        return result;
    }
} // namespace

LocalMedia::LocalMedia(MediaContext& context, VideoSinks* sinks, QObject* parent)
    : QObject(parent)
    , m_context(context)
    , m_sharing(context.sharing())
    , m_camera(context.camera())
    , m_captureTargets(this)
    , m_audioTargets(this)
    , m_cameraController(
          m_camera,
          [guard = QPointer<VideoSinks>(sinks)](const QVideoFrame& frame) {
              if (guard)
                  guard->show(VideoSinks::kSelfCamera, frame);
          },
          [guard = QPointer<VideoSinks>(sinks)](const GuidedCameraFrame& frame) {
              if (guard)
                  guard->show(VideoSinks::kSelfCamera, frame);
          },
          [guidedFlag = sinks ? sinks->selfCameraGuidedFlag() : std::shared_ptr<const std::atomic<bool>>{}]() {
              return guidedFlag && guidedFlag->load(std::memory_order_acquire);
          })
    , m_screenResolution(video_settings_store::loadScreenResolution())
    , m_screenFps(video_settings_store::loadScreenFps(m_sharing.default_fps()))
    , m_localPreviewFps(video_settings_store::loadLocalPreviewFps())
    , m_activityVideoResolution(video_settings_store::loadActivityVideoResolution())
    , m_activityVideoFps(video_settings_store::loadActivityVideoFps())
    , m_dynamicStreamPreviewDisabled(video_settings_store::loadDynamicStreamPreviewDisabled()) {
    const int fps = media::normalized_screen_fps(m_screenResolution.width(), m_screenResolution.height(), m_screenFps);
    if (fps != m_screenFps) {
        m_screenFps = fps;
        video_settings_store::saveScreenFps(fps);
    }
    m_sharing.set_local_preview_fps(m_localPreviewFps);

    connect(&m_cameraController, &CameraController::devicesChanged, this, [this] {
        emit cameraDevicesChanged();
        emit cameraDeviceChanged();
    });
    connect(&m_cameraController.effects(), &CameraEffects::changed, this, &LocalMedia::cameraBackgroundChanged);
    m_cameraController.effects().setImage(video_settings_store::loadCameraBackgroundImage());
    m_cameraController.effects().setMode(video_settings_store::loadCameraBackgroundMode());
    if (qGuiApp) {
        const auto trackScreen = [this](QScreen* screen) {
            connect(screen, &QScreen::refreshRateChanged, this, &LocalMedia::screenQualitiesChanged);
            connect(screen, &QScreen::geometryChanged, this, &LocalMedia::screenQualitiesChanged);
        };
        for (auto* screen : QGuiApplication::screens()) trackScreen(screen);
        connect(qGuiApp, &QGuiApplication::screenAdded, this, [this, trackScreen](QScreen* screen) {
            trackScreen(screen);
            emit screenQualitiesChanged();
        });
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, &LocalMedia::screenQualitiesChanged);
        const auto refresh = [this] {
            if (m_encoderListState != EncoderListState::Empty)
                refreshVideoEncoders();
        };
        connect(qGuiApp, &QGuiApplication::screenAdded, this, refresh);
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, refresh);
    }
}

QString LocalMedia::failureNotice(Failure failure, const QString& code) {
    switch (failure) {
        case Failure::ShareStart:
            return tr("Failed to start screen sharing. The selected source may no longer be available.");
        case Failure::ShareUpdate:
            return tr("Failed to update screen sharing. The selected source may no longer be available.");
        case Failure::ShareAudio:
            return tr("The stream has no sound: this sound cannot be captured. Pick an application under Audio.");
        case Failure::CameraStart:
            return tr("Could not turn the camera on.");
        case Failure::CameraStopped:
            if (code == QStringLiteral("permission"))
                return tr("Driscord is not allowed to use the camera. Allow it in the system settings.");
            if (code == QStringLiteral("none"))
                return tr("No camera was found.");
            return tr("The camera stopped working, so it was turned off.");
    }
    LOG_ERROR() << "[media] our media failed in an unknown way" << static_cast<int>(failure);
    return tr("The camera or the screen share stopped working.");
}

void LocalMedia::onTargetsListed(std::vector<media::DesktopCaptureTarget> video,
                                 std::vector<AudioCaptureTarget> audio) {
    if (const auto current = m_sharing.active_request(); current && current->audio == media::ShareAudio::Target) {
        const auto found = std::ranges::find_if(audio, [&current](const auto& target) {
            return target.scope == current->audio_target.scope && target.id == current->audio_target.id;
        });
        if (found == audio.end())
            audio.push_back(current->audio_target);
    }
    // Populate audio targets before video targets so slots listening to captureTargets::listed()
    // observe the matching refreshed audioTargets list synchronously.
    m_audioTargets.showAudio(audio);
    m_captureTargets.showVideo(video);
}

void LocalMedia::onThumbnail(media::CaptureSelection selection, media::DesktopCaptureThumbnail thumbnail) {
    m_captureTargets.setThumbnail(selection, thumbnail);
}

void LocalMedia::onSharingChanged(media::SharingState::State) { emit sharingChanged(); }

void LocalMedia::onCameraChanged(media::CameraState::State) { emit cameraChanged(); }

void LocalMedia::onCameraDeviceChosen(std::string device) {
    video_settings_store::saveCameraDevice(QString::fromStdString(device));
    emit cameraDeviceChanged();
}

void LocalMedia::retranslate() {
    if (!m_videoEncoderInfos.empty())
        m_videoEncoders = videoEncoderList(m_videoEncoderInfos);
    emit videoEncodersChanged();
    emit cameraBackgroundChanged();
}

bool LocalMedia::screenSharingSupported() const {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    return true;
#endif
}

bool LocalMedia::sharing() const { return m_sharing.active(); }
bool LocalMedia::sharingPaused() const { return m_sharing.paused(); }
QString LocalMedia::sharingSource() const { return m_sharingSource; }
QSize LocalMedia::sharingResolution() const {
    const auto current = m_sharing.active_request();
    return current ? QSize(current->max_width, current->max_height) : m_screenResolution;
}
int LocalMedia::sharingFps() const {
    const auto current = m_sharing.active_request();
    return current ? current->fps : m_screenFps;
}
int LocalMedia::defaultScreenFps() const { return m_sharing.default_fps(); }

QSize LocalMedia::screenResolution() const { return m_screenResolution; }

void LocalMedia::setScreenResolution(const QSize& resolution) {
    if (resolution == m_screenResolution)
        return;
    const bool supported = std::ranges::any_of(stream_defaults::kScreenResolutions, [&resolution](const auto& preset) {
        return resolution == QSize(preset.width, preset.height);
    });
    if (!supported)
        return;
    m_screenResolution = resolution;
    const int fps = media::normalized_screen_fps(resolution.width(), resolution.height(), m_screenFps);
    const bool fpsChanged = fps != m_screenFps;
    m_screenFps = fps;
    video_settings_store::saveScreenResolution(resolution);
    if (fpsChanged)
        video_settings_store::saveScreenFps(fps);
    emit screenResolutionChanged();
    if (fpsChanged)
        emit screenFpsChanged();
}

int LocalMedia::screenFps() const { return m_screenFps; }
QSize LocalMedia::activityVideoResolution() const { return m_activityVideoResolution; }
int LocalMedia::activityVideoFps() const { return m_activityVideoFps; }
void LocalMedia::setActivityVideoResolution(const QSize& size) {
    if (size.width() <= 0 || size.height() <= 0 || size.width() > media::kActivityVideoMaxSide ||
        size.height() > media::kActivityVideoMaxSide ||
        qint64(size.width()) * size.height() > media::kActivityVideoMaxPixels || size == m_activityVideoResolution)
        return;

    m_activityVideoResolution = size;
    video_settings_store::saveActivityVideoResolution(size);
    emit activityVideoProfileChanged();
}
void LocalMedia::setActivityVideoFps(int fps) {
    if ((fps != 0 && fps != 15 && fps != 30 && fps != 60) || fps == m_activityVideoFps)
        return;

    m_activityVideoFps = fps;
    video_settings_store::saveActivityVideoFps(fps);
    emit activityVideoProfileChanged();
}

void LocalMedia::setScreenFps(int fps) {
    const auto rates = media::screen_frame_rates(m_screenResolution.width(), m_screenResolution.height());
    if (std::ranges::find(rates, fps) == rates.end())
        return;
    video_settings_store::saveScreenFps(fps);
    if (fps == m_screenFps)
        return;
    m_screenFps = fps;
    emit screenFpsChanged();
}

int LocalMedia::localPreviewFps() const { return m_localPreviewFps; }

void LocalMedia::setLocalPreviewFps(int fps) {
    if (!media::is_supported_local_preview_fps(fps) || fps == m_localPreviewFps)
        return;

    m_localPreviewFps = fps;
    video_settings_store::saveLocalPreviewFps(fps);
    m_sharing.set_local_preview_fps(fps);
    emit localPreviewFpsChanged();
}

QVariantList LocalMedia::localPreviewFpsOptions() {
    auto options = screenFrameRates();
    options.push_front(media::kLocalPreviewFollowsStream);
    return options;
}

QVariantList LocalMedia::screenQualities() {
    const auto screens = screenModes();
    QVariantList qualities;
    for (const auto& preset : media::fitting_screen_resolutions(screens)) {
        QVariantList rates;
        for (const int fps : media::screen_frame_rates(preset.width, preset.height, screens)) rates.push_back(fps);
        qualities.push_back(QVariantMap{
            {QStringLiteral("label"), QString::fromUtf8(preset.label.data(), qsizetype(preset.label.size()))},
            {QStringLiteral("w"), preset.width},
            {QStringLiteral("h"), preset.height},
            {QStringLiteral("frameRates"), rates},
        });
    }
    return qualities;
}

QVariantList LocalMedia::screenFrameRates() {
    QVariantList rates;
    for (const int fps : stream_defaults::kScreenFrameRates) rates.push_back(fps);
    return rates;
}

QString LocalMedia::windowCaptureMethod() const {
    return QString::fromUtf8(media::window_capture_method_name(m_sharing.window_capture_method()));
}

QmlVideoBitrateMode::Value LocalMedia::bitrateMode() const {
    return QmlVideoBitrateMode::fromCore(m_context.video_bitrate_mode());
}

void LocalMedia::setBitrateMode(QmlVideoBitrateMode::Value mode) {
    const auto coreMode = QmlVideoBitrateMode::toCore(mode);
    if (coreMode == m_context.video_bitrate_mode())
        return;
    m_context.set_video_bitrate_mode(coreMode);
    if (coreMode != m_context.video_bitrate_mode())
        return;
    video_settings_store::saveBitrateMode(coreMode);
    emit bitrateModeChanged();
}

QmlScreenEncoder::Value LocalMedia::screenEncoder() const {
    return QmlScreenEncoder::fromCore(m_context.screen_encoder());
}

void LocalMedia::setScreenEncoder(QmlScreenEncoder::Value encoder) {
    const auto coreEncoder = QmlScreenEncoder::toCore(encoder);
    if (coreEncoder == m_context.screen_encoder())
        return;
    m_context.set_screen_encoder(coreEncoder);
    if (coreEncoder != m_context.screen_encoder())
        return;
    video_settings_store::saveScreenEncoder(coreEncoder);
    emit screenEncoderChanged();
}

bool LocalMedia::screenH264Available() const { return m_context.screen_h264_available(); }

QString LocalMedia::videoEncoder() const { return QString::fromStdString(m_context.video_encoder()); }

void LocalMedia::setVideoEncoder(const QString& id) {
    if (id == videoEncoder())
        return;
    m_context.set_video_encoder(id.toStdString());
    if (id != videoEncoder())
        return;
    video_settings_store::saveVideoEncoder(id);
    emit videoEncoderChanged();
}

QVariantList LocalMedia::videoEncoders() const {
    return m_videoEncoders.isEmpty()
               ? QVariantList{QVariantMap{{"value", QStringLiteral("auto")}, {"text", tr("Automatic (GPU first)")}},
                              QVariantMap{{"value", QStringLiteral("software")}, {"text", tr("CPU (software)")}}}
               : m_videoEncoders;
}

bool LocalMedia::loadingVideoEncoders() const {
    return m_encoderListState == EncoderListState::Loading || m_encoderListState == EncoderListState::RefreshPending;
}

bool LocalMedia::dynamicStreamPreviewDisabled() const { return m_dynamicStreamPreviewDisabled; }

void LocalMedia::setDynamicStreamPreviewDisabled(bool disabled) {
    if (disabled == m_dynamicStreamPreviewDisabled)
        return;
    m_dynamicStreamPreviewDisabled = disabled;
    video_settings_store::saveDynamicStreamPreviewDisabled(disabled);
    emit dynamicStreamPreviewDisabledChanged();
}

void LocalMedia::ensureVideoEncoders() {
    if (m_encoderListState == EncoderListState::Empty)
        refreshVideoEncoders();
}

void LocalMedia::refreshVideoEncoders() {
    if (loadingVideoEncoders()) {
        m_encoderListState = EncoderListState::RefreshPending;
        return;
    }
    m_encoderListState = EncoderListState::Loading;
    emit videoEncodersChanged();
    m_context.runtime().list_video_encoders(
        [guard = QPointer<LocalMedia>(this)](std::vector<media::VideoEncoderInfo> encoders) {
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [guard, encoders = std::move(encoders)] {
                    if (!guard)
                        return;
                    guard->m_videoEncoderInfos = encoders;
                    guard->m_videoEncoders = videoEncoderList(guard->m_videoEncoderInfos);
                    const bool refresh = guard->m_encoderListState == EncoderListState::RefreshPending;
                    guard->m_encoderListState = EncoderListState::Ready;
                    if (guard->videoEncoder() == QStringLiteral("nvenc")) {
                        for (const auto& encoder : encoders) {
                            if (encoder.id.starts_with("nvenc:")) {
                                guard->setVideoEncoder(QString::fromStdString(encoder.id));
                                break;
                            }
                        }
                    }
                    if (refresh)
                        guard->refreshVideoEncoders();
                    else
                        emit guard->videoEncodersChanged();
                },
                Qt::QueuedConnection);
        });
}

void LocalMedia::setWindowCaptureMethod(const QString& name) {
    const auto method = media::parse_window_capture_method(name.toStdString());
    if (!method || *method == m_sharing.window_capture_method())
        return;
    m_sharing.set_window_capture_method(*method);
    video_settings_store::saveWindowCaptureMethod(*method);
    emit windowCaptureMethodChanged();
}

void LocalMedia::refreshCaptureTargets(int thumbnailWidth, int thumbnailHeight) {
    m_sharing.refresh_targets(thumbnailWidth, thumbnailHeight);
}

void LocalMedia::startSharing(int target, int maxW, int maxH, int fps, int audio) {
    submitSharing(target, maxW, maxH, fps, audio, false);
}

void LocalMedia::updateSharing(int target, int maxW, int maxH, int fps, int audio) {
    submitSharing(target, maxW, maxH, fps, audio, true);
}

int LocalMedia::sharingTarget() const {
    const auto current = m_sharing.active_request();
    if (!current)
        return -1;
    for (int row = 0; row < m_captureTargets.count(); ++row) {
        const auto selection = m_captureTargets.selection(row);
        if (selection && selection->kind == current->selection.kind && selection->id == current->selection.id)
            return row;
    }
    return -1;
}

int LocalMedia::sharingAudioTarget() const {
    const auto current = m_sharing.active_request();
    if (!current)
        return -1;
    for (int row = 0; row < m_audioTargets.count(); ++row) {
        const auto [sound, target] = m_audioTargets.audio(row);
        if (sound == current->audio &&
            (sound != media::ShareAudio::Target ||
             (target.scope == current->audio_target.scope && target.id == current->audio_target.id)))
            return row;
    }
    return -1;
}

void LocalMedia::submitSharing(int target, int maxW, int maxH, int fps, int audio, bool update) {
    m_sharingFailure = update ? Failure::ShareUpdate : Failure::ShareStart;
    const auto selection = m_captureTargets.selection(target);
    if (!selection) {
        m_sharingRequest = 0;
        QMetaObject::invokeMethod(
            this,
            [this] { finishSharingStart(0, media::StartResult::Failed); },
            Qt::QueuedConnection);
        return;
    }
    m_requestedSource = m_captureTargets.data(m_captureTargets.index(target), CaptureTargets::NameRole).toString();
    auto [sound, soundTarget] = m_audioTargets.audio(audio);
    const media::SharingRequest request{
        .selection = *selection,
        .max_width = maxW,
        .max_height = maxH,
        .fps = std::min(fps, media::screen_frame_rates(maxW, maxH, screenModes()).front()),
        .audio = sound,
        .audio_target = std::move(soundTarget),
    };
    m_sharingRequest = update ? m_sharing.request_update(request) : m_sharing.request_start(request);
}

void LocalMedia::finishSharingStart(uint64_t request, media::StartResult result) {
    if (m_sharingRequest != request)
        return;
    m_sharingRequest.reset();
    const auto failure = m_sharingFailure;
    LOG_INFO() << (failure == Failure::ShareUpdate ? "call.share_update outcome=" : "call.share_start outcome=")
               << media::to_string(result);
    if (result == media::StartResult::Started || result == media::StartResult::StartedWithoutAudio) {
        if (const auto current = m_sharing.active_request()) {
            setScreenResolution(QSize(current->max_width, current->max_height));
            setScreenFps(current->fps);
        }
    }
    switch (result) {
        case media::StartResult::Started:
            m_sharingSource = m_requestedSource;
            emit sharingChanged();
            emit sharingStartFinished(true);
            return;
        case media::StartResult::StartedWithoutAudio:
            m_sharingSource = m_requestedSource;
            emit sharingChanged();
            emit sharingStartFinished(true);
            emit failed(Failure::ShareAudio, {});
            return;
        case media::StartResult::Overtaken:
            emit sharingStartFinished(false);
            return;
        case media::StartResult::NoSession:
        case media::StartResult::Failed:
            emit sharingStartFinished(false);
            emit failed(failure, {});
            return;
    }
    LOG_ERROR() << "[share] a start answered in an unknown way" << static_cast<int>(result);
    emit sharingStartFinished(false);
    emit failed(failure, {});
}

void LocalMedia::stopSharing() {
    m_sharingRequest.reset();
    m_sharing.request_stop();
}

void LocalMedia::setLocalPreviewVisible(QObject* view, bool visible, bool fullResolution) {
    if (!view)
        return;
    const auto found = m_previewViews.constFind(view);
    if (visible && found != m_previewViews.cend() && *found == fullResolution)
        return;
    const bool wasEnabled = !m_previewViews.isEmpty();
    const bool wasFullResolution =
        std::any_of(m_previewViews.cbegin(), m_previewViews.cend(), [](bool full) { return full; });
    if (visible) {
        m_previewViews.insert(view, fullResolution);
        connect(view, &QObject::destroyed, this, &LocalMedia::onPreviewViewDestroyed, Qt::UniqueConnection);
    } else {
        m_previewViews.remove(view);
    }
    const bool enabled = !m_previewViews.isEmpty();
    const bool full = std::any_of(m_previewViews.cbegin(), m_previewViews.cend(), [](bool value) { return value; });
    if (visible || wasEnabled != enabled || wasFullResolution != full)
        m_sharing.set_local_preview_enabled(enabled, full);
}

void LocalMedia::onPreviewViewDestroyed(QObject* view) { setLocalPreviewVisible(view, false); }

bool LocalMedia::cameraOn() const { return m_camera.active(); }
QmlCameraState::Value LocalMedia::cameraState() const { return QmlCameraState::fromCore(m_camera.state()); }

QString LocalMedia::cameraFailure() const {
    const auto failure = m_camera.failure();
    return failure ? QString::fromUtf8(media::to_string(*failure)) : QString();
}

QVariantList LocalMedia::cameraDevices() const { return m_cameraController.devices(); }
QString LocalMedia::cameraDevice() const { return m_cameraController.device(); }
void LocalMedia::setCameraDevice(const QString& id) { m_camera.choose_device(id.toStdString()); }

bool LocalMedia::cameraBackgroundSupported() const { return true; }
QString LocalMedia::cameraBackgroundMode() const { return m_cameraController.effects().mode(); }

void LocalMedia::setCameraBackgroundMode(const QString& mode) {
    m_cameraController.effects().setMode(mode);
    video_settings_store::saveCameraBackgroundMode(m_cameraController.effects().mode());
}

QUrl LocalMedia::cameraBackgroundImage() const { return m_cameraController.effects().image(); }

void LocalMedia::setCameraBackgroundImage(const QUrl& image) {
    m_cameraController.effects().setImage(image);
    video_settings_store::saveCameraBackgroundImage(image);
}

bool LocalMedia::cameraBackgroundLoading() const { return m_cameraController.effects().loading(); }
QString LocalMedia::cameraBackgroundError() const { return m_cameraController.effects().error(); }
void LocalMedia::chooseCameraBackgroundImage() {}

void LocalMedia::openCameraPreview() { m_camera.open_preview(); }
void LocalMedia::closeCameraPreview() { m_camera.close_preview(); }
void LocalMedia::startCamera() { (void) m_camera.request_start(); }
void LocalMedia::stopCamera() { m_camera.request_stop(); }

void LocalMedia::finishCameraStart(uint64_t, media::StartResult result) {
    LOG_INFO() << "call.camera_start outcome=" << media::to_string(result);
    switch (result) {
        case media::StartResult::Started:
        case media::StartResult::StartedWithoutAudio:
        case media::StartResult::Overtaken:
            return;
        case media::StartResult::NoSession:
        case media::StartResult::Failed:
            emit failed(Failure::CameraStart, {});
            return;
    }
    LOG_ERROR() << "[camera] a start answered in an unknown way" << static_cast<int>(result);
    emit failed(Failure::CameraStart, {});
}

void LocalMedia::cameraFailed(media::CameraFailure failure, media::CameraState::State left) {
    switch (left) {
        case media::CameraState::State::Previewing:
            return;
        case media::CameraState::State::Sending:
            emit failed(Failure::CameraStopped, QString::fromUtf8(media::to_string(failure)));
            return;
        case media::CameraState::State::Off:
        case media::CameraState::State::Failed:
            qWarning() << "[camera] failed while closed" << static_cast<int>(left);
            return;
    }
    LOG_ERROR() << "[camera] failed in an unknown state" << static_cast<int>(left);
}

CaptureTargets* LocalMedia::captureTargets() { return &m_captureTargets; }

CaptureTargets* LocalMedia::audioTargets() { return &m_audioTargets; }
