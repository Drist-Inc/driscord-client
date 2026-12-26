import QtQuick
import QtQuick.Controls.Basic
import driscord

Slider {
    id: root

    property real level: from
    property bool automatic: false
    property bool sending: false

    readonly property real levelPosition: Math.max(0, Math.min(1, (level - from) / (to - from)))

    from: -100
    to: 0
    stepSize: 1
    enabled: !automatic

    background: Rectangle {
        x: root.leftPadding
        y: root.topPadding + root.availableHeight / 2 - height / 2
        implicitWidth: 200
        implicitHeight: 8
        width: root.availableWidth
        height: implicitHeight
        radius: height / 2
        color: Theme.bgTertiary

        Rectangle {
            objectName: "inputLevelBar"
            width: parent.width
            height: parent.height
            radius: height / 2
            color: root.sending ? Theme.green : Theme.yellow
            transform: Scale {
                origin.x: 0
                xScale: root.levelPosition
                Behavior on xScale {
                    enabled: !Theme.reducedMotion
                    NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                }
            }
        }
    }
    handle: Rectangle {
        x: root.leftPadding + root.visualPosition * (root.availableWidth - width)
        y: root.topPadding + root.availableHeight / 2 - height / 2
        implicitWidth: 16
        implicitHeight: 16
        radius: width / 2
        visible: !root.automatic
        color: Theme.textOnAccent
        border.color: Theme.brand
        border.width: root.pressed ? 2 : 0
    }
}
