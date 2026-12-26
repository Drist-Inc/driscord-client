pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property AudioSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.Audio audio
    required property App.Activities activities

    property bool inCall: false
    readonly property bool micTesting: root.audio.microphoneTest === App.MicrophoneTest.On
    readonly property real meterLevel: {
        // Processing can lift the bottom few PCM counts into the visible meter range.
        const noiseFloor = -85;
        const displayFloor = root.audio.inputSensitivityAutomatic ? noiseFloor : Math.min(noiseFloor, root.audio.inputSensitivity);
        const level = root.audio.inputLevel;
        return level < displayFloor ? root.audio.silenceLevel : level;
    }

    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)

    title: qsTr("Voice Settings")

    Binding {
        target: root.audio
        property: "meterEnabled"
        value: root.visible && root.windowVisible
    }

    SettingsCard {
        GridLayout {
            id: devices
            readonly property bool stacked: root.mobile && width < Theme.dp(420)
            columns: stacked ? 1 : 2
            columnSpacing: Theme.space16
            rowSpacing: Theme.space8
            Layout.fillWidth: true

            SettingCaption {
                id: inputDeviceCaption
                Layout.row: 0
                Layout.column: 0
                text: root.entryTitle(root.searchDefinition.inputDevice)
                Layout.fillWidth: true
            }
            SettingCaption {
                id: outputDeviceCaption
                Layout.row: devices.stacked ? 2 : 0
                Layout.column: devices.stacked ? 0 : 1
                text: root.entryTitle(root.searchDefinition.outputDevice)
                Layout.fillWidth: true
            }

            DiscordComboBox {
                id: inputDeviceBoxControl
                Layout.row: 1
                Layout.column: 0
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.inputDevice
                    targetItem: inputDeviceBoxControl
                    captionItem: inputDeviceCaption
                    viewport: root.contentItem
                    focusItem: inputDeviceBoxControl
                }
                objectName: "inputDeviceBox"
                model: root.audio.inputDevices
                currentIndex: root.audio.inputDeviceIndex
                textRole: "name"
                valueRole: "id"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                onActivated: index => root.audio.setInputDevice(valueAt(index))
            }
            DiscordComboBox {
                id: outputDeviceBoxControl
                Layout.row: devices.stacked ? 3 : 1
                Layout.column: devices.stacked ? 0 : 1
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.outputDevice
                    targetItem: outputDeviceBoxControl
                    captionItem: outputDeviceCaption
                    viewport: root.contentItem
                    focusItem: outputDeviceBoxControl
                }
                objectName: "outputDeviceBox"
                model: root.audio.outputDevices
                currentIndex: root.audio.outputDeviceIndex
                textRole: "name"
                valueRole: "id"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                onActivated: index => root.audio.setOutputDevice(valueAt(index))
            }

            VolumeLabel {
                id: inputVolumeCaption
                Layout.row: devices.stacked ? 4 : 2
                Layout.column: 0
                text: root.entryTitle(root.searchDefinition.inputVolume)
                value: inputVolumeSlider.value
                Layout.topMargin: Theme.space8
            }
            VolumeLabel {
                id: outputVolumeCaption
                Layout.row: devices.stacked ? 6 : 2
                Layout.column: devices.stacked ? 0 : 1
                text: root.entryTitle(root.searchDefinition.masterVolume)
                value: outputVolumeSlider.value
                Layout.topMargin: Theme.space8
            }

            DiscordSlider {
                id: inputVolumeSlider
                Layout.row: devices.stacked ? 5 : 3
                Layout.column: 0
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.inputVolume
                    targetItem: inputVolumeSlider
                    captionItem: inputVolumeCaption
                    viewport: root.contentItem
                    focusItem: inputVolumeSlider
                }
                objectName: "inputVolumeSlider"
                from: 0
                to: 2
                value: root.audio.inputVolume
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                onMoved: root.audio.setInputVolume(value)
            }
            DiscordSlider {
                id: outputVolumeSlider
                Layout.row: devices.stacked ? 7 : 3
                Layout.column: devices.stacked ? 0 : 1
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.masterVolume
                    targetItem: outputVolumeSlider
                    captionItem: outputVolumeCaption
                    viewport: root.contentItem
                    focusItem: outputVolumeSlider
                }
                objectName: "masterVolumeSlider"
                from: 0
                to: 2
                value: root.audio.masterVolume
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                onMoved: root.audio.setMasterVolume(value)
            }
        }

        VolumeLabel {
            id: notificationVolumeCaption
            text: root.entryTitle(root.searchDefinition.notificationVolume)
            value: notificationVolumeSlider.value
            Layout.topMargin: Theme.space8
        }
        DiscordSlider {
            id: notificationVolumeSlider
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.notificationVolume
                targetItem: notificationVolumeSlider
                captionItem: notificationVolumeCaption
                viewport: root.contentItem
                focusItem: notificationVolumeSlider
            }
            objectName: "notificationVolumeSlider"
            from: 0
            to: 1
            value: root.audio.notificationVolume
            Layout.fillWidth: true
            onMoved: root.audio.setNotificationVolume(value)
        }

        Text {
            objectName: "audioDeviceError"
            textFormat: Text.PlainText
            text: root.audio.deviceError
            visible: text.length > 0
            color: Theme.red
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        ColumnLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.topMargin: Theme.space8

            GridLayout {
                columns: width < Theme.dp(380) ? 1 : 2
                columnSpacing: Theme.space16
                rowSpacing: Theme.space8
                Layout.fillWidth: true

                ColumnLayout {
                    id: micTestControlGroup
                    Layout.fillWidth: false
                    spacing: reasonmicTest.visible ? Theme.space8 : 0
                    DiscordButton {
                        id: micTestControl
                        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                            session: root.searchSession
                            entry: root.searchDefinition.micTest
                            targetItem: micTestControlGroup
                            viewport: root.contentItem
                            focusItem: micTestControl
                        }
                        objectName: "micTestButton"
                        font.pixelSize: Theme.fontBody
                        variant: "neutral"
                        enabled: root.searchDefinition.micTest.availability === App.SettingsSearchEntry.Available
                        text: root.micTesting ? qsTr("Stop Testing") : root.entryTitle(root.searchDefinition.micTest)
                        onClicked: root.micTesting ? root.audio.stopMicrophoneTest() : root.audio.startMicrophoneTest()
                    }
                    SettingsSearchReason {
                        id: reasonmicTest
                        entry: root.searchDefinition.micTest
                    }
                }
                LevelMeterBar {
                    objectName: "microphoneTestMeter"
                    from: root.audio.silenceLevel
                    level: root.meterLevel
                    sending: root.audio.inputGateOpen
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
            }
            Text {
                objectName: "micTestHint"
                textFormat: Text.PlainText
                readonly property bool failed: root.audio.microphoneTest === App.MicrophoneTest.Failed
                text: root.entryHint(root.searchDefinition.micTest)
                color: failed ? Theme.red : Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }

        Divider {
            Layout.fillWidth: true
            Layout.topMargin: Theme.space8
        }

        CollapsibleSection {
            id: advancedVoice
            objectName: "advancedVoiceSettings"
            title: qsTr("Advanced voice settings")

            SettingRow {
                id: searchNoiseTarget
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.noise
                    targetItem: searchNoiseTarget
                    viewport: root.contentItem
                    focusItem: noiseSuppressionBox
                    groups: [advancedVoice]
                }
                title: root.entryTitle(root.searchDefinition.noise)
                hintName: "noiseSuppressionHint"
                hint: root.entryHint(root.searchDefinition.noise)
                DiscordComboBox {
                    id: noiseSuppressionBox
                    objectName: "noiseSuppressionBox"
                    readonly property var modes: [
                        {
                            value: "rnnoise",
                            text: qsTr("Neural (RNNoise)")
                        },
                        {
                            value: "webrtc",
                            text: qsTr("Standard")
                        },
                        {
                            value: "off",
                            text: qsTr("Off")
                        }
                    ]
                    model: modes
                    currentIndex: modes.findIndex(mode => mode.value === root.audio.noiseSuppression)
                    textRole: "text"
                    valueRole: "value"
                    Layout.preferredWidth: Platform.isWeb ? 240 : 200
                    onActivated: index => {
                        const mode = modes[index];
                        if (mode)
                            root.audio.setNoiseSuppression(mode.value);
                    }
                }
            }

            ColumnLayout {
                visible: root.searchDefinition.rnnoise.included
                spacing: Theme.space8
                Layout.fillWidth: true
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        textFormat: Text.PlainText
                        text: root.entryTitle(root.searchDefinition.rnnoise)
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        Layout.fillWidth: true
                    }
                    Text {
                        textFormat: Text.PlainText
                        text: Math.round(rnnoiseThreshold.value) + "%"
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                }
                DiscordSlider {
                    id: rnnoiseThreshold
                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                        session: root.searchSession
                        entry: root.searchDefinition.rnnoise
                        targetItem: rnnoiseThreshold.parent
                        viewport: root.contentItem
                        focusItem: rnnoiseThreshold
                        groups: [advancedVoice]
                    }
                    objectName: "rnnoiseThresholdSlider"
                    from: 0
                    to: 100
                    stepSize: 1
                    value: root.audio.rnnoiseThreshold
                    Layout.fillWidth: true
                    onMoved: root.audio.setRnnoiseThreshold(value)
                }
                Text {
                    textFormat: Text.PlainText
                    text: root.entryHint(root.searchDefinition.rnnoise)
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontCaption
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
            }

            ColumnLayout {
                spacing: Theme.space8
                Layout.fillWidth: true

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        textFormat: Text.PlainText
                        text: root.entryTitle(root.searchDefinition.sensitivity)
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        Layout.fillWidth: true
                    }
                    Text {
                        objectName: "inputSensitivityValue"
                        textFormat: Text.PlainText
                        text: sensitivity.automatic ? qsTr("Automatic") : qsTr("%1 dB").arg(Math.round(sensitivity.value))
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                }
                InputSensitivityMeter {
                    id: sensitivity
                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                        session: root.searchSession
                        entry: root.searchDefinition.sensitivity
                        targetItem: sensitivity.parent
                        viewport: root.contentItem
                        focusItem: sensitivity
                        groups: [advancedVoice]
                    }
                    objectName: "inputSensitivityMeter"
                    from: root.audio.silenceLevel
                    automatic: root.audio.inputSensitivityAutomatic
                    sending: root.audio.inputGateOpen
                    level: root.meterLevel
                    value: root.audio.inputSensitivity
                    Layout.fillWidth: true
                    onMoved: root.audio.setInputSensitivity(value)
                }
                Text {
                    objectName: "inputSensitivityHint"
                    textFormat: Text.PlainText
                    text: root.entryHint(root.searchDefinition.sensitivity)
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }

            ProcessingSwitch {
                id: searchEchoTarget
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.echo
                    focusItem: searchEchoTarget.focusControl
                    targetItem: searchEchoTarget
                    viewport: root.contentItem
                    groups: [advancedVoice]
                }
                switchName: "echoCancellationSwitch"
                title: root.entryTitle(root.searchDefinition.echo)
                hint: root.entryHint(root.searchDefinition.echo)
                checked: root.audio.echoCancellation
                onToggled: enabled => root.audio.setEchoCancellation(enabled)
            }
            ProcessingSwitch {
                id: searchAgcTarget
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.agc
                    focusItem: searchAgcTarget.focusControl
                    targetItem: searchAgcTarget
                    viewport: root.contentItem
                    groups: [advancedVoice]
                }
                switchName: "autoGainControlSwitch"
                title: root.entryTitle(root.searchDefinition.agc)
                hint: root.entryHint(root.searchDefinition.agc)
                checked: root.audio.autoGainControl
                onToggled: enabled => root.audio.setAutoGainControl(enabled)
            }
        }
    }

    SettingsCard {
        objectName: "activityAudioSettingsCard"
        visible: root.searchDefinition.autoListen.included
        SettingCaption {
            text: qsTr("Activity audio")
        }
        SettingRow {
            id: searchAutoListenTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.autoListen
                targetItem: searchAutoListenTarget
                viewport: root.contentItem
            }
            title: root.entryTitle(root.searchDefinition.autoListen)
            hintName: "activityAutoListenHint"
            hint: root.entryHint(root.searchDefinition.autoListen)
            DiscordSwitch {
                objectName: "activityAutoListenSwitch"
                checked: root.activities.autoListen
                Accessible.name: qsTr("Listen to activity audio automatically")
                onToggled: root.activities.autoListen = checked
            }
        }
    }

    onVisibleChanged: {
        if (!visible && root.audio)
            root.audio.stopMicrophoneTest();
    }

    component VolumeLabel: RowLayout {
        id: volumeLabel
        property alias text: caption.text
        property real value
        Layout.fillWidth: true
        SettingCaption {
            id: caption
            Layout.fillWidth: true
        }
        Text {
            textFormat: Text.PlainText
            text: Math.round(volumeLabel.value * 100) + "%"
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
    }

    component ProcessingSwitch: SettingRow {
        id: row
        readonly property alias focusControl: toggle
        property alias switchName: toggle.objectName
        property alias checked: toggle.checked
        signal toggled(bool enabled)
        DiscordSwitch {
            id: toggle
            onToggled: row.toggled(toggle.checked)
        }
    }
}
