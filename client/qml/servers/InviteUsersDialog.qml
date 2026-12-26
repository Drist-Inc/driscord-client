pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.AvatarTint avatarTint
    required property App.Directory directory
    property int openedServerId: -1

    objectName: "inviteUsersDialog"
    title: qsTr("Invite people")
    preferredWidth: 540
    preferredHeight: root.directory.canInviteSelectedUsers ? 620 : root.directory.inviteError !== "" ? 430 : 380
    acceptText: qsTr("Done")
    acceptVariant: "neutral"

    onAboutToShow: {
        root.openedServerId = root.directory.selectedServerId;
        invitesPanel.reset();
        invitesPanel.restoreCreated();
        root.directory.loadOwnInvite();
    }
    onOpened: {
        if (root.directory.canInviteSelectedUsers) {
            root.directory.userSearch = "";
            root.directory.loadUsers();
            Qt.callLater(() => inviteSearchField.forceActiveFocus());
        }
    }
    onAboutToHide: root.directory.cancelUserInvites()
    onClosed: invitesPanel.reset()

    Connections {
        target: root.directory
        function onSelectionChanged() {
            if (root.visible && root.openedServerId !== root.directory.selectedServerId)
                root.close();
        }
        function onRolesChanged() {
            if (root.visible && !root.directory.canInviteSelectedUsers && !root.directory.canCreateSelectedInvite)
                root.close();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space12

        ServerInvitesPanel {
            id: invitesPanel
            objectName: "serverInvitesPanel"
            directory: root.directory
            management: false
            followCreatedInvite: true
            Layout.fillWidth: true
            Layout.fillHeight: invitesPanel.creationExpanded || !root.directory.canInviteSelectedUsers
        }

        ColumnLayout {
            visible: root.directory.canInviteSelectedUsers && !invitesPanel.creationExpanded
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.space8

            Text {
                text: qsTr("Send a server invitation in a direct message. They can choose to join.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            DiscordTextField {
                id: inviteSearchField
                objectName: "inviteSearchField"
                placeholderText: qsTr("Search by name or username")
                text: root.directory.userSearch
                Accessible.name: qsTr("Search users by name or username")
                Layout.fillWidth: true
                onTextChanged: root.directory.userSearch = text
            }

            Rectangle {
                color: Theme.bgSecondary
                radius: Theme.radiusSurface
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: usersList
                    objectName: "inviteUsersList"
                    anchors {
                        fill: parent
                        margins: Theme.space8
                    }
                    clip: true
                    spacing: Theme.space2
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    model: root.directory.users

                    delegate: Rectangle {
                        id: userRow
                        required property var modelData
                        width: usersList.width
                        height: Theme.controlHeight + Theme.space8
                        radius: Theme.radiusControl
                        color: rowHover.hovered ? Theme.bgHover : "transparent"

                        HoverHandler {
                            id: rowHover
                        }

                        RowLayout {
                            spacing: Theme.space12
                            anchors {
                                fill: parent
                                leftMargin: Theme.space12
                                rightMargin: usersBar.reservesSpace ? usersBar.width + Theme.space8 : Theme.space8
                            }

                            AvatarBox {
                                avatarTint: root.avatarTint
                                size: Theme.space32
                                displayName: userRow.modelData.displayName
                                avatarUrl: userRow.modelData.avatarUrl
                            }
                            ColumnLayout {
                                spacing: Theme.space2
                                Layout.fillWidth: true
                                Text {
                                    text: userRow.modelData.displayName
                                    textFormat: Text.PlainText
                                    color: Theme.textStrong
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                    font {
                                        pixelSize: Theme.fontMd
                                        weight: Font.DemiBold
                                    }
                                }
                                Text {
                                    text: "@" + userRow.modelData.username
                                    textFormat: Text.PlainText
                                    color: Theme.textFaint
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }
                            DiscordButton {
                                objectName: "inviteUserButton"
                                text: userRow.modelData.inviteSent ? qsTr("Sent")
                                      : userRow.modelData.invitePending ? qsTr("Sending...") : qsTr("Invite")
                                enabled: !userRow.modelData.invitePending && !userRow.modelData.inviteSent
                                compact: true
                                onClicked: root.directory.inviteUser(userRow.modelData.id)
                            }
                        }
                    }

                    ScrollBar.vertical: DiscordScrollBar {
                        id: usersBar
                        thin: true
                        revealed: usersHover.hovered
                    }
                    HoverHandler {
                        id: usersHover
                    }
                }

                Text {
                    anchors.centerIn: parent
                    objectName: "inviteUsersEmpty"
                    visible: usersList.count === 0
                    text: root.directory.usersSearched ? qsTr("No users found") : qsTr("Type a name to search")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontBody
                }
            }
        }
    }
}
