pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ScrollView {
    id: root
    objectName: "channelList"

    required property App.AvatarTint avatarTint
    required property App.Media media
    required property App.VideoSinks videoSinks

    required property App.Session session
    property App.Call call: null
    property MemberRow previewRow: null
    property int previewChannelId: -1
    property bool streamPreviewBlocked: false
    onStreamPreviewBlockedChanged: {
        if (streamPreviewBlocked)
            dismissPreview()
    }

    property bool voiceCollapsed: false
    property bool textCollapsed: false
    readonly property bool hasServer: root.session.directory.selectedServerId >= 0

    signal inviteUsersRequested
    signal createChannelRequested
    signal voiceChannelRequested()
    signal callChannelRequested()
    signal spaceBroadcastRequested(string key)
    signal newMessageRequested()
    signal contentRequested()
    signal channelSettingsRequested(int channelId, string name)
    signal groupSettingsRequested(int conversationId)
    signal groupClearHistoryRequested(int conversationId)
    signal memberMenuRequested(Item row, real x, real y, var target)
    signal memberProfileRequested(int userId, Item anchor)

    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

    Component.onCompleted: followCall()
    Component.onDestruction: dismissPreview()
    Connections {
        target: root.session
        function onCallChanged() {
            root.dismissPreview()
            root.followCall()
        }
    }
    Connections {
        target: root.contentItem as Flickable
        function onContentYChanged() { root.dismissPreview() }
    }
    Connections {
        target: root.session.directory
        function onSelectionChanged() { root.dismissPreview() }
    }

    Timer {
        id: previewDelay
        interval: 300
        onTriggered: {
            if (!root.streamPreviewBlocked && root.previewRow && root.previewRow.streamHovered)
                previewLoader.active = true
        }
    }
    Timer {
        id: previewDismiss
        interval: 200
        onTriggered: {
            const popup = previewLoader.item as StreamPreview
            if (!Platform.isMobile && (!root.previewRow || !root.previewRow.streamHovered)
                    && (!popup || !popup.hovered))
                root.dismissPreview()
        }
    }
    Loader {
        id: previewLoader
        objectName: "streamPreviewLoader"
        active: false
        onLoaded: root.releasePrefetch()
        sourceComponent: StreamPreview {
            call: root.call
            session: root.session
            channelId: root.previewChannelId
            media: root.media
            videoSinks: root.videoSinks
            avatarTint: root.avatarTint
            anchorItem: root.previewRow
            key: root.previewRow ? root.previewRow.key : ""
            label: root.previewRow ? root.previewRow.label : ""
            avatarUrl: root.previewRow ? root.previewRow.avatarUrl : ""
            isYou: root.previewRow ? root.previewRow.isYou : false
            inCall: root.previewRow !== null && root.previewRow.inCall && root.call === root.session.call
            onHoveredChanged: {
                if (Platform.isMobile)
                    return
                if (hovered)
                    previewDismiss.stop()
                else
                    previewDismiss.restart()
            }
            onClosed: root.dismissPreview()
            onWatchRequested: {
                if (root.call !== null && root.call.spaceChannelId > 0 && root.previewRow?.inCall)
                    root.spaceBroadcastRequested(root.previewRow.key)
                else
                    root.callChannelRequested()
            }
            onJoinRequested: {
                const serverId = root.session.directory.selectedServerId
                const channelId = root.previewChannelId
                root.dismissPreview()
                root.session.joinVoiceChannel(serverId, channelId)
                if (Platform.isMobile)
                    root.voiceChannelRequested()
            }
        }
    }

    onPreviewRowChanged: {
        if (!previewRow)
            dismissPreview()
    }

    rightPadding: channelListBar.reservesSpace ? channelListBar.width + Theme.space8 : 0

    Binding {
        target: root.contentItem as Flickable
        property: "boundsBehavior"
        value: Flickable.DragAndOvershootBounds
    }

    ScrollBar.vertical: DiscordScrollBar {
        id: channelListBar
        parent: root
        thin: true
        revealed: root.hovered
        x: root.mirrored ? 0 : root.width - width
        y: root.topPadding
        height: root.availableHeight
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: root.hasServer && !Theme.compactLayout ? Theme.space2 : 0

        Item {
            visible: root.hasServer
            implicitHeight: Theme.compactLayout ? Theme.space4 : Theme.space8
        }

        DirectList {
            objectName: "homeDirectList"
            visible: !root.hasServer
            messages: root.session.messages
            avatarTint: root.avatarTint
            Layout.fillWidth: true
            Layout.preferredHeight: root.availableHeight - (root.hasServer ? Theme.space8 : 0)
            onConversationRequested: userId => {
                root.session.openDirect(userId)
                root.contentRequested()
            }
            onGroupRequested: conversationId => {
                root.session.openGroup(conversationId)
                root.contentRequested()
            }
            onSearchRequested: root.newMessageRequested()
            onGroupSettingsRequested: conversationId => root.groupSettingsRequested(conversationId)
            onGroupClearHistoryRequested: conversationId => root.groupClearHistoryRequested(conversationId)
        }

        Item {
            objectName: "textChannelsHeader"
            visible: root.hasServer && textChannels.count > 0
            implicitHeight: Theme.space24
            Layout.fillWidth: true

            HoverHandler { id: textHeaderHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: root.textCollapsed = !root.textCollapsed }

            RowLayout {
                spacing: Theme.space4
                anchors {
                    left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                    leftMargin: Theme.space8; rightMargin: Theme.space8
                }
                IconBox {
                    source: "qrc:/icons/chevron-down.svg"
                    size: 12
                    color: textHeaderHover.hovered ? Theme.textNormal : Theme.textFaint
                    rotation: root.textCollapsed ? -90 : 0
                    Behavior on rotation { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }
                }
                Text {
                    text: qsTr("TEXT CHANNELS")
                    color: textHeaderHover.hovered ? Theme.textNormal : Theme.textFaint
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    font { pixelSize: Theme.fontCaption; weight: Font.DemiBold; letterSpacing: 0.3 }
                    Behavior on color {
                        enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                        ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                    }
                }
            }
        }

        Repeater {
            id: textChannels
            model: root.hasServer ? root.session.messages.textChannels : null
            delegate: Rectangle {
                id: textItem
                required property int id
                required property string name
                required property bool unread
                required property bool selected
                property bool canManage: root.session.directory.canManageChannel(textItem.id)
                property bool canEditPermissions: root.session.directory.canEditChannelOverwrites(textItem.id)
                Connections {
                    target: root.session.directory
                    function onRolesChanged() {
                        textItem.canManage = root.session.directory.canManageChannel(textItem.id)
                        textItem.canEditPermissions = root.session.directory.canEditChannelOverwrites(textItem.id)
                    }
                }
                objectName: "textChannelRow"
                Accessible.role: Accessible.ListItem
                Accessible.name: textItem.name
                Accessible.selected: textItem.selected
                Accessible.onPressAction: {
                    root.session.directory.selectChannel(textItem.id)
                    root.contentRequested()
                }
                visible: !root.textCollapsed || textItem.selected
                radius: Theme.cornerRadius(Theme.radiusControl)
                color: textItem.selected || textMouse.pressed ? Theme.bgSelected
                     : textHover.hovered ? Theme.bgHover : "transparent"
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space8
                Layout.rightMargin: Theme.space8
                Layout.preferredHeight: Theme.channelHeight
                Behavior on color {
                    enabled: !textMouse.pressed && !Theme.themeTransitioning && !Theme.reducedMotion
                    ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                }

                HoverHandler { id: textHover }
                MouseArea {
                    id: textMouse
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.session.directory.selectChannel(textItem.id)
                        root.contentRequested()
                    }
                }
                Rectangle {
                    objectName: "textChannelUnreadPill"
                    visible: textItem.unread
                    x: -Theme.space8
                    width: 4
                    height: 8
                    radius: 2
                    color: Theme.textOnAccent
                    anchors.verticalCenter: parent.verticalCenter
                }
                RowLayout {
                    spacing: Theme.space8
                    anchors {
                        left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                        leftMargin: Theme.space8; rightMargin: Theme.space8
                    }
                    IconBox {
                        source: "qrc:/icons/hash.svg"
                        size: 16
                        color: textItem.unread || textHover.hovered || textItem.selected ? Theme.textNormal : Theme.textFaint
                        Behavior on color {
                            enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                            ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                        }
                    }
                    Text {
                        text: textItem.name
                        textFormat: Text.PlainText
                        color: textItem.unread || textItem.selected ? Theme.textStrong
                             : textHover.hovered ? Theme.textNormal : Theme.textFaint
                        font { pixelSize: Theme.fontMd; weight: textItem.unread ? Font.Bold : Font.Medium }
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Behavior on color {
                            enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                            ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                        }
                    }
                    IconButton {
                        objectName: "textChannelSettingsButton"
                        visible: textHover.hovered && (textItem.canManage || textItem.canEditPermissions)
                        icon.source: "qrc:/icons/settings.svg"
                        iconSize: 15
                        implicitWidth: Theme.space24; implicitHeight: Theme.space24
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Edit channel")
                        Accessible.name: ToolTip.text
                        onClicked: root.channelSettingsRequested(textItem.id, textItem.name)
                    }
                }
            }
        }

        Label {
            text: qsTr("SPACES")
            visible: root.hasServer && root.session.directory.spacesEnabled && root.session.directory.spaceChannels.length > 0
            color: Theme.textFaint
            font.pixelSize: Theme.fontCaption
            Layout.leftMargin: Theme.space16
        }
        Repeater {
            model: root.hasServer && root.session.directory.spacesEnabled ? root.session.directory.spaceChannels : []
            delegate: ColumnLayout {
                id: spaceRow
                required property var modelData
                readonly property bool joined: root.session.spaceScene.live
                    && root.session.spaceScene.serverId === root.session.directory.selectedServerId
                    && root.session.spaceScene.channelId === spaceRow.modelData.id
                readonly property bool selected: root.session.directory.selectedChannelId === spaceRow.modelData.id
                readonly property var roster: root.session.spaceRosters[String(spaceRow.modelData.id)] ?? {rooms: [], otherCount: 0}
                spacing: 0
                Layout.fillWidth: true
                Rectangle {
                    objectName: "spaceChannelRow"
                    Accessible.role: Accessible.ListItem
                    Accessible.name: spaceRow.modelData.name
                    Accessible.selected: spaceRow.selected
                    Accessible.onPressAction: {
                        root.session.joinSpace(root.session.directory.selectedServerId, spaceRow.modelData.id)
                        root.contentRequested()
                    }
                    radius: Theme.cornerRadius(Theme.radiusControl)
                    color: spaceRow.selected ? Theme.bgSelected : spaceHover.hovered ? Theme.bgHover : "transparent"
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space8
                    Layout.rightMargin: Theme.space8
                    Layout.preferredHeight: Theme.channelHeight
                    HoverHandler { id: spaceHover }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.session.joinSpace(root.session.directory.selectedServerId,spaceRow.modelData.id)
                            root.contentRequested()
                        }
                    }
                    RowLayout {
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                            leftMargin: Theme.space8; rightMargin: Theme.space8 }
                        spacing: Theme.space8
                        IconBox {
                            objectName: "spaceChannelIcon"
                            source: "qrc:/icons/space.svg"
                            size: 16
                            color: spaceRow.joined ? Theme.green : spaceRow.selected || spaceHover.hovered ? Theme.textNormal : Theme.textFaint
                        }
                        Text {
                            text: spaceRow.modelData.name
                            textFormat: Text.PlainText
                            color: spaceRow.joined || spaceRow.selected ? Theme.textStrong : spaceHover.hovered ? Theme.textNormal : Theme.textFaint
                            font { pixelSize: Theme.fontMd; weight: spaceRow.joined ? Font.DemiBold : Font.Medium }
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        IconButton {
                            objectName: "spaceInviteButton"
                            visible: spaceHover.hovered && (root.session.directory.canInviteSelectedUsers
                                || root.session.directory.canCreateSelectedInvite)
                            icon.source: "qrc:/icons/user-plus.svg"
                            iconSize: 15
                            implicitWidth: Theme.space24; implicitHeight: Theme.space24
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Invite people")
                            Accessible.name: ToolTip.text
                            onClicked: root.inviteUsersRequested()
                        }
                        IconButton {
                            objectName: "leaveSpaceButton"
                            visible: spaceRow.joined && spaceHover.hovered
                            icon.source: "qrc:/icons/phone-off.svg"
                            iconSize: 15
                            implicitWidth: Theme.space24; implicitHeight: Theme.space24
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Leave Space")
                            Accessible.name: ToolTip.text
                            onClicked: root.session.leaveSpace()
                        }
                        IconButton {
                            objectName: "spaceChannelSettingsButton"
                            visible: spaceHover.hovered && (root.session.directory.canManageChannel(spaceRow.modelData.id)
                                || root.session.directory.canEditChannelOverwrites(spaceRow.modelData.id))
                            icon.source: "qrc:/icons/settings.svg"
                            iconSize: 15
                            implicitWidth: Theme.space24; implicitHeight: Theme.space24
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Edit channel")
                            Accessible.name: ToolTip.text
                            onClicked: root.channelSettingsRequested(spaceRow.modelData.id, spaceRow.modelData.name)
                        }
                    }
                }
                Repeater {
                    model: spaceRow.roster.rooms
                    delegate: Rectangle {
                        id: roomRow
                        objectName: "spaceRoomRow"
                        required property var modelData
                        Accessible.role: Accessible.ListItem
                        Accessible.name: roomRow.modelData.name
                        Accessible.onPressAction: {
                            root.session.joinSpaceRoom(root.session.directory.selectedServerId,
                                spaceRow.modelData.id, roomRow.modelData.roomId, roomRow.modelData.floor)
                            root.contentRequested()
                        }
                        Layout.fillWidth: true
                        Layout.leftMargin: Theme.space32
                        Layout.rightMargin: Theme.space8
                        implicitHeight: 30
                        radius: Theme.cornerRadius(Theme.radiusControl)
                        color: roomHover.hovered ? Theme.bgHover : "transparent"
                        HoverHandler { id: roomHover }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.session.joinSpaceRoom(root.session.directory.selectedServerId,
                                    spaceRow.modelData.id, roomRow.modelData.roomId, roomRow.modelData.floor)
                                root.contentRequested()
                            }
                        }
                        RowLayout {
                            anchors { fill: parent; leftMargin: Theme.space4; rightMargin: Theme.space4 }
                            spacing: Theme.space4
                            Text {
                                objectName: "spaceRoomName"
                                text: roomRow.modelData.name + (roomRow.modelData.floor !== 0
                                    ? qsTr(" - Floor %1").arg(roomRow.modelData.floor) : "")
                                textFormat: Text.PlainText
                                color: Theme.textFaint
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Row {
                                spacing: -Theme.space4
                                Repeater {
                                    model: roomRow.modelData.previews
                                    delegate: AvatarBox {
                                        required property var modelData
                                        objectName: "spaceRoomAvatar"
                                        avatarTint: root.avatarTint
                                        avatarUrl: modelData.avatarUrl ?? ""
                                        displayName: modelData.displayName ?? ""
                                        speaking: spaceRow.joined && (root.session.spaceScene.speakingUsers[String(modelData.userId)] ?? false)
                                        size: 20
                                    }
                                }
                            }
                            Text {
                                objectName: "spaceRoomCount"
                                textFormat: Text.PlainText
                                text: roomRow.modelData.count
                                color: Theme.textFaint
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        ToolTip.visible: roomHover.hovered
                        ToolTip.text: qsTr("Join this room")
                    }
                }
                Text {
                    objectName: "spaceMoreMembers"
                    textFormat: Text.PlainText
                    visible: spaceRow.roster.otherCount > 0
                    text: qsTr("and %1 people more").arg(spaceRow.roster.otherCount)
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontCaption
                    Layout.leftMargin: Theme.space32
                    Layout.rightMargin: Theme.space8
                    Layout.bottomMargin: visible ? Theme.space4 : 0
                }
            }
        }

        Item {
            objectName: "voiceChannelsHeader"
            visible: root.hasServer
            implicitHeight: Theme.space24
            Layout.fillWidth: true

            HoverHandler { id: headerHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: root.voiceCollapsed = !root.voiceCollapsed }

            RowLayout {
                spacing: Theme.space4
                anchors {
                    left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                    leftMargin: Theme.space8; rightMargin: Theme.space8
                }
                IconBox {
                    source: "qrc:/icons/chevron-down.svg"
                    size: 12
                    color: headerHover.hovered ? Theme.textNormal : Theme.textFaint
                    rotation: root.voiceCollapsed ? -90 : 0
                    Behavior on rotation { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }
                }
                Text {
                    text: qsTr("VOICE CHANNELS")
                    color: headerHover.hovered ? Theme.textNormal : Theme.textFaint
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    font { pixelSize: Theme.fontCaption; weight: Font.DemiBold; letterSpacing: 0.3 }
                    Behavior on color {
                        enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                        ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                    }
                }
            }
        }

        Repeater {
            model: root.session.voiceChannels
            delegate: ColumnLayout {
                id: channelItem
                required property int id
                required property string name
                required property bool joined
                required property bool selected
                required property string elapsed
                required property QtObject members
                required property var activities
                required property string activityName
                required property string activityAppId
                required property string activityId
                required property int activityCount
                required property var activityParticipantUserIds
                required property string activityPreviewTitle
                required property bool activityPreviewVideo
                required property string activityPreviewSubtitle
                readonly property bool currentVoiceChannel: root.session.call !== null
                    && root.session.call.serverId === root.session.directory.selectedServerId
                    && root.session.call.channelId === channelItem.id
                readonly property bool chatUnread: root.session.messages.voiceChannelUnread[String(channelItem.id)] ?? false
                readonly property var activitySummaries: {
                    const summaries = channelItem.activities.length > 0 ? [...channelItem.activities]
                        : channelItem.activityId !== "" ? [{
                            id: channelItem.activityId,
                            activityId: channelItem.activityId,
                            appId: channelItem.activityAppId,
                            appName: channelItem.activityName,
                            participantCount: channelItem.activityCount,
                            previewTitle: channelItem.activityPreviewTitle,
                            previewVideo: channelItem.activityPreviewVideo,
                            previewSubtitle: channelItem.activityPreviewSubtitle,
                            participantUserIds: channelItem.activityParticipantUserIds
                        }] : [];
                    if (channelItem.currentVoiceChannel) {
                        for (const activitySession of root.session.activities.sessions) {
                            const activityId = activitySession.activityId;
                            if (activityId !== "" && !summaries.some(summary =>
                                    (summary.activityId ?? summary.id) === activityId)) {
                                summaries.push({
                                    id: activityId,
                                    activityId: activityId,
                                    appId: activitySession.appId,
                                    appName: activitySession.appName,
                                    participantCount: activitySession.participantCount,
                                    previewVideo: false,
                                    participantUserIds: []
                                });
                            }
                        }
                    }
                    return summaries;
                }
                readonly property var localActivitySessions: root.session.activities.sessions.filter(activitySession =>
                    activitySession.activityId !== ""
                    && channelItem.activitySummaries.some(summary =>
                        (summary.activityId ?? summary.id) === activitySession.activityId))
                readonly property var activityParticipantIds: {
                    const ids = [...channelItem.activityParticipantUserIds];
                    for (const summary of channelItem.activitySummaries)
                        ids.push(...(summary.participantUserIds ?? []));
                    return [...new Set(ids)];
                }
                function openActivity(summary) {
                    const serverId = root.session.directory.selectedServerId;
                    if (!channelItem.currentVoiceChannel) {
                        root.session.joinVoiceChannel(serverId, channelItem.id);
                        root.voiceChannelRequested();
                    } else
                        root.callChannelRequested();
                    root.session.activities.choose(summary.appId);
                }
                property bool canManage: root.session.directory.canManageChannel(channelItem.id)
                property bool canEditPermissions: root.session.directory.canEditChannelOverwrites(channelItem.id)
                property bool canConnect: root.session.directory.canConnectChannel(channelItem.id)
                Connections {
                    target: root.session.directory
                    function onRolesChanged() {
                        channelItem.canManage = root.session.directory.canManageChannel(channelItem.id)
                        channelItem.canEditPermissions = root.session.directory.canEditChannelOverwrites(channelItem.id)
                        channelItem.canConnect = root.session.directory.canConnectChannel(channelItem.id)
                    }
                }
                // A collapsed category keeps the channel you are in or looking at.
                visible: !root.voiceCollapsed || channelItem.joined || channelItem.selected
                spacing: 0
                Layout.fillWidth: true

                Rectangle {
                    id: voiceRow
                    objectName: "voiceChannelRow"
                    readonly property bool compactActions: width < Theme.dp(192)
                    Accessible.role: Accessible.ListItem
                    Accessible.name: channelItem.name
                    Accessible.selected: channelItem.selected
                    Accessible.onPressAction: {
                        root.session.directory.selectChannel(channelItem.id)
                        if (channelItem.canConnect)
                            root.session.joinVoiceChannel(root.session.directory.selectedServerId, channelItem.id)
                        root.voiceChannelRequested()
                    }

                    radius: Theme.cornerRadius(Theme.radiusControl)
                    color: channelItem.selected || voiceMouse.pressed ? Theme.bgSelected
                         : channelHover.hovered ? Theme.bgHover : "transparent"
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space8
                    Layout.rightMargin: Theme.space8
                    Layout.preferredHeight: Theme.channelHeight
                    Behavior on color {
                        enabled: !voiceMouse.pressed && !Theme.themeTransitioning && !Theme.reducedMotion
                        ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                    }

                    HoverHandler { id: channelHover }
                    MouseArea {
                        id: voiceMouse
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.session.directory.selectChannel(channelItem.id)
                            if (channelItem.canConnect)
                                root.session.joinVoiceChannel(root.session.directory.selectedServerId, channelItem.id)
                            root.voiceChannelRequested()
                        }
                    }
                    RowLayout {
                        spacing: voiceRow.compactActions ? Theme.space4 : Theme.space8
                        anchors {
                            left: parent.left; right: channelChatButton.left; verticalCenter: parent.verticalCenter
                            leftMargin: Theme.space8
                            rightMargin: channelChatButton.revealed ? spacing : 0
                        }
                        IconBox {
                            source: "qrc:/icons/volume.svg"
                            size: 16
                            color: channelItem.joined ? Theme.green
                                 : channelHover.hovered || channelItem.selected ? Theme.textNormal : Theme.textFaint
                            Behavior on color {
                                enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                                ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                            }
                        }
                        Text {
                            objectName: "voiceChannelName"
                            text: channelItem.name
                            textFormat: Text.PlainText
                            color: channelItem.joined || channelItem.selected ? Theme.textStrong
                                 : channelHover.hovered ? Theme.textNormal : Theme.textFaint
                            font { pixelSize: Theme.fontMd; weight: channelItem.joined ? Font.DemiBold : Font.Medium }
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            Behavior on color {
                                enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                                ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
                            }
                        }
                        Text {
                            objectName: "roomTimer"
                            textFormat: Text.PlainText
                            visible: channelItem.elapsed !== "" && (!voiceRow.compactActions || !channelChatButton.revealed)
                            text: channelItem.elapsed
                            color: Theme.green
                            font.pixelSize: Theme.fontCaption
                        }
                        IconButton {
                            objectName: "channelInviteButton"
                            visible: channelHover.hovered && (root.session.directory.canInviteSelectedUsers
                                                               || root.session.directory.canCreateSelectedInvite)
                            icon.source: "qrc:/icons/user-plus.svg"
                            iconSize: 15
                            implicitWidth: Theme.space24; implicitHeight: Theme.space24
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Invite people")
                            Accessible.name: ToolTip.text
                            onClicked: root.inviteUsersRequested()
                        }
                        IconButton {
                            objectName: "channelSettingsButton"
                            visible: channelHover.hovered && (channelItem.canManage || channelItem.canEditPermissions)
                            icon.source: "qrc:/icons/settings.svg"
                            iconSize: 15
                            implicitWidth: Theme.space24; implicitHeight: Theme.space24
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Edit channel")
                            Accessible.name: ToolTip.text
                            onClicked: root.channelSettingsRequested(channelItem.id, channelItem.name)
                        }
                    }
                    IconButton {
                        id: channelChatButton
                        objectName: "voiceChannelChatButton"
                        readonly property bool revealed: channelHover.hovered || activeFocus || channelItem.chatUnread
                            || (channelItem.selected && root.session.voiceChannelChatOpen)
                        anchors { right: parent.right; rightMargin: Theme.space8; verticalCenter: parent.verticalCenter }
                        width: revealed ? Theme.space24 : 0
                        height: Theme.space24
                        clip: true
                        focusPolicy: Qt.StrongFocus
                        icon.source: "qrc:/icons/chat.svg"
                        iconColor: channelItem.chatUnread ? Theme.brand : Theme.textNormal
                        iconSize: 15
                        ToolTip.visible: hovered || visualFocus
                        ToolTip.text: qsTr("Open chat")
                        Accessible.name: ToolTip.text
                        onClicked: root.session.openVoiceChannelChat(root.session.directory.selectedServerId, channelItem.id)
                    }
                }

                Flow {
                    objectName: "channelActivityChips"
                    visible: channelItem.activitySummaries.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space24
                    Layout.rightMargin: Theme.space16
                    Layout.topMargin: Theme.space4
                    Layout.bottomMargin: 0
                    spacing: Theme.space4

                    Repeater {
                        model: channelItem.activitySummaries
                        delegate: ActivityChip {
                            required property var modelData
                            summary: modelData
                            session: root.session
                            media: root.media
                            videoSinks: root.videoSinks
                            channelId: channelItem.id
                            enabled: root.session.activities.supported && channelItem.canConnect
                            canConnect: channelItem.canConnect && !root.streamPreviewBlocked
                            joined: channelItem.localActivitySessions.some(activitySession =>
                                activitySession.activityId === (modelData.activityId ?? modelData.id))
                            current: root.session.activities.currentSession !== null
                                && root.session.activities.currentSession.activityId === (modelData.activityId ?? modelData.id)
                            onHoveredChanged: if (hovered) root.dismissPreview()
                            onOpenRequested: channelItem.openActivity(modelData)
                        }
                    }
                    IconButton {
                        objectName: "addChannelActivityButton"
                        visible: channelItem.activitySummaries.length > 0 && channelItem.currentVoiceChannel && root.session.activities.available
                            && root.session.activities.supported && channelItem.canConnect
                        enabled: visible && !root.session.activities.pending
                        icon.source: "qrc:/icons/plus.svg"
                        iconColor: Theme.textMuted
                        iconSize: 14
                        implicitWidth: Theme.controlHeightCompact
                        implicitHeight: Theme.controlHeightCompact
                        ToolTip.visible: hovered || visualFocus
                        ToolTip.text: qsTr("Add activity")
                        Accessible.name: ToolTip.text
                        onClicked: root.session.activities.showPicker()
                    }
                    ActivityAudioButton {
                        visible: root.session.activities.audioAvailable
                            && channelItem.id === root.session.activities.audioChannelId
                        implicitWidth: Theme.controlHeightCompact
                        implicitHeight: Theme.controlHeightCompact
                        iconSize: Theme.space16
                        activities: root.session.activities
                        session: root.session.activities.currentSession
                        serverId: root.session.directory.selectedServerId
                        channelId: channelItem.id
                    }
                }

                Repeater {
                    id: voiceMembers
                    model: channelItem.members
                    delegate: Loader {
                        id: memberSlot
                        required property int index
                        required property int userId
                        required property string key
                        required property string label
                        required property string avatarUrl
                        required property int voice
                        required property bool streaming
                        required property bool camera
                        required property bool speaking
                        required property bool isYou
                        required property var model
                        objectName: memberSlot.index < 10 ? "" : "memberRow"
                        active: memberSlot.index < 10
                        visible: memberSlot.index < 10
                        Layout.fillWidth: true
                        Layout.topMargin: memberSlot.index === 0 ? Theme.space4 : 0
                        sourceComponent: MemberRow {
                            id: member
                            avatarTint: root.avatarTint
                            key: memberSlot.key
                            userId: memberSlot.userId
                            label: memberSlot.label
                            avatarUrl: memberSlot.avatarUrl
                            voice: memberSlot.voice
                            streaming: memberSlot.streaming
                            camera: memberSlot.camera
                            speaking: memberSlot.speaking
                            isYou: memberSlot.isYou
                            displayNameStyle: memberSlot.model.displayNameStyle ?? ""
                            displayNameFont: memberSlot.model.displayNameFont ?? ""
                            displayNameColor: memberSlot.model.displayNameColor ?? ""
                            activityParticipant: channelItem.activityParticipantIds.indexOf(memberSlot.userId) >= 0
                            streamPreviewEnabled: !root.streamPreviewBlocked
                            inCall: channelItem.joined && root.call !== null
                                && channelItem.members === root.call.participants
                            onStreamHoveredChanged: root.hoverStream(member, channelItem.id)
                            onStreamPreviewRequested: root.openStreamPreview(member, channelItem.id)
                            onStreamingChanged: {
                                if (!streaming && root.previewRow === member)
                                    root.dismissPreview()
                            }
                            onInCallChanged: {
                                if (!inCall && root.previewRow === member)
                                    root.dismissPreview()
                            }
                            onProfileRequested: {
                                if (memberSlot.userId > 0) {
                                    root.memberProfileRequested(memberSlot.userId, member)
                                    return
                                }
                                const identity = /^u:(\d+)$/.exec(member.key)
                                if (identity)
                                    root.memberProfileRequested(Number(identity[1]), member)
                            }
                            onMenuRequested: (x, y) => root.memberMenuRequested(member, x, y, {
                                kind: App.TileKind.Participant,
                                key: member.key,
                                serverId: root.session.directory.selectedServerId,
                                isYou: member.isYou
                            })
                        }
                    }
                }
                Label {
                    objectName: "voiceMoreMembers"
                    textFormat: Text.PlainText
                    visible: voiceMembers.count > 10
                    text: qsTr("+%1 more").arg(voiceMembers.count - 10)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    Layout.leftMargin: Theme.space32
                    Layout.bottomMargin: Theme.space4
                }
            }
        }

        Text {
            objectName: "addChannelButton"
            visible: root.hasServer && root.session.directory.canCreateSelectedChannel
            text: qsTr("+ Add Channel")
            color: addChannelHover.hovered ? Theme.textNormal : Theme.textMuted
            font.pixelSize: Theme.fontBody
            leftPadding: Theme.space16
            topPadding: Theme.space4
            bottomPadding: Theme.space8
            Behavior on color {
                enabled: !Theme.themeTransitioning && !Theme.reducedMotion
                ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
            }
            HoverHandler { id: addChannelHover }
            MouseArea { anchors.fill: parent; onClicked: root.createChannelRequested(); cursorShape: Qt.PointingHandCursor }
        }
    }

    function followCall() {
        if (root.session.call)
            root.call = root.session.call
    }

    function hoverStream(row: MemberRow, channelId: int) {
        if (Platform.isMobile || root.streamPreviewBlocked)
            return
        if (row.streamHovered) {
            previewDismiss.stop()
            if (root.previewRow !== row) {
                dismissPreview()
                root.previewRow = row
                root.previewChannelId = channelId
                previewDelay.restart()
            } else if (!previewLoader.active && !previewDelay.running) {
                previewDelay.restart()
            }
            if (!previewLoader.active && !row.isYou) {
                if (row.inCall && root.call !== null && root.call.connected)
                    root.call.setStreamPreview(root, row.key)
                else if (!row.inCall)
                    root.session.setRoomStreamPreview(root, channelId, row.key)
            }
        } else if (root.previewRow === row) {
            releasePrefetch()
            previewDelay.stop()
            previewDismiss.restart()
        }
    }

    function openStreamPreview(row: MemberRow, channelId: int) {
        if (root.streamPreviewBlocked || !row.streaming || !row.streamPreviewEnabled)
            return
        dismissPreview()
        root.previewRow = row
        root.previewChannelId = channelId
        previewLoader.active = true
    }

    function dismissPreview() {
        releasePrefetch()
        previewDelay.stop()
        previewDismiss.stop()
        previewLoader.active = false
        root.previewRow = null
        root.previewChannelId = -1
    }

    function releasePrefetch() {
        if (root.call)
            root.call.setStreamPreview(root, "")
        if (root.session)
            root.session.setRoomStreamPreview(root, -1, "")
    }
}
