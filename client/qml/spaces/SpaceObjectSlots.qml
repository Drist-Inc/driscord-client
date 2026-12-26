pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceScene scene
    property int objectId: 0
    readonly property var info: { const selected = scene.editor.selectedObject; return objectId > 0 ? scene.editor.objectInfo(objectId) : selected }
    readonly property var slots: info.canDecorate ? (info.slots ?? []) : []
    signal inspectRequested(int objectId)
    property int openSlot: -1
    property int supportId: 0
    readonly property var selectedSlot: slots.find(slot => slot.index === openSlot) ?? null
    visible: slots.length > 0
    spacing: Theme.space8
    Connections {
        target: root.scene.editor
        function onChanged() {
            if (root.supportId !== (root.info.supportId ?? 0) || !root.scene.editor.canEdit && root.scene.live || !root.scene.editor.editing && root.scene.live) gallery.close()
        }
    }
    Label { text: qsTr("Extension slots"); color: Theme.textNormal; font.pixelSize: Theme.fontBody }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.space8
        Repeater {
            model: root.slots
            Button {
                id: slotButton
                required property var modelData
                objectName: "spaceObjectSlot"
                Layout.fillWidth: true
                implicitWidth: 72
                implicitHeight: 112
                hoverEnabled: true
                Accessible.name: modelData.name + ": " + modelData.itemName
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: slotButton.hovered ? Theme.bgHover : Theme.bgTertiary
                    border { width: 1; color: gallery.opened && root.openSlot === slotButton.modelData.index ? Theme.brand : Theme.divider }
                }
                contentItem: ColumnLayout {
                    spacing: Theme.space4
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 56
                        Image { anchors.fill: parent; visible: slotButton.modelData.objectId > 0; source: slotButton.modelData.preview; fillMode: Image.PreserveAspectFit; smooth: false }
                        Label { anchors.centerIn: parent; visible: slotButton.modelData.objectId === 0; text: "+"; font.pixelSize: Theme.fontTitle; color: Theme.textMuted }
                    }
                    Label { text: slotButton.modelData.name; textFormat: Text.PlainText; color: Theme.textMuted; font.pixelSize: Theme.fontCaption; Layout.fillWidth: true; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter }
                    Label { text: slotButton.modelData.itemName; textFormat: Text.PlainText; color: Theme.textNormal; font.pixelSize: Theme.fontCaption; Layout.fillWidth: true; elide: Text.ElideRight; horizontalAlignment: Text.AlignHCenter }
                }
                onClicked: {
                    root.openSlot = modelData.index
                    root.supportId = root.info.supportId
                    gallery.y = slotButton.mapToItem(popupAnchor,0,0).y
                    gallery.open()
                }
            }
        }
    }
    Item {
        id: popupAnchor
        Layout.fillWidth: true
        implicitHeight: 0
        Popup {
            id: gallery
            objectName: "spaceSlotGallery"
            enter: SurfaceEnterTransition {}
            exit: SurfaceExitTransition {}
            x: -width - Theme.space12
            width: 232
            padding: Theme.space12
            margins: Theme.space12
            focus: true
            modal: true
            dim: false
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            background: Rectangle {
                radius: Theme.radiusSurface
                color: Theme.bgFloating
                border { width: Theme.popupOutlineWidth; color: Theme.divider }
            }
            contentItem: ColumnLayout {
                spacing: Theme.space8
                Label { text: root.selectedSlot?.name ?? ""; textFormat: Text.PlainText; color: Theme.textStrong; font.pixelSize: Theme.fontMd; Layout.fillWidth: true }
                ScrollView {
                    id: choiceScroller
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(slotChoices.implicitHeight,
                        Math.max(102, (root.Window.window?.height ?? 700) - 240))
                    contentWidth: availableWidth
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {}
                    GridLayout {
                        id: slotChoices
                        width: choiceScroller.availableWidth
                        columns: 2
                        Repeater {
                            model: root.selectedSlot?.choices ?? []
                            Button {
                                id: choice
                                required property var modelData
                                objectName: "spaceSlotChoice"
                                implicitHeight: 102
                                Layout.fillWidth: true
                                hoverEnabled: true
                                Accessible.name: modelData.name
                                background: Rectangle { radius: Theme.radiusControl; color: choice.hovered ? Theme.bgHover : Theme.bgTertiary; border { width: 1; color: root.selectedSlot?.asset === choice.modelData.asset ? Theme.brand : Theme.divider } }
                                contentItem: ColumnLayout {
                                    Image { source: choice.modelData.preview; Layout.fillWidth: true; Layout.preferredHeight: 64; fillMode: Image.PreserveAspectFit; smooth: false }
                                    Label { text: choice.modelData.name; textFormat: Text.PlainText; color: Theme.textNormal; font.pixelSize: Theme.fontCaption; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                                }
                                onClicked: {
                                    const parentId = root.info.supportId
                                    root.scene.editor.selectObject(parentId)
                                    root.scene.editor.setDecoration(root.openSlot, modelData.asset)
                                    const placed = root.scene.editor.objectInfo(parentId).slots.find(slot => slot.index === root.openSlot)
                                    gallery.close()
                                    if (placed?.objectId > 0) root.inspectRequested(placed.objectId)
                                }
                            }
                        }
                    }
                }
                DiscordButton {
                    objectName: "spaceSelectSlotItem"
                    visible: (root.selectedSlot?.objectId ?? 0) > 0
                    text: qsTr("Edit this item")
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: { root.inspectRequested(root.selectedSlot.objectId); gallery.close() }
                }
                DiscordButton {
                    objectName: "spaceClearSlot"
                    visible: (root.selectedSlot?.objectId ?? 0) > 0
                    text: qsTr("Clear slot")
                    variant: "neutral"
                    Layout.fillWidth: true
                    onClicked: { root.scene.editor.selectObject(root.info.supportId); root.scene.editor.setDecoration(root.openSlot, -1); gallery.close() }
                }
            }
        }
    }
}
