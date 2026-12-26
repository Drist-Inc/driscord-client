pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root
    required property App.Session session
    required property App.AvatarTint avatarTint
    property bool callsPage: false
    signal newMessageRequested()
    signal createServerRequested()
    signal joinServerRequested()
    signal settingsRequested()
    color: Theme.bgSecondary
    objectName: "mobileHome"

    ChatFeedModel {
        id: feed
        conversations: root.session.messages.conversations
        servers: root.session.directory.servers
        serverPreviews: root.session.messages.serverPreviews
        unreadServers: root.session.messages.unreadServers
        search: searchField.text
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space8
            Layout.preferredHeight: Math.max(Theme.navigationHeaderHeight, Theme.touchTarget)
            Text {
                text: root.callsPage ? qsTr("Calls") : qsTr("Chats")
                color: Theme.textStrong
                font { pixelSize: Theme.fontH1; weight: Font.Bold }
                Layout.fillWidth: true
            }
            IconButton {
                id: createButton
                objectName: "mobileNewChatButton"
                implicitWidth: Theme.touchTarget
                implicitHeight: Theme.touchTarget
                icon.source: "qrc:/icons/pencil.svg"
                Accessible.name: qsTr("New conversation")
                onClicked: createMenu.open()
                DiscordPopup {
                    id: createMenu
                    x: createButton.width - width
                    y: createButton.height
                    width: Math.min(Theme.dp(260), root.width - Theme.space32)
                    padding: Theme.space8
                    ColumnLayout {
                        width: parent.width
                        spacing: Theme.space4
                        DiscordButton {
                            touch: true
                            text: qsTr("New conversation")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { createMenu.close(); root.newMessageRequested(); }
                        }
                        DiscordButton {
                            touch: true
                            text: qsTr("Create server")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { createMenu.close(); root.createServerRequested(); }
                        }
                        DiscordButton {
                            touch: true
                            text: qsTr("Join server")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { createMenu.close(); root.joinServerRequested(); }
                        }
                    }
                }
            }
        }
        DiscordTextField {
            id: searchField
            objectName: "mobileChatSearch"
            visible: !root.callsPage
            placeholderText: qsTr("Search chats")
            Accessible.name: placeholderText
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.bottomMargin: Theme.space8
        }
        ListView {
            id: chats
            transform: MobileSlide { depth: root.callsPage ? 1 : 0 }
            objectName: "mobileChatFeed"
            visible: !root.callsPage
            model: feed
            clip: true
            reuseItems: true
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollBar.vertical: DiscordScrollBar { thin: true }
            delegate: MobileChatRow {
                required property int targetId
                required property int groupId
                required property bool savedMessages
                required property string displayName
                required author
                required preview
                required timestamp
                required unread
                required server
                required avatarUrl
                width: chats.width
                text: displayName
                avatarTint: root.avatarTint
                symbol: savedMessages ? "qrc:/icons/star.svg" : ""
                onClicked: {
                    InputMethod.hide();
                    if (server) root.session.openServer(targetId);
                    else if (groupId > 0) root.session.openGroup(groupId);
                    else root.session.openDirect(targetId);
                }
            }
            Text {
                anchors { centerIn: parent; margins: Theme.space24 }
                width: parent.width - Theme.space32
                visible: chats.count === 0
                text: searchField.text === "" ? qsTr("No conversations yet.") : qsTr("No chats found")
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: Theme.textMuted
                font.pixelSize: Theme.fontMd
            }
        }
        ScrollView {
            visible: root.callsPage
            transform: MobileSlide { depth: root.callsPage ? 1 : 0 }
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: DiscordScrollBar { mobile: true }
            ColumnLayout {
                width: parent.width
                spacing: Theme.space8
                MobileChatRow {
                    visible: root.session.call !== null
                    text: root.session.call?.channelName ?? ""
                    preview: qsTr("Return to call")
                    symbol: "qrc:/icons/phone.svg"
                    avatarTint: root.avatarTint
                    Layout.fillWidth: true
                    onClicked: root.session.showCallChannel()
                }
                Repeater {
                    model: root.session.privateCalls
                    delegate: MobileChatRow {
                        required property var modelData
                        visible: !modelData.current
                        text: modelData.title
                        preview: qsTr("Join call")
                        symbol: "qrc:/icons/phone.svg"
                        avatarTint: root.avatarTint
                        Layout.fillWidth: true
                        onClicked: root.session.acceptCall(modelData.id)
                    }
                }
                Text {
                    visible: root.session.call === null && root.session.privateCalls.length === 0
                    text: qsTr("No active calls")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontMd
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.margins: Theme.space24
                }
            }
        }
        Divider { Layout.fillWidth: true }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(Theme.touchTarget, Theme.dp(64))
            Layout.maximumHeight: Layout.preferredHeight
            spacing: Theme.space4
            component Tab: AbstractButton {
                id: tab
                required property string symbol
                property bool selected: false
                implicitHeight: Theme.dp(64)
                Layout.preferredWidth: 1
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                Accessible.name: text
                contentItem: Item {
                    Column {
                        width: parent.width
                        anchors.centerIn: parent
                        spacing: Theme.space4
                        IconBox {
                            source: tab.symbol
                            size: Theme.space24
                            color: tab.selected ? Theme.brand : Theme.textMuted
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                        Text {
                            textFormat: Text.PlainText
                            text: tab.text
                            width: parent.width
                            font.pixelSize: Theme.fontCaption
                            color: tab.selected ? Theme.linkText : Theme.textMuted
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                    }
                }
                background: Rectangle {
                    color: tab.down ? Theme.bgSelected : "transparent"
                    border.width: tab.visualFocus ? 2 : 0
                    border.color: Theme.focusRing
                }
            }
            Tab {
                objectName: "mobileChatsTab"
                text: qsTr("Chats")
                symbol: "qrc:/icons/chat.svg"
                selected: !root.callsPage
                onClicked: { root.callsPage = false; InputMethod.hide(); }
            }
            Tab {
                objectName: "mobileCallsTab"
                text: qsTr("Calls")
                symbol: "qrc:/icons/phone.svg"
                selected: root.callsPage
                onClicked: { root.callsPage = true; InputMethod.hide(); }
            }
            Tab {
                objectName: "mobileProfileTab"
                text: qsTr("Profile")
                symbol: "qrc:/icons/user.svg"
                onClicked: root.settingsRequested()
            }
        }
    }
}
