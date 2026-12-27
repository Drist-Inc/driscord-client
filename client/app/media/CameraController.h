#pragma once
#include "media/CameraEffects.h"
#include <QCamera>
#include <QCameraDevice>
#include <QList>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVideoSink>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "media/video/camera/capture.hpp"

class QVideoFrame;

class CameraController final
    : public QObject
    , public driscord::media::CameraSource {
    Q_OBJECT
public:
    using Preview = std::function<void(const QVideoFrame&)>;
    using GuidedPreview = std::function<void(const GuidedCameraFrame&)>;
    using SupportsGuidedPreview = std::function<bool()>;

    CameraController(driscord::media::CameraCapture& capture,
                     Preview preview,
                     GuidedPreview guidedPreview = {},
                     SupportsGuidedPreview supportsGuidedPreview = {},
                     QObject* parent = nullptr);
    ~CameraController() override;

    [[nodiscard]] QVariantList devices() const;
    [[nodiscard]] QString device() const;
    [[nodiscard]] CameraEffects& effects();
    [[nodiscard]] const CameraEffects& effects() const;

signals:
    void devicesChanged();

private:
    struct PendingOpen {
        uint64_t opening = 0;
        QString id;
    };

    void open(uint64_t opening, const std::string& device_id) override;
    void close() override;
    void ensureCaptureSession();
    void refreshDevices();
    void finishRefresh(QList<QCameraDevice> inputs, QCameraDevice fallback);
    void openCamera(uint64_t opening, const QString& id);
    void openGranted(uint64_t opening, const QString& id);
    void closeCamera();

    driscord::media::CameraCapture& m_capture;
    const Preview m_preview;
    const GuidedPreview m_guidedPreview;
    const SupportsGuidedPreview m_supportsGuidedPreview;
    CameraEffects m_effects;
    struct FrameState;
    std::shared_ptr<FrameState> m_frames;
    std::unique_ptr<QMediaDevices> m_devices;
    std::unique_ptr<QVideoSink> m_sink;
    std::unique_ptr<QMediaCaptureSession> m_session;
    std::unique_ptr<QCamera> m_camera;
    QList<QCameraDevice> m_cachedInputs;
    QCameraDevice m_cachedDefault;
    QVariantList m_cachedDevices;
    std::optional<PendingOpen> m_pendingOpen;
    bool m_devicesLoaded = false;
    bool m_refreshInFlight = false;
    bool m_refreshAgain = false;
};
