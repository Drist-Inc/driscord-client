#pragma once
#include <QHash>

#include "app/QmlEnums.h"
#include "media/CaptureTargets.h"
#include "media/enums.hpp"
#include "media/media_config.hpp"
#include "media/video/screen/capture.hpp"
#include "media/video/screen/sharing_state.hpp"
#include "mocks/MockProperty.h"

#include <QObject>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

class MockMedia final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool screenSharingSupported READ screenSharingSupported CONSTANT)
    Q_PROPERTY(bool sharing READ sharing WRITE setSharing NOTIFY sharingChanged)
    Q_PROPERTY(QString videoEncoder READ videoEncoder WRITE setVideoEncoder NOTIFY videoEncoderChanged)
    Q_PROPERTY(QVariantList videoEncoders READ videoEncoders CONSTANT)
    Q_PROPERTY(bool loadingVideoEncoders READ loadingVideoEncoders CONSTANT)
    Q_PROPERTY(bool dynamicStreamPreviewDisabled READ dynamicStreamPreviewDisabled WRITE setDynamicStreamPreviewDisabled
                   NOTIFY dynamicStreamPreviewDisabledChanged)
    Q_PROPERTY(bool sharingPaused READ sharingPaused WRITE setSharingPaused NOTIFY sharingChanged)
    Q_PROPERTY(QString sharingSource READ sharingSource WRITE setSharingSource NOTIFY sharingChanged)
    Q_PROPERTY(QSize sharingResolution READ sharingResolution WRITE setSharingResolution NOTIFY sharingChanged)
    Q_PROPERTY(int sharingFps READ sharingFps WRITE setSharingFps NOTIFY sharingChanged)
    Q_PROPERTY(int sharingTargetIndex READ sharingTarget WRITE setSharingTarget NOTIFY sharingChanged)
    Q_PROPERTY(int sharingAudioTargetIndex READ sharingAudioTarget WRITE setSharingAudioTarget NOTIFY sharingChanged)
    Q_PROPERTY(bool cameraOn READ cameraOn WRITE setCameraOn NOTIFY cameraChanged)
    Q_PROPERTY(QmlCameraState::Value cameraState READ cameraState NOTIFY cameraChanged)
    Q_PROPERTY(QString cameraFailure READ cameraFailure NOTIFY cameraChanged)
    Q_PROPERTY(int defaultScreenFps READ defaultScreenFps CONSTANT)
    Q_PROPERTY(QSize screenResolution READ screenResolution WRITE setScreenResolution NOTIFY screenResolutionChanged)
    Q_PROPERTY(int screenFps READ screenFps WRITE setScreenFps NOTIFY screenFpsChanged)
    Q_PROPERTY(int localPreviewFps READ localPreviewFps WRITE setLocalPreviewFps NOTIFY localPreviewFpsChanged)
    Q_PROPERTY(QVariantList localPreviewFpsOptions READ localPreviewFpsOptions CONSTANT)
    Q_PROPERTY(QSize activityVideoResolution READ activityVideoResolution WRITE setActivityVideoResolution NOTIFY
                   activityVideoProfileChanged)
    Q_PROPERTY(int activityVideoFps READ activityVideoFps WRITE setActivityVideoFps NOTIFY activityVideoProfileChanged)
    Q_PROPERTY(QVariantList screenQualities READ screenQualities WRITE setScreenQualities NOTIFY screenQualitiesChanged)
    Q_PROPERTY(QVariantList screenFrameRates READ screenFrameRates CONSTANT)
    Q_PROPERTY(QString windowCaptureMethod READ windowCaptureMethod WRITE setWindowCaptureMethod NOTIFY
                   windowCaptureMethodChanged)
    Q_PROPERTY(CaptureTargets* captureTargets READ captureTargets CONSTANT)
    Q_PROPERTY(CaptureTargets* audioTargets READ audioTargets CONSTANT)
    Q_PROPERTY(QVariantList cameraDevices READ cameraDevices WRITE setCameraDevices NOTIFY cameraDevicesChanged)
    Q_PROPERTY(QString cameraDevice READ cameraDevice WRITE setCameraDevice NOTIFY cameraDeviceChanged)
    Q_PROPERTY(QString cameraBackgroundMode READ cameraBackgroundMode WRITE setCameraBackgroundMode NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(QUrl cameraBackgroundImage READ cameraBackgroundImage WRITE setCameraBackgroundImage NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(bool cameraBackgroundLoading READ cameraBackgroundLoading WRITE setCameraBackgroundLoading NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(QString cameraBackgroundError READ cameraBackgroundError WRITE setCameraBackgroundError NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(QmlVideoBitrateMode::Value bitrateMode READ bitrateMode WRITE setBitrateMode NOTIFY bitrateModeChanged)
    Q_PROPERTY(
        QmlScreenEncoder::Value screenEncoder READ screenEncoder WRITE setScreenEncoder NOTIFY screenEncoderChanged)
    Q_PROPERTY(bool screenH264Available READ screenH264Available WRITE setScreenH264Available NOTIFY
                   screenH264AvailableChanged)
    Q_PROPERTY(int previewCalls READ previewCalls NOTIFY previewChanged)
    Q_PROPERTY(bool previewEnabled READ previewEnabled NOTIFY previewChanged)
    Q_PROPERTY(bool previewFullResolution READ previewFullResolution NOTIFY previewChanged)
    Q_PROPERTY(int thumbnailCalls MEMBER thumbnailCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList videoTargets MEMBER videoTargets_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList audioSources MEMBER audioSources_ NOTIFY settingsChanged)
    Q_PROPERTY(int startSharingCalls MEMBER startSharingCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int stopSharingCalls MEMBER stopSharingCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap lastSharingTarget MEMBER lastSharingTarget_ NOTIFY settingsChanged)
    Q_PROPERTY(int updateSharingCalls MEMBER updateSharingCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap lastUpdatedSharingTarget MEMBER lastUpdatedSharingTarget_ NOTIFY settingsChanged)
    Q_PROPERTY(bool updateSharingSucceeds MEMBER updateSharingSucceeds_ NOTIFY settingsChanged)
    Q_PROPERTY(bool sharingSucceeds MEMBER sharingSucceeds_ NOTIFY settingsChanged)
    Q_PROPERTY(int ensureVideoEncodersCalls MEMBER ensureVideoEncodersCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int refreshVideoEncodersCalls MEMBER refreshVideoEncodersCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int startCameraCalls MEMBER startCameraCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int stopCameraCalls MEMBER stopCameraCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int openPreviewCalls MEMBER openPreviewCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(int closePreviewCalls MEMBER closePreviewCalls_ NOTIFY settingsChanged)
    Q_PROPERTY(QString lastCameraDevice MEMBER lastCameraDevice_ NOTIFY settingsChanged)

    MOCK_PROPERTY(QString, videoEncoder, setVideoEncoder, videoEncoderChanged, QStringLiteral("auto"))
    MOCK_PROPERTY(bool, sharing, setSharing, sharingChanged, false)
    MOCK_PROPERTY(bool, sharingPaused, setSharingPaused, sharingChanged, false)
    MOCK_PROPERTY(QString, sharingSource, setSharingSource, sharingChanged, QString())
    MOCK_PROPERTY(QSize, sharingResolution, setSharingResolution, sharingChanged, QSize(1920, 1080))
    MOCK_PROPERTY(int, sharingFps, setSharingFps, sharingChanged, 60)
    MOCK_PROPERTY(bool, cameraOn, setCameraOn, cameraChanged, false)
    MOCK_PROPERTY(QString,
                  cameraBackgroundMode,
                  setCameraBackgroundMode,
                  cameraBackgroundChanged,
                  QStringLiteral("off"))
    MOCK_PROPERTY(QUrl, cameraBackgroundImage, setCameraBackgroundImage, cameraBackgroundChanged, QUrl())
    MOCK_PROPERTY(bool, cameraBackgroundLoading, setCameraBackgroundLoading, cameraBackgroundChanged, false)
    MOCK_PROPERTY(QString, cameraBackgroundError, setCameraBackgroundError, cameraBackgroundChanged, QString())
    MOCK_PROPERTY(QSize, screenResolution, setScreenResolution, screenResolutionChanged, QSize())
    MOCK_PROPERTY(int, screenFps, setScreenFps, screenFpsChanged, 60)
    MOCK_PROPERTY(int,
                  localPreviewFps,
                  setLocalPreviewFps,
                  localPreviewFpsChanged,
                  driscord::media::kDefaultLocalPreviewFps)
    MOCK_PROPERTY(QSize,
                  activityVideoResolution,
                  setActivityVideoResolution,
                  activityVideoProfileChanged,
                  QSize(960, 540))
    MOCK_PROPERTY(int, activityVideoFps, setActivityVideoFps, activityVideoProfileChanged, 30)
    MOCK_PROPERTY(bool,
                  dynamicStreamPreviewDisabled,
                  setDynamicStreamPreviewDisabled,
                  dynamicStreamPreviewDisabledChanged,
                  false)
    MOCK_PROPERTY(QmlVideoBitrateMode::Value,
                  bitrateMode,
                  setBitrateMode,
                  bitrateModeChanged,
                  QmlVideoBitrateMode::fromCore(driscord::media::kDefaultVideoBitrateMode))
    MOCK_PROPERTY(QmlScreenEncoder::Value,
                  screenEncoder,
                  setScreenEncoder,
                  screenEncoderChanged,
                  QmlScreenEncoder::fromCore(driscord::media::kDefaultScreenEncoder))
    MOCK_PROPERTY(bool, screenH264Available, setScreenH264Available, screenH264AvailableChanged, true)

public:
    constexpr bool screenSharingSupported() const { return true; }
    using CameraState = QmlCameraState::Value;
    QVariantList videoEncoders() const {
        return {QVariantMap{{"value", "auto"}, {"text", "Automatic (GPU first)"}},
                QVariantMap{{"value", "software"}, {"text", "CPU (software)"}},
                QVariantMap{{"value", "nvenc:1"}, {"text", "NVIDIA GPU / NVENC"}},
                QVariantMap{{"value", "mf:123"}, {"text", "Intel GPU / Windows H.264"}},
                QVariantMap{{"value", "mf:456"},
                            {"text", "AMD GPU / Windows H.264 (unavailable)"},
                            {"available", false},
                            {"unavailableReason", "GPU driver cannot activate the H.264 encoder"}}};
    }
    bool loadingVideoEncoders() const { return false; }
    Q_INVOKABLE void refreshVideoEncoders() {
        ++refreshVideoEncodersCalls_;
        emit settingsChanged();
    }
    Q_INVOKABLE void ensureVideoEncoders() {
        ++ensureVideoEncodersCalls_;
        emit settingsChanged();
    }

    int defaultScreenFps() const { return 60; }
    Q_INVOKABLE int sharingTarget() const { return sharingTarget_; }
    Q_INVOKABLE int sharingAudioTarget() const { return sharingAudioTarget_; }
    void setSharingTarget(int target) { sharingTarget_ = target; }
    void setSharingAudioTarget(int target) { sharingAudioTarget_ = target; }
    QVariantList screenQualities() const { return screenQualities_; }
    void setScreenQualities(const QVariantList& qualities) {
        screenQualities_ = qualities;
        emit screenQualitiesChanged();
    }
    static QVariantList defaultScreenQualities() {
        QVariantList qualities;
        const std::array screens{driscord::media::ScreenMode{2560, 1440, 240}};
        for (const auto& preset : driscord::media::fitting_screen_resolutions(screens)) {
            QVariantList rates;
            for (const int fps : driscord::media::screen_frame_rates(preset.width, preset.height, screens))
                rates.push_back(fps);
            qualities.push_back(QVariantMap{
                {QStringLiteral("label"), QString::fromUtf8(preset.label.data(), qsizetype(preset.label.size()))},
                {QStringLiteral("w"), preset.width},
                {QStringLiteral("h"), preset.height},
                {QStringLiteral("frameRates"), rates},
            });
        }
        return qualities;
    }
    static QVariantList screenFrameRates() { return {30, 60}; }
    static QVariantList localPreviewFpsOptions() {
        QVariantList options{driscord::media::kLocalPreviewFollowsStream};
        for (const int fps : stream_defaults::kScreenFrameRates) options.push_back(fps);
        return options;
    }
    CameraState cameraState() const { return cameraState_; }
    QString cameraFailure() const { return cameraFailure_; }
    int previewCalls() const { return previewCalls_; }
    bool previewEnabled() const { return previewEnabled_; }
    bool previewFullResolution() const {
        return std::any_of(previewViews_.cbegin(), previewViews_.cend(), [](bool full) { return full; });
    }
    CaptureTargets* captureTargets() { return &captureTargets_; }
    CaptureTargets* audioTargets() { return &audioTargets_; }

    QString windowCaptureMethod() const { return windowCaptureMethod_; }
    void setWindowCaptureMethod(const QString& method) {
        if (method == windowCaptureMethod_)
            return;
        windowCaptureMethod_ = method;
        emit windowCaptureMethodChanged();
    }

    QVariantList cameraDevices() const { return cameraDevices_; }
    void setCameraDevices(const QVariantList& devices) {
        cameraDevices_ = devices;
        emit cameraDevicesChanged();
    }
    QString cameraDevice() const { return cameraDevice_; }
    void setCameraDevice(const QString& id) {
        lastCameraDevice_ = id;
        emit settingsChanged();
        if (cameraState_ == CameraState::Failed)
            setCameraState(CameraState::Previewing);
        if (id == cameraDevice_)
            return;
        cameraDevice_ = id;
        emit cameraDeviceChanged();
    }

    Q_INVOKABLE void setLocalPreviewVisible(QObject* view, bool visible, bool fullResolution = false) {
        if (!view)
            return;
        if (visible) {
            previewViews_.insert(view, fullResolution);
            connect(view, &QObject::destroyed, this, &MockMedia::onPreviewViewDestroyed, Qt::UniqueConnection);
        } else {
            previewViews_.remove(view);
        }
        ++previewCalls_;
        previewEnabled_ = !previewViews_.isEmpty();
        emit previewChanged();
    }

    Q_INVOKABLE void refreshCaptureTargets(int, int) {
        QMetaObject::invokeMethod(
            this,
            [this] {
                std::vector<driscord::media::DesktopCaptureTarget> video;
                for (const auto& entry : videoTargets_) {
                    const auto target = entry.toMap();
                    video.push_back({
                        .selection = selection(target.value(QStringLiteral("type")).toInt(),
                                               target.value(QStringLiteral("id")).toString()),
                        .title = target.value(QStringLiteral("name")).toString().toStdString(),
                    });
                }
                std::vector<AudioCaptureTarget> audio;
                for (const auto& entry : audioSources_) {
                    const auto source = entry.toMap();
                    audio.push_back({
                        .scope = static_cast<AudioCaptureScope>(source.value(QStringLiteral("scope")).toInt()),
                        .id = source.value(QStringLiteral("id")).toString().toStdString(),
                        .name = source.value(QStringLiteral("name")).toString().toStdString(),
                    });
                }
                captureTargets_.showVideo(video);
                audioTargets_.showAudio(audio);
                for (const auto& target : video) {
                    if (target.selection.kind != driscord::media::DesktopCaptureKind::Portal)
                        ++thumbnailCalls_;
                }
                emit settingsChanged();
            },
            Qt::QueuedConnection);
    }
    Q_INVOKABLE void emitThumbnail(int type, const QString& id, int width, int height) {
        captureTargets_.setThumbnail(
            selection(type, id),
            {.rgba = std::vector<uint8_t>(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0xff),
             .width = width,
             .height = height});
    }
    Q_INVOKABLE void startSharing(int row, int maxWidth, int maxHeight, int fps, int audio) {
        ++startSharingCalls_;
        const auto target = captureTargets_.selection(row);
        const auto [sound, soundTarget] = audioTargets_.audio(audio);
        lastSharingTarget_ = QVariantMap{
            {QStringLiteral("type"), target ? static_cast<int>(target->kind) : -1},
            {QStringLiteral("id"), target ? QString::number(target->id) : QString()},
            {QStringLiteral("fps"), fps},
            {QStringLiteral("maxWidth"), maxWidth},
            {QStringLiteral("maxHeight"), maxHeight},
            {QStringLiteral("audio"), audio},
            {QStringLiteral("audioKind"), static_cast<int>(sound)},
            {QStringLiteral("audioScope"), static_cast<int>(soundTarget.scope)},
            {QStringLiteral("audioTarget"), QString::fromStdString(soundTarget.id)},
        };
        emit settingsChanged();
        const bool started = sharingSucceeds_;
        QMetaObject::invokeMethod(this, [this, started] { emit sharingStartFinished(started); }, Qt::QueuedConnection);
    }
    Q_INVOKABLE void stopSharing() {
        ++stopSharingCalls_;
        emit settingsChanged();
        setSharing(false);
    }
    Q_INVOKABLE void updateSharing(int row, int maxWidth, int maxHeight, int fps, int audio) {
        ++updateSharingCalls_;
        const auto target = captureTargets_.selection(row);
        const auto [sound, soundTarget] = audioTargets_.audio(audio);
        lastUpdatedSharingTarget_ = QVariantMap{
            {QStringLiteral("type"), target ? static_cast<int>(target->kind) : -1},
            {QStringLiteral("id"), target ? QString::number(target->id) : QString()},
            {QStringLiteral("fps"), fps},
            {QStringLiteral("maxWidth"), maxWidth},
            {QStringLiteral("maxHeight"), maxHeight},
            {QStringLiteral("audio"), audio},
            {QStringLiteral("audioKind"), static_cast<int>(sound)},
            {QStringLiteral("audioScope"), static_cast<int>(soundTarget.scope)},
            {QStringLiteral("audioTarget"), QString::fromStdString(soundTarget.id)},
        };
        emit settingsChanged();
        const bool updated = updateSharingSucceeds_;
        QMetaObject::invokeMethod(
            this,
            [this, updated, row, maxWidth, maxHeight, fps, audio] {
                if (updated) {
                    setSharingResolution(QSize(maxWidth, maxHeight));
                    setSharingFps(fps);
                    sharingTarget_ = row;
                    sharingAudioTarget_ = audio;
                    setScreenResolution(QSize(maxWidth, maxHeight));
                    setScreenFps(fps);
                }
                emit sharingStartFinished(updated);
            },
            Qt::QueuedConnection);
    }

    Q_INVOKABLE void openCameraPreview() {
        setSetting(openPreviewCalls_, openPreviewCalls_ + 1);
        if (cameraState_ == CameraState::Off || cameraState_ == CameraState::Failed)
            setCameraState(CameraState::Previewing);
    }
    Q_INVOKABLE void closeCameraPreview() {
        setSetting(closePreviewCalls_, closePreviewCalls_ + 1);
        if (cameraState_ == CameraState::Previewing || cameraState_ == CameraState::Failed)
            setCameraState(CameraState::Off);
    }
    Q_INVOKABLE void failCameraPreview(const QString& code) { setCameraState(CameraState::Failed, code); }
    Q_INVOKABLE void startCamera() {
        setSetting(startCameraCalls_, startCameraCalls_ + 1);
        setCameraOn(true);
        setCameraState(CameraState::Sending);
    }
    Q_INVOKABLE void stopCamera() {
        setSetting(stopCameraCalls_, stopCameraCalls_ + 1);
        setCameraOn(false);
        setCameraState(CameraState::Off);
    }

    void reset() {
        sharing_ = false;
        sharingPaused_ = false;
        sharingSource_.clear();
        cameraOn_ = false;
        cameraState_ = CameraState::Off;
        cameraFailure_.clear();
        previewCalls_ = 0;
        previewEnabled_ = false;
        previewViews_.clear();
        windowCaptureMethod_ = defaultWindowCaptureMethod();
        bitrateMode_ = QmlVideoBitrateMode::fromCore(driscord::media::kDefaultVideoBitrateMode);
        screenEncoder_ = QmlScreenEncoder::fromCore(driscord::media::kDefaultScreenEncoder);
        screenH264Available_ = true;
        videoEncoder_ = QStringLiteral("auto");
        dynamicStreamPreviewDisabled_ = false;
        screenResolution_ = QSize();
        screenFps_ = defaultScreenFps();
        localPreviewFps_ = driscord::media::kDefaultLocalPreviewFps;
        activityVideoResolution_ = QSize(960, 540);
        activityVideoFps_ = 30;
        emit activityVideoProfileChanged();
        sharingResolution_ = QSize(1920, 1080);
        sharingFps_ = 60;
        sharingTarget_ = 0;
        sharingAudioTarget_ = 0;
        screenQualities_ = defaultScreenQualities();
        thumbnailCalls_ = 0;
        videoTargets_ = defaultVideoTargets();
        audioSources_.clear();
        captureTargets_.showVideo({});
        audioTargets_.showAudio({});
        startSharingCalls_ = 0;
        stopSharingCalls_ = 0;
        lastSharingTarget_.clear();
        updateSharingCalls_ = 0;
        lastUpdatedSharingTarget_.clear();
        updateSharingSucceeds_ = true;
        sharingSucceeds_ = true;
        ensureVideoEncodersCalls_ = 0;
        refreshVideoEncodersCalls_ = 0;
        startCameraCalls_ = 0;
        stopCameraCalls_ = 0;
        openPreviewCalls_ = 0;
        closePreviewCalls_ = 0;
        lastCameraDevice_.clear();
        cameraDevice_ = QStringLiteral("cam-a");
        cameraDevices_ = defaultCameraDevices();
        setCameraBackgroundMode(QStringLiteral("off"));
        setCameraBackgroundImage(QUrl());
        setCameraBackgroundLoading(false);
        setCameraBackgroundError(QString());
        emit sharingChanged();
        emit cameraChanged();
        emit previewChanged();
        emit windowCaptureMethodChanged();
        emit cameraDeviceChanged();
        emit cameraDevicesChanged();
        emit bitrateModeChanged();
        emit screenEncoderChanged();
        emit screenH264AvailableChanged();
        emit videoEncoderChanged();
        emit dynamicStreamPreviewDisabledChanged();
        emit screenResolutionChanged();
        emit screenFpsChanged();
        emit localPreviewFpsChanged();
        emit screenQualitiesChanged();
        emit settingsChanged();
    }

signals:
    void bitrateModeChanged();
    void screenEncoderChanged();
    void screenH264AvailableChanged();
    void videoEncoderChanged();
    void dynamicStreamPreviewDisabledChanged();
    void screenResolutionChanged();
    void screenFpsChanged();
    void localPreviewFpsChanged();
    void activityVideoProfileChanged();
    void screenQualitiesChanged();
    void sharingChanged();
    void cameraChanged();
    void previewChanged();
    void settingsChanged();
    void windowCaptureMethodChanged();
    void sharingStartFinished(bool started);
    void cameraDevicesChanged();
    void cameraDeviceChanged();
    void cameraBackgroundChanged();

private:
    void onPreviewViewDestroyed(QObject* view) { setLocalPreviewVisible(view, false); }

    static driscord::media::CaptureSelection selection(int kind, const QString& id) {
        return {.kind = static_cast<driscord::media::DesktopCaptureKind>(kind), .id = id.toLongLong()};
    }
    static QString defaultWindowCaptureMethod() {
        return QString::fromUtf8(
            driscord::media::window_capture_method_name(driscord::media::kDefaultWindowCaptureMethod));
    }
    static QVariantList defaultVideoTargets() {
        return {QVariantMap{
            {QStringLiteral("type"), 0},
            {QStringLiteral("id"), QStringLiteral("1")},
            {QStringLiteral("name"), QStringLiteral("Screen 1")},
        }};
    }
    static QVariantList defaultCameraDevices() {
        return {QVariantMap{{"id", "cam-a"}, {"name", "Front"}}, QVariantMap{{"id", "cam-b"}, {"name", "USB Camera"}}};
    }

    void setCameraState(CameraState state, const QString& failure = {}) {
        cameraState_ = state;
        cameraFailure_ = failure;
        emit cameraChanged();
    }

    template<typename T>
    void setSetting(T& setting, T value) {
        setting = value;
        emit settingsChanged();
    }

    CaptureTargets captureTargets_;
    CaptureTargets audioTargets_;
    CameraState cameraState_ = CameraState::Off;
    QString cameraFailure_;
    int previewCalls_ = 0;
    bool previewEnabled_ = false;
    QHash<QObject*, bool> previewViews_;
    QString windowCaptureMethod_ = defaultWindowCaptureMethod();
    QVariantList screenQualities_ = defaultScreenQualities();
    int thumbnailCalls_ = 0;
    QVariantList videoTargets_ = defaultVideoTargets();
    QVariantList audioSources_;
    int startSharingCalls_ = 0;
    int stopSharingCalls_ = 0;
    QVariantMap lastSharingTarget_;
    bool sharingSucceeds_ = true;
    int updateSharingCalls_ = 0;
    QVariantMap lastUpdatedSharingTarget_;
    bool updateSharingSucceeds_ = true;
    int sharingTarget_ = 0;
    int sharingAudioTarget_ = 0;
    int ensureVideoEncodersCalls_ = 0;
    int refreshVideoEncodersCalls_ = 0;
    int startCameraCalls_ = 0;
    int stopCameraCalls_ = 0;
    int openPreviewCalls_ = 0;
    int closePreviewCalls_ = 0;
    QString lastCameraDevice_;
    QString cameraDevice_ = QStringLiteral("cam-a");
    QVariantList cameraDevices_ = defaultCameraDevices();
};
