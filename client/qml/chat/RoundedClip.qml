pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import driscord

// Clips its children to a rounded rectangle, which `clip` cannot do.
Item {
    id: root

    property real radius: Theme.radiusControl
    readonly property bool maskSupported: GraphicsInfo.api !== GraphicsInfo.Software
        && GraphicsInfo.api !== GraphicsInfo.Unknown

    clip: !root.maskSupported
    layer.enabled: root.maskSupported
    layer.effect: MultiEffect {
        maskEnabled: true
        maskSource: mask
        maskThresholdMin: 0.5
        maskSpreadAtMin: 1.0
    }

    Rectangle {
        id: mask
        anchors.fill: parent
        radius: root.radius
        color: Theme.mask
        antialiasing: true
        visible: false
        layer.enabled: true
        layer.smooth: true
    }
}
