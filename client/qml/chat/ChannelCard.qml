pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

// A message that is only a link to a channel, such as an invitation to a
// voice call: the server's icon and name, the channel, who is in it now and a
// button to go there. The card keeps its size while the channel's name loads.
Rectangle {
    id: root

    required property App.Directory directory
    required property App.AvatarTint avatarTint
    required property int serverId
    required property int channelId
    // The voice channel of our call, -1 outside one.
    property int callChannelId: -1
    property int spaceRoomId: 0
    property real maxWidth: 400

    signal openRequested

    // Method snapshots need an explicit refresh when the directory changes.
    property var card: ({})
    property bool completed: false
    readonly property bool member: root.card.member === true
    readonly property bool voice: root.card.channelKind !== "text"
    readonly property var members: root.card.members ?? []
    readonly property bool joined: root.spaceRoomId === 0 && root.voice && root.callChannelId === root.channelId
    readonly property int shownAvatars: 5

    objectName: "channelCard"
    implicitWidth: Math.min(360, root.maxWidth)
    implicitHeight: content.implicitHeight + 2 * Theme.space12
    radius: Theme.radiusControl
    color: Theme.bgCard
    border.color: Theme.divider
    border.width: Theme.popupOutlineWidth
    Accessible.role: Accessible.Grouping
    Accessible.name: !root.member ? qsTr("Channel invitation")
                                  : qsTr("Invitation to %1 in %2").arg(root.channelLabel()).arg(root.card.serverName)

    onDirectoryChanged: {
        if (root.completed)
            root.loadCard();
    }
    onServerIdChanged: {
        if (root.completed)
            root.loadCard();
    }
    onChannelIdChanged: {
        if (root.completed)
            root.loadCard();
    }
    Component.onCompleted: {
        root.completed = true;
        root.loadCard();
    }
    Connections {
        target: root.directory
        function onCardsChanged() {
            root.refreshCard();
        }
    }

    ColumnLayout {
        id: content
        anchors {
            fill: parent
            margins: Theme.space12
        }
        spacing: Theme.space8

        Text {
            text: root.spaceRoomId > 0 ? qsTr("Invitation to a Space room") : root.voice ? qsTr("Invitation to a voice channel") : qsTr("Link to a channel")
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontSm
                weight: Font.DemiBold
                capitalization: Font.AllUppercase
            }
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        RowLayout {
            spacing: Theme.space12
            Layout.fillWidth: true

            ServerIcon {
                avatarTint: root.avatarTint
                objectName: "channelCardServerIcon"
                name: root.card.serverName ?? ""
                avatarUrl: root.card.serverAvatarUrl ?? ""
                Layout.preferredWidth: 48
                Layout.preferredHeight: 48
                Layout.alignment: Qt.AlignTop
            }
            ColumnLayout {
                spacing: Theme.space2
                Layout.fillWidth: true

                Text {
                    objectName: "channelCardServerName"
                    text: root.member ? root.card.serverName : qsTr("A server you are not in")
                    textFormat: Text.PlainText
                    color: root.member ? Theme.textStrong : Theme.textMuted
                    font {
                        pixelSize: Theme.fontXl
                        weight: Font.Bold
                    }
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                RowLayout {
                    spacing: Theme.space4
                    Layout.fillWidth: true

                    IconBox {
                        source: root.spaceRoomId > 0 ? "qrc:/icons/space.svg" : root.voice ? "qrc:/icons/volume.svg" : "qrc:/icons/hash.svg"
                        color: Theme.textMuted
                        size: 14
                    }
                    Text {
                        objectName: "channelCardChannelName"
                        text: root.channelLabel()
                        textFormat: Text.PlainText
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // Who is in the voice channel now, a line tall even when empty.
        RowLayout {
            objectName: "channelCardMembers"
            visible: root.member && root.voice && root.spaceRoomId === 0
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.preferredHeight: 24

            Row {
                spacing: -6
                visible: root.members.length > 0

                Repeater {
                    model: root.members.slice(0, root.shownAvatars)

                    delegate: Rectangle {
                        id: face

                        required property var modelData

                        width: 28
                        height: 28
                        radius: 14
                        color: Theme.bgCard

                        AvatarBox {
                            anchors.centerIn: parent
                            avatarTint: root.avatarTint
                            avatarUrl: face.modelData.avatarUrl ?? ""
                            displayName: face.modelData.label ?? ""
                            size: 24
                        }
                    }
                }
            }
            Text {
                objectName: "channelCardMemberText"
                text: root.memberText()
                textFormat: Text.PlainText
                color: root.members.length > 0 ? Theme.textNormal : Theme.textMuted
                font.pixelSize: Theme.fontBody
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        DiscordButton {
            objectName: "channelCardButton"
            variant: root.joined ? "neutral" : "primary"
            visible: root.member
            enabled: !root.joined && (root.spaceRoomId === 0 || root.directory.spacesEnabled)
            compact: true
            text: root.spaceRoomId > 0 ? qsTr("Join room voice chat") : root.joined ? qsTr("Joined") : root.voice ? qsTr("Join") : qsTr("Open")
            Layout.fillWidth: true
            onClicked: root.openRequested()
        }
    }

    function refreshCard(): void {
        root.card = root.directory ? root.directory.channelCard(root.serverId, root.channelId) : ({});
    }

    function loadCard(): void {
        root.refreshCard();
        if (root.directory)
            root.directory.loadChannelCard(root.serverId);
    }

    function channelLabel(): string {
        const name = root.card.channelName ?? "";
        if (name !== "")
            return name;
        return root.voice ? qsTr("Voice channel") : qsTr("Channel");
    }

    function memberText(): string {
        const names = root.members.map(member => member.label ?? "");
        switch (names.length) {
        case 0:
            return qsTr("No one is here yet");
        case 1:
            return qsTr("%1 is here").arg(names[0]);
        case 2:
            return qsTr("%1 and %2 are here").arg(names[0]).arg(names[1]);
        default:
            return qsTr("%1, %2 and %n more are here", "", names.length - 2).arg(names[0]).arg(names[1]);
        }
    }
}
