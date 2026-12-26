pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceScene scene
    readonly property int supportId: scene.editor.selectedObject.supportId ?? 0
    property int inspectedId: 0
    property int inspectedSupport: 0
    spacing: Theme.space12
    function inspect(id: int) {
        inspectedId = id
        inspectedSupport = supportId
        childCard.open()
    }
    Connections {
        target: root.scene.editor
        function onChanged() {
            if (!root.visible || root.scene.live && (!root.scene.editor.editing || !root.scene.editor.canEdit)) {
                childCard.close()
                return
            }
            if (root.inspectedSupport !== root.supportId || !root.scene.editor.objectInfo(root.inspectedId).id) childCard.close()
            const selected = root.scene.editor.selectedObject
            if (selected.id && selected.id !== selected.supportId && (!childCard.opened || root.inspectedId !== selected.id)) root.inspect(selected.id)
        }
    }
    onVisibleChanged: if (!visible) childCard.close()
    Label { text: qsTr("Catalog"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
    SpaceObjectPalette { editSession: root.scene.editor; Layout.fillWidth: true }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }
    RowLayout {
        objectName: "spaceObjectTools"
        spacing: Theme.space4
        IconButton {
            objectName: "spaceSelectObjectTool"
            icon.source: "qrc:/icons/select-object.svg"
            restColor: root.scene.editor.tool === App.SpaceEditSession.SelectObject ? Theme.bgSelected : "transparent"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Select object")
            Accessible.name: ToolTip.text
            onClicked: root.scene.editor.tool = App.SpaceEditSession.SelectObject
        }
        IconButton {
            objectName: "spaceDeleteObjectTool"
            icon.source: "qrc:/icons/trash.svg"
            restColor: root.scene.editor.tool === App.SpaceEditSession.DeleteObject ? Theme.bgSelected : "transparent"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Delete objects")
            Accessible.name: ToolTip.text
            onClicked: root.scene.editor.tool = App.SpaceEditSession.DeleteObject
        }
    }
    Label { textFormat: Text.PlainText; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fontBody; Layout.fillWidth: true; visible: root.supportId === 0; text: root.scene.editor.tool === App.SpaceEditSession.DeleteObject ? qsTr("Click an object to delete it.") : qsTr("Select or place an object to edit its properties.") }
    SpaceObjectCard {
        objectName: "spaceMainObjectCard"
        scene: root.scene
        objectId: root.supportId
        visible: root.supportId > 0
        Layout.fillWidth: true
        onInspectRequested: id => root.inspect(id)
    }
    Item { Layout.fillHeight: true }
    Item {
        Layout.fillWidth: true
        implicitHeight: 0
        Popup {
            id: childCard
            objectName: "spaceChildObjectPopup"
            enter: SurfaceEnterTransition {}
            exit: SurfaceExitTransition {}
            x: root.width + Theme.space12
            y: -height
            width: 288
            padding: Theme.space12
            margins: Theme.space12
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            background: Rectangle {
                radius: Theme.radiusSurface
                color: Theme.bgFloating
                border { width: Theme.popupOutlineWidth; color: Theme.divider }
            }
            contentItem: SpaceObjectCard {
                objectName: "spaceChildObjectCard"
                scene: root.scene
                objectId: root.inspectedId
                onInspectRequested: id => root.inspect(id)
            }
        }
    }
}
