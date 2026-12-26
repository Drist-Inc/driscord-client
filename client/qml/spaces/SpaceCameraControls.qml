pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

Row {
    id: root
    required property App.SpaceCanvas canvas
    readonly property string directionDescription: [qsTr("Viewing Space from the northeast"), qsTr("Viewing Space from the southeast"), qsTr("Viewing Space from the southwest"), qsTr("Viewing Space from the northwest")][canvas.cameraOrientation]
    spacing: Theme.space4
    IconButton {
        objectName: "rotateSpaceLeft"
        icon.source: "qrc:/icons/rotate-left.svg"
        ToolTip.visible: hovered || visualFocus
        ToolTip.text: qsTr("Rotate view left")
        Accessible.name: ToolTip.text
        onClicked: root.canvas.cameraOrientation = (root.canvas.cameraOrientation + 3) % 4
    }
    Rectangle {
        id: viewDirection
        objectName: "spaceViewDirection"
        width: Theme.controlHeightCompact
        height: width
        radius: width/2
        color: "transparent"
        border { width: 1; color: Theme.divider }
        IconBox {
            anchors.centerIn: parent
            source: "qrc:/icons/view-direction.svg"
            size: 24
            color: Theme.textNormal
            rotation: root.canvas.cameraOrientation * 90
        }
        Accessible.role: Accessible.Indicator
        Accessible.name: root.directionDescription
        HoverHandler { id: directionHover }
        Loader {
            active: directionHover.hovered && root.directionDescription !== ""
            sourceComponent: PlainToolTip {
                parent: viewDirection
                visible: true
                text: root.directionDescription
            }
        }
    }
    IconButton {
        objectName: "rotateSpaceRight"
        icon.source: "qrc:/icons/rotate-right.svg"
        ToolTip.visible: hovered || visualFocus
        ToolTip.text: qsTr("Rotate view right")
        Accessible.name: ToolTip.text
        onClicked: root.canvas.cameraOrientation = (root.canvas.cameraOrientation + 1) % 4
    }
}
