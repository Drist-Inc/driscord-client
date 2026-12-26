import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

Flow {
    id: root
    required property App.SpaceScene scene
    property bool editable: false
    spacing: Theme.space8
    Label { text: qsTr("Floor"); color: Theme.textNormal; height: floorPicker.implicitHeight; verticalAlignment: Text.AlignVCenter }
    DiscordButton { text: "↓"; compact: true; variant: "neutral"; enabled: root.scene.canvas.floors.indexOf(root.scene.canvas.viewedFloor-1)>=0; onClicked: root.scene.canvas.viewedFloor -= 1 }
    DiscordComboBox {
        id: floorPicker
        objectName: root.editable ? "spaceLayoutFloorSelector" : "spaceFloorSelector"
        model: root.scene.canvas.floors
        currentIndex: root.scene.canvas.floors.indexOf(root.scene.canvas.viewedFloor)
        width: 80
        onActivated: index => root.scene.canvas.viewedFloor = root.scene.canvas.floors[index]
    }
    DiscordButton { text: "↑"; compact: true; variant: "neutral"; enabled: root.scene.canvas.floors.indexOf(root.scene.canvas.viewedFloor+1)>=0; onClicked: root.scene.canvas.viewedFloor += 1 }
    DiscordButton { text: qsTr("Add above"); compact: true; variant: "neutral"; visible: root.editable; enabled: root.scene.canvas.viewedFloor<4 && root.scene.canvas.floors.indexOf(root.scene.canvas.viewedFloor+1)<0; onClicked: root.scene.editor.addFloor(root.scene.canvas.viewedFloor+1) }
    DiscordButton { text: qsTr("Add below"); compact: true; variant: "neutral"; visible: root.editable; enabled: root.scene.canvas.viewedFloor>-4 && root.scene.canvas.floors.indexOf(root.scene.canvas.viewedFloor-1)<0; onClicked: root.scene.editor.addFloor(root.scene.canvas.viewedFloor-1) }
    DiscordButton { text: qsTr("Remove floor"); compact: true; variant: "neutral"; visible: root.editable; enabled: root.scene.canvas.viewedFloor!==0; onClicked: root.scene.editor.removeFloor() }
}
