import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

IconButton {
    id: root

    required property App.Messages messages
    required property var attachment

    objectName: "attachmentSaveButton"
    implicitWidth: 32
    implicitHeight: 32
    surfaceRadius: height / 2
    iconSize: 16
    iconColor: Theme.textOnAccent
    restColor: Theme.overlayPanel
    hoverColor: Theme.scrim
    pressedColor: Theme.scrim
    icon.source: "qrc:/icons/download.svg"
    ToolTip.visible: hovered
    ToolTip.text: qsTr("Save as…")
    Accessible.name: qsTr("Save %1 as…").arg(root.attachment.name)
    onClicked: saving.openFor(root.attachment.id, root.attachment.name)

    SaveAsDialog {
        id: saving
        objectName: "attachmentSaveDialog"
        messages: root.messages
    }
}
