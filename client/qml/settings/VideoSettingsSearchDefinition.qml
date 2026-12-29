pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Media media
    readonly property CameraBackgroundSearchDefinition cameraBackground: CameraBackgroundSearchDefinition {
        media: definition.media
    }
    readonly property alias bitrate: bitrateEntry
    readonly property alias acceleration: accelerationEntry
    readonly property alias screenEncoder: screenEncoderEntry
    readonly property alias preview: previewEntry
    readonly property alias capture: captureEntry
    readonly property alias resolution: resolutionEntry
    readonly property alias size: sizeEntry
    readonly property alias fps: fpsEntry
    readonly property alias localPreviewFps: localPreviewFpsEntry
    sectionId: "video"
    translationContext: "VideoSettingsPage"
    titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Video Settings")

    App.SettingsSearchEntry {
        id: bitrateEntry
        key: "user.video.bitrate-mode"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Bitrate mode")
        hintSource: definition.media.bitrateMode === App.VideoBitrateMode.Static ? QT_TRANSLATE_NOOP("VideoSettingsPage", "Uses a fixed bitrate for each video resolution. Applies immediately.") : QT_TRANSLATE_NOOP("VideoSettingsPage", "Adjusts the video bitrate to the available bandwidth. Applies immediately.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "camera screen sharing adaptive static bitrate")
    }

    App.SettingsSearchEntry {
        id: accelerationEntry
        key: "user.video.acceleration"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Video acceleration")
        hintSource: Platform.isWeb
            ? QT_TRANSLATE_NOOP("VideoSettingsPage", "The browser chooses the encoder and decoder. Stream statistics show which implementations are in use when available.")
            : definition.media.loadingVideoEncoders
                ? QT_TRANSLATE_NOOP("VideoSettingsPage", "Finding available video encoders…")
                : QT_TRANSLATE_NOOP("VideoSettingsPage", "Choose the GPU for sending video and hardware decoding of supported incoming streams. Takes effect on the next share or reopened stream. Uses CPU if hardware acceleration is unavailable.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "hardware GPU encoder decoder NVENC CPU")
        included: !Platform.isMobile
        availability: Platform.isWeb || !definition.media.loadingVideoEncoders ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("VideoSettingsPage", QT_TRANSLATE_NOOP("VideoSettingsPage", "Finding available video encoders…"))
    }

    App.SettingsSearchEntry {
        id: screenEncoderEntry
        key: "user.video.screen-encoder"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Stream encoder")
        hintSource: {
            if (!definition.media.screenH264Available)
                return QT_TRANSLATE_NOOP("VideoSettingsPage", "H.264 and HybridTile are unavailable in this build. Changes apply to the next stream.")
            if (definition.media.screenEncoder === App.ScreenEncoder.Av1)
                return QT_TRANSLATE_NOOP("VideoSettingsPage", "AV1 uses the CPU if hardware encoding is unavailable. Changes apply to the next stream.")
            if (definition.media.screenEncoder === App.ScreenEncoder.HybridTile)
                return QT_TRANSLATE_NOOP("VideoSettingsPage", "If the server does not support HybridTile, the stream uses H.264. Changes apply to the next stream.")
            if (definition.media.screenEncoder === App.ScreenEncoder.H264)
                return QT_TRANSLATE_NOOP("VideoSettingsPage", "Changes apply to the next stream.")
            return QT_TRANSLATE_NOOP("VideoSettingsPage", "On the GPU, Auto tries AV1 (NVENC on supported NVIDIA GPUs), then HybridTile, then H.264. On the CPU, Auto uses AV1. Changes apply to the next stream.")
        }
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "screen sharing codec AV1 H.264 H264 HybridTile NVENC")
        included: !Platform.isWeb && !Platform.isMobile
    }

    App.SettingsSearchEntry {
        id: previewEntry
        key: "user.video.dynamic-preview"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Disable dynamic preview on hover")
        hintSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Show a single frame instead of updating the video.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "dynamic stream preview hover")
        included: !Platform.isMobile
    }

    App.SettingsSearchEntry {
        id: captureEntry
        key: "user.video.window-capture"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Window capture")
        hintSource: definition.media.windowCaptureMethod === "wgc" ? QT_TRANSLATE_NOOP("VideoSettingsPage", "Captures windows behind others and hardware-accelerated ones; Windows 10 outlines the shared window in yellow. Takes effect on the next share.") : QT_TRANSLATE_NOOP("VideoSettingsPage", "The classic capture: some hardware-accelerated windows come out black. Takes effect on the next share.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "screen sharing window capture WGC GDI")
        included: Platform.isWindows
    }

    App.SettingsSearchEntry {
        id: resolutionEntry
        key: "user.video.activity-resolution"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Output resolution")
        hintSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Used for picture-in-picture, monitors and previews. Keeps the video aspect ratio and allows upscaling.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "activity video resolution size")
        included: !Platform.isMobile
    }

    App.SettingsSearchEntry {
        id: sizeEntry
        key: "user.video.activity-size"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Custom size")
        hintSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Up to 3840 pixels per side and 2,073,600 pixels in total.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "activity width height dimensions pixels")
        included: !Platform.isMobile
    }

    App.SettingsSearchEntry {
        id: fpsEntry
        key: "user.video.activity-fps"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Frame rate limit")
        hintSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Lower limits reduce video processing while playing games. Applies immediately.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "activity frame rate FPS")
        included: !Platform.isMobile
    }

    App.SettingsSearchEntry {
        id: localPreviewFpsEntry
        key: "user.video.local-preview-fps"
        translationContext: "VideoSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Local stream preview frame rate")
        hintSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "Preview frame rate is limited by the stream frame rate. Changes apply immediately.")
        aliasesSource: QT_TRANSLATE_NOOP("VideoSettingsPage", "screen sharing self stream preview FPS frame rate sync")
        included: !Platform.isMobile
    }
}
