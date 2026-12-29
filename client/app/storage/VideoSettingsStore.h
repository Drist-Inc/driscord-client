#pragma once

#include "media/enums.hpp"
#include "media/video/screen/capture.hpp"
#include <QSize>
#include <QString>
#include <QUrl>

namespace video_settings_store {
    [[nodiscard]] QSize loadActivityVideoResolution();
    void saveActivityVideoResolution(const QSize& resolution);
    [[nodiscard]] int loadActivityVideoFps();
    void saveActivityVideoFps(int fps);

    [[nodiscard]] QSize loadScreenResolution();
    void saveScreenResolution(const QSize& resolution);

    [[nodiscard]] int loadScreenFps(int fallback);
    void saveScreenFps(int fps);
    [[nodiscard]] int loadLocalPreviewFps();
    void saveLocalPreviewFps(int fps);

    [[nodiscard]] driscord::media::VideoBitrateMode loadBitrateMode();
    void saveBitrateMode(driscord::media::VideoBitrateMode mode);

    [[nodiscard]] driscord::media::ScreenEncoder loadScreenEncoder();
    void saveScreenEncoder(driscord::media::ScreenEncoder encoder);

    [[nodiscard]] driscord::media::WindowCaptureMethod loadWindowCaptureMethod();
    void saveWindowCaptureMethod(driscord::media::WindowCaptureMethod method);

    [[nodiscard]] QString loadVideoEncoder();
    void saveVideoEncoder(const QString& id);

    [[nodiscard]] QString loadCameraDevice();
    void saveCameraDevice(const QString& id);

    [[nodiscard]] QString loadCameraBackgroundMode();
    void saveCameraBackgroundMode(const QString& mode);
    [[nodiscard]] QUrl loadCameraBackgroundImage();
    void saveCameraBackgroundImage(const QUrl& image);

    [[nodiscard]] bool loadDynamicStreamPreviewDisabled();
    void saveDynamicStreamPreviewDisabled(bool disabled);

} // namespace video_settings_store
