pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord

ToolTip {
    id: root

    palette.toolTipBase: Theme.popup
    palette.toolTipText: Theme.textStrong

    contentItem: Text {
        text: root.text
        textFormat: Text.PlainText
        font: root.font
        color: root.palette.toolTipText
        wrapMode: Text.Wrap
    }
}
