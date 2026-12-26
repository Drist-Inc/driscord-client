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
    property bool mobile: Platform.isMobile
    property int conversationId: -1
    property string page: "overview"
    property string loadedName: ""
    readonly property bool renamable: !root.session.messages.groupSaving
        && nameField.text.trim().length > 0 && nameField.text.trim() !== root.session.messages.groupName
    signal memberProfileRequested(int userId, Item anchor)

    objectName: "groupConversationDialog"
    title: qsTr("Group settings")
    preferredWidth: Overlay.overlay ? Math.max(1, Math.min(780, Overlay.overlay.width - (root.mobile ? Theme.space16 : Theme.space32))) : 780
    preferredHeight: Overlay.overlay ? Math.max(1, Math.min(660, Overlay.overlay.height - (root.mobile ? Theme.space16 : Theme.space32))) : 660
    leftPadding: root.mobile ? Theme.space16 : Theme.space24
    rightPadding: root.mobile ? Theme.space16 : Theme.space24
    acceptText: qsTr("Close")
    acceptVariant: "neutral"
    footerLeading: DiscordButton {
        objectName: "groupLeaveButton"
        text: qsTr("Leave group")
        variant: "danger"
        enabled: !root.session.messages.groupSaving
        onClicked: leaveConfirmation.open()
    }

    onAboutToShow: {
        root.conversationId = root.session.messages.groupId;
        root.loadedName = root.session.messages.groupName;
        nameField.text = root.loadedName;
        if (root.mobile) {
            root.contentItem.forceActiveFocus(Qt.PopupFocusReason);
            InputMethod.hide();
        }
    }
    onClosed: {
        addMembersDialog.close();
        leaveConfirmation.close();
    }

    Connections {
        target: root.session.messages
        function onPlaceChanged() {
            if (!root.visible)
                return;
            if (root.session.messages.groupId !== root.conversationId) {
                root.close();
                return;
            }
            if (nameField.text === root.loadedName || nameField.text.trim() === root.session.messages.groupName)
                nameField.text = root.session.messages.groupName;
            root.loadedName = root.session.messages.groupName;
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space12

        Flickable {
            id: tabsViewport
            objectName: "groupSettingsTabsViewport"
            Layout.fillWidth: true
            implicitHeight: tabs.implicitHeight
            contentWidth: tabs.width
            contentHeight: tabs.height
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds
            interactive: root.mobile
            clip: true
            ScrollBar.horizontal: DiscordScrollBar { policy: ScrollBar.AlwaysOff }

            Flow {
                id: tabs
                width: root.mobile ? implicitWidth : tabsViewport.width
                height: root.mobile ? Theme.controlHeightCompact : implicitHeight
                flow: root.mobile ? Flow.TopToBottom : Flow.LeftToRight
                spacing: Theme.space8
                DiscordButton {
                    objectName: "groupOverviewTab"
                    text: qsTr("Overview")
                    compact: root.mobile
                    variant: root.page === "overview" ? "neutral" : "secondary"
                    onClicked: root.page = "overview"
                }
                DiscordButton {
                    objectName: "groupMembersTab"
                    text: qsTr("Members")
                    compact: root.mobile
                    variant: root.page === "members" ? "neutral" : "secondary"
                    onClicked: root.page = "members"
                }
                DiscordButton {
                    objectName: "groupNotificationsTab"
                    text: qsTr("Notifications")
                    compact: root.mobile
                    variant: root.page === "notifications" ? "neutral" : "secondary"
                    onClicked: root.page = "notifications"
                }
            }
        }

        ColumnLayout {
            objectName: "groupOverviewPage"
            visible: root.page === "overview"
            spacing: Theme.space12
            Layout.fillWidth: true
            Layout.fillHeight: true

            RowLayout {
                spacing: Theme.space16
                Layout.fillWidth: true
                AvatarBox {
                    avatarTint: root.avatarTint
                    displayName: root.session.messages.title
                    size: 80
                }
                ColumnLayout {
                    spacing: Theme.space4
                    Layout.fillWidth: true
                    Text {
                        text: root.session.messages.title
                        textFormat: Text.PlainText
                        color: Theme.textStrong
                        font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        textFormat: Text.PlainText
                        text: qsTr("%n members", "", root.session.messages.groupMembers.length)
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                }
            }
            Text {
                text: qsTr("Group name")
                color: Theme.textMuted
                font { pixelSize: Theme.fontCaption; bold: true }
            }
            RowLayout {
                spacing: Theme.space8
                Layout.fillWidth: true
                DiscordTextField {
                    id: nameField
                    objectName: "groupNameField"
                    placeholderText: root.session.messages.title
                    maximumLength: root.session.messages.maxGroupNameLength
                    enabled: !root.session.messages.groupSaving
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Group name")
                    onAccepted: if (root.renamable) root.session.messages.renameGroup(nameField.text.trim())
                }
                DiscordButton {
                    objectName: "groupRenameButton"
                    variant: "primary"
                    text: qsTr("Save")
                    enabled: root.renamable
                    onClicked: root.session.messages.renameGroup(nameField.text.trim())
                }
            }
            Item { Layout.fillHeight: true }
        }

        ColumnLayout {
            visible: root.page === "members"
            spacing: Theme.space12
            Layout.fillWidth: true
            Layout.fillHeight: true

            RowLayout {
                Layout.fillWidth: true
                Text {
                    textFormat: Text.PlainText
                    text: qsTr("%n members", "", root.session.messages.groupMembers.length)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    Layout.fillWidth: true
                }
                DiscordButton {
                    objectName: "groupAddMembersButton"
                    text: qsTr("Add members")
                    enabled: !root.session.messages.groupSaving
                        && root.session.messages.groupMembers.length < root.session.messages.maxGroupMembers
                    onClicked: addMembersDialog.open()
                }
            }
            ListView {
                id: members
                objectName: "groupMembersList"
                model: root.session.messages.groupMembers
                clip: true
                boundsBehavior: Flickable.DragAndOvershootBounds
                Layout.fillWidth: true
                Layout.fillHeight: true
                ScrollBar.vertical: DiscordScrollBar {
                    id: membersBar
                }
                delegate: ItemDelegate {
                    id: member
                    required property var modelData
                    objectName: "groupSettingsMember_" + member.modelData.id
                    width: members.width
                    height: Theme.headerHeight
                    rightPadding: membersBar.reservesSpace ? membersBar.width + Theme.space8 : Theme.space12
                    onClicked: root.memberProfileRequested(member.modelData.id, member)
                    contentItem: RowLayout {
                        spacing: Theme.space8
                        AvatarBox {
                            avatarTint: root.avatarTint
                            displayName: member.modelData.displayName
                            avatarUrl: member.modelData.avatarUrl || ""
                            size: Theme.space32
                        }
                        Text {
                            text: member.modelData.displayName
                            textFormat: Text.PlainText
                            color: Theme.textNormal
                            elide: Text.ElideRight
                            font.pixelSize: Theme.fontMd
                            Layout.fillWidth: true
                        }
                        Text {
                            visible: member.modelData.mine
                            text: qsTr("You")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                        }
                    }
                    background: Rectangle {
                        color: member.hovered ? Theme.bgHover : "transparent"
                        radius: Theme.radiusControl
                    }
                }
            }
        }

        MessageNotificationSettings {
            objectName: "groupNotificationsPage"
            visible: root.page === "notifications"
            mode: root.session.messages.notificationMode
            inheritLabel: qsTr("Use global setting")
            onModeSelected: mode => root.session.messages.notificationMode = mode
        }
    }

    NewDirectDialog {
        id: addMembersDialog
        session: root.session
        avatarTint: root.avatarTint
        addMembers: true
    }

    DiscordDialog {
        id: leaveConfirmation
        objectName: "leaveGroupDialog"
        title: qsTr("Leave group")
        preferredWidth: 400
        acceptText: qsTr("Leave group")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmLeaveGroupButton"
        acceptEnabled: !root.session.messages.groupSaving
        onAccepted: root.session.messages.leaveGroup()
        Text {
            width: parent.width
            text: qsTr("Leave %1? A member will need to add you again to rejoin.").arg(root.session.messages.title)
            textFormat: Text.PlainText
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }

    function openFor(page: string) {
        root.page = page;
        root.open();
    }
}
