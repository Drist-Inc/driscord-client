import QtQuick
import QtQuick.Layouts
import driscord

RowLayout {
    id: root

    property string label: ""
    property string value: ""
    property string valueIconSource: ""
    property color valueColor: Theme.textOnAccent
    property int fontSize: Theme.fontCaption
    property bool valueBold: true
    property bool alignRight: false

    Layout.fillWidth: true

    Text {
        textFormat: Text.PlainText
        Layout.alignment: Qt.AlignBaseline
        text: root.label
        color: Theme.textMuted
        font.pixelSize: root.fontSize
    }
    Text {
        Layout.alignment: Qt.AlignBaseline
        Layout.fillWidth: root.alignRight
        Layout.minimumWidth: root.alignRight ? 0 : implicitWidth
        horizontalAlignment: root.alignRight ? Text.AlignRight : Text.AlignLeft
        elide: root.alignRight ? Text.ElideLeft : Text.ElideNone
        rightPadding: flag.visible ? flag.width + Theme.space4 : 0
        text: root.value
        textFormat: Text.PlainText
        color: root.valueColor
        font { pixelSize: root.fontSize; bold: root.valueBold }

        Image {
            id: flag
            source: root.valueIconSource
            visible: root.valueIconSource !== ""
            width: Theme.space16
            height: width
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            fillMode: Image.PreserveAspectFit
            Accessible.ignored: true
        }
    }
}
