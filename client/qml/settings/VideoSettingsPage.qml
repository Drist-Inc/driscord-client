pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property VideoSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.Media media

    readonly property var localPreviewFpsItems: root.media.localPreviewFpsOptions.map(fps => ({
        value: fps,
        text: fps === 0 ? qsTr("Sync with stream") : qsTr("%1 FPS").arg(fps)
    }))

    property SettingsSearchAnchor backgroundModeAnchor: SettingsSearchAnchor {
        session: root.searchSession
        entry: root.searchDefinition.cameraBackground.mode
        targetItem: backgroundControls.modeTarget
        captionItem: backgroundControls.modeCaption
        focusItem: backgroundControls.modeTarget
        viewport: root.contentItem
    }
    property SettingsSearchAnchor backgroundImageAnchor: SettingsSearchAnchor {
        session: root.searchSession
        entry: root.searchDefinition.cameraBackground.image
        targetItem: backgroundControls.imageTarget
        focusItem: backgroundControls.imageTarget
        viewport: root.contentItem
    }

    title: qsTr("Video Settings")
    Component.onCompleted: {
        if (!Platform.isWeb)
            root.media.ensureVideoEncoders()
    }

    SettingsCard {
        CameraBackgroundControls {
            id: backgroundControls
            media: root.media
            searchDefinition: root.searchDefinition.cameraBackground
            Layout.fillWidth: true
        }
    }

    SettingsCard {
        SettingCaption {
            text: qsTr("Camera and screen sharing")
        }
        SettingRow {
            id: searchBitrateTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.bitrate
                targetItem: searchBitrateTarget
                viewport: root.contentItem
                focusItem: bitrateModeBox
            }
            columns: root.mobile ? 1 : 2
            title: root.entryTitle(root.searchDefinition.bitrate)
            hintName: "bitrateModeHint"
            hint: root.entryHint(root.searchDefinition.bitrate)
            DiscordComboBox {
                id: bitrateModeBox
                objectName: "bitrateModeBox"
                model: [
                    {
                        value: App.VideoBitrateMode.Adaptive,
                        text: qsTr("Adaptive")
                    },
                    {
                        value: App.VideoBitrateMode.Static,
                        text: qsTr("Static")
                    }
                ]
                textRole: "text"
                valueRole: "value"
                Layout.fillWidth: root.mobile
                Layout.preferredWidth: root.mobile ? 1 : 220
                currentIndex: root.media.bitrateMode === App.VideoBitrateMode.Static ? 1 : 0
                onActivated: index => root.media.bitrateMode = valueAt(index)
            }
        }
        ColumnLayout {
            id: searchAccelerationTargetGroup
            visible: root.searchDefinition.acceleration.included
            Layout.fillWidth: true
            spacing: reasonacceleration.visible ? Theme.space8 : 0
            SettingRow {
                id: searchAccelerationTarget
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.acceleration
                    targetItem: searchAccelerationTargetGroup
                    viewport: root.contentItem
                    focusItem: Platform.isWeb ? null : videoEncoderBox
                }
                visible: root.searchDefinition.acceleration.included
                columns: root.mobile || width < Theme.dp(480) ? 1 : 2
                title: root.entryTitle(root.searchDefinition.acceleration)
                hintName: "videoEncoderHint"
                hint: root.entryHint(root.searchDefinition.acceleration)
                RowLayout {
                    spacing: Theme.space8
                    Layout.fillWidth: searchAccelerationTarget.columns === 1
                    Layout.minimumWidth: 0
                    Layout.alignment: searchAccelerationTarget.columns === 1 ? Qt.AlignLeft : Qt.AlignRight | Qt.AlignVCenter
                    Text {
                        objectName: "videoAccelerationBrowserStatus"
                        visible: Platform.isWeb
                        text: qsTr("Automatic")
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    }
                    DiscordComboBox {
                        id: videoEncoderBox
                        objectName: "videoEncoderBox"
                        visible: !Platform.isWeb
                        model: root.media.videoEncoders
                        textRole: "text"
                        valueRole: "value"
                        enabledRole: "available"
                        tooltipRole: "unavailableReason"
                        Layout.fillWidth: searchAccelerationTarget.columns === 1
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: searchAccelerationTarget.columns === 1 ? 1 : 300
                        enabled: root.searchDefinition.acceleration.availability === App.SettingsSearchEntry.Available
                        currentIndex: root.media.videoEncoders.findIndex(encoder => encoder.value === root.media.videoEncoder)
                        displayText: currentIndex < 0 ? qsTr("Unavailable; using CPU") : currentText
                        onActivated: index => root.media.videoEncoder = valueAt(index)
                    }
                    DiscordButton {
                        objectName: "refreshVideoEncodersButton"
                        visible: !Platform.isWeb
                        text: qsTr("Refresh")
                        compact: true
                        variant: "neutral"
                        enabled: root.searchDefinition.acceleration.availability === App.SettingsSearchEntry.Available
                        onClicked: root.media.refreshVideoEncoders()
                    }
                }
            }
            SettingsSearchReason {
                id: reasonacceleration
                entry: root.searchDefinition.acceleration
            }
        }
        SettingRow {
            id: searchScreenEncoderTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.screenEncoder
                targetItem: searchScreenEncoderTarget
                viewport: root.contentItem
                focusItem: screenEncoderBox
            }
            visible: root.searchDefinition.screenEncoder.included
            title: root.entryTitle(root.searchDefinition.screenEncoder)
            hintName: "screenEncoderHint"
            hint: root.entryHint(root.searchDefinition.screenEncoder)
            DiscordComboBox {
                id: screenEncoderBox
                objectName: "screenEncoderBox"
                readonly property bool nvencSelected: root.media.videoEncoder.startsWith("nvenc:")
                    && root.media.videoEncoders.some(encoder => encoder.value === root.media.videoEncoder && encoder.available !== false)
                model: [
                    {
                        value: App.ScreenEncoder.Automatic,
                        text: screenEncoderBox.nvencSelected ? qsTr("Auto (NVENC)") : qsTr("Auto"),
                        available: true
                    },
                    {
                        value: App.ScreenEncoder.H264,
                        text: "H.264",
                        available: root.media.screenH264Available
                    },
                    {
                        value: App.ScreenEncoder.HybridTile,
                        text: "HybridTile",
                        available: root.media.screenH264Available
                    },
                    {
                        value: App.ScreenEncoder.Av1,
                        text: "AV1",
                        available: true
                    }
                ].filter(item => item.available)
                textRole: "text"
                valueRole: "value"
                Layout.fillWidth: searchScreenEncoderTarget.columns === 1
                Layout.preferredWidth: searchScreenEncoderTarget.columns === 1 ? 1 : 240
                currentIndex: model.findIndex(item => item.value === root.media.screenEncoder)
                Accessible.name: searchScreenEncoderTarget.title
                onActivated: index => root.media.screenEncoder = valueAt(index)
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.preview.included
        SettingCaption {
            text: qsTr("Превью стримов")
        }
        RowLayout {
            id: searchPreviewTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.preview
                targetItem: searchPreviewTarget
                viewport: root.contentItem
                focusItem: previewCheckBox
            }
            spacing: Theme.space16
            Layout.fillWidth: true
            SettingText {
                title: root.entryTitle(root.searchDefinition.preview)
                hint: root.entryHint(root.searchDefinition.preview)
            }
            DiscordCheckBox {
                id: previewCheckBox
                objectName: "disableDynamicStreamPreviewCheckBox"
                checked: root.media.dynamicStreamPreviewDisabled
                Accessible.name: root.entryTitle(root.searchDefinition.preview)
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                onClicked: root.media.dynamicStreamPreviewDisabled = checked
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.capture.included || root.searchDefinition.localPreviewFps.included
        SettingCaption {
            text: qsTr("Screen sharing")
        }
        RowLayout {
            id: searchCaptureTarget
            visible: root.searchDefinition.capture.included
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.capture
                targetItem: searchCaptureTarget
                viewport: root.contentItem
                focusItem: windowCaptureMethodBox
            }
            spacing: Theme.space16
            Layout.fillWidth: true
            SettingText {
                title: root.entryTitle(root.searchDefinition.capture)
                hintName: "windowCaptureMethodHint"
                hint: root.entryHint(root.searchDefinition.capture)
            }
            DiscordComboBox {
                id: windowCaptureMethodBox
                objectName: "windowCaptureMethodBox"
                model: [
                    {
                        value: "wgc",
                        text: qsTr("Windows Graphics Capture")
                    },
                    {
                        value: "gdi",
                        text: qsTr("GDI (classic)")
                    }
                ]
                textRole: "text"
                valueRole: "value"
                Layout.preferredWidth: 220
                Component.onCompleted: currentIndex = indexOfValue(root.media.windowCaptureMethod)
                onActivated: root.media.windowCaptureMethod = currentValue
            }
        }
        RowLayout {
            id: searchLocalPreviewFpsTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.localPreviewFps
                targetItem: searchLocalPreviewFpsTarget
                viewport: root.contentItem
                focusItem: localPreviewFpsBox
            }
            spacing: Theme.space16
            Layout.fillWidth: true
            SettingText {
                title: root.entryTitle(root.searchDefinition.localPreviewFps)
                hint: root.entryHint(root.searchDefinition.localPreviewFps)
            }
            DiscordComboBox {
                id: localPreviewFpsBox
                objectName: "localPreviewFpsBox"
                Layout.preferredWidth: 220
                model: root.localPreviewFpsItems
                textRole: "text"
                valueRole: "value"
                currentIndex: model.findIndex(item => item.value === root.media.localPreviewFps)
                Accessible.name: root.entryTitle(root.searchDefinition.localPreviewFps)
                onActivated: index => root.media.localPreviewFps = valueAt(index)
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.resolution.included
        SettingCaption {
            text: qsTr("Activity video")
        }
        RowLayout {
            id: searchResolutionTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.resolution
                targetItem: searchResolutionTarget
                viewport: root.contentItem
                focusItem: activityResolutionBox
            }
            Layout.fillWidth: true
            spacing: Theme.space16
            SettingText {
                title: root.entryTitle(root.searchDefinition.resolution)
                hint: root.entryHint(root.searchDefinition.resolution)
            }
            DiscordComboBox {
                id: activityResolutionBox
                objectName: "activityVideoResolutionBox"
                Layout.preferredWidth: 220
                model: [
                    {
                        w: 640,
                        h: 360,
                        text: "640 × 360"
                    },
                    {
                        w: 960,
                        h: 540,
                        text: "960 × 540"
                    },
                    {
                        w: 1280,
                        h: 720,
                        text: "1280 × 720"
                    },
                    {
                        w: 1920,
                        h: 1080,
                        text: "1920 × 1080"
                    },
                    {
                        w: 0,
                        h: 0,
                        text: qsTr("Custom")
                    }
                ]
                textRole: "text"
                currentIndex: {
                    const size = root.media.activityVideoResolution;
                    const index = model.findIndex(item => item.w === size.width && item.h === size.height);
                    return index < 0 ? 4 : index;
                }
                onActivated: index => {
                    if (index < 4)
                        root.media.activityVideoResolution = Qt.size(model[index].w, model[index].h);
                }
            }
        }
        RowLayout {
            id: searchSizeTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.size
                targetItem: searchSizeTarget
                viewport: root.contentItem
                focusItem: activityWidth
            }
            Layout.fillWidth: true
            spacing: Theme.space8
            SettingText {
                title: root.entryTitle(root.searchDefinition.size)
                hint: root.entryHint(root.searchDefinition.size)
            }
            DiscordTextField {
                id: activityWidth
                objectName: "activityVideoWidth"
                Layout.preferredWidth: 90
                text: String(root.media.activityVideoResolution.width)
                validator: IntValidator {
                    bottom: 1
                    top: 3840
                }
                Accessible.name: qsTr("Activity video width")
            }
            Text {
                text: "×"
                color: Theme.textNormal
            }
            DiscordTextField {
                id: activityHeight
                objectName: "activityVideoHeight"
                Layout.preferredWidth: 90
                text: String(root.media.activityVideoResolution.height)
                validator: IntValidator {
                    bottom: 1
                    top: 3840
                }
                Accessible.name: qsTr("Activity video height")
            }
            DiscordButton {
                objectName: "applyActivityVideoSize"
                text: qsTr("Apply")
                enabled: activityWidth.acceptableInput && activityHeight.acceptableInput && Number(activityWidth.text) * Number(activityHeight.text) <= 2073600
                onClicked: root.media.activityVideoResolution = Qt.size(Number(activityWidth.text), Number(activityHeight.text))
            }
        }
        RowLayout {
            id: searchFpsTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.fps
                targetItem: searchFpsTarget
                viewport: root.contentItem
                focusItem: activityFpsBox
            }
            Layout.fillWidth: true
            spacing: Theme.space16
            SettingText {
                title: root.entryTitle(root.searchDefinition.fps)
                hint: root.entryHint(root.searchDefinition.fps)
            }
            DiscordComboBox {
                id: activityFpsBox
                objectName: "activityVideoFpsBox"
                Layout.preferredWidth: 220
                model: [
                    {
                        value: 0,
                        text: qsTr("Source (up to 60 FPS)")
                    },
                    {
                        value: 15,
                        text: "15 FPS"
                    },
                    {
                        value: 30,
                        text: "30 FPS"
                    },
                    {
                        value: 60,
                        text: "60 FPS"
                    }
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: model.findIndex(item => item.value === root.media.activityVideoFps)
                onActivated: index => root.media.activityVideoFps = valueAt(index)
            }
        }
    }

    function reset() {
        windowCaptureMethodBox.currentIndex = windowCaptureMethodBox.indexOfValue(root.media.windowCaptureMethod);
    }
}
