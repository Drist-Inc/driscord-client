pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Messages messages
    required property App.AvatarTint avatarTint

    signal memberProfileRequested(int userId, Item anchor)

    objectName: "groupMembersPanel"
    implicitWidth: Theme.membersPanelWidth
    color: Theme.bgSecondary

    Rectangle {
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        width: 1
        color: Theme.divider
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.navigationHeaderHeight

            Text {
                objectName: "groupMembersHeading"
                textFormat: Text.PlainText
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    margins: Theme.space16
                    rightMargin: Theme.controlHeightCompact + 2 * Theme.space16
                }
                text: qsTr("Members (%1)").arg(root.messages.groupMembers.length)
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                elide: Text.ElideRight
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1
                color: Theme.divider
            }
        }

        ListView {
            id: members
            objectName: "groupSidebarMembersList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: count > 0
            model: root.visible ? root.messages.groupMembers : []
            clip: true
            boundsBehavior: Flickable.DragAndOvershootBounds
            topMargin: Theme.space8
            bottomMargin: Theme.space8
            ScrollBar.vertical: DiscordScrollBar {
                id: membersBar
            }

            delegate: ItemDelegate {
                id: member
                required property var modelData
                objectName: "groupMemberRow"
                width: members.width
                height: Theme.headerHeight
                leftInset: Theme.space8
                rightInset: Theme.space8
                leftPadding: Theme.space16
                rightPadding: membersBar.reservesSpace ? membersBar.width + Theme.space8 : Theme.space16
                verticalPadding: Theme.space4
                Accessible.role: Accessible.ListItem
                Accessible.name: [member.modelData.displayName, member.modelData.mine ? qsTr("you") : ""].filter(value => value !== "").join(", ")
                onClicked: root.memberProfileRequested(member.modelData.id, member)

                contentItem: RowLayout {
                    spacing: Theme.space8
                    AvatarBox {
                        objectName: "groupMemberAvatar"
                        avatarTint: root.avatarTint
                        avatarUrl: member.modelData.avatarUrl || ""
                        displayName: member.modelData.displayName
                        size: Theme.space32
                    }
                    SelectableLabel {
                        objectName: "groupMemberName"
                        selectionKey: String(member.modelData.id)
                        activateImmediately: true
                        onActivated: root.memberProfileRequested(member.modelData.id, member)
                        text: member.modelData.displayName
                        textFormat: Text.PlainText
                        color: member.hovered ? Theme.textStrong : Theme.textNormal
                        font { pixelSize: Theme.fontMd; weight: member.modelData.mine ? Font.DemiBold : Font.Normal }
                        elide: Text.ElideRight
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
                    radius: Theme.radiusControl
                    color: member.hovered ? Theme.bgHover : member.modelData.mine ? Theme.bgCard : "transparent"
                    border { width: member.visualFocus ? 1 : 0; color: Theme.focusRing }
                }
            }
        }

        Text {
            objectName: "groupMembersEmptyState"
            visible: members.count === 0
            text: qsTr("No members to show.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.space16
        }
    }
}
