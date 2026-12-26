import QtQuick
import driscord

Transition {
    id: root

    property real startScale: Theme.surfaceStartScale

    NumberAnimation {
        property: "opacity"
        to: 0
        duration: Theme.animFast
        easing.type: Theme.easeExit
    }
    NumberAnimation {
        property: "scale"
        to: root.startScale
        duration: Theme.animFast
        easing.type: Theme.easeExit
    }
}
