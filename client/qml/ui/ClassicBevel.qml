pragma ComponentBehavior: Bound
import QtQuick
import driscord

// Two-pixel Win98 / Capture98 / 1px GoldSrc VGUI 3D bevel frame.
// Zero child items instantiated when hidden so standard themes pay zero scene-graph cost.
Loader {
    id: root

    property bool raised: true
    property bool singleLine: false
    property string paletteId: Theme.paletteId
    property color fillColor: "transparent"
    property bool focused: false
    readonly property bool thinEdge: root.singleLine || root.paletteId === "classic-hl1"

    readonly property color outerTopLeft: root.raised
        ? Theme.classicToken(root.paletteId, "bevelOuterLight")
        : Theme.classicToken(root.paletteId, "bevelInnerDark")
    readonly property color outerBottomRight: root.raised
        ? Theme.classicToken(root.paletteId, "bevelOuterDark")
        : Theme.classicToken(root.paletteId, "bevelOuterLight")
    readonly property color innerTopLeft: root.raised
        ? Theme.classicToken(root.paletteId, "bevelInnerLight")
        : Theme.classicToken(root.paletteId, "bevelOuterDark")
    readonly property color innerBottomRight: root.raised
        ? Theme.classicToken(root.paletteId, "bevelInnerDark")
        : Theme.classicToken(root.paletteId, "bevelInnerLight")

    active: root.visible
    sourceComponent: bevelComponent

    Component {
        id: bevelComponent

        Item {
            anchors.fill: parent

            Rectangle {
                anchors.fill: parent
                color: root.fillColor
                visible: root.fillColor.a > 0
            }

            // Outer 1px bevel edges
            Rectangle {
                anchors { left: parent.left; right: parent.right; top: parent.top }
                height: 1
                color: root.outerTopLeft
            }
            Rectangle {
                anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
                width: 1
                color: root.outerTopLeft
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1
                color: root.outerBottomRight
            }
            Rectangle {
                anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                width: 1
                color: root.outerBottomRight
            }

            // Inner 1px bevel edges (Win98 / Capture98 2px frame; omitted for 1px VGUI / thin controls)
            Loader {
                anchors.fill: parent
                active: !root.thinEdge
                sourceComponent: Item {
                    anchors.fill: parent
                    visible: parent.width >= 4 && parent.height >= 4

                    Rectangle {
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 1 }
                        height: 1
                        color: root.innerTopLeft
                    }
                    Rectangle {
                        anchors { left: parent.left; top: parent.top; bottom: parent.bottom; margins: 1 }
                        width: 1
                        color: root.innerTopLeft
                    }
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1 }
                        height: 1
                        color: root.innerBottomRight
                    }
                    Rectangle {
                        anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
                        width: 1
                        color: root.innerBottomRight
                    }
                }
            }

            // Keyboard focus outline inside the bevel
            Loader {
                anchors { fill: parent; margins: root.thinEdge ? 1 : 2 }
                active: root.focused
                sourceComponent: Rectangle {
                    anchors.fill: parent
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.focusRing
                }
            }
        }
    }
}
