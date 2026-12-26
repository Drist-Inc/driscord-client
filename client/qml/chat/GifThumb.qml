pragma ComponentBehavior: Bound
import QtQuick
import driscord

// The still a GIF link carries, small: a reply to it, a search result or a
// pin. Loaded from the provider through the HTTP cache and the image cache;
// the frame keeps its size while it loads.
Item {
    id: root

    required property string url

    objectName: "gifThumb"
    implicitWidth: 32
    implicitHeight: 24
    Accessible.ignored: true

    RoundedClip {
        anchors.fill: parent
        radius: Theme.radiusSmall

        Rectangle {
            objectName: "gifThumbPlaceholder"
            anchors.fill: parent
            visible: still.status !== Image.Ready
            color: Theme.bgSecondary
        }
        Image {
            id: still
            objectName: "gifThumbStill"
            anchors.fill: parent
            source: root.url
            sourceSize: Qt.size(2 * root.width, 2 * root.height)
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
        }
    }
}
