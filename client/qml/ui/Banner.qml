import QtQuick
import driscord

Rectangle {
    id: root

    property string text: ""
    property bool closable: false
    readonly property color foregroundColor: Theme.luminance(root.color) > 0.179 ? Theme.callBackground : Theme.textOnAccent

    signal activated()
    signal closed()

    implicitHeight: Math.max(36, message.implicitHeight + Theme.space16)

    Text {
        id: message
        objectName: root.objectName + "Text"
        anchors {
            left: parent.left
            right: parent.right
            verticalCenter: parent.verticalCenter
            leftMargin: Theme.space16
            rightMargin: root.closable ? 36 : Theme.space16
        }
        wrapMode: Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        text: root.text
        textFormat: Text.PlainText
        color: root.foregroundColor
        font.pixelSize: Theme.fontBody
    }
    MouseArea {
        objectName: root.objectName + "Area"
        anchors.fill: parent
        anchors.rightMargin: root.closable ? 36 : 0
        cursorShape: Qt.PointingHandCursor
        onClicked: root.activated()
    }
    Text {
        visible: root.closable
        text: "✕"
        color: root.foregroundColor
        font.pixelSize: Theme.fontBody
        anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: Theme.space12 }
        MouseArea {
            objectName: root.objectName + "CloseArea"
            anchors.fill: parent
            anchors.margins: -8
            cursorShape: Qt.PointingHandCursor
            onClicked: root.closed()
        }
    }
}
