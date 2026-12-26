pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceEditSession editSession
    property string category: ""
    readonly property var categories: [{id: "", name: qsTr("All materials")}].concat(
        editSession.groundMaterials.filter((item, index, items) => items.findIndex(other => other.category === item.category) === index)
            .map(item => ({id: item.category, name: item.categoryName})))
    spacing: Theme.space8
    DiscordComboBox {
        objectName: "spaceGroundCategory"
        Accessible.name: qsTr("Ground category")
        Layout.fillWidth: true
        model: root.categories
        textRole: "name"
        currentIndex: root.categories.findIndex(item => item.id === root.category)
        onActivated: index => root.category = root.categories[index].id
    }
    GridLayout {
        Layout.fillWidth: true
        columns: 3
        columnSpacing: Theme.space8
        rowSpacing: Theme.space8
        Repeater {
            model: root.editSession.groundMaterials.filter(item => !root.category || item.category === root.category)
            Button {
                id: swatch
                required property var modelData
                objectName: "spaceMaterialSwatch"
                readonly property bool selected: root.editSession.tool !== App.SpaceEditSession.EraseGround && root.editSession.groundMaterial === modelData.material
                Layout.fillWidth: true
                implicitWidth: 80
                implicitHeight: 98
                Accessible.name: modelData.name
                hoverEnabled: true
                Loader {
                    active: (swatch.hovered || swatch.visualFocus) && swatch.modelData.name !== ""
                    sourceComponent: PlainToolTip {
                        parent: swatch
                        visible: true
                        text: swatch.modelData.name
                    }
                }
                background: Rectangle {
                    color: swatch.hovered ? Theme.bgHover : Theme.bgTertiary
                    radius: Theme.radiusControl
                    border { width: 2; color: swatch.selected ? Theme.brand : Theme.divider }
                }
                contentItem: ColumnLayout {
                    spacing: Theme.space4
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 64
                        Image {
                            objectName: "spaceMaterialPreview"
                            anchors.fill: parent
                            source: swatch.modelData.preview
                            cache: true
                            smooth: false
                            fillMode: Image.PreserveAspectFit
                        }
                    }
                    Label {
                        text: swatch.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontCaption
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }
                }
                onClicked: {
                    root.editSession.groundMaterial = modelData.material
                    root.editSession.tool = modelData.tool
                }
            }
        }
    }
}
