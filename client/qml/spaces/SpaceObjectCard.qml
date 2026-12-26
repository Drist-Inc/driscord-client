pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceScene scene
    required property int objectId
    readonly property var info: { const selected = scene.editor.selectedObject; return objectId === selected.id ? selected : scene.editor.objectInfo(objectId) }
    signal inspectRequested(int objectId)
    spacing: Theme.space8
    RowLayout {
        Layout.fillWidth: true
        Image { source: root.info.preview ?? ""; Layout.preferredWidth: 72; Layout.preferredHeight: 64; fillMode: Image.PreserveAspectFit; smooth: false }
        Label { text: root.info.name ?? ""; textFormat: Text.PlainText; color: Theme.textStrong; font.pixelSize: Theme.fontMd; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        IconButton {
            objectName: "spaceMoveObjectTool"
            visible: root.info.ground ?? false
            icon.source: "qrc:/icons/move-object.svg"
            restColor: root.scene.editor.tool === App.SpaceEditSession.MoveObject ? Theme.bgSelected : "transparent"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Move object")
            Accessible.name: ToolTip.text
            onClicked: { root.scene.editor.selectObject(root.objectId); root.scene.editor.moveSelection() }
        }
        IconButton {
            objectName: "rotateSpaceObject"
            icon.source: "qrc:/icons/rotate-right.svg"
            enabled: (root.info.frames ?? 0) > 1
            ToolTip.visible: hovered; ToolTip.text: qsTr("Rotate object")
            Accessible.name: ToolTip.text
            onClicked: root.scene.editor.rotateSelection(root.objectId)
        }
        IconButton {
            objectName: "spaceObjectMirrored"
            visible: root.info.mirrorable ?? false
            icon.source: "qrc:/icons/mirror-object.svg"
            checkable: true
            checked: root.info.mirrored ?? false
            restColor: checked ? Theme.bgSelected : "transparent"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Mirror artwork")
            Accessible.name: ToolTip.text
            onClicked: root.scene.editor.setObjectMirrored(!root.info.mirrored, root.objectId)
        }
        IconButton {
            objectName: "removeSpaceObject"
            icon.source: "qrc:/icons/trash.svg"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Delete object")
            Accessible.name: ToolTip.text
            onClicked: root.scene.editor.removeSelection(root.objectId)
        }
    }
    RowLayout {
        visible: root.info.door ?? false
        Layout.fillWidth: true
        Label { text: qsTr("Door open"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
        DiscordCheckBox {
            objectName: "spaceDoorOpen"
            Accessible.name: qsTr("Door open")
            checked: root.info.doorOpen ?? false
            onToggled: root.scene.editor.setDoorOpen(root.objectId, checked)
        }
    }
    RowLayout {
        visible: (root.info.wallMounted ?? false) && (root.info.wallMaxHeight ?? 0) > (root.info.wallMinHeight ?? 0)
        Layout.fillWidth: true
        Label { text: qsTr("Mounting height"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
        SpinBox {
            objectName: "spaceWallObjectHeight"
            from: root.info.wallMinHeight ?? 0
            to: root.info.wallMaxHeight ?? 0
            value: root.info.wallHeight ?? 0
            editable: true
            palette.base: Theme.bgTertiary; palette.text: Theme.textNormal
            palette.button: Theme.bgHover; palette.buttonText: Theme.textNormal
            onValueModified: root.scene.editor.setWallObjectHeight(root.objectId, value)
        }
    }
    RowLayout {
        visible: root.info.ground ?? false
        Layout.fillWidth: true
        Label { text: qsTr("Blocks avatars"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
        DiscordCheckBox {
            objectName: "spaceObjectBlocking"
            Accessible.name: qsTr("Blocks avatars")
            checked: root.info.blocksAvatars ?? true
            onToggled: root.scene.editor.setObjectBlocking(checked, root.objectId)
        }
    }
    Label { textFormat: Text.PlainText; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fontBody; Layout.fillWidth: true;
        visible: root.info.ground ?? false
        text: qsTr("Turn off to let people occupy this item's ground. Other furniture still needs its own space.")
    }
    ColumnLayout {
        visible: root.info.id !== undefined && root.scene.editor.canEditStyles
        Layout.fillWidth: true
        Label { text: qsTr("Render style"); color: Theme.textNormal }
        DiscordComboBox {
            objectName: "spaceObjectStyle"
            Layout.fillWidth: true
            Accessible.name: qsTr("Render style")
            model: [qsTr("Inherit Space style")].concat(Array.from(root.scene.editor.styleNames))
            currentIndex: root.scene.editor.styles.indexOf(root.info.style ?? "") + 1
            onActivated: index => root.scene.editor.setObjectStyle(root.objectId, index ? root.scene.editor.styles[index - 1] : "")
        }
    }
    RowLayout {
        visible: root.info.id !== undefined
        Layout.fillWidth: true
        Label { text: qsTr("Draw order"); color: Theme.textNormal; Layout.fillWidth: true }
        DiscordComboBox {
            objectName: "spaceObjectDrawPriority"
            Accessible.name: qsTr("Draw order")
            textRole: "label"
            model: [{value: App.SpaceEditSession.DrawBehind, label: qsTr("Behind")},
                    {value: App.SpaceEditSession.AutomaticDrawOrder, label: qsTr("Auto")},
                    {value: App.SpaceEditSession.DrawInFront, label: qsTr("In front")}]
            currentIndex: model.findIndex(order => order.value === (root.info.drawPriority ?? App.SpaceEditSession.AutomaticDrawOrder))
            onActivated: index => root.scene.editor.setObjectDrawPriority(root.objectId, model[index].value)
        }
    }
    SpaceObjectSlots { scene: root.scene; objectId: root.objectId; Layout.fillWidth: true; onInspectRequested: id => root.inspectRequested(id) }
    RowLayout {
        visible: (root.info.monitor ?? false) && (root.info.ground ?? false)
        Layout.fillWidth: true
        Label { text: qsTr("Screen width"); color: Theme.textNormal; Layout.fillWidth: true }
        DiscordComboBox {
            objectName: "spaceMonitorWidth"
            model: [2, 4, 6, 8]
            currentIndex: model.indexOf(root.info.monitorWidth ?? 2)
            onActivated: index => root.scene.editor.setMonitorProperties(model[index], root.info.monitorDiagonal ?? false, root.objectId)
        }
        Label { text: qsTr("tiles"); color: Theme.textMuted }
    }
    DiscordCheckBox {
        objectName: "spaceMonitorDiagonal"
        visible: (root.info.monitor ?? false) && (root.info.ground ?? false)
        text: qsTr("Diagonal across the grid")
        checked: root.info.monitorDiagonal ?? false
        onToggled: root.scene.editor.setMonitorProperties(root.info.monitorWidth ?? 2, checked, root.objectId)
    }
}
