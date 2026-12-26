import QtQuick
import QtQuick.Layouts
import driscord

ColumnLayout {
    property alias title: titleText.text
    readonly property alias titleHeight: titleText.implicitHeight
    property alias hint: hintText.text
    property alias hintName: hintText.objectName

    spacing: Theme.space2
    Layout.fillWidth: true

    Text {
        id: titleText
        objectName: "settingTextTitle"
        textFormat: Text.PlainText
        color: Theme.textNormal
        font.pixelSize: Theme.fontBody
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }
    Text {
        id: hintText
        textFormat: Text.PlainText
        visible: text !== ""
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }
}
