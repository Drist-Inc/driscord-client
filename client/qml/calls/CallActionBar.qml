pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Audio audio
    required property App.Media media
    required property App.Call call
    property App.Soundboard soundboard: null
    property bool compact: Platform.isMobile
    property bool statisticsAvailable: false
    property bool statisticsVisible: false
    property bool returnToCallVisible: false
    property url returnToCallIcon: "qrc:/icons/volume.svg"
    property string returnToCallText: qsTr("Return to call")
    property real bottomInset: 0
    property real leftInset: 0
    property real rightInset: 0
    readonly property bool popupOpen: ((moreMenuLoader.item as DiscordPopup)?.visible ?? false)
        || ((soundboardPopupLoader.item as SoundboardPopup)?.visible ?? false)

    signal statisticsToggled()
    signal cameraRequested()
    signal returnToCallRequested()
    signal leaveRequested()

    implicitHeight: Math.max(Theme.touchTarget, Theme.navigationHeaderHeight) + root.bottomInset
    color: Theme.bgPrimary

    RowLayout {
        anchors {
            fill: parent
            leftMargin: Theme.space8 + root.leftInset
            rightMargin: Theme.space8 + root.rightInset
            bottomMargin: root.bottomInset
        }
        spacing: root.compact ? Theme.space4 : 0

        IconButton {
            objectName: "callMicrophoneButton"
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: root.audio.voice === App.VoiceMode.Active ? "qrc:/icons/mic.svg" : "qrc:/icons/mic-off.svg"
            enabled: root.call !== null && root.call.canSpeak
            Accessible.name: qsTr("Toggle microphone")
            onClicked: root.audio.toggleMute()
        }
        IconButton {
            objectName: "callSoundButton"
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: root.audio.voice === App.VoiceMode.Deafened ? "qrc:/icons/headphones-off.svg" : "qrc:/icons/headphones.svg"
            Accessible.name: qsTr("Toggle sound")
            onClicked: root.audio.toggleDeafen()
        }
        IconButton {
            objectName: "callCameraButton"
            visible: !root.compact
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: root.media.cameraOn ? "qrc:/icons/video-off.svg" : "qrc:/icons/video.svg"
            iconColor: root.media.cameraOn ? Theme.green : Theme.textNormal
            enabled: root.call !== null && (root.call.canVideo || root.media.cameraOn)
            Accessible.name: root.media.cameraOn ? qsTr("Turn off camera") : qsTr("Turn on camera")
            onClicked: root.media.cameraOn ? root.media.stopCamera() : root.cameraRequested()
        }
        IconButton {
            objectName: "callSoundboardButton"
            visible: root.soundboard !== null && root.call !== null && !root.call.privateCall
            enabled: root.call !== null && root.call.connected
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: "qrc:/icons/volume.svg"
            Accessible.name: qsTr("Soundboard")
            onClicked: {
                soundboardPopupLoader.active = true;
                (soundboardPopupLoader.item as SoundboardPopup).open();
            }
        }
        IconButton {
            objectName: "streamStatsButton"
            visible: !root.compact && root.statisticsAvailable
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: "qrc:/icons/signal.svg"
            iconColor: root.statisticsVisible ? Theme.green : Theme.textNormal
            Accessible.name: qsTr("Stream statistics")
            onClicked: root.statisticsToggled()
        }
        IconButton {
            objectName: "returnToCallButton"
            visible: !root.compact && root.returnToCallVisible
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: root.returnToCallIcon
            Accessible.name: root.returnToCallText
            onClicked: root.returnToCallRequested()
        }
        IconButton {
            id: moreButton
            objectName: "callMoreButton"
            visible: root.compact
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: "qrc:/icons/more-horizontal.svg"
            Accessible.name: qsTr("More")
            onClicked: {
                moreMenuLoader.active = true;
                (moreMenuLoader.item as DiscordPopup).open();
            }
        }
        IconButton {
            objectName: "callDisconnectButton"
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.fillWidth: true
            Layout.fillHeight: true
            icon.source: "qrc:/icons/x.svg"
            iconColor: Theme.red
            Accessible.name: qsTr("Disconnect")
            onClicked: root.leaveRequested()
        }
    }
    Loader {
        id: moreMenuLoader
        active: false
        sourceComponent: DiscordPopup {
            id: moreMenu
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(Theme.dp(320), parent.width - Theme.space32)
            padding: Theme.space12
            modal: true
            ColumnLayout {
                width: parent.width
                spacing: Theme.space8
                DiscordButton {
                    objectName: "callCameraMenuButton"
                    touch: root.compact
                    text: root.media.cameraOn ? qsTr("Turn off camera") : qsTr("Turn on camera")
                    enabled: root.call !== null && (root.call.canVideo || root.media.cameraOn)
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: {
                        moreMenu.close();
                        if (root.media.cameraOn) root.media.stopCamera();
                        else root.cameraRequested();
                    }
                }
                DiscordButton {
                    objectName: "callStatsMenuButton"
                    touch: root.compact
                    visible: root.statisticsAvailable
                    text: qsTr("Stream statistics")
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: { moreMenu.close(); root.statisticsToggled(); }
                }
                DiscordButton {
                    visible: root.returnToCallVisible
                    touch: root.compact
                    text: root.returnToCallText
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: { moreMenu.close(); root.returnToCallRequested(); }
                }
                DiscordButton {
                    text: qsTr("Close")
                    touch: root.compact
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: moreMenu.close()
                }
            }
        }
    }
    Loader {
        id: soundboardPopupLoader
        active: false
        sourceComponent: SoundboardPopup {
            objectName: "callSoundboardPopup"
            soundboard: root.soundboard
        }
    }
}
