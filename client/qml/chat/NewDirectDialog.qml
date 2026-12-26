pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Session session
    required property App.AvatarTint avatarTint
    property var selectedUsers: []
    property bool addMembers: false
    property int conversationId: -1
    signal conversationOpened()

    objectName: "newDirectDialog"
    title: addMembers ? qsTr("Add group members") : qsTr("New conversation")
    preferredWidth: 480
    preferredHeight: 520
    acceptText: qsTr("Close")
    acceptVariant: "neutral"

    onAboutToShow: {
        root.conversationId = root.session.messages.groupId;
        root.selectedUsers = [];
        nameField.text = "";
        root.session.directory.userSearch = "";
        root.session.directory.loadUsers();
    }

    onOpened: {
        Qt.callLater(() => searchField.forceActiveFocus());
    }

    Connections {
        target: root.session.messages
        function onPlaceChanged() {
            if (!root.visible || !root.addMembers)
                return;
            if (root.session.messages.groupId !== root.conversationId) {
                root.close();
                return;
            }
            root.selectedUsers = root.selectedUsers.filter(id => !root.session.messages.groupMembers.some(member => member.id === id));
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space8

        DiscordTextField {
            id: searchField
            objectName: "newDirectSearchField"
            placeholderText: qsTr("Search by name or username")
            text: root.session.directory.userSearch
            Accessible.name: qsTr("Search users by name or username")
            Layout.fillWidth: true
            onTextChanged: root.session.directory.userSearch = text
        }

        DiscordTextField {
            id: nameField
            objectName: "newGroupNameField"
            visible: !root.addMembers && root.selectedUsers.length > 1
            placeholderText: qsTr("Group name (optional)")
            maximumLength: root.session.messages.maxGroupNameLength
            Layout.fillWidth: true
        }

        RowLayout {
            visible: root.selectedUsers.length > 0
            Layout.fillWidth: true
            Text {
                textFormat: Text.PlainText
                text: qsTr("%n selected", "", root.selectedUsers.length)
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                Layout.fillWidth: true
            }
            DiscordButton {
                objectName: "newConversationCreateButton"
                variant: "primary"
                text: root.addMembers ? qsTr("Add members") : root.selectedUsers.length > 1 ? qsTr("Create group") : qsTr("Message")
                compact: true
                enabled: root.selectedUsers.length > 0 && (!root.addMembers
                    || (!root.session.messages.groupSaving && root.selectedUsers.length
                        <= root.session.messages.maxGroupMembers - root.session.messages.groupMembers.length))
                onClicked: {
                    if (root.addMembers) {
                        root.session.messages.addGroupMembers(root.selectedUsers);
                    } else if (root.selectedUsers.length === 1) {
                        root.session.openDirect(root.selectedUsers[0]);
                        root.conversationOpened();
                    } else {
                        root.session.messages.createGroup(root.selectedUsers, nameField.text);
                    }
                    root.close();
                }
            }
        }

        Rectangle {
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: usersList
                objectName: "newDirectUsersList"
                anchors {
                    fill: parent
                    margins: Theme.space8
                }
                clip: true
                spacing: Theme.space2
                boundsBehavior: Flickable.DragAndOvershootBounds
                model: root.session.directory.users

                delegate: Rectangle {
                    id: userRow
                    required property var modelData
                    readonly property bool stacked: usersList.width < Theme.dp(260)
                    width: usersList.width
                    height: Math.max(Theme.controlHeight + Theme.space8, rowGrid.implicitHeight + Theme.space8)
                    radius: Theme.radiusControl
                    color: rowHover.hovered ? Theme.bgHover : "transparent"

                    HoverHandler {
                        id: rowHover
                    }

                    GridLayout {
                        id: rowGrid
                        columns: userRow.stacked ? 1 : 2
                        columnSpacing: Theme.space8
                        rowSpacing: Theme.space4
                        anchors {
                            left: parent.left
                            right: parent.right
                            verticalCenter: parent.verticalCenter
                            leftMargin: userRow.stacked ? Theme.space8 : Theme.space12
                            rightMargin: usersBar.reservesSpace ? usersBar.width + Theme.space8 : Theme.space8
                        }

                        RowLayout {
                            spacing: Theme.space8
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0

                            AvatarBox {
                                avatarTint: root.avatarTint
                                size: Theme.space32
                                displayName: userRow.modelData.displayName
                                avatarUrl: userRow.modelData.avatarUrl
                            }
                            ColumnLayout {
                                spacing: Theme.space2
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Text {
                                    text: userRow.modelData.displayName
                                    textFormat: Text.PlainText
                                    color: Theme.textStrong
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    font {
                                        pixelSize: Theme.fontMd
                                        weight: Font.DemiBold
                                    }
                                }
                                Text {
                                    text: "@" + userRow.modelData.username
                                    textFormat: Text.PlainText
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                }
                            }
                        }
                        DiscordButton {
                            objectName: "newDirectMessageButton"
                            readonly property bool selected: root.selectedUsers.indexOf(userRow.modelData.id) >= 0
                            readonly property bool member: root.addMembers && root.session.messages.groupMembers.some(person => person.id === userRow.modelData.id)
                            text: member ? qsTr("Member") : selected ? qsTr("Selected") : qsTr("Select")
                            enabled: !member && userRow.modelData.id !== root.session.profile.id && (selected || root.selectedUsers.length < root.session.messages.maxGroupMembers - (root.addMembers ? root.session.messages.groupMembers.length : 1))
                            compact: true
                            Layout.alignment: userRow.stacked ? Qt.AlignRight : Qt.AlignVCenter
                            onClicked: {
                                const ids = root.selectedUsers.slice();
                                const at = ids.indexOf(userRow.modelData.id);
                                if (at >= 0)
                                    ids.splice(at, 1);
                                else
                                    ids.push(userRow.modelData.id);
                                root.selectedUsers = ids;
                            }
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
                objectName: "newDirectEmpty"
                visible: usersList.count === 0
                text: root.session.directory.usersSearched ? qsTr("No users found") : qsTr("Type a name to search")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }
    }
}
