pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceScene scene
    spacing: Theme.space12
    Label { text: qsTr("Walls"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
    RowLayout {
        spacing: Theme.space4
        Repeater {
            model: [{key: "Draw", text: qsTr("Draw"), tool: App.SpaceEditSession.DrawWalls},
                    {key: "Erase", text: qsTr("Erase"), tool: App.SpaceEditSession.EraseWalls},
                    {key: "Paint", text: qsTr("Paint"), tool: App.SpaceEditSession.PaintWalls}]
            DiscordButton {
                required property var modelData
                objectName: "spaceWallTool" + modelData.key
                text: modelData.text
                compact: true
                Layout.fillWidth: true
                variant: root.scene.editor.tool === modelData.tool ? "neutral" : "secondary"
                enabled: modelData.tool === App.SpaceEditSession.EraseWalls || root.scene.editor.wallFinishes.length > 0
                onClicked: root.scene.editor.tool = modelData.tool
            }
        }
    }
    Label {
        text: qsTr("Click tile edges to build walls. Rotate the view to paint the other side.")
        color: Theme.textMuted; font.pixelSize: Theme.fontBody
        Layout.fillWidth: true; wrapMode: Text.WordWrap
    }
    GridLayout {
        columns: 3
        Layout.fillWidth: true
        columnSpacing: Theme.space4; rowSpacing: Theme.space4
        Repeater {
            model: root.scene.editor.wallFinishes
            DiscordButton {
                id: finishButton
                required property var modelData
                objectName: "spaceWallFinish_" + modelData.id
                Layout.fillWidth: true
                Layout.preferredHeight: 72
                variant: root.scene.editor.wallFinish === modelData.id ? "neutral" : "secondary"
                contentItem: ColumnLayout {
                    spacing: Theme.space4
                    Image { source: finishButton.modelData.source; Layout.fillWidth: true; Layout.preferredHeight: 32; fillMode: Image.Tile; smooth: false }
                    Label { text: finishButton.modelData.name; textFormat: Text.PlainText; color: Theme.textNormal; font.pixelSize: Theme.fontCaption; Layout.fillWidth: true; elide: Text.ElideRight }
                }
                Loader {
                    active: finishButton.hovered && finishButton.modelData.name !== ""
                    sourceComponent: PlainToolTip {
                        parent: finishButton
                        visible: true
                        text: finishButton.modelData.name
                    }
                }
                onClicked: root.scene.editor.wallFinish = modelData.id
            }
        }
    }
    DiscordCheckBox {
        objectName: "spacePaintBothWallSides"
        text: qsTr("Paint both sides")
        palette.windowText: Theme.textNormal
        checked: root.scene.editor.paintBothWallSides
        onToggled: root.scene.editor.paintBothWallSides = checked
    }
    Item { Layout.fillHeight: true }
}
