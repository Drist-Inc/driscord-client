#pragma once
#include "app/QmlEnums.h"
#include "media/CaptureTargets.h"
#if !defined(Q_OS_WASM)
#include "media/CameraController.h"
#endif
#include <QHash>
#include <QObject>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <optional>
#include <vector>

#include "media/enums.hpp"
#include "media/types.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/sharing.hpp"

#if defined(Q_OS_WASM)
class WebCallBackend;
#else
class MediaContext;
class VideoSinks;
#endif

class LocalMedia final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Media)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(bool screenSharingSupported READ screenSharingSupported CONSTANT)
    Q_PROPERTY(bool sharing READ sharing NOTIFY sharingChanged)
    Q_PROPERTY(QVariantMap otherTabCall READ otherTabCall NOTIFY otherTabCallChanged)
    Q_PROPERTY(bool sharingPaused READ sharingPaused NOTIFY sharingChanged)
    Q_PROPERTY(QString sharingSource READ sharingSource NOTIFY sharingChanged)
    Q_PROPERTY(QSize sharingResolution READ sharingResolution NOTIFY sharingChanged)
    Q_PROPERTY(int sharingFps READ sharingFps NOTIFY sharingChanged)
    Q_PROPERTY(int sharingMaxFps READ sharingMaxFps NOTIFY sharingChanged)
    Q_PROPERTY(bool cameraOn READ cameraOn NOTIFY cameraChanged)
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
    Q_PROPERTY(QVariantList screenQualities READ screenQualities NOTIFY screenQualitiesChanged)
    Q_PROPERTY(QVariantList screenFrameRates READ screenFrameRates CONSTANT)
    Q_PROPERTY(QString windowCaptureMethod READ windowCaptureMethod WRITE setWindowCaptureMethod NOTIFY
                   windowCaptureMethodChanged)
    Q_PROPERTY(CaptureTargets* captureTargets READ captureTargets CONSTANT)
    Q_PROPERTY(CaptureTargets* audioTargets READ audioTargets CONSTANT)
    Q_PROPERTY(QVariantList cameraDevices READ cameraDevices NOTIFY cameraDevicesChanged)
    Q_PROPERTY(QString cameraDevice READ cameraDevice WRITE setCameraDevice NOTIFY cameraDeviceChanged)
    Q_PROPERTY(bool cameraBackgroundSupported READ cameraBackgroundSupported NOTIFY cameraBackgroundChanged)
    Q_PROPERTY(QString cameraBackgroundMode READ cameraBackgroundMode WRITE setCameraBackgroundMode NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(QUrl cameraBackgroundImage READ cameraBackgroundImage WRITE setCameraBackgroundImage NOTIFY
                   cameraBackgroundChanged)
    Q_PROPERTY(bool cameraBackgroundLoading READ cameraBackgroundLoading NOTIFY cameraBackgroundChanged)
    Q_PROPERTY(QString cameraBackgroundError READ cameraBackgroundError NOTIFY cameraBackgroundChanged)
    Q_PROPERTY(QmlVideoBitrateMode::Value bitrateMode READ bitrateMode WRITE setBitrateMode NOTIFY bitrateModeChanged)
    Q_PROPERTY(
        QmlScreenEncoder::Value screenEncoder READ screenEncoder WRITE setScreenEncoder NOTIFY screenEncoderChanged)
    Q_PROPERTY(bool screenH264Available READ screenH264Available CONSTANT)
    Q_PROPERTY(QString videoEncoder READ videoEncoder WRITE setVideoEncoder NOTIFY videoEncoderChanged)
    Q_PROPERTY(QVariantList videoEncoders READ videoEncoders NOTIFY videoEncodersChanged)
    Q_PROPERTY(bool loadingVideoEncoders READ loadingVideoEncoders NOTIFY videoEncodersChanged)
    Q_PROPERTY(bool dynamicStreamPreviewDisabled READ dynamicStreamPreviewDisabled WRITE setDynamicStreamPreviewDisabled
                   NOTIFY dynamicStreamPreviewDisabledChanged)
public:
    enum class Failure
    {
        ShareStart,
        ShareUpdate,
        ShareAudio,
        CameraStart,
        CameraStopped,
    };

#if defined(Q_OS_WASM)
    explicit LocalMedia(WebCallBackend& backend, QObject* parent = nullptr);
    ~LocalMedia() override;
#else
    LocalMedia(MediaContext& context, VideoSinks* sinks, QObject* parent = nullptr);
#endif

    void retranslate();
    [[nodiscard]] static QString failureNotice(Failure failure, const QString& code);

#if !defined(Q_OS_WASM)
    void finishSharingStart(uint64_t request, driscord::media::StartResult result);
    void onTargetsListed(std::vector<driscord::media::DesktopCaptureTarget> video,
                         std::vector<AudioCaptureTarget> audio);
    void onThumbnail(driscord::media::CaptureSelection selection, driscord::media::DesktopCaptureThumbnail thumbnail);
    void onSharingChanged(driscord::media::SharingState::State state);
    void finishCameraStart(uint64_t request, driscord::media::StartResult result);
    void onCameraChanged(driscord::media::CameraState::State state);
    void cameraFailed(driscord::media::CameraFailure failure, driscord::media::CameraState::State left);
    void onCameraDeviceChosen(std::string device);
#endif

    [[nodiscard]] bool screenSharingSupported() const;
    [[nodiscard]] bool sharing() const;
#if defined(Q_OS_WASM)
    [[nodiscard]] QVariantMap otherTabCall() const;
#else
    [[nodiscard]] QVariantMap otherTabCall() const { return {}; }
#endif
    [[nodiscard]] bool sharingPaused() const;
    [[nodiscard]] QString sharingSource() const;
    [[nodiscard]] QSize sharingResolution() const;
    [[nodiscard]] int sharingFps() const;
#if defined(Q_OS_WASM)
    [[nodiscard]] int sharingMaxFps() const;
#else
    [[nodiscard]] int sharingMaxFps() const { return 0; }
#endif
    [[nodiscard]] bool cameraOn() const;
    [[nodiscard]] QmlCameraState::Value cameraState() const;
    [[nodiscard]] QString cameraFailure() const;
    [[nodiscard]] int defaultScreenFps() const;
    [[nodiscard]] QSize screenResolution() const;
    void setScreenResolution(const QSize& resolution);
    [[nodiscard]] int screenFps() const;
    void setScreenFps(int fps);
    [[nodiscard]] int localPreviewFps() const;
    void setLocalPreviewFps(int fps);
    [[nodiscard]] static QVariantList localPreviewFpsOptions();
    QSize activityVideoResolution() const;
    void setActivityVideoResolution(const QSize& size);
    int activityVideoFps() const;
    void setActivityVideoFps(int fps);
    [[nodiscard]] static QVariantList screenQualities();
    [[nodiscard]] static QVariantList screenFrameRates();
    [[nodiscard]] QString windowCaptureMethod() const;
    void setWindowCaptureMethod(const QString& method);
    [[nodiscard]] CaptureTargets* captureTargets();
    [[nodiscard]] CaptureTargets* audioTargets();
    [[nodiscard]] QVariantList cameraDevices() const;
    [[nodiscard]] QString cameraDevice() const;
    void setCameraDevice(const QString& id);
    [[nodiscard]] bool cameraBackgroundSupported() const;
    [[nodiscard]] QString cameraBackgroundMode() const;
    void setCameraBackgroundMode(const QString& mode);
    [[nodiscard]] QUrl cameraBackgroundImage() const;
    void setCameraBackgroundImage(const QUrl& image);
    [[nodiscard]] bool cameraBackgroundLoading() const;
    [[nodiscard]] QString cameraBackgroundError() const;
    Q_INVOKABLE void chooseCameraBackgroundImage();
    [[nodiscard]] QmlVideoBitrateMode::Value bitrateMode() const;
    void setBitrateMode(QmlVideoBitrateMode::Value mode);
    [[nodiscard]] QmlScreenEncoder::Value screenEncoder() const;
    void setScreenEncoder(QmlScreenEncoder::Value encoder);
    [[nodiscard]] bool screenH264Available() const;
    [[nodiscard]] QString videoEncoder() const;
    void setVideoEncoder(const QString& id);
    [[nodiscard]] QVariantList videoEncoders() const;
    [[nodiscard]] bool loadingVideoEncoders() const;
    [[nodiscard]] bool dynamicStreamPreviewDisabled() const;
    void setDynamicStreamPreviewDisabled(bool disabled);
    Q_INVOKABLE void refreshVideoEncoders();
    Q_INVOKABLE void ensureVideoEncoders();

    Q_INVOKABLE void refreshCaptureTargets(int thumbnailWidth, int thumbnailHeight);
    Q_INVOKABLE void startSharing(int target, int maxW, int maxH, int fps, int audio);
    Q_INVOKABLE void updateSharing(int target, int maxW, int maxH, int fps, int audio);
    Q_INVOKABLE int sharingTarget() const;
    Q_INVOKABLE int sharingAudioTarget() const;
    Q_INVOKABLE void stopSharing();
    Q_INVOKABLE void setLocalPreviewVisible(QObject* view, bool visible, bool fullResolution = false);

    Q_INVOKABLE void openCameraPreview();
    Q_INVOKABLE void closeCameraPreview();
    Q_INVOKABLE void startCamera();
    Q_INVOKABLE void stopCamera();

signals:
    void sharingChanged();
    void otherTabCallChanged();
    void screenResolutionChanged();
    void screenFpsChanged();
    void localPreviewFpsChanged();
    void activityVideoProfileChanged();
    void screenQualitiesChanged();
    void cameraChanged();
    void windowCaptureMethodChanged();
    void sharingStartFinished(bool started);
    void cameraDevicesChanged();
    void cameraDeviceChanged();
    void cameraBackgroundChanged();
    void bitrateModeChanged();
    void screenEncoderChanged();
    void videoEncoderChanged();
    void videoEncodersChanged();
    void dynamicStreamPreviewDisabledChanged();
    void failed(LocalMedia::Failure failure, const QString& code);

private:
#if defined(Q_OS_WASM)
    struct ScreenShare {
        QSize size;
        int fps = 0;
        int maxFps = 0;
        bool paused = false;
        int audioTarget = -1;

        bool operator==(const ScreenShare&) const = default;
    };

    struct ScreenRequest {
        QSize resolution;
        int fps;
        Failure failure;
    };

    void updateBrowserMedia();
    void updateBrowserCameraSettings(const QByteArray& json);
    void updateBrowserCameraState(bool failureChanged = false);
    void submitScreenSharing(QSize resolution, int fps, bool audio, Failure failure);
    void finishScreenSharing(bool enabled, const QString& error);
    void finishCamera(bool enabled, const QString& error);

    WebCallBackend& m_backend;
    CaptureTargets m_captureTargets;
    CaptureTargets m_audioTargets;
    std::optional<ScreenShare> m_browserShare;
    driscord::media::camera::State m_browserCamera = driscord::media::camera::State::Off;
    driscord::media::camera::State m_browserCameraPreview = driscord::media::camera::State::Off;
    QString m_browserPreviewError;
    QString m_cameraDevice;
    QString m_cameraBackgroundMode;
    QUrl m_cameraBackgroundImage;
    QString m_browserBackgroundError;
    bool m_cameraBackgroundSupported = false;
    bool m_cameraBackgroundLoading = false;
    bool m_browserBackgroundImageRejected = false;
    unsigned m_browserImageSelection = 0;
    QVariantList m_cameraDevices;
    unsigned m_cameraObserver = 0;
    bool m_cameraSupported = false;
    QSize m_screenResolution;
    int m_screenFps;
    int m_localPreviewFps;
    std::optional<ScreenRequest> m_screenRequest;
    bool m_startingCamera = false;
#else
    enum class EncoderListState
    {
        Empty,
        Loading,
        RefreshPending,
        Ready
    };
    void submitSharing(int target, int maxW, int maxH, int fps, int audio, bool update);
    void onPreviewViewDestroyed(QObject* view);

    MediaContext& m_context;
    driscord::media::ScreenSharing& m_sharing;
    driscord::media::CameraCapture& m_camera;
    CaptureTargets m_captureTargets;
    CaptureTargets m_audioTargets;
    CameraController m_cameraController;
    QString m_requestedSource;
    std::optional<uint64_t> m_sharingRequest;
    Failure m_sharingFailure = Failure::ShareStart;
    QString m_sharingSource;
    QSize m_screenResolution;
    int m_screenFps;
    int m_localPreviewFps;
    QSize m_activityVideoResolution;
    int m_activityVideoFps;
    std::vector<driscord::media::VideoEncoderInfo> m_videoEncoderInfos;
    QVariantList m_videoEncoders;
    EncoderListState m_encoderListState = EncoderListState::Empty;
    bool m_dynamicStreamPreviewDisabled = false;
    QHash<QObject*, bool> m_previewViews;
#endif
};
