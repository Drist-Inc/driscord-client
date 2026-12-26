pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root
    required property App.Session session
    required property App.AvatarTint avatarTint
    signal backRequested()
    signal settingsRequested()
    signal membersRequested()
    signal inviteUsersRequested()
    signal createChannelRequested()
    signal channelSettingsRequested(int channelId, string name)
    readonly property string query: search.text.trim().toLocaleLowerCase()
    readonly property int serverId: session.directory.selectedServerId
    onServerIdChanged: {
        search.clear();
        channels.positionViewAtBeginning();
    }
    onQueryChanged: matchingChannels.invalidate()
    color: Theme.bgSecondary
    objectName: "mobileServer"

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(Theme.navigationHeaderHeight, Theme.touchTarget)
            Layout.leftMargin: Theme.space4
            Layout.rightMargin: Theme.space4
            spacing: Theme.space4
            IconButton {
                objectName: "mobileServerBack"
                implicitWidth: Theme.touchTarget
                implicitHeight: Theme.touchTarget
                icon.source: "qrc:/icons/arrow-left.svg"
                Accessible.name: qsTr("Back to chats")
                onClicked: root.backRequested()
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: Theme.space2
                Text {
                    text: root.session.directory.selectedServerName
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    font { pixelSize: Theme.fontTitle; weight: Font.DemiBold }
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    textFormat: Text.PlainText
                    text: root.session.directory.membersLoading ? qsTr("Loading…")
                        : qsTr("%1 members").arg(root.session.directory.serverMembers.length)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
            IconButton {
                id: moreButton
                objectName: "mobileServerMore"
                implicitWidth: Theme.touchTarget
                implicitHeight: Theme.touchTarget
                icon.source: "qrc:/icons/more-horizontal.svg"
                Accessible.name: qsTr("Server actions")
                onClicked: moreMenu.open()
                DiscordPopup {
                    id: moreMenu
                    x: moreButton.width - width
                    y: moreButton.height
                    width: Math.min(Theme.dp(260), root.width - Theme.space32)
                    padding: Theme.space8
                    ColumnLayout {
                        width: parent.width
                        spacing: Theme.space4
                        DiscordButton {
                            touch: true
                            text: qsTr("Members")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { moreMenu.close(); root.membersRequested(); }
                        }
                        DiscordButton {
                            touch: true
                            text: qsTr("Server settings")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { moreMenu.close(); root.settingsRequested(); }
                        }
                        DiscordButton {
                            touch: true
                            visible: root.session.directory.canInviteSelectedUsers
                            text: qsTr("Invite users")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { moreMenu.close(); root.inviteUsersRequested(); }
                        }
                        DiscordButton {
                            touch: true
                            visible: root.session.directory.canCreateSelectedChannel
                            text: qsTr("Create channel")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: { moreMenu.close(); root.createChannelRequested(); }
                        }
                    }
                }
            }
        }
        DiscordTextField {
            id: search
            objectName: "mobileServerSearch"
            placeholderText: qsTr("Search this server")
            Accessible.name: placeholderText
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.topMargin: Theme.space4
            Layout.bottomMargin: Theme.space8
        }
        DiscordButton {
            id: voiceButton
            touch: true
            objectName: "mobileVoiceRoomsButton"
            text: qsTr("Voice rooms - %1 participants").arg(root.session.directory.voiceMemberCount)
            variant: "neutral"
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.bottomMargin: Theme.space8
            Layout.minimumHeight: implicitHeight
            onClicked: { InputMethod.hide(); voiceRooms.open(); }
        }
        ListView {
            id: channels
            objectName: "mobileServerTopics"
            model: SortFilterProxyModel {
                model: root.session.messages.textChannels
                filters: FunctionFilter {
                    id: matchingChannels
                    component RoleData: QtObject { property string name }
                    function filter(data: RoleData): bool {
                        return data.name.toLocaleLowerCase().includes(root.query);
                    }
                }
            }
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            reuseItems: true
            ScrollBar.vertical: DiscordScrollBar { thin: true }
            delegate: MobileChatRow {
                id: channel
                required property int id
                required property string name
                required property real lastMessageId
                required author
                required preview
                required timestamp
                required unread
                width: channels.width
                topic: true
                topicId: channel.id
                text: name
                avatarTint: root.avatarTint
                onClicked: {
                    InputMethod.hide();
                    root.session.directory.selectChannel(channel.id);
                }
                onPressAndHold: {
                    if (root.session.directory.canManageChannel(channel.id)
                            || root.session.directory.canEditChannelOverwrites(channel.id))
                        root.channelSettingsRequested(channel.id, name);
                }
            }
            header: Item {
                width: channels.width
                height: channels.count === 0 ? emptyTopics.implicitHeight : 0
                Text {
                    id: emptyTopics
                    objectName: "mobileServerTopicsEmpty"
                    visible: channels.count === 0
                    width: parent.width
                    padding: Theme.space24
                    text: root.session.directory.membersLoading ? qsTr("Loading…")
                        : root.query === "" ? qsTr("No text channels yet") : qsTr("No chats found")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontMd
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }
            footer: ColumnLayout {
                width: channels.width
                spacing: 0
                Repeater {
                    model: root.session.directory.spacesEnabled ? root.session.directory.spaceChannels : []
                    delegate: MobileChatRow {
                        required property var modelData
                        text: modelData.name
                        preview: qsTr("Space")
                        symbol: "qrc:/icons/space.svg"
                        avatarTint: root.avatarTint
                        Layout.fillWidth: true
                        onClicked: root.session.joinSpace(root.session.directory.selectedServerId, modelData.id)
                    }
                }
            }
        }
    }

    DiscordPopup {
        id: voiceRooms
        objectName: "mobileVoiceRooms"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(Theme.dp(480), parent ? parent.width - Theme.space16 : root.width)
        height: Math.min(voiceContent.implicitHeight + topPadding + bottomPadding, parent ? parent.height - Theme.space32 : root.height)
        padding: width < Theme.dp(320) ? Theme.space8 : Theme.space16
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        ScrollView {
            anchors.fill: parent
            clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: DiscordScrollBar { mobile: true }
            ColumnLayout {
                id: voiceContent
                width: parent.width
                spacing: Theme.space4
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space4
                    Text {
                        objectName: "mobileVoiceRoomsTitle"
                        text: qsTr("Voice rooms")
                        font { pixelSize: Theme.fontTitle; weight: Font.DemiBold }
                        color: Theme.textStrong
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        wrapMode: Text.Wrap
                    }
                    IconButton {
                        objectName: "mobileVoiceRoomsClose"
                        implicitWidth: Theme.touchTarget
                        implicitHeight: Theme.touchTarget
                        icon.source: "qrc:/icons/x.svg"
                        Accessible.name: qsTr("Close")
                        onClicked: voiceRooms.close()
                    }
                }
                Repeater {
                    id: voiceList
                    model: root.session.voiceChannels
                    delegate: MobileChatRow {
                        id: voiceRow
                        required property int id
                        required property string name
                        required property bool joined
                        required property string elapsed
                        required property string appearanceAccent
                        readonly property string appliedAccent: Theme.simpleAppearance ? ""
                            : voiceRow.appearanceAccent || root.session.directory.selectedServerAppearanceAccent
                        text: name
                        preview: joined ? qsTr("Return to call") : elapsed !== "" ? elapsed : qsTr("Join voice room")
                        symbol: "qrc:/icons/headphones.svg"
                        avatarTint: root.avatarTint
                        showChatButton: true
                        Layout.fillWidth: true
                        leftPadding: appliedAccent !== "" ? Theme.space12 : 0
                        Rectangle {
                            visible: voiceRow.appliedAccent !== ""
                            anchors.left: voiceRow.left
                            anchors.leftMargin: Theme.space2
                            anchors.verticalCenter: voiceRow.verticalCenter
                            width: Theme.space4
                            height: voiceRow.height - 2 * Theme.space12
                            radius: Theme.space2
                            color: voiceRow.appliedAccent !== "" ? voiceRow.appliedAccent : Theme.divider
                        }
                        onClicked: {
                            voiceRooms.close();
                            root.session.joinVoiceChannel(root.session.directory.selectedServerId, id);
                        }
                        onChatRequested: {
                            voiceRooms.close();
                            root.session.openVoiceChannelChat(root.session.directory.selectedServerId, id);
                        }
                        onPressAndHold: {
                            if (root.session.directory.canManageChannel(id)
                                    || root.session.directory.canEditChannelOverwrites(id)) {
                                voiceRooms.close();
                                root.channelSettingsRequested(id, name);
                            }
                        }
                    }
                }
                Text {
                    visible: voiceList.count === 0
                    text: qsTr("No voice rooms yet")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontMd
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}
