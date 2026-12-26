pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

// Deleting a message asks first, showing whose message it is.
DiscordDialog {
    id: root

    required property App.Messages messages
    required property App.AvatarTint avatarTint

    property real messageId: -1
    property string displayName: ""
    property string avatarUrl: ""
    property string roleColor: ""
    property string text: ""
    property int threadReplyCount: -1

    objectName: "deleteMessageDialog"
    title: qsTr("Delete message?")
    preferredWidth: 440
    acceptText: qsTr("Delete")
    rejectText: qsTr("Cancel")
    acceptVariant: "danger"
    acceptObjectName: "confirmDeleteMessageButton"
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAccepted: root.messages.remove(root.messageId)

    Column {
        width: parent.width
        spacing: Theme.space12

        Text {
            objectName: "deleteMessageWarning"
            textFormat: Text.PlainText
            width: parent.width
            text: root.threadReplyCount > 0
                  ? qsTr("It disappears for everyone with its attachments and %n thread replies. This can't be undone.", "", root.threadReplyCount)
                  : qsTr("It disappears for everyone, with its attachments. This can't be undone.")
            color: Theme.textMuted
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontMd
        }
        Rectangle {
            width: parent.width
            height: 52
            radius: Theme.radiusControl
            color: Theme.bgSecondary

            AvatarBox {
                id: avatar
                anchors {
                    left: parent.left
                    leftMargin: Theme.space12
                    verticalCenter: parent.verticalCenter
                }
                avatarTint: root.avatarTint
                avatarUrl: root.avatarUrl
                displayName: root.displayName
                size: 32
            }
            Column {
                anchors {
                    left: avatar.right
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: Theme.space12
                    rightMargin: Theme.space12
                }

                Text {
                    objectName: "deleteMessageAuthor"
                    width: parent.width
                    text: root.displayName
                    textFormat: Text.PlainText
                    color: root.roleColor !== "" ? root.roleColor : Theme.textStrong
                    elide: Text.ElideRight
                    font {
                        pixelSize: Theme.fontBody
                        weight: Font.DemiBold
                    }
                }
                Text {
                    objectName: "deleteMessageText"
                    width: parent.width
                    text: root.text !== "" ? root.text : qsTr("Attachment")
                    textFormat: Text.PlainText
                    color: root.text !== "" ? Theme.textNormal : Theme.textMuted
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    font.pixelSize: Theme.fontMd
                }
            }
        }
    }

    function openFor(id: real, name: string, avatar: string, color: string, body: string, replies: int) {
        root.messageId = id;
        root.displayName = name;
        root.avatarUrl = avatar;
        root.roleColor = color;
        root.text = body;
        root.threadReplyCount = replies ?? -1;
        root.open();
    }
}
