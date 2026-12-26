pragma ComponentBehavior: Bound
import QtQuick
import driscord

// Recessed hardware status LED matching Capture98 / Win98 / HEV instrumentation.
Item {
    id: root

    property bool lit: true
    property string paletteId: Theme.paletteId
    property color onColor: Theme.classicToken(root.paletteId, "ledOn")
    property color highlightColor: Theme.classicToken(root.paletteId, "ledHi")
    property color offColor: Theme.classicToken(root.paletteId, "ledOff")
    property int size: 9

    implicitWidth: root.size
    implicitHeight: root.size
    width: implicitWidth
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        color: Theme.classicToken(root.paletteId, "ledBezel")
    }

    Rectangle {
        anchors { fill: parent; margins: 1 }
        color: root.lit ? root.onColor : root.offColor
    }

    Rectangle {
        visible: root.lit && root.width >= 7 && root.height >= 7
        x: 2
        y: 2
        width: Math.max(2, Math.floor(root.width * 0.25))
        height: width
        color: root.highlightColor
    }
}
