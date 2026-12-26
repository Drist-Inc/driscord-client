import QtQuick
import QtQuick.Controls.impl as Impl
import driscord

Item {
    id: root

    property string source: ""
    property color color: Theme.textNormal
    property int size: Theme.dp(16)
    readonly property int pixelSize: Math.max(1, Math.ceil(root.size * (Screen.devicePixelRatio || 1)))

    width: size; height: size

    Impl.IconImage {
        anchors.fill: parent
        source: root.source
        color: root.color
        sourceSize: Qt.size(root.pixelSize, root.pixelSize)
        fillMode: Image.PreserveAspectFit
        smooth: true
    }
}
