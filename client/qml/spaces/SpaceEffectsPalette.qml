pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceEditSession editSession
    property int heightTool: App.SpaceEditSession.RaiseGround
    property bool stylesAvailable: false
    property bool filtered: false
    readonly property bool styleSelected: editSession.tool === App.SpaceEditSession.PaintStyle
    readonly property bool showAll: stylesAvailable && !filtered
    spacing: Theme.space8
    DiscordComboBox {
        objectName: "spaceEffectsCategory"
        visible: root.stylesAvailable
        Accessible.name: qsTr("Tool category")
        Layout.fillWidth: true
        model: [qsTr("All tools"), qsTr("Height"), qsTr("Style")]
        currentIndex: !root.filtered ? 0 : root.styleSelected ? 2 : 1
        onActivated: index => {
            root.filtered = index !== 0
            if (index === 1) root.editSession.tool = root.heightTool
            if (index === 2) root.editSession.tool = App.SpaceEditSession.PaintStyle
        }
    }
    GridLayout {
        visible: root.showAll || !root.styleSelected
        Layout.fillWidth: true
        columns: root.showAll ? 2 : 3
        uniformCellWidths: true
        rowSpacing: Theme.space8
        columnSpacing: Theme.space8
        Repeater {
            model: [{key: "Raise", tool: App.SpaceEditSession.RaiseGround, name: qsTr("Raise"), symbol: "↑"},
                    {key: "Lower", tool: App.SpaceEditSession.LowerGround, name: qsTr("Lower"), symbol: "↓"},
                    {key: "Level", tool: App.SpaceEditSession.LevelGround, name: qsTr("Set level"), symbol: "="},
                    {key: "Style", tool: App.SpaceEditSession.PaintStyle, name: qsTr("Style"), symbol: "✦"}]
            Button {
                id: brush
                required property var modelData
                objectName: "spaceEffectBrush" + modelData.key
                visible: modelData.tool !== App.SpaceEditSession.PaintStyle || root.showAll
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                implicitHeight: 68
                Accessible.name: modelData.name
                hoverEnabled: true
                background: Rectangle {
                    color: brush.hovered ? Theme.bgHover : Theme.bgTertiary
                    radius: Theme.radiusControl
                    border.width: 2
                    border.color: root.editSession.tool === brush.modelData.tool ? Theme.brand : Theme.divider
                }
                contentItem: ColumnLayout {
                    spacing: Theme.space4
                    Label {
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        Layout.preferredHeight: 32
                        text: brush.modelData.symbol
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontTitle
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    Label {
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        text: brush.modelData.name
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontCaption
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
                onClicked: root.editSession.tool = modelData.tool
            }
        }
    }
}
