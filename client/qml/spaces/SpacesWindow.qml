pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ApplicationWindow {
    id: root
    required property App.SpaceScene scene
    width: 1360; height: 840
    minimumWidth: 1080; minimumHeight: 650
    visible: true
    title: qsTr("Driscord - Spaces editor")
    color: Theme.bgPrimary
    palette.window: Theme.bgPrimary
    palette.windowText: Theme.textNormal
    palette.base: Theme.bgSecondary
    palette.text: Theme.textNormal
    palette.button: Theme.bgCard
    palette.buttonText: Theme.textNormal
    palette.highlight: Theme.brand
    property int groundPage: 0
    property int blocksTool: App.SpaceEditSession.PaintGrass
    property int heightTool: App.SpaceEditSession.RaiseGround
    property int objectsTool: App.SpaceEditSession.SelectObject
    property bool monitorLabelsVisible: false
    function activateSection(index: int) {
        if (root.scene.editor.roomEditing) return
        const target = index === 0 ? 0 : 2
        const page = Math.max(0, index - 1)
        editor.currentIndex = target
        if (index === 0) scene.editor.tool = objectsTool
        else { groundPage = page; scene.editor.tool = page === 2 ? App.SpaceEditSession.Teleport : page === 1 ? heightTool : blocksTool }
    }
    Connections {
        target: root.scene.editor
        function onChanged() {
            if (root.scene.editor.roomEditing || root.scene.editor.tool === App.SpaceEditSession.DrawRoom || root.scene.editor.tool === App.SpaceEditSession.SelectRoom) editor.currentIndex = 1
            else if (root.scene.editor.boundsPending) { editor.currentIndex = 2; root.groundPage = 2 }
            else if (root.scene.editor.brushTool) {
                editor.currentIndex = 2
                root.groundPage = [App.SpaceEditSession.RaiseGround, App.SpaceEditSession.LowerGround, App.SpaceEditSession.LevelGround].includes(root.scene.editor.tool) ? 1 : 0
                if (root.groundPage === 1) root.heightTool = root.scene.editor.tool
                else root.blocksTool = root.scene.editor.tool
            } else if ([App.SpaceEditSession.SelectObject, App.SpaceEditSession.PlaceDesk, App.SpaceEditSession.PlaceChair, App.SpaceEditSession.PlacePlanter, App.SpaceEditSession.MoveObject, App.SpaceEditSession.DeleteObject].includes(root.scene.editor.tool)) {
                root.objectsTool = root.scene.editor.tool
                editor.currentIndex = 0
            }
        }
    }

    component HelpLabel: Label {
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
    }

    DiscordDialog {
        id: movementSettings
        objectName: "spacePreviewSettings"
        title: qsTr("Spaces settings")
        preferredWidth: 400
        acceptText: qsTr("Close")
        acceptVariant: "neutral"
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.space12
            Label { text: qsTr("Avatar movement"); color: Theme.textNormal }
            DiscordComboBox {
                objectName: "spacePreviewMovementMode"
                Layout.fillWidth: true
                model: root.scene.movementModes
                currentIndex: root.scene.movementMode
                onActivated: index => root.scene.movementMode = index
            }
        }
    }

    RowLayout {
        anchors { fill: parent; margins: Theme.space16 }
        spacing: Theme.space12
        enabled: !root.scene.editor.busy || root.scene.editor.rotating

        Rectangle {
            Layout.preferredWidth: 190
            Layout.fillHeight: true
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            ColumnLayout {
                anchors { fill: parent; margins: Theme.space12 }
                spacing: Theme.space12
                Label {
                    text: qsTr("Neighborhood")
                    font { pixelSize: Theme.fontTitle; bold: true }
                    color: Theme.textStrong
                }
                HelpLabel { text: qsTr("An optional atlas. Entrances can lead to the same Space.") }
                Repeater {
                    model: root.scene.editor.placements
                    DiscordButton {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label
                        variant: root.scene.editor.activeSpace === modelData.space ? "neutral" : "secondary"
                        onClicked: root.scene.editor.openSpace(modelData.space)
                    }
                }
                Label {
                    text: qsTr("Standalone")
                    font { pixelSize: Theme.fontMd; bold: true }
                    color: Theme.textStrong
                }
                DiscordButton {
                    text: qsTr("Quiet Space")
                    Layout.fillWidth: true
                    variant: root.scene.editor.activeSpace === "quiet" ? "neutral" : "secondary"
                    onClicked: root.scene.editor.openSpace("quiet")
                }
                Item { Layout.fillHeight: true }
                HelpLabel { text: qsTr("LOCAL EDITOR\nRooms and voice targets are saved locally. Voice is not connected.") }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.space12
            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: root.scene.editor.activeName
                    textFormat: Text.PlainText
                    font { pixelSize: Theme.fontH1; bold: true }
                    color: Theme.textStrong
                    Layout.fillWidth: true
                }
                DiscordButton {
                    objectName: "manageSpaceRoomsButton"
                    text: root.scene.editor.roomEditing ? qsTr("Exit Rooms") : qsTr("Rooms")
                    variant: "neutral"
                    onClicked: {
                        if (root.scene.editor.roomEditing) { root.scene.editor.editing = false; root.activateSection(0) }
                        else root.scene.editor.startRoomEditing()
                    }
                }
                DiscordButton { text: "−"; compact: true; onClicked: view.zoom = Math.max(0.5, view.zoom - 0.25) }
                Label { text: Math.round(view.zoom * 100) + "%"; color: Theme.textMuted; textFormat: Text.PlainText }
                DiscordButton { text: "+"; compact: true; onClicked: view.zoom = Math.min(2, view.zoom + 0.25) }
            }
            Flow {
                Layout.fillWidth: true
                Layout.preferredHeight: childrenRect.height
                spacing: Theme.space8
                DiscordButton { objectName: "openSpaceSettings"; text: qsTr("Settings"); compact: true; variant: "neutral"; onClicked: movementSettings.open() }
                DiscordButton { objectName: "stopSpaceMovement"; text: qsTr("Stop"); compact: true; variant: "neutral"; visible: root.scene.moving; onClicked: root.scene.stopMovement() }
                SpaceCameraControls { canvas: root.scene.canvas }
            }
            SpaceFloorControls { scene: root.scene; Layout.fillWidth: true }
            RowLayout {

                HelpLabel { text: root.scene.editor.tool === App.SpaceEditSession.DrawRoom ? qsTr("Outline the room on the map, then Save or Cancel in the room form - middle-drag or arrows to pan") : qsTr("Click to use tool - middle-drag or arrows to pan") }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.bgDeepest
                radius: Theme.radiusSurface
                SpaceView { id: view; objectName: "spaceView"; anchors.fill: parent; scene: root.scene; showObjectSelection: objectInspector.visible; showMonitorLabels: root.monitorLabelsVisible }
            }
            Label {
                text: root.scene.editor.status
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Layout.minimumHeight: 36
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
            }
        }

        Rectangle {
            Layout.preferredWidth: 284
            Layout.fillHeight: true
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            ColumnLayout {
                anchors { fill: parent; margins: Theme.space12 }
                spacing: Theme.space12
                Label { visible: root.scene.editor.roomEditing; text: qsTr("Rooms"); color: Theme.textStrong; font.pixelSize: Theme.fontTitle }
                RowLayout {
                    visible: !root.scene.editor.roomEditing
                    enabled: !root.scene.editor.busy
                    Repeater {
                        model: [qsTr("Objects"), qsTr("Blocks"), qsTr("Effects"), qsTr("Layout")]
                        DiscordButton {
                            required property int index
                            required property string modelData
                            objectName: "spaceEditorSection" + index
                            text: modelData
                            leftPadding: Theme.space4
                            rightPadding: Theme.space4
                            enabled: index === 3 || !root.scene.editor.boundsPending
                            compact: true
                            Layout.fillWidth: true
                            variant: (editor.currentIndex === 0 ? 0 : root.groundPage+1) === index ? "neutral" : "secondary"
                            onClicked: root.activateSection(index)
                        }
                    }
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {}
                    StackLayout {
                        id: editor
                        objectName: "spaceEditor"
                        width: parent.width
                        enabled: !root.scene.editor.busy
                        currentIndex: 0
                        SpaceObjectInspector { id: objectInspector; scene: root.scene }
                        SpaceRoomPanel {
                            scene: root.scene
                            monitorLabelsVisible: root.monitorLabelsVisible
                            onMonitorLabelsToggled: checked => root.monitorLabelsVisible = checked
                        }
                        ColumnLayout {
                            spacing: Theme.space12
                            Label { text: root.groundPage === 2 ? qsTr("Layout") : root.groundPage === 1 ? qsTr("Effects") : qsTr("Blocks"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
                            SpaceEffectsPalette { editSession: root.scene.editor; visible: root.groundPage === 1; Layout.fillWidth: true }
                            DiscordButton {
                                objectName: "spaceEraseSwatch"
                                visible: root.groundPage === 0
                                text: qsTranslate("SpaceEditor", "Erase")
                                compact: true
                                variant: root.scene.editor.tool === App.SpaceEditSession.EraseGround ? "neutral" : "secondary"
                                onClicked: root.scene.editor.tool = App.SpaceEditSession.EraseGround
                            }
                            SpaceBlockPalette { editSession: root.scene.editor; visible: root.groundPage===0; Layout.fillWidth: true }
                            RowLayout {
                                visible: root.groundPage !== 2
                                Layout.fillWidth: true
                                Label { text:qsTr("Brush size"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true }
                                SpinBox { objectName:"spaceBrushSize"; from:1; to:8; value:root.scene.editor.brushSize; editable:true; onValueModified:root.scene.editor.brushSize=value }
                            }
                            RowLayout {
                                visible: root.groundPage !== 2
                                Layout.fillWidth:true
                                Label {text:qsTr("Edit beneath furniture"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true; wrapMode:Text.WordWrap}
                                DiscordCheckBox {
                                    objectName:"spaceBrushTouchesObjects"
                                    Accessible.name:qsTr("Edit ground beneath furniture")
                                    checked:root.scene.editor.brushTouchesObjects
                                    onToggled:root.scene.editor.brushTouchesObjects=checked
                                }
                            }
                            HelpLabel { visible: root.groundPage !== 2; text:qsTr("Height brushes change all supporting ground beneath touched furniture together. Invalid stamps are skipped.") }
                            RowLayout {
                                visible:root.scene.editor.tool===App.SpaceEditSession.LevelGround
                                Layout.fillWidth:true
                                Label { text:qsTr("Target level"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true }
                                SpinBox { objectName:"spaceGroundLevel"; from:-4; to:4; value:root.scene.editor.groundLevel; editable:true; onValueModified:root.scene.editor.groundLevel=value }
                            }
                            HelpLabel { visible: root.groundPage !== 2; text:qsTr("Floors and room rules remain independent. Avatars and the spawn cell are protected when erasing.") }
                            ColumnLayout {
                                visible:root.groundPage===2 || root.scene.editor.boundsPending
                                Layout.fillWidth:true
                            SpaceFloorControls { scene: root.scene; editable: true; Layout.fillWidth: true }
                            DiscordButton { text: qsTr("Set spawn point"); compact: true; variant: root.scene.editor.tool === App.SpaceEditSession.SetSpawn ? "neutral" : "secondary"; onClicked: root.scene.editor.tool = App.SpaceEditSession.SetSpawn }
                            Label { text: root.scene.editor.mapWidth + " × " + root.scene.editor.mapHeight; color: Theme.textMuted; textFormat: Text.PlainText }
                            HelpLabel { text: qsTranslate("SpaceEditor", "Paint beyond the edge to extend the floor. Empty edges shrink when you finish erasing.") }
                            }
                            Item { Layout.fillHeight: true }
                        }
                    }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }
                Label { text: qsTr("Local document"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
                TextField {
                    id: documentPathInput
                    objectName: "spaceDocumentPath"
                    Layout.fillWidth: true
                    text: root.scene.editor.documentPath
                    placeholderText: qsTr("Path to space document")
                    font.pixelSize: Theme.fontBody
                    selectByMouse: true
                    enabled: !root.scene.editor.busy
                }
                RowLayout {
                    visible: root.scene.editor.tool !== App.SpaceEditSession.DrawRoom && (!root.scene.live || !root.scene.editor.roomEditing)
                    enabled: !root.scene.editor.busy
                    DiscordButton {
                        objectName: "saveSpaceDocument"
                        variant: "primary"
                        text: qsTr("Save"); Layout.fillWidth: true
                        enabled: (!root.scene.live || root.scene.editor.unsavedChanges) && !root.scene.editor.boundsPending
                        onClicked: { root.scene.editor.documentPath = documentPathInput.text; root.scene.editor.saveDocument() }
                    }
                    DiscordButton {
                        text: qsTr("Reload"); Layout.fillWidth: true; variant: "neutral"
                        onClicked: { root.scene.editor.documentPath = documentPathInput.text; root.scene.editor.loadDocument() }
                    }
                }
            }
        }
    }
}
