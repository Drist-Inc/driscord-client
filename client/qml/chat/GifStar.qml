import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

IconButton {
    id: root

    required property App.Messages messages
    required property real attachmentId

    readonly property real savedId: root.messages.savedGifs[String(root.attachmentId)] ?? 0
    readonly property bool saved: root.savedId > 0

    objectName: "gifStarButton"
    implicitWidth: 32
    implicitHeight: 32
    surfaceRadius: height / 2
    iconSize: 16
    iconColor: root.saved ? Theme.yellow : Theme.textOnAccent
    restColor: Theme.overlayPanel
    hoverColor: Theme.scrim
    pressedColor: Theme.scrim
    icon.source: root.saved ? "qrc:/icons/star-filled.svg" : "qrc:/icons/star.svg"
    ToolTip.visible: hovered
    ToolTip.text: root.saved ? qsTr("Remove from saved GIFs") : qsTr("Save GIF")
    Accessible.name: ToolTip.text
    onClicked: {
        if (root.saved)
            root.messages.removeGif(root.savedId);
        else
            root.messages.saveGif(root.attachmentId);
    }
}
