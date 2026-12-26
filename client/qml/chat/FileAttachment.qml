pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// A file of a message: it can be saved, and is never opened or run.
Rectangle {
    id: root

    required property App.Messages messages
    required property var attachment

    property real maxWidth: 400

    readonly property bool saving: root.attachment.progress >= 0

    objectName: "fileAttachment"
    implicitWidth: Math.min(400, root.maxWidth)
    implicitHeight: 64
    clip: true
    radius: Theme.radiusControl
    color: Theme.bgCard
    border {
        width: 1
        color: Theme.divider
    }

    RowLayout {
        anchors {
            fill: parent
            leftMargin: Theme.space12
            rightMargin: Theme.space12
        }
        spacing: Theme.space12

        IconBox {
            source: "qrc:/icons/file.svg"
            color: Theme.textMuted
            size: 28
        }
        ColumnLayout {
            spacing: Theme.space4
            Layout.fillWidth: true
            Layout.minimumWidth: 0

            Text {
                objectName: "fileName"
                text: root.attachment.name
                textFormat: Text.PlainText
                color: Theme.textStrong
                elide: Text.ElideMiddle
                font {
                    pixelSize: Theme.fontMd
                    weight: Font.Medium
                }
                Layout.fillWidth: true
            }
            Rectangle {
                objectName: "fileProgress"
                visible: root.saving
                radius: height / 2
                color: Theme.neutral
                Layout.fillWidth: true
                Layout.preferredHeight: 4

                Rectangle {
                    objectName: "fileProgressFill"
                    width: parent.width * Math.max(0, Math.min(1, root.attachment.progress))
                    height: parent.height
                    radius: height / 2
                    color: Theme.brand
                }
            }
            Text {
                objectName: "fileSize"
                text: root.attachment.sizeText
                textFormat: Text.PlainText
                color: Theme.textMuted
                elide: Text.ElideRight
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
        }
        IconButton {
            objectName: "fileSaveButton"
            visible: !root.saving
            icon.source: "qrc:/icons/download.svg"
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Save as…")
            Accessible.name: ToolTip.text
            onClicked: saveDialog.openFor(root.attachment.id, root.attachment.name)
        }
        IconButton {
            objectName: "fileCancelButton"
            visible: root.saving
            icon.source: "qrc:/icons/x.svg"
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Cancel download")
            Accessible.name: ToolTip.text
            onClicked: root.messages.cancel(root.attachment.id, false)
        }
    }

    SaveAsDialog {
        id: saveDialog
        objectName: "fileSaveDialog"
        messages: root.messages
    }
}
