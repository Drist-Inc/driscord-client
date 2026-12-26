pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord

Popup {
    id: root

    property real surfaceRadius: Theme.radiusSurface

    enter: SurfaceEnterTransition {}
    exit: SurfaceExitTransition {}

    background: Rectangle {
        color: Theme.popup
        border.color: Theme.popupBorder
        border.width: Theme.classicChrome ? 0 : Theme.popupOutlineWidth
        radius: Theme.cornerRadius(root.surfaceRadius)

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: true
        }
    }
}
