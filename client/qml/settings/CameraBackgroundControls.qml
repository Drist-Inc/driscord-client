pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Dialogs
import driscord
import driscord as App

ColumnLayout {
    id: root

    property CameraBackgroundSearchDefinition searchDefinition: CameraBackgroundSearchDefinition {
        media: root.media
    }
    readonly property alias modeTarget: modeBox
    readonly property alias modeCaption: modeCaption
    readonly property alias imageTarget: imageButton

    required property App.Media media
    readonly property bool effectsSupported: !Platform.isWeb || root.media.cameraBackgroundSupported

    spacing: Theme.space12

    SettingCaption {
        id: modeCaption
        text: qsTranslate(root.searchDefinition.mode.translationContext, root.searchDefinition.mode.titleSource)
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.space12

        DiscordComboBox {
            id: modeBox
            objectName: "cameraBackgroundModeBox"
            Layout.fillWidth: true
            model: [
                {
                    value: "off",
                    text: qsTr("Off"),
                    available: true
                },
                {
                    value: "blur",
                    text: qsTr("Blur"),
                    available: root.effectsSupported
                },
                {
                    value: "image",
                    text: qsTr("Image"),
                    available: root.effectsSupported
                }
            ]
            textRole: "text"
            valueRole: "value"
            enabledRole: "available"
            currentIndex: indexOfValue(root.media.cameraBackgroundMode)
            onActivated: index => {
                if (valueAt(index) !== "off" && !root.effectsSupported) {
                    modeBox.currentIndex = Qt.binding(() => modeBox.indexOfValue(root.media.cameraBackgroundMode));
                    return;
                }
                root.media.cameraBackgroundMode = valueAt(index);
                if (valueAt(index) === "image" && root.media.cameraBackgroundImage.toString() === "")
                    root.chooseImage();
            }
        }

        DiscordButton {
            id: imageButton
            objectName: "cameraBackgroundImageButton"
            visible: root.searchDefinition.image.included
            variant: "neutral"
            enabled: root.effectsSupported
            text: qsTranslate(root.searchDefinition.image.translationContext, root.searchDefinition.image.titleSource)
            onClicked: root.chooseImage()
        }
    }
    Text {
        Layout.fillWidth: true
        visible: root.media.cameraBackgroundMode === "image" && root.media.cameraBackgroundImage.toString() !== ""
        text: decodeURIComponent(root.media.cameraBackgroundImage.toString().split("/").pop())
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontSm
        elide: Text.ElideMiddle
    }
    Text {
        objectName: "cameraBackgroundStatus"
        Layout.fillWidth: true
        visible: root.media.cameraBackgroundLoading || root.media.cameraBackgroundError !== ""
        text: root.media.cameraBackgroundLoading ? qsTr("Loading background effect…") : root.media.cameraBackgroundError
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontSm
        wrapMode: Text.WordWrap
    }
    FileDialog {
        id: imageDialog
        title: qsTr("Choose a background image")
        nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.gif *.bmp)")]
        fileMode: FileDialog.OpenFile
        onAccepted: root.media.cameraBackgroundImage = selectedFile
    }

    function chooseImage() {
        if (Platform.isWeb)
            root.media.chooseCameraBackgroundImage()
        else
            imageDialog.open()
    }
}
