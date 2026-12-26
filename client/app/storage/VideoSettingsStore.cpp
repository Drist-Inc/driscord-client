#include "storage/VideoSettingsStore.h"
#include "config.hpp"
#include "media/media_config.hpp"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"
#include <QSettings>
#include <algorithm>

namespace {
    constexpr auto kScreenResolution = "video/screenResolution";
    constexpr auto kScreenFps = "video/screenFps";
    constexpr auto kLocalPreviewFps = "video/localPreviewFps";
    constexpr auto kWindowCaptureMethod = "video/windowCaptureMethod";
    constexpr auto kCameraDevice = "video/cameraDevice";
    constexpr auto kCameraBackgroundMode = "video/cameraBackgroundMode";
    constexpr auto kCameraBackgroundImage = "video/cameraBackgroundImage";
    constexpr auto kHardwareAcceleration = "video/hardwareAcceleration";
    constexpr auto kVideoEncoder = "video/encoder";
    constexpr auto kBitrateMode = "video/bitrateMode";
    constexpr auto kDynamicStreamPreviewDisabled = "video/dynamicStreamPreviewDisabled";
} // namespace

namespace video_settings_store {
    QSize loadActivityVideoResolution() {
        using namespace driscord::media;
        const auto size = QSettings().value("video/activityResolution").toSize();
        return size.width() > 0 && size.height() > 0 && size.width() <= kActivityVideoMaxSide &&
                       size.height() <= kActivityVideoMaxSide &&
                       qint64(size.width()) * size.height() <= kActivityVideoMaxPixels
                   ? size
                   : QSize(kActivityVideoDefaultWidth, kActivityVideoDefaultHeight);
    }
    void saveActivityVideoResolution(const QSize& resolution) {
        QSettings().setValue("video/activityResolution", resolution);
    }
    int loadActivityVideoFps() {
        const int fps = QSettings().value("video/activityFps", driscord::media::kActivityVideoDefaultFps).toInt();
        return fps == 0 || fps == 15 || fps == 30 || fps == 60 ? fps : driscord::media::kActivityVideoDefaultFps;
    }
    void saveActivityVideoFps(int fps) { QSettings().setValue("video/activityFps", fps); }

    QSize loadScreenResolution() {
        const auto stored = QSettings().value(kScreenResolution).toSize();
        for (const auto& preset : stream_defaults::kScreenResolutions) {
            if (stored == QSize(preset.width, preset.height))
                return stored;
        }
        return {};
    }

    void saveScreenResolution(const QSize& resolution) { QSettings().setValue(kScreenResolution, resolution); }

    int loadScreenFps(int fallback) {
        const int stored = QSettings().value(kScreenFps).toInt();
        return std::ranges::find(stream_defaults::kScreenFrameRates, stored) != stream_defaults::kScreenFrameRates.end()
                   ? stored
                   : fallback;
    }

    void saveScreenFps(int fps) { QSettings().setValue(kScreenFps, fps); }

    int loadLocalPreviewFps() {
        using namespace driscord::media;
        bool valid = false;
        const int fps = QSettings().value(kLocalPreviewFps).toInt(&valid);
        return valid && is_supported_local_preview_fps(fps) ? fps : kDefaultLocalPreviewFps;
    }

    void saveLocalPreviewFps(int fps) { QSettings().setValue(kLocalPreviewFps, fps); }

    driscord::media::VideoBitrateMode loadBitrateMode() {
        return QSettings().value(kBitrateMode).toString() == QStringLiteral("adaptive")
                   ? driscord::media::VideoBitrateMode::Adaptive
                   : driscord::media::kDefaultVideoBitrateMode;
    }

    void saveBitrateMode(driscord::media::VideoBitrateMode mode) {
        using Mode = driscord::media::VideoBitrateMode;
        switch (mode) {
            case Mode::Adaptive:
                QSettings().setValue(kBitrateMode, QStringLiteral("adaptive"));
                return;
            case Mode::Static:
                QSettings().setValue(kBitrateMode, QStringLiteral("static"));
                return;
        }
        LOG_ERROR() << "Video settings: unknown bitrate mode " << static_cast<int>(mode);
    }

    driscord::media::WindowCaptureMethod loadWindowCaptureMethod() {
        const auto stored = QSettings().value(kWindowCaptureMethod).toString();
        return driscord::media::parse_window_capture_method(stored.toStdString())
            .value_or(driscord::media::kDefaultWindowCaptureMethod);
    }

    void saveWindowCaptureMethod(driscord::media::WindowCaptureMethod method) {
        QSettings().setValue(kWindowCaptureMethod,
                             QString::fromUtf8(driscord::media::window_capture_method_name(method)));
    }

    QString loadVideoEncoder() {
        const auto stored = QSettings().value(kVideoEncoder).toString();
        if (stored == QStringLiteral("auto") || stored == QStringLiteral("software") ||
            stored == QStringLiteral("nvenc") || stored.startsWith(QStringLiteral("nvenc:")) ||
            stored.startsWith(QStringLiteral("mf:")) || stored.startsWith(QStringLiteral("vaapi:")) ||
            stored.startsWith(QStringLiteral("videotoolbox:")))
            return stored;
        if (!stored.isEmpty())
            return QStringLiteral("software");
        const QSettings settings;
        if (!settings.contains(kHardwareAcceleration))
            return QStringLiteral("auto");
        return settings.value(kHardwareAcceleration).toBool() ? QStringLiteral("nvenc") : QStringLiteral("software");
    }

    void saveVideoEncoder(const QString& id) { QSettings().setValue(kVideoEncoder, id); }

    QString loadCameraDevice() { return QSettings().value(kCameraDevice).toString(); }

    void saveCameraDevice(const QString& id) { QSettings().setValue(kCameraDevice, id); }

    QString loadCameraBackgroundMode() {
        const auto mode = QSettings().value(kCameraBackgroundMode).toString();
        return mode == QStringLiteral("blur") || mode == QStringLiteral("image") ? mode : QStringLiteral("off");
    }

    void saveCameraBackgroundMode(const QString& mode) { QSettings().setValue(kCameraBackgroundMode, mode); }

    QUrl loadCameraBackgroundImage() {
        const auto image = QSettings().value(kCameraBackgroundImage).toUrl();
        return document_files::path(image) ? image : QUrl();
    }

    void saveCameraBackgroundImage(const QUrl& image) {
        if (image.isEmpty() || document_files::path(image))
            QSettings().setValue(kCameraBackgroundImage, image);
    }

    bool loadDynamicStreamPreviewDisabled() { return QSettings().value(kDynamicStreamPreviewDisabled, false).toBool(); }

    void saveDynamicStreamPreviewDisabled(bool disabled) {
        QSettings().setValue(kDynamicStreamPreviewDisabled, disabled);
    }

} // namespace video_settings_store
