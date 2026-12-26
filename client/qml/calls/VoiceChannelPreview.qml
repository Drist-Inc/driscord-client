pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Session session
    property bool mobile: Platform.isMobile
    signal backRequested()

    readonly property int serverId: root.session.directory.selectedServerId
    readonly property int channelId: root.session.directory.selectedChannelId
    readonly property string channelName: root.session.directory.selectedChannelName

    color: Theme.bgPrimary

    Rectangle {
        objectName: "voicePreviewHeader"
        color: Theme.bgSecondary
        height: root.mobile ? Math.max(Theme.navigationHeaderHeight, Theme.touchTarget) : Theme.navigationHeaderHeight
        anchors { left: parent.left; right: parent.right; top: parent.top }

        IconButton {
            id: backButton
            objectName: "mobileVoicePreviewBack"
            visible: root.mobile
            anchors { left: parent.left; verticalCenter: parent.verticalCenter; leftMargin: Theme.space4 }
            implicitWidth: Theme.touchTarget
            implicitHeight: Theme.touchTarget
            icon.source: "qrc:/icons/arrow-left.svg"
            Accessible.name: qsTranslate("ChatView", "Back")
            onClicked: root.backRequested()
        }
        Text {
            objectName: "voicePreviewChannelName"
            anchors {
                left: root.mobile ? backButton.right : parent.left
                right: chatButton.left
                verticalCenter: parent.verticalCenter
                leftMargin: root.mobile ? Theme.space4 : Theme.space16
                rightMargin: Theme.space8
            }
            text: root.channelName
            textFormat: Text.PlainText
            color: Theme.textStrong
            font { pixelSize: Theme.fontXl; weight: Font.DemiBold }
            elide: Text.ElideRight
        }
        IconButton {
            id: chatButton
            objectName: "voicePreviewChatButton"
            anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: root.mobile ? Theme.space4 : Theme.space12 }
            implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
            implicitHeight: implicitWidth
            icon.source: "qrc:/icons/chat.svg"
            iconSize: root.mobile ? Theme.dp(18) : 18
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: root.session.voiceChannelChatOpen ? qsTr("Hide chat") : qsTr("Show chat")
            Accessible.name: ToolTip.text
            onClicked: root.session.voiceChannelChatOpen ? root.session.closeVoiceChannelChat()
                : root.session.openVoiceChannelChat(root.serverId, root.channelId)
        }
    }

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.space32, Theme.dp(420))
        spacing: Theme.space16

        IconBox {
            source: "qrc:/icons/volume.svg"
            color: Theme.textMuted
            size: 40
            Layout.alignment: Qt.AlignHCenter
        }
        Text {
            objectName: "voicePreviewTitle"
            text: root.channelName
            textFormat: Text.PlainText
            color: Theme.textStrong
            font { pixelSize: Theme.fontH1; weight: Font.DemiBold }
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        DiscordButton {
            objectName: "voicePreviewJoinButton"
            touch: root.mobile
            text: qsTr("Join")
            variant: "primary"
            enabled: root.channelId > 0 && root.session.directory.canConnectChannel(root.channelId)
            Layout.alignment: Qt.AlignHCenter
            onClicked: root.session.joinVoiceChannel(root.serverId, root.channelId)
        }
    }
}
