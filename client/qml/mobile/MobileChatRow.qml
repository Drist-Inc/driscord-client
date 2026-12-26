import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

AbstractButton {
    id: root
    required property App.AvatarTint avatarTint
    property string avatarUrl: ""
    property string author: ""
    property string preview: ""
    property string timestamp: ""
    property bool unread: false
    property bool topic: false
    property int topicId: 0
    property bool server: false
    property string symbol: ""
    property bool showChatButton: false
    readonly property bool compactRoom: showChatButton && width < Theme.dp(270)
    readonly property int faceSize: compactRoom ? Theme.controlHeightCompact : Theme.mobileAvatarSize
    signal chatRequested()

    implicitHeight: Math.max(Theme.mobileRowHeight, body.implicitHeight + Theme.space24)
    height: implicitHeight
    padding: showChatButton ? 0 : Theme.space16
    topPadding: Theme.space12
    bottomPadding: Theme.space12
    Accessible.role: Accessible.ListItem
    Accessible.name: [text, author, preview, unread ? qsTr("unread") : ""].filter(part => part !== "").join(", ")
    background: Rectangle {
        color: root.down ? Theme.bgSelected : root.hovered ? Theme.bgHover : "transparent"
        border.width: root.visualFocus ? 2 : 0
        border.color: Theme.focusRing
        Divider {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            anchors.leftMargin: root.leftPadding + root.faceSize + body.spacing
        }
    }
    contentItem: RowLayout {
        id: body
        spacing: root.compactRoom ? Theme.space8 : Theme.space12
        Item {
            Layout.preferredWidth: root.faceSize
            Layout.preferredHeight: root.faceSize
            Layout.alignment: Qt.AlignVCenter
            AvatarBox {
                anchors.fill: parent
                visible: !root.topic && root.symbol === ""
                size: root.faceSize
                avatarTint: root.avatarTint
                avatarUrl: root.avatarUrl
                displayName: root.text
            }
            Rectangle {
                anchors.fill: parent
                visible: root.topic || root.symbol !== ""
                radius: Theme.radiusSurface
                color: root.topic ? Theme.avatarPalette[Math.abs(root.topicId) % Theme.avatarPalette.length] : Theme.brand
                Text {
                    anchors.centerIn: parent
                    visible: root.topic && root.symbol === ""
                    text: root.text.slice(0, 1).toUpperCase()
                    textFormat: Text.PlainText
                    color: Theme.textOnAccent
                    font { pixelSize: Theme.fontH1; weight: Font.DemiBold }
                }
                IconBox {
                    anchors.centerIn: parent
                    visible: root.symbol !== ""
                    source: root.symbol
                    size: Theme.space24
                    color: Theme.textOnAccent
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: Theme.space2
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space4
                IconBox {
                    visible: root.server
                    source: "qrc:/icons/users.svg"
                    size: Theme.fontMd
                    color: Theme.textStrong
                }
                Text {
                    objectName: "mobileChatTitle"
                    text: root.text
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.textStrong
                    font { pixelSize: Theme.fontXl; weight: Font.DemiBold }
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
            }
            Text {
                visible: root.topic && root.author !== ""
                text: root.author
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontMd
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                objectName: "mobileChatPreview"
                visible: text !== ""
                text: !root.topic && root.author !== "" && root.preview !== ""
                    ? qsTr("%1: %2").arg(root.author).arg(root.preview) : root.preview
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontMd
                elide: Text.ElideRight
                wrapMode: root.showChatButton ? Text.Wrap : Text.NoWrap
                maximumLineCount: root.showChatButton ? 3 : 1
                Layout.fillWidth: true
            }
        }
        IconButton {
            objectName: "mobileVoiceChannelChatButton"
            visible: root.showChatButton
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            Layout.alignment: Qt.AlignVCenter
            icon.source: "qrc:/icons/chat.svg"
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: qsTr("Open chat")
            Accessible.name: ToolTip.text
            onClicked: root.chatRequested()
        }
        ColumnLayout {
            visible: !root.showChatButton && (time.text !== "" || root.unread)
            Layout.alignment: (time.text === "" ? Qt.AlignVCenter : Qt.AlignTop) | Qt.AlignRight
            spacing: Theme.space8
            Text {
                id: time
                textFormat: Text.PlainText
                visible: text !== ""
                text: root.timeLabel()
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.alignment: Qt.AlignRight
            }
            Rectangle {
                objectName: "mobileChatUnread"
                visible: root.unread
                color: Theme.brand
                radius: width / 2
                implicitWidth: Theme.space12
                implicitHeight: Theme.space12
                Layout.alignment: Qt.AlignRight
            }
        }
    }

    function timeLabel(): string {
        if (root.timestamp === "") return "";
        const time = new Date(root.timestamp);
        if (isNaN(time.getTime())) return "";
        return Qt.formatDateTime(time, time.toDateString() === new Date().toDateString() ? "HH:mm" : "dd.MM");
    }
}
