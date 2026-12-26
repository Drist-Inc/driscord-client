pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// The content area outside a call: Driscord's home while no server is open,
// the open server's voice channels otherwise.
ScrollView {
    id: root

    required property App.Session session
    required property App.AvatarTint avatarTint
    property bool mobile: Platform.isMobile

    readonly property bool hasServer: root.session.directory.selectedServerId >= 0
    readonly property string serverAccent: Theme.simpleAppearance ? "" : root.session.directory.selectedServerAppearanceAccent

    signal createServerRequested()
    signal joinServerRequested()
    signal inviteUsersRequested()
    signal createChannelRequested()
    signal voiceChannelRequested()

    objectName: "welcomePage"
    rightPadding: root.mobile || !welcomeBar.overflowing ? 0 : welcomeBar.width + Theme.space8
    contentWidth: availableWidth
    contentHeight: page.implicitHeight + (root.mobile ? Theme.space32 : 96)

    Binding {
        target: root.contentItem as Flickable
        property: "boundsBehavior"
        value: Flickable.DragAndOvershootBounds
    }

    ScrollBar.vertical: DiscordScrollBar {
        id: welcomeBar
        parent: root
        x: root.mirrored ? 0 : root.width - width - 2
        y: root.topPadding + 2
        height: root.availableHeight - 4
    }

    component ActionCard: Button {
        id: card
        property string iconSource
        property color accent: Theme.brand
        property string description
        hoverEnabled: true
        padding: Theme.space16
        Layout.fillWidth: true
        contentItem: RowLayout {
            spacing: Theme.space16
            Rectangle {
                radius: Theme.radiusSurface
                color: card.accent
                Layout.preferredWidth: 44; Layout.preferredHeight: 44
                IconBox { anchors.centerIn: parent; source: card.iconSource; color: Theme.textOnAccent; size: 22 }
            }
            ColumnLayout {
                spacing: Theme.space2
                Layout.fillWidth: true
                Text {
                    textFormat: Text.PlainText
                    text: card.text
                    color: Theme.textStrong
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    font { pixelSize: Theme.fontLg; weight: Font.DemiBold }
                }
                Text {
                    textFormat: Text.PlainText
                    text: card.description
                    color: Theme.textMuted
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    font.pixelSize: Theme.fontBody
                }
            }
            IconBox { source: "qrc:/icons/chevron-down.svg"; rotation: -90; color: Theme.textMuted; size: 18 }
        }
        background: Rectangle {
            radius: Theme.radiusSurface
            color: card.down ? Theme.neutral : card.hovered ? Theme.bgSelected : Theme.bgCard
            Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
    }

    ColumnLayout {
        id: page
        objectName: "welcomeContent"
        x: (root.availableWidth - width) / 2
        y: root.mobile ? Theme.space16 : 48
        width: Math.min(root.availableWidth - (root.mobile ? Theme.space32 : 64), 720)
        spacing: Theme.space12

        Rectangle {
            visible: !root.hasServer
            radius: Theme.radiusSurface
            color: Theme.brand
            Layout.preferredWidth: 88; Layout.preferredHeight: 88
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: Theme.space8
            Text {
                anchors.centerIn: parent
                text: "D"
                color: Theme.textOnAccent
                font { pixelSize: Theme.fontLogo; bold: true }
            }
        }

        Text {
            objectName: "welcomeTitle"
            text: root.hasServer ? qsTr("Welcome to %1").arg(root.session.directory.selectedServerName)
                                 : qsTr("Welcome to Driscord")
            textFormat: Text.PlainText
            color: Theme.textStrong
            horizontalAlignment: root.hasServer ? Text.AlignLeft : Text.AlignHCenter
            wrapMode: root.mobile ? Text.Wrap : Text.NoWrap
            elide: Text.ElideRight
            Layout.fillWidth: true
            font { pixelSize: Theme.fontDisplay; weight: Font.Bold }
        }
        Text {
            text: root.hasServer ? qsTr("Pick a voice channel to jump in. Everyone there hears you as soon as you join.")
                                 : qsTr("Talk, share your screen and turn on your camera with friends. Start with a server.")
            color: Theme.textMuted
            horizontalAlignment: root.hasServer ? Text.AlignLeft : Text.AlignHCenter
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            Layout.bottomMargin: Theme.space12
            font.pixelSize: Theme.fontLg
        }

        Rectangle {
            visible: root.hasServer && root.serverAccent !== ""
            Layout.preferredWidth: Theme.space32
            Layout.preferredHeight: Theme.space4
            radius: Theme.space2
            color: root.serverAccent !== "" ? root.serverAccent : Theme.divider
        }

        ActionCard {
            objectName: "welcomeCreateServer"
            visible: !root.hasServer
            text: qsTr("Create a server")
            description: qsTr("Your own place with voice channels for you and your friends.")
            iconSource: "qrc:/icons/plus.svg"
            accent: Theme.green
            onClicked: root.createServerRequested()
        }
        ActionCard {
            objectName: "welcomeJoinServer"
            visible: !root.hasServer
            text: qsTr("Join a server")
            description: qsTr("Got an invite from a friend? Paste it here.")
            iconSource: "qrc:/icons/link.svg"
            onClicked: root.joinServerRequested()
        }

        Text {
            visible: root.hasServer
            text: qsTr("VOICE CHANNELS")
            color: Theme.textFaint
            Layout.topMargin: Theme.space4
            font { pixelSize: Theme.fontCaption; weight: Font.DemiBold; letterSpacing: 0.3 }
        }

        GridLayout {
            visible: root.hasServer
            uniformCellWidths: true
            columns: Math.max(1, Math.floor((page.width + columnSpacing) / (240 + columnSpacing)))
            columnSpacing: Theme.space12
            rowSpacing: Theme.space12
            Layout.fillWidth: true

            Repeater {
                id: channelCards
                model: root.session.voiceChannels
                delegate: Button {
                    id: channelCard
                    required property int id
                    required property string name
                    required property bool joined
                    required property string elapsed
                    required property QtObject members
                    required property string appearanceAccent
                    readonly property string appliedAccent: Theme.simpleAppearance ? ""
                        : channelCard.appearanceAccent || root.serverAccent
                    property bool canConnect: root.session.directory.canConnectChannel(channelCard.id)
                    Connections {
                        target: root.session.directory
                        function onRolesChanged() { channelCard.canConnect = root.session.directory.canConnectChannel(channelCard.id) }
                    }
                    readonly property color surface: channelCard.down ? Theme.neutral
                                                   : channelCard.hovered ? Theme.bgSelected : Theme.bgCard

                    objectName: "welcomeChannelCard"
                    hoverEnabled: true
                    padding: Theme.space16
                    Layout.fillWidth: true
                    Layout.preferredHeight: 92
                    onClicked: {
                        root.session.directory.selectChannel(channelCard.id)
                        if (channelCard.canConnect) {
                            root.session.joinVoiceChannel(root.session.directory.selectedServerId, channelCard.id)
                            root.voiceChannelRequested()
                        }
                    }

                    contentItem: ColumnLayout {
                        spacing: Theme.space12
                        RowLayout {
                            spacing: Theme.space8
                            Layout.fillWidth: true
                            IconBox {
                                source: "qrc:/icons/volume.svg"
                                size: 18
                                color: channelCard.elapsed !== "" ? Theme.green : Theme.textMuted
                            }
                            Text {
                                text: channelCard.name
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                font { pixelSize: Theme.fontLg; weight: Font.DemiBold }
                            }
                            Text {
                                textFormat: Text.PlainText
                                visible: channelCard.elapsed !== ""
                                text: channelCard.elapsed
                                color: Theme.green
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        RowLayout {
                            spacing: -6
                            Layout.fillWidth: true
                            Repeater {
                                id: faces
                                model: channelCard.members
                                delegate: Rectangle {
                                    id: face
                                    required property int index
                                    required property string label
                                    required property string avatarUrl
                                    visible: face.index < 6
                                    radius: width / 2
                                    color: channelCard.surface
                                    Layout.preferredWidth: 30; Layout.preferredHeight: 30
                                    AvatarBox {
                                        anchors.centerIn: parent
                                        avatarTint: root.avatarTint
                                        size: 26
                                        displayName: face.label
                                        avatarUrl: face.avatarUrl
                                    }
                                }
                            }
                            Text {
                                textFormat: Text.PlainText
                                visible: faces.count > 6
                                text: qsTr("+%1").arg(faces.count - 6)
                                color: Theme.textMuted
                                Layout.leftMargin: Theme.space12
                                font { pixelSize: Theme.fontCaption; weight: Font.DemiBold }
                            }
                            Text {
                                visible: faces.count === 0
                                text: channelCard.hovered ? qsTr("Click to join") : qsTr("No one here yet")
                                color: channelCard.hovered ? Theme.textNormal : Theme.textFaint
                                Layout.fillWidth: true
                                font.pixelSize: Theme.fontBody
                            }
                            Item { Layout.fillWidth: faces.count > 0 }
                        }
                    }
                    background: Rectangle {
                        id: roomSurface
                        radius: Theme.radiusSurface
                        color: channelCard.surface
                        border { width: channelCard.joined ? 2 : 0; color: Theme.green }
                        Rectangle {
                            visible: channelCard.appliedAccent !== ""
                            anchors.left: roomSurface.left
                            anchors.leftMargin: Theme.space4
                            anchors.verticalCenter: roomSurface.verticalCenter
                            width: Theme.space4
                            height: roomSurface.height - 2 * Theme.space12
                            radius: Theme.space2
                            color: channelCard.appliedAccent !== "" ? channelCard.appliedAccent : Theme.divider
                        }
                        Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                }
            }
        }

        Text {
            visible: root.hasServer && channelCards.count === 0
            text: qsTr("There are no voice channels here yet.")
            color: Theme.textFaint
            font.pixelSize: Theme.fontBody
        }

        ColumnLayout {
            visible: root.hasServer
            spacing: Theme.space12
            Layout.fillWidth: true
            Layout.topMargin: Theme.space16

            Text {
                text: qsTr("GET YOUR SERVER GOING")
                color: Theme.textFaint
                font { pixelSize: Theme.fontCaption; weight: Font.DemiBold; letterSpacing: 0.3 }
            }
            ActionCard {
                objectName: "welcomeInvite"
                visible: root.session.directory.canInviteSelectedUsers
                         || root.session.directory.canCreateSelectedInvite
                text: qsTr("Invite your friends")
                description: qsTr("A server is better with the people you talk to.")
                iconSource: "qrc:/icons/user-plus.svg"
                onClicked: root.inviteUsersRequested()
            }
            ActionCard {
                objectName: "welcomeCreateChannel"
                visible: root.session.directory.canCreateSelectedChannel
                text: qsTr("Create a voice channel")
                description: qsTr("One room per game, team or topic.")
                iconSource: "qrc:/icons/volume.svg"
                accent: Theme.green
                onClicked: root.createChannelRequested()
            }
        }
    }
}
