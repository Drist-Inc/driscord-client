import QtQuick
import driscord
import driscord as App

Item {
    id: root

    required property App.ActivitySession session
    required property App.ActivityBridge bridge
    required property App.Session clientSession
    required property App.Media media
    required property App.VideoSinks videoSinks
    signal returnFromPictureInPictureRequested()

    Text {
        anchors.centerIn: parent
        width: parent.width - Theme.space24 * 2
        text: qsTr("Activities are not available on mobile devices.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }
}
