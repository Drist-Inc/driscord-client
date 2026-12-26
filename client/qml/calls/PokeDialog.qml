pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Session session
    property int serverId: -1
    property int userId: -1
    property string displayName: ""
    property string error: ""
    acceptMinimumWidth: Math.max((root.width - 2 * Theme.space24 - Theme.space8) / 2,
                                 pokeLabelMetrics.width + 2 * Theme.space16,
                                 sendingLabelMetrics.width + 2 * Theme.space16)

    TextMetrics {
        id: pokeLabelMetrics
        text: qsTr("Poke")
        font.pixelSize: Theme.fontMd
        font.weight: Font.DemiBold
    }

    TextMetrics {
        id: sendingLabelMetrics
        text: qsTr("Sending…")
        font.pixelSize: Theme.fontMd
        font.weight: Font.DemiBold
    }

    objectName: "pokeDialog"
    title: qsTr("Poke user")
    preferredWidth: 420
    acceptText: root.session.pokePending ? qsTr("Sending…") : qsTr("Poke")
    acceptVariant: "primary"
    acceptObjectName: "pokeSendButton"
    acceptEnabled: !root.session.pokePending && Array.from(messageInput.text).length <= 256
    acceptKeepsOpen: true
    rejectText: qsTr("Cancel")

    onAboutToShow: {
        messageInput.text = "";
        root.error = "";
    }
    onClosed: {
        messageInput.text = "";
        root.error = "";
    }
    onAcceptAction: {
        root.error = "";
        root.session.pokeUser(root.serverId, root.userId, messageInput.text);
    }

    Connections {
        target: root.session
        function onPokeSent(serverId, userId) {
            if (serverId === root.serverId && userId === root.userId)
                root.close();
        }
        function onPokeFailed(serverId, userId, reason) {
            if (serverId === root.serverId && userId === root.userId)
                root.error = reason;
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: Theme.space12

        Text {
            Layout.fillWidth: true
            text: qsTr("Send a poke to %1. Add an optional message.").arg(root.displayName)
            textFormat: Text.PlainText
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 112
            color: Theme.bgDeepest
            border.color: messageInput.activeFocus ? Theme.brand : Theme.popupBorder
            radius: Theme.radiusControl

            Flickable {
                id: messageScroll
                anchors.fill: parent
                anchors.margins: Theme.space8
                contentWidth: width
                contentHeight: messageInput.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: DiscordScrollBar { policy: ScrollBar.AlwaysOff }

                TextArea.flickable: TextArea {
                    id: messageInput
                    objectName: "pokeMessage"
                    textFormat: TextEdit.PlainText
                    color: Theme.textNormal
                    placeholderText: qsTr("Message (optional)")
                    placeholderTextColor: Theme.textDim
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    background: null
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                objectName: "pokeError"
                Layout.fillWidth: true
                text: root.error
                color: Theme.red
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                Layout.minimumHeight: Theme.fontCaption * 2 + Theme.space2
            }
            Text {
                objectName: "pokeMessageLength"
                textFormat: Text.PlainText
                text: Array.from(messageInput.text).length + "/256"
                color: Theme.textDim
                font.pixelSize: Theme.fontCaption
            }
        }
    }
}
