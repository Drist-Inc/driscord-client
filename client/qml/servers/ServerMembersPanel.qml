pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Directory directory
    required property App.AvatarTint avatarTint

    property ServerMembersSearchDefinition searchDefinition: ServerMembersSearchDefinition { directory: root.directory }

    readonly property int memberCount: root.directory.memberCount

    signal memberProfileRequested(int userId, Item anchor)

    objectName: "serverMembersPanel"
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
                objectName: "serverMembersHeading"
                textFormat: Text.PlainText
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Theme.space16; rightMargin: Theme.controlHeightCompact + 2 * Theme.space16 }
                text: qsTr("Members (%1)").arg(root.memberCount)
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
            id: membersList
            objectName: "serverMembersList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !root.directory.membersLoading && count > 0
            model: root.visible ? root.directory.memberModel : null
            reuseItems: root.visible
            clip: true
            boundsBehavior: Flickable.DragAndOvershootBounds
            topMargin: Theme.space8
            bottomMargin: Theme.space8
            ScrollBar.vertical: DiscordScrollBar {
                id: membersBar
                objectName: "serverMembersScrollBar"
            }

            delegate: Item {
                id: member
                required property int id
                required property string displayName
                required property string username
                required property string avatarUrl
                required property string avatarFrame
                required property string displayNameStyle
                required property string displayNameFont
                required property string displayNameColor
                required property bool isYou
                required property bool inVoice
                required property string channelName
                required property string section
                required property bool startsSection
                required property int sectionCount
                required property string status
                required property var activity
                required property string roleLabel
                required property string roleColor
                required property string serverTag
                required property string serverTagIcon
                required property string serverTagColor
                required property string serverTagServerName
                readonly property bool available: member.status === "online" || member.status === "dnd" || member.status === "unknown"
                readonly property bool offline: !member.available
                readonly property string statusLabel: member.status === "online" ? qsTr("Online")
                    : member.status === "invisible" ? qsTr("Invisible")
                    : member.status === "dnd" ? qsTr("Do not disturb")
                    : member.status === "unknown" ? qsTr("Status unavailable") : qsTr("Offline")
                readonly property string activityLabel: {
                    if (!member.available)
                        return ""
                    const labels = []
                    if (member.activity.streaming)
                        labels.push(qsTr("Streaming"))
                    if (member.activity.watching)
                        labels.push(qsTr("Watching"))
                    if (labels.length > 0)
                        return labels.join(", ")
                    if (member.inVoice)
                        return member.channelName
                    return member.activity.voiceChannelId > 0 ? qsTr("In voice chat") : ""
                }
                readonly property int rowHeight: Theme.headerHeight

                objectName: "serverMemberRow"
                width: membersList.width
                height: member.rowHeight + (member.startsSection ? Theme.space32 : 0)
                Accessible.role: Accessible.ListItem
                Accessible.name: [member.displayName, member.isYou ? qsTr("you") : "", member.roleLabel,
                                  member.statusLabel, member.activityLabel].filter(value => value !== "").join(", ")

                Text {
                    objectName: "serverMembersSection"
                    visible: member.startsSection
                    anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: Theme.space16; rightMargin: Theme.space16; topMargin: Theme.space12 }
                    text: qsTr("%1 (%2)").arg(member.section).arg(member.sectionCount)
                    textFormat: Text.PlainText
                    color: Theme.textFaint
                    font { pixelSize: Theme.fontCaption; weight: Font.DemiBold }
                    elide: Text.ElideRight
                }

                Rectangle {
                    id: memberBackground
                    objectName: "serverMemberBackground"
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: Theme.space8; rightMargin: Theme.space8 }
                    height: member.rowHeight
                    radius: Theme.radiusControl
                    color: rowHover.hovered ? Theme.bgHover : member.isYou ? Theme.bgCard : "transparent"
                    HoverHandler { id: rowHover }
                    TapHandler {
                        onTapped: eventPoint => {
                            const point = memberName.mapFromItem(memberBackground, eventPoint.position.x, eventPoint.position.y);
                            if (!memberName.contains(point))
                                root.memberProfileRequested(member.id, memberBackground);
                        }
                    }

                    RowLayout {
                        anchors { fill: parent; leftMargin: Theme.space8; rightMargin: membersBar.reservesSpace ? membersBar.width : Theme.space8; topMargin: Theme.space4; bottomMargin: Theme.space4 }
                        spacing: Theme.space8

                        AvatarBox {
                            objectName: "serverMemberAvatar"
                            avatarTint: root.avatarTint
                            avatarUrl: member.avatarUrl
                            displayName: member.displayName
                            decoration: member.avatarFrame
                            status: member.status
                            statusBackground: rowHover.hovered ? Theme.bgHover : member.isYou ? Theme.bgCard : root.color
                            size: Theme.space32
                            Layout.preferredWidth: Theme.space32
                            Layout.preferredHeight: Theme.space32
                            opacity: member.offline ? 0.45 : 1
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.rightMargin: memberTagLoader.visible ? memberTagLoader.implicitWidth + Theme.space16 : 0
                            spacing: Theme.space2

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space4
                                SelectableLabel {
                                    id: memberName
                                    objectName: "serverMemberName"
                                    selectionKey: String(member.id)
                                    activateImmediately: true
                                    onActivated: root.memberProfileRequested(member.id, memberBackground)
                                    text: member.displayName
                                    textFormat: Text.PlainText
                                    color: member.roleColor !== "" ? member.roleColor
                                        : member.available ? (rowHover.hovered ? Theme.textStrong : Theme.textNormal)
                                        : rowHover.hovered ? Theme.textMuted : Theme.textFaint
                                    decoration: Theme.displayNameDecoration(member.displayNameStyle, member.displayNameFont, member.displayNameColor)
                                    surfaceColor: memberBackground.color.a > 0 ? memberBackground.color : root.color
                                    opacity: member.offline && member.roleColor !== "" ? 0.55 : 1
                                    font { pixelSize: Theme.fontMd; weight: member.isYou ? Font.DemiBold : Font.Normal }
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }

                            Loader {
                                active: member.activityLabel !== ""
                                visible: active
                                Layout.fillWidth: true
                                sourceComponent: RowLayout {
                                    spacing: Theme.space4
                                    Image {
                                        objectName: "serverMemberActivityIcon"
                                        source: member.activity.streaming ? "qrc:/icons/monitor.svg"
                                            : member.activity.watching ? "qrc:/icons/eye.svg" : "qrc:/icons/volume.svg"
                                        sourceSize: Qt.size(Theme.fontMd * 2, Theme.fontMd * 2)
                                        fillMode: Image.PreserveAspectFit
                                        asynchronous: true
                                        Layout.preferredWidth: Theme.fontMd
                                        Layout.preferredHeight: Theme.fontMd
                                        opacity: 0.7
                                    }
                                    Text {
                                        id: memberDetail
                                        objectName: "serverMemberDetail"
                                        text: member.activityLabel
                                        textFormat: Text.PlainText
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                        HoverHandler { id: detailHover }
                                        Loader {
                                            active: detailHover.hovered && member.available && member.inVoice && member.channelName !== ""
                                            sourceComponent: PlainToolTip {
                                                objectName: "serverMemberChannelTooltip"
                                                parent: memberDetail
                                                visible: true
                                                text: member.channelName
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Loader {
                        id: memberTagLoader
                        active: member.serverTag !== ""
                        visible: active
                        anchors {
                            right: parent.right
                            rightMargin: Theme.space16
                            verticalCenter: parent.verticalCenter
                        }
                        sourceComponent: ServerTagBadge {
                            objectName: "serverMemberTag"
                            tagText: member.serverTag
                            icon: member.serverTagIcon
                            tagColor: member.serverTagColor
                            serverName: member.serverTagServerName
                        }
                    }
                }
            }
        }

        ColumnLayout {
            visible: root.directory.membersLoading || root.memberCount === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.space16
            spacing: Theme.space12
            Item { Layout.fillHeight: true }
            BusyIndicator {
                objectName: "serverMembersLoading"
                visible: root.directory.membersLoading
                running: visible && root.visible
                Layout.alignment: Qt.AlignHCenter
            }
            Text {
                objectName: "serverMembersEmptyState"
                text: root.directory.membersLoading ? qsTr("Loading members...") : qsTr("No members to show.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Item { Layout.fillHeight: true }
        }
    }
}
