pragma ComponentBehavior: Bound
import QtQuick
import driscord

Rectangle {
    id: root

    property bool vertical: false
    property color lineColor: Theme.divider

    implicitWidth: vertical ? 1 : 0
    implicitHeight: vertical ? 0 : 1
    radius: Math.min(width, height) / 2
    antialiasing: true

    // Fade into the surrounding surface instead of ending at a hard edge.
    gradient: Gradient {
        orientation: root.vertical ? Gradient.Vertical : Gradient.Horizontal
        GradientStop { position: 0; color: "transparent" }
        GradientStop {
            position: root.vertical ? Math.min(0.5, Theme.space12 / Math.max(1, root.height)) : 0.16
            color: root.lineColor
        }
        GradientStop {
            position: root.vertical ? 1 - Math.min(0.5, Theme.space12 / Math.max(1, root.height)) : 0.84
            color: root.lineColor
        }
        GradientStop { position: 1; color: "transparent" }
    }
}
