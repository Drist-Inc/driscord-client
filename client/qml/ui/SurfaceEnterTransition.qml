import QtQuick
import driscord

Transition {
    id: root

    property real startScale: Theme.surfaceStartScale

    NumberAnimation {
        property: "opacity"
        from: 0
        to: 1
        duration: Theme.animNormal
        easing.type: Theme.easeStandard
    }
    NumberAnimation {
        property: "scale"
        from: root.startScale
        to: 1
        duration: Theme.animNormal
        easing.type: Theme.easeStandard
    }
}
