pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// Direct conversations, shared by Home and the sidebar.
Item {
    id: root

    required property App.Messages messages
    required property App.AvatarTint avatarTint

    signal conversationRequested(int userId)
    signal groupRequested(int conversationId)
    signal groupSettingsRequested(int conversationId)
    signal groupClearHistoryRequested(int conversationId)
    signal searchRequested

    objectName: "directList"
    implicitWidth: Theme.membersPanelWidth

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            objectName: "directSearchHeader"
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.navigationHeaderHeight

            AbstractButton {
                id: search
                objectName: "directSearchButton"
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: Theme.space12
                    rightMargin: Theme.space12
                }
                height: Theme.controlHeight
                text: qsTr("Search in this conversation")
                Accessible.name: text
                onClicked: root.searchRequested()

                HoverHandler {
                    cursorShape: Qt.PointingHandCursor
                }

                background: Rectangle {
                    radius: Theme.radiusControl
                    color: search.down ? Theme.bgSelected
                        : search.hovered ? Theme.bgHover : Theme.bgTertiary
                    border {
                        width: 1
                        color: search.visualFocus ? Theme.focusRing : Theme.popupBorder
                    }
                }
                contentItem: Item {
                    RowLayout {
                        id: searchContent
                        objectName: "directSearchContent"
                        anchors.centerIn: parent
                        height: parent.height
                        spacing: Theme.space8
                        width: Math.min(searchIcon.width + spacing + searchLabel.implicitWidth, parent.width)

                        IconBox {
                            id: searchIcon
                            source: "qrc:/icons/search.svg"
                            color: Theme.textMuted
                            size: 14
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text {
                            id: searchLabel
                            objectName: "directSearchLabel"
                            textFormat: Text.PlainText
                            text: search.text
                            color: Theme.textDim
                            elide: Text.ElideRight
                            font.pixelSize: Theme.fontMd
                            verticalAlignment: Text.AlignVCenter
                            Layout.alignment: Qt.AlignVCenter
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: Math.max(0, searchContent.width - searchIcon.width - searchContent.spacing)
                            Layout.maximumWidth: Math.max(0, searchContent.width - searchIcon.width - searchContent.spacing)
                        }
                    }
                }
            }
            Rectangle {
                anchors {
                    left: parent.left
                    right: parent.right
                    bottom: parent.bottom
                }
                height: 1
                color: Theme.divider
            }
        }

        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.topMargin: Theme.space12

            Text {
                objectName: "directHeading"
                text: qsTr("CONVERSATIONS")
                color: Theme.textMuted
                elide: Text.ElideRight
                font {
                    pixelSize: Theme.fontSm
                    weight: Font.DemiBold
                    letterSpacing: 0.2
                }
                Layout.fillWidth: true
            }
            IconButton {
                objectName: "directNewButton"
                implicitWidth: 20
                implicitHeight: 20
                padding: Theme.space2
                iconSize: 16
                iconColor: Theme.textMuted
                icon.source: "qrc:/icons/plus.svg"
                ToolTip.visible: hovered
                ToolTip.text: qsTr("New conversation")
                Accessible.name: ToolTip.text
                onClicked: root.searchRequested()
            }
        }

        ListView {
            id: list
            objectName: "directRows"
            visible: count > 0
            model: root.messages.conversations
            reuseItems: true
            spacing: Theme.space2
            topMargin: Theme.space8
            bottomMargin: Theme.space8
            clip: true
            boundsBehavior: Flickable.DragAndOvershootBounds
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollBar.vertical: DiscordScrollBar {
                thin: true
                revealed: listHover.hovered
            }

            HoverHandler {
                id: listHover
            }

            delegate: AbstractButton {
                id: row

                required property int id
                required property bool savedMessages
                required property int groupId
                required property string displayName
                required property string avatarUrl
                required property string serverTag
                required property string serverTagIcon
                required property string serverTagColor
                required property string serverTagServerName
                required property string status
                required property bool unread
                required property bool selected

                readonly property bool present: row.status === "online" || row.status === "dnd" || row.status === "unknown"
                readonly property string statusLabel: row.savedMessages ? "" : row.groupId > 0 ? qsTr("group") : row.status === "dnd" ? qsTr("Do not disturb") : row.status === "online" ? qsTr("online") : row.status === "unknown" ? "" : qsTr("offline")
                readonly property color surface: row.selected ? Theme.bgSelected : row.hovered ? Theme.bgHover : Theme.bgSecondary

                objectName: "directRow"
                width: list.width
                height: 44
                leftInset: Theme.space8
                rightInset: Theme.space8
                leftPadding: Theme.space16
                rightPadding: Theme.space16
                Accessible.role: Accessible.ListItem
                Accessible.name: [row.displayName, row.statusLabel, row.unread ? qsTr("unread") : ""].filter(part => part !== "").join(", ")
                Keys.onReturnPressed: row.clicked()
                Keys.onPressed: event => {
                    if (row.groupId > 0 && (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && event.modifiers & Qt.ShiftModifier))) {
                        root.openGroupMenu(row, row.width / 2, row.height / 2, row.groupId);
                        event.accepted = true;
                    }
                }
                onClicked: {
                    if (row.groupId > 0)
                        root.groupRequested(row.groupId);
                    else
                        root.conversationRequested(row.id);
                }

                HoverHandler {
                    cursorShape: Qt.PointingHandCursor
                }
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.RightButton
                    enabled: row.groupId > 0
                    onClicked: mouse => root.openGroupMenu(row, mouse.x, mouse.y, row.groupId)
                }

                background: Rectangle {
                    objectName: "directRowBackground"
                    radius: Theme.radiusControl
                    color: row.selected || row.hovered ? row.surface : "transparent"
                    border {
                        width: row.visualFocus ? 1 : 0
                        color: Theme.focusRing
                    }
                }
                contentItem: RowLayout {
                    spacing: Theme.space12

                    AvatarBox {
                        objectName: "directRowAvatar"
                        visible: !row.savedMessages
                        avatarTint: root.avatarTint
                        avatarUrl: row.avatarUrl
                        displayName: row.displayName
                        status: row.status
                        statusBackground: row.surface
                        size: Theme.space32
                    }
                    IconBox {
                        visible: row.savedMessages
                        source: "qrc:/icons/star.svg"
                        color: Theme.brand
                        size: Theme.space32
                    }
                    SelectableLabel {
                        id: rowName
                        objectName: "directRowName"
                        selectionKey: row.groupId > 0 ? "group:" + row.groupId : "user:" + row.id
                        onActivated: row.clicked()
                        onContextMenuRequested: (x, y) => {
                            if (row.groupId > 0) {
                                const point = rowName.mapToItem(row, x, y)
                                root.openGroupMenu(row, point.x, point.y, row.groupId)
                            }
                        }
                        text: row.displayName
                        textFormat: Text.PlainText
                        color: row.selected || row.unread || row.present ? Theme.textStrong : Theme.textMuted
                        elide: Text.ElideRight
                        font {
                            pixelSize: Theme.fontMd
                            weight: row.unread ? Font.Bold : Font.Medium
                        }
                        Layout.fillWidth: true
                    }
                    ServerTagBadge {
                        objectName: "directRowServerTag"
                        visible: row.serverTag !== ""
                        tagText: row.serverTag
                        icon: row.serverTagIcon
                        tagColor: row.serverTagColor
                        serverName: row.serverTagServerName
                    }
                    Rectangle {
                        objectName: "directRowUnread"
                        visible: row.unread
                        radius: width / 2
                        color: Theme.textStrong
                        Layout.preferredWidth: Theme.space8
                        Layout.preferredHeight: Theme.space8
                    }
                }
            }
        }

        Text {
            objectName: "directEmpty"
            visible: list.count === 0
            text: qsTr("No conversations yet.")
            color: Theme.textMuted
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontBody
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.space16
        }
    }

    Menu {
        id: groupMenu
        objectName: "groupConversationMenu"
        property bool immediateClose: false
        property Transition closeTransition: SurfaceExitTransition {}
        enter: SurfaceEnterTransition {}
        exit: groupMenu.immediateClose ? null : groupMenu.closeTransition
        parent: Overlay.overlay
        property int conversationId: -1
        property point clickPoint
        x: parent ? Math.max(Theme.space8, Math.min(clickPoint.x, parent.width - width - Theme.space8)) : 0
        y: parent ? Math.max(Theme.space8, Math.min(clickPoint.y, parent.height - height - Theme.space8)) : 0
        width: Theme.membersPanelWidth
        padding: Theme.space4
        onAboutToShow: groupMenu.immediateClose = false
        background: Rectangle {
            color: Theme.popup
            radius: Theme.radiusControl
            border.color: Theme.popupBorder
            border.width: Theme.popupOutlineWidth
        }
        component GroupMenuItem: MenuItem {
            id: action
            property bool danger: false
            readonly property bool lit: action.enabled && (action.hovered || action.visualFocus)
            implicitHeight: Theme.controlHeightCompact
            leftPadding: Theme.space12
            rightPadding: Theme.space12
            hoverEnabled: true
            contentItem: Text {
                text: action.text
                textFormat: Text.PlainText
                color: !action.enabled ? Theme.textFaint : action.lit ? Theme.textOnAccent
                    : action.danger ? Theme.dangerText : Theme.textNormal
                font.pixelSize: Theme.fontMd
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                radius: Theme.radiusControl
                color: action.lit ? action.danger ? Theme.danger : Theme.brand : "transparent"
            }
        }
        GroupMenuItem {
            objectName: "groupContextSettingsAction"
            text: qsTr("Settings")
            onTriggered: {
                const conversationId = groupMenu.conversationId;
                groupMenu.immediateClose = true;
                groupMenu.close();
                root.groupSettingsRequested(conversationId);
            }
        }
        MenuSeparator {
            topPadding: Theme.space4
            bottomPadding: Theme.space4
            leftPadding: 0
            rightPadding: 0
            contentItem: Rectangle {
                implicitHeight: 1
                color: Theme.popupBorder
            }
        }
        GroupMenuItem {
            objectName: "groupContextClearHistoryAction"
            text: qsTr("Clear history")
            danger: true
            enabled: !root.messages.groupHistoryClearing
            onTriggered: {
                const conversationId = groupMenu.conversationId;
                groupMenu.immediateClose = true;
                groupMenu.close();
                root.groupClearHistoryRequested(conversationId);
            }
        }
    }

    function openGroupMenu(anchor: Item, x: real, y: real, conversationId: int) {
        groupMenu.conversationId = conversationId;
        groupMenu.clickPoint = anchor.mapToItem(groupMenu.parent, x, y);
        groupMenu.open();
    }
}
