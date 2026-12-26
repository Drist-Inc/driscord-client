import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

ColumnLayout {
    id: root

    property string title
    property bool expanded: false
    default property alias content: body.data

    spacing: Theme.space16
    Layout.fillWidth: true

    AbstractButton {
        id: header
        hoverEnabled: true
        implicitHeight: 28
        Layout.fillWidth: true
        onClicked: root.expanded = !root.expanded

        HoverHandler { cursorShape: Qt.PointingHandCursor }

        contentItem: RowLayout {
            spacing: Theme.space8
            IconBox {
                source: "qrc:/icons/chevron-down.svg"
                rotation: root.expanded ? 0 : -90
                color: header.hovered ? Theme.textNormal : Theme.textMuted
                size: Theme.fontSm
                Behavior on rotation { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }
            }
            Text {
                textFormat: Text.PlainText
                text: root.title
                color: header.hovered ? Theme.textStrong : Theme.textNormal
                elide: Text.ElideRight
                Layout.fillWidth: true
                font { pixelSize: Theme.fontMd; bold: true }
            }
        }
        background: Item { }
    }

    ColumnLayout {
        id: body
        visible: root.expanded
        spacing: Theme.space16
        Layout.fillWidth: true
    }
}
