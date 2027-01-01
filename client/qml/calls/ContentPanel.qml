pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Audio audio
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.AvatarTint avatarTint

    property bool mobile: Platform.isMobile
    property bool clientWallpaperVisible: false
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    required property App.Session session
    property App.Call call: null
    readonly property bool inCall: root.call !== null && root.call === root.session.call
    readonly property bool activityOpen: !root.spaceBroadcastOpen && root.session.activities.currentSession !== null
        && root.session.activities.view === App.Activities.Activity
    readonly property alias view: callView.item
    readonly property Item popOutChatHost: (callView.item as CallView)?.chatHost ?? null
    readonly property bool streamStatsAvailable: (callView.item as CallView)?.streamStatsAvailable ?? false
    readonly property bool streamStatsVisible: (callView.item as CallView)?.showStreamStats ?? false
    readonly property int content: root.session.content
    readonly property bool voiceContent: root.content === App.Session.Content.VoiceChannel
        || root.content === App.Session.Content.PrivateCall
    readonly property bool callChatOpen: root.content === App.Session.Content.VoiceChannel
        && root.session.voiceChannelChatOpen
    readonly property bool voicePreviewContent: root.content === App.Session.Content.VoiceChannelPreview
    readonly property bool chatContent: root.content === App.Session.Content.Direct
        || root.content === App.Session.Content.Group
        || root.content === App.Session.Content.TextChannel
    property App.Call spaceBroadcastCall: null
    property string spaceBroadcastKey: ""
    readonly property bool spaceBroadcastOpen: spaceBroadcastCall !== null && spaceBroadcastCall === root.session.call
        && root.inCall && root.content === App.Session.Content.SpaceChannel
    readonly property bool spaceCall: root.inCall && root.content === App.Session.Content.SpaceChannel
        && root.call.spaceChannelId === root.session.spaceScene.channelId && root.call.serverId === root.session.spaceScene.serverId
    readonly property bool spaceActivityOpen: root.spaceCall && root.activityOpen
    readonly property string spaceActivityId: root.spaceActivityOpen ? root.session.activities.currentSession?.activityId ?? "" : ""
    readonly property bool canDockActivity: root.spaceActivityId !== ""
        && (root.session.activities.channelActivities[root.call.serverId + ":" + root.call.channelId] ?? [])
            .some(entry => entry.activityId === root.spaceActivityId && entry.compact)
    property bool activityExpanded: false
    readonly property bool activityDocked: root.canDockActivity && !root.activityExpanded
    onSpaceActivityIdChanged: root.activityExpanded = false
    readonly property bool callShown: root.inCall && (root.voiceContent || root.spaceBroadcastOpen || root.spaceActivityOpen)
    onContentChanged: if (root.content !== App.Session.Content.SpaceChannel) root.closeSpaceBroadcast()
    onInCallChanged: if (!root.inCall) root.closeSpaceBroadcast()
    Component.onDestruction: {
        if (root.inCall) root.call.pictureInPictureKey = "";
        root.closeSpaceBroadcast();
    }
    Loader {
        objectName: "broadcastPictureInPictureLoader"
        active: Platform.supportsSeparateWindows && root.inCall && root.call.state !== App.Call.Ended
            && root.call.pictureInPictureKey !== ""
        sourceComponent: BroadcastPictureInPicture {
            call: root.call
            videoSinks: root.videoSinks
            onReturnRequested: root.returnFromPictureInPicture()
        }
    }
    function openPictureInPicture(key: string) {
        if (!root.inCall) return;
        if (Platform.isWeb) {
            if (root.videoSinks.openWebPictureInPicture(key))
                (callView.item as CallView)?.leaveFullscreen();
            return;
        }
        if (!Platform.supportsSeparateWindows) return;
        root.call.pictureInPictureKey = key;
        if (root.call.pictureInPictureKey === key) {
            root.closeSpaceBroadcast();
            for (const activity of root.session.activities.sessions)
                activity.setPictureInPicture(false);
            (callView.item as CallView)?.leaveFullscreen();
        }
    }
    function openActivityPictureInPicture(activity: App.ActivitySession) {
        if (!activity || !activity.joined || !root.inCall || !Platform.supportsSeparateWindows) return;
        root.session.activities.popOut(activity);
        if (activity.pictureInPicture) {
            root.call.pictureInPictureKey = "";
            (callView.item as CallView)?.leaveFullscreen();
        }
    }
    function returnFromActivityPictureInPicture(activity: App.ActivitySession) {
        if (!activity || !activity.joined || !root.inCall) return;
        const owner = root.Window.window;
        if (owner && (owner.visibility === Window.Minimized || owner.visibility === Window.Hidden))
            owner.showNormal();
        root.session.showCallChannel();
        root.closeSpaceBroadcast();
        root.session.activities.present(activity);
        if (owner)
            owner.requestActivate();
    }
    function returnFromPictureInPicture() {
        if (!root.inCall) return;
        const key = root.call.pictureInPictureKey;
        root.session.showCallChannel();
        root.session.activities.minimize();
        if (root.content === App.Session.Content.SpaceChannel)
            root.openSpaceStream(key);
        else
            root.call.openStream(key);
        root.call.pictureInPictureKey = "";
        const owner = root.Window.window;
        if (owner) {
            if (owner.visibility === Window.Minimized || owner.visibility === Window.Hidden)
                owner.showNormal();
            owner.requestActivate();
        }
    }
    function openSpaceBroadcast(userId: int) {
        const scene = root.session.spaceScene;
        const member = scene.members.find(person => person.userId === userId);
        if (!member?.streaming) return;
        root.openSpaceStream("u:" + userId);
    }
    function openSpaceStream(key: string) {
        const scene = root.session.spaceScene;
        const call = root.session.call;
        if (!call || call.serverId !== scene.serverId || call.spaceChannelId !== scene.channelId) return;
        root.closeSpaceBroadcast();
        root.spaceBroadcastCall = call;
        root.spaceBroadcastKey = key;
        if (key !== "") call.openStream(key);
    }
    function closeSpaceBroadcast() {
        const call = root.spaceBroadcastCall;
        root.spaceBroadcastCall = null;
        root.spaceBroadcastKey = "";
        if (!call) return;
        (callView.item as CallView)?.leaveFullscreen();
        call.clearFocus();
        call.leaveStreams();
    }
    property bool membersVisible: false
    readonly property bool membersToggleShown: root.content === App.Session.Content.ServerHome
        || root.content === App.Session.Content.TextChannel || root.content === App.Session.Content.SpaceChannel || root.content === App.Session.Content.Group
        || (root.callShown && !root.call.privateCall && (!root.session.voiceChannelChatOpen || root.popOutChatHost !== null))
    readonly property real membersToggleInset: !root.mobile && root.membersToggleShown && !root.membersVisible
        ? Theme.controlHeightCompact + Theme.space16 : 0

    signal backRequested()
    signal settingsRequested()
    signal serverSettingsRequested()
    signal channelSettingsRequested(int channelId, string name)
    signal newMessageRequested
    signal groupClearHistoryRequested(int conversationId)
    signal createServerRequested
    signal joinServerRequested
    signal inviteUsersRequested
    signal createChannelRequested
    signal kickMemberRequested(int userId)
    signal memberProfileRequested(int userId, Item anchor)
    signal membersRequested()
    signal cameraRequested()
    signal shareSettingsRequested(Item anchor)
    signal leaveCallRequested()

    color: root.callShown ? Theme.callBackground : !root.clientWallpaperVisible ? Theme.bgPrimary
        : Theme.clientWallpaperSurface(root.mobile && (root.content === App.Session.Content.Home || root.content === App.Session.Content.ServerHome)
            ? Theme.bgSecondary : Theme.bgPrimary)

    Component.onCompleted: root.followCall()
    Connections {
        target: root.session
        function onMonitorViewerRequested(userId: int, activityId: string, appId: string) {
            if (root.content !== App.Session.Content.SpaceChannel) return
            if (activityId !== "") {
                root.closeSpaceBroadcast()
                root.session.activities.choose(appId)
            } else root.openSpaceStream(userId > 0 ? "u:" + userId : "")
        }
        function onCallChanged() {
            if (root.spaceBroadcastCall !== root.session.call) root.closeSpaceBroadcast();
            root.followCall();
        }
    }

    Connections {
        target: root.call
        function onStateChanged() { if (root.call?.state === App.Call.Ended) root.closeSpaceBroadcast() }
    }

    Component {
        id: mobileServer
        MobileServer {
            color: root.clientWallpaperVisible ? "transparent" : Theme.bgSecondary
            session: root.session
            avatarTint: root.avatarTint
            onBackRequested: root.backRequested()
            onSettingsRequested: root.serverSettingsRequested()
            onMembersRequested: root.membersRequested()
            onInviteUsersRequested: root.inviteUsersRequested()
            onCreateChannelRequested: root.createChannelRequested()
            onChannelSettingsRequested: (channelId, name) => root.channelSettingsRequested(channelId, name)
        }
    }
    Component {
        id: desktopServer
        WelcomePage {
            session: root.session
            avatarTint: root.avatarTint
            onCreateServerRequested: root.createServerRequested()
            onJoinServerRequested: root.joinServerRequested()
            onInviteUsersRequested: root.inviteUsersRequested()
            onCreateChannelRequested: root.createChannelRequested()
        }
    }
    Loader {
        objectName: "serverWelcomeLoader"
        anchors.fill: parent
        visible: root.content === App.Session.Content.ServerHome
        active: root.content === App.Session.Content.ServerHome || (root.mobile && root.session.directory.selectedServerId >= 0)
        sourceComponent: root.mobile ? mobileServer : desktopServer
    }

    Loader {
        objectName: "openingChannelLoader"
        anchors.fill: parent
        active: root.content === App.Session.Content.OpeningChannel
        sourceComponent: Item {
            BusyIndicator {
                anchors.centerIn: parent
                running: root.windowVisible
            }
        }
    }

    Loader {
        objectName: "voiceChannelPreviewLoader"
        anchors.fill: parent
        active: root.voicePreviewContent
        sourceComponent: VoiceChannelPreview {
            session: root.session
            mobile: root.mobile
            onBackRequested: root.backRequested()
        }
    }

    Component {
        id: mobileHome
        MobileHome {
            color: root.clientWallpaperVisible ? "transparent" : Theme.bgSecondary
            session: root.session
            avatarTint: root.avatarTint
            onNewMessageRequested: root.newMessageRequested()
            onCreateServerRequested: root.createServerRequested()
            onJoinServerRequested: root.joinServerRequested()
            onSettingsRequested: root.settingsRequested()
        }
    }
    Component {
        id: desktopHome
        DirectList {
            messages: root.session.messages
            avatarTint: root.avatarTint
            onConversationRequested: userId => root.session.openDirect(userId)
            onGroupRequested: conversationId => root.session.openGroup(conversationId)
            onSearchRequested: root.newMessageRequested()
            onGroupSettingsRequested: conversationId => {
                root.session.openGroup(conversationId);
                root.openGroupSettings();
            }
            onGroupClearHistoryRequested: conversationId => root.groupClearHistoryRequested(conversationId)
        }
    }
    Loader {
        objectName: "homeChatsLoader"
        anchors.fill: parent
        visible: root.content === App.Session.Content.Home
        active: root.mobile || root.content === App.Session.Content.Home
        sourceComponent: root.mobile ? mobileHome : desktopHome
    }

    Loader {
        id: chatLoader
        objectName: "chatViewLoader"
        property bool loadedOnce: false
        anchors.fill: parent
        visible: root.chatContent
        active: root.chatContent || loadedOnce
        onStatusChanged: if (status === Loader.Ready) loadedOnce = true
        sourceComponent: ChatView {
            clientWallpaperVisible: root.clientWallpaperVisible
            mobile: root.mobile
            onBackRequested: root.backRequested()
            messages: root.session.messages
            directory: root.session.directory
            callChannelId: root.session.call?.channelId ?? -1
            avatarTint: root.avatarTint
            headerInset: root.membersToggleInset
            membersAvailable: root.mobile && root.membersToggleShown
            onMembersRequested: root.membersRequested()
            onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
            callPending: root.session.callPending
            callActive: root.session.conversationCalling
            onCallRequested: root.session.callConversation()
            onGroupSettingsRequested: root.openGroupSettings()
        }
    }

    Loader {
        objectName: "serverSpaceLoader"
        anchors.fill: parent
        visible: !root.spaceBroadcastOpen && (!root.spaceActivityOpen || root.activityDocked)
        active: root.content === App.Session.Content.SpaceChannel
        sourceComponent: SpaceEditor {
            scene: root.session.spaceScene
            session: root.session
            videoSinks: root.videoSinks
            media: root.media
            avatarTint: root.avatarTint
            channelActivities: root.session.activities.channelActivities
            activitiesAvailable: root.spaceCall && root.session.activities.available
            roomVoiceActive: root.spaceCall
            voiceRoomId: root.spaceCall ? root.call.spaceRoomId : 0
            headerInset: root.membersToggleInset
            onLeaveRoomVoiceRequested: root.session.leaveCall()
            onJoinRoomVoiceRequested: root.session.joinSpaceVoice()
            onRoomActivityRequested: appId => root.session.activities.choose(appId)
            onBroadcastRequested: userId => root.openSpaceBroadcast(userId)
            onMemberMenuRequested: (userId, anchor, x, y) => (spaceMemberMenu.item as ParticipantMenu)?.openAt(anchor, x, y, {kind: App.TileKind.Participant, key: "u:" + userId, serverId: root.session.directory.selectedServerId})
            onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
        }
    }

    Loader {
        id: spaceMemberMenu
        active: root.content === App.Session.Content.SpaceChannel
        sourceComponent: ParticipantMenu {
            audio: root.audio
            media: root.media
            directory: root.session.directory
            session: root.session
            call: root.session.call
            onProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
            onKickRequested: userId => root.kickMemberRequested(userId)
        }
    }

    Loader {
        id: groupConversationDialogLoader
        active: false
        sourceComponent: GroupConversationDialog {
            session: root.session
            avatarTint: root.avatarTint
            onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
            onClosed: groupConversationDialogLoader.active = false
        }
    }

    function openGroupSettings() {
        if (root.session.messages.groupId <= 0)
            return;
        groupConversationDialogLoader.active = true;
        (groupConversationDialogLoader.item as GroupConversationDialog)?.openFor("overview");
    }

    Loader {
        id: callView
        objectName: "activeCallViewLoader"
        anchors.fill: parent
        active: root.inCall
        visible: root.callShown && !root.activityOpen
        sourceComponent: CallView {}
    }

    // The picker closes before the join response supplies a browser and its title.
    Loader {
        objectName: "activityJoinLoader"
        anchors.centerIn: parent
        z: 1
        readonly property App.ActivitySession joining: root.callShown && root.activityOpen
            ? root.session.activities.currentSession : null
        active: joining !== null && !joining.joined && joining.error === ""
        sourceComponent: BusyIndicator {
            width: Theme.space32
            height: width
            padding: 0
            palette.dark: Theme.brand
            running: root.windowVisible
            Accessible.name: qsTranslate("ActivityPicker", "Loading activities…")
        }
    }

    // Keep one ActivityPanel and CEF host per joined session. The incremental
    // model preserves existing delegates when another activity is added.
    Repeater {
        model: root.session.activities.sessionsModel
        delegate: Loader {
            id: activityPanelLoader
            required property App.ActivitySession session
            readonly property bool activityPresented: root.callShown && root.activityOpen
                && root.session.activities.currentSession === session
            objectName: "activityViewLoader"
            readonly property bool docked: activityPresented && root.activityDocked
            anchors { right: parent.right; bottom: parent.bottom; margins: docked ? 12 : 0 }
            width: docked ? Math.min(364, Math.max(0, parent.width - 24)) : parent.width
            height: docked ? Math.min(550, Math.max(0, parent.height - 24)) : parent.height
            active: root.inCall && session.joined
            visible: active && (activityPresented || session.videoSurfaceRequested)
            opacity: activityPresented ? 1 : 0
            enabled: activityPresented || session.audioAvailable || session.pictureInPicture
            z: activityPresented ? 1 : -1
            sourceComponent: ActivityPanel {
                activities: root.session.activities
                session: activityPanelLoader.session
                clientSession: root.session
                media: root.media
                videoSinks: root.videoSinks
                headerInset: activityPanelLoader.docked ? 0 : root.membersToggleInset
                canDock: root.canDockActivity
                docked: activityPanelLoader.docked
                onDockRequested: root.activityExpanded = !root.activityExpanded
                returnText: root.spaceCall ? qsTr("Return to Space") : qsTr("Return to call")
                onPictureInPictureRequested: root.openActivityPictureInPicture(activityPanelLoader.session)
                onReturnFromPictureInPictureRequested: root.returnFromActivityPictureInPicture(activityPanelLoader.session)
            }
        }
    }

    component VoiceChatButton: IconButton {
        icon.source: "qrc:/icons/chat.svg"
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        ToolTip.visible: hovered || visualFocus
        ToolTip.text: root.callChatOpen ? qsTr("Hide chat") : qsTr("Show chat")
        Accessible.name: ToolTip.text
        onClicked: {
            if (root.callChatOpen) {
                root.session.closeVoiceChannelChat();
                return;
            }
            if (root.session.directory.selectedServerId !== root.call.serverId)
                root.session.showCallChannel();
            root.session.openVoiceChannelChat(root.call.serverId, root.call.channelId);
        }
    }

    component CallView: ColumnLayout {
            id: view
            objectName: "callView"

            readonly property bool enlarged: stage.enlarged
            property bool showStreamStats: false
            property bool stripOpen: true
            property bool fullscreen: false
            property bool fullscreenControlsVisible: false
            property App.Call popOutCall: null
            property App.Call restoreStreamFocusCall: null
            property int popOutPresentation: App.VisibleTiles.All
            readonly property bool detached: view.popOutCall !== null && view.popOutCall === root.session.call
                && view.popOutCall.state !== App.Call.Ended
            readonly property Item chatHost: view.detached && root.callChatOpen ? popOutChat : null
            readonly property bool inlineFullscreen: view.fullscreen && !Platform.supportsSeparateWindows
            property int windowVisibilityBeforeFullscreen: Window.Windowed
            readonly property MediaTile focusedTile: stage.focusedTile
            readonly property bool streamStatsAvailable: (view.detached || (root.callShown && !root.activityOpen))
                && view.focusedTile !== null && view.focusedTile.isStream
                && view.focusedTile.playing && !view.focusedTile.ended

            spacing: 0

            Component.onDestruction: view.leaveFullscreen()

            Connections {
                target: root
                function onCallChanged() {
                    view.clearRestoreStreamFocus();
                }
                function onVoiceContentChanged() {
                    if (!root.voiceContent)
                        view.leaveFullscreen();
                }
            }

            Connections {
                target: root.Window.window
                function onVisibleChanged() {
                    if (root.Window.window && !root.Window.window.visible)
                        view.leaveFullscreen();
                }
                function onVisibilityChanged() {
                    if (root.Window.window?.visibility === Window.Minimized)
                        view.leaveFullscreen();
                }
            }

            Shortcut {
                sequences: [StandardKey.Cancel]
                enabled: view.enlarged && !view.fullscreen && !view.detached
                onActivated: root.spaceBroadcastOpen ? root.closeSpaceBroadcast() : root.call.clearFocus()
            }

            Shortcut {
                sequence: "Back"
                enabled: Platform.isMobile && view.enlarged && !view.fullscreen
                onActivated: root.handleBack()
            }

            function enterFullscreen() {
                if (view.fullscreen || !view.focusedTile || !root.Window.window)
                    return;
                if (view.detached)
                    view.returnFromPopOut();
                view.clearRestoreStreamFocus();
                if (root.call) {
                    view.restoreStreamFocusCall = root.call;
                    view.restoreStreamFocusCall.setRestoreStreamFocus(true);
                }
                if (Platform.isMobile)
                    view.windowVisibilityBeforeFullscreen = root.Window.window.visibility;
                view.fullscreenControlsVisible = false;
                view.fullscreen = true;
                if (Platform.isMobile) {
                    root.Window.window.showFullScreen();
                } else if (Platform.isWeb) {
                    fullscreenWindow.setBrowserFullscreen(true);
                }
                if (Platform.supportsSeparateWindows)
                    Qt.callLater(view.completeFullscreenEntry);
                else
                    Qt.callLater(stage.reportViewports);
            }

            function completeFullscreenEntry() {
                if (!view || !view.fullscreen || !fullscreenWindow || !fullscreenWindow.visible || !stage)
                    return;
                const fullscreenStage = fullscreenLoader.item as CallStage;
                if (!fullscreenStage || fullscreenStage.width <= 0 || fullscreenStage.height <= 0)
                    return;
                fullscreenStage.reportViewports();
                stage.visible = false;
            }

            function clearRestoreStreamFocus() {
                const call = view.restoreStreamFocusCall;
                view.restoreStreamFocusCall = null;
                if (call)
                    call.setRestoreStreamFocus(false);
            }

            function leaveFullscreen() {
                view.clearRestoreStreamFocus();
                if (!view.fullscreen)
                    return;
                if (stage) {
                    stage.visible = true;
                    stage.reportViewports();
                }
                view.fullscreen = false;
                if (Platform.isMobile) {
                    if (root.Window.window)
                        root.Window.window.visibility = view.windowVisibilityBeforeFullscreen;
                } else if (Platform.isWeb && fullscreenWindow) {
                    fullscreenWindow.setBrowserFullscreen(false);
                }
                if (!Platform.supportsSeparateWindows && stage)
                    Qt.callLater(stage.reportViewports);
                if (!Platform.isWeb && root.Window.window)
                    root.Window.window.requestActivate();
            }

            function openPopOut() {
                if (!Platform.supportsSeparateWindows || !root.inCall || root.call.state === App.Call.Ended)
                    return;
                view.leaveFullscreen();
                participantMenu.close();
                view.popOutCall = root.call;
                popOutWindow.requestActivate();
            }

            function returnFromPopOut() {
                if (!view.detached)
                    return;
                participantMenu.close();
                view.popOutCall = null;
                root.session.showCallChannel();
                root.session.activities.minimize();
                const owner = root.Window.window;
                if (owner) {
                    if (owner.visibility === Window.Minimized || owner.visibility === Window.Hidden)
                        owner.showNormal();
                    owner.requestActivate();
                }
            }

            states: State {
                name: "inlineFullscreen"
                when: view.inlineFullscreen
                ParentChange {
                    target: stage
                    parent: inlineFullscreenStage
                }
            }

            StreamWindow {
                id: fullscreenWindow
                objectName: "callFullscreenWindow"
                title: root.call.channelName
                color: Theme.callBackground
                transientParent: root.Window.window
                flags: Qt.Window | Qt.FramelessWindowHint
                fullscreenVisible: view.fullscreen && Platform.supportsSeparateWindows
                videoPlaying: (fullscreenLoader.item as CallStage)?.presentingVideo ?? false
                excludeFromCapture: view.enlarged ? view.focusedTile !== null && view.focusedTile.isStream && view.focusedTile.isYou : root.media.sharing
                onDismissed: view.leaveFullscreen()
                onBrowserFullscreenExited: view.leaveFullscreen()
                onVisibleChanged: if (fullscreenWindow.visible) Qt.callLater(view.completeFullscreenEntry)
                onWidthChanged: Qt.callLater(view.completeFullscreenEntry)
                onHeightChanged: Qt.callLater(view.completeFullscreenEntry)

                Loader {
                    id: fullscreenLoader
                    anchors.fill: parent
                    active: view.fullscreen && Platform.supportsSeparateWindows
                    onLoaded: Qt.callLater(view.completeFullscreenEntry)

                    Shortcut {
                        sequences: [StandardKey.Cancel]
                        enabled: view.fullscreen
                        onActivated: view.leaveFullscreen()
                    }

                    sourceComponent: CallStage {
                        id: fullscreenStage
                        anchors {
                            fill: parent
                            margins: fullscreenStage.enlarged ? 0 : Theme.space16
                        }
                        media: root.media
                        videoSinks: root.videoSinks
                        avatarTint: root.avatarTint
                        call: root.call
                        fullscreen: true
                        showStreamStats: view.showStreamStats
                        onFullscreenToggled: view.leaveFullscreen()
                        onPictureInPictureRequested: key => root.openPictureInPicture(key)
                        onShareSettingsRequested: anchor => root.shareSettingsRequested(anchor)
                        onMenuRequested: (tile, x, y) => fullscreenMenu.openAt(tile, x, y, {
                                kind: tile.kind,
                                key: tile.key
                            })
                    }

                    IconButton {
                        objectName: "fullscreenExitButton"
                        anchors {
                            right: parent.right
                            bottom: parent.bottom
                            margins: Theme.space12
                        }
                        z: 2
                        visible: view.fullscreen && !view.enlarged
                        icon.source: "qrc:/icons/minimize.svg"
                        iconColor: Theme.textOnAccent
                        restColor: Theme.scrim
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Exit full screen")
                        Accessible.name: ToolTip.text
                        onClicked: view.leaveFullscreen()
                    }
                }

                ParticipantMenu {
                    id: fullscreenMenu
                    audio: root.audio
                    media: root.media
                    directory: root.session.directory
                    session: root.session
                    call: root.call
                    streamStatsVisible: view.showStreamStats
                    onStreamStatsToggled: view.showStreamStats = !view.showStreamStats
                    onProfileRequested: (userId, anchor) => {
                        view.leaveFullscreen();
                        root.memberProfileRequested(userId, null);
                    }
                    onKickRequested: userId => {
                        view.leaveFullscreen();
                        root.kickMemberRequested(userId);
                    }
                }
            }

            StreamWindow {
                id: popOutWindow
                objectName: "callPopOutWindow"
                title: root.call.channelName
                color: Theme.callBackground
                flags: Qt.Window | Qt.WindowStaysOnTopHint
                transientParent: null
                visible: view.detached
                readonly property int minimumCallWidth: Theme.dp(340)
                minimumWidth: popOutChat.open ? popOutChat.callWidth + popOutChat.minimumChatWidth : minimumCallWidth
                minimumHeight: Theme.dp(210)
                videoPlaying: view.detached && stage.presentingVideo
                excludeFromCapture: view.detached && root.media.sharing
                onDismissed: view.returnFromPopOut()
                onXChanged: Qt.callLater(popOutChat.trackLeftEdge)
                onWidthChanged: Qt.callLater(popOutChat.trackLeftEdge)
                Component.onCompleted: {
                    width = Theme.dp(480);
                    height = Theme.dp(340);
                }

                VoiceChatPanel {
                    id: popOutChat
                    objectName: "callPopOutChat"
                    anchors { top: parent.top; bottom: parent.bottom; left: popOutCallArea.right; right: parent.right }
                    readonly property bool open: view.chatHost !== null
                    minimumChatWidth: Math.min(Theme.dp(280), Math.max(0, Screen.width - popOutWindow.minimumCallWidth))
                    maximumChatWidth: Math.max(0, popOutWindow.width - popOutWindow.minimumCallWidth)
                    visible: open

                    // Pin the call itself throughout native right-edge resizing, including intermediate frames.
                    property int callWidth: popOutWindow.minimumCallWidth
                    property int closedWidth: 0
                    property int previousX: 0
                    property int previousWidth: 0
                    onOpenChanged: fitWindow()
                    onDividerMoved: chatWidth => {
                        if (Window.visibility === Window.Windowed)
                            callWidth = popOutWindow.width - chatWidth;
                    }
                    Window.onVisibilityChanged: fitWindow()
                    function fitWindow() {
                        if (Window.visibility !== Window.Windowed)
                            return;
                        if (open && !closedWidth) {
                            closedWidth = popOutWindow.width;
                            const targetWidth = Math.min(Screen.width, closedWidth + requestedWidth);
                            callWidth = Math.max(popOutWindow.minimumCallWidth, targetWidth - requestedWidth);
                            popOutWindow.width = targetWidth;
                            popOutWindow.x = Math.max(Screen.virtualX, Math.min(popOutWindow.x,
                                Screen.virtualX + Screen.width - popOutWindow.width));
                        } else if (!open && closedWidth) {
                            customWidthDp = (popOutWindow.width - callWidth) / Theme.uiScale;
                            callWidth = popOutWindow.minimumCallWidth;
                            popOutWindow.width = closedWidth;
                            closedWidth = 0;
                        }
                        previousX = popOutWindow.x;
                        previousWidth = popOutWindow.width;
                    }

                    // Frame margins and pixel rounding can move the opposite edge slightly.
                    function trackLeftEdge() {
                        if (!open || !closedWidth || Window.visibility !== Window.Windowed)
                            return;
                        const delta = popOutWindow.width - previousWidth;
                        const leftDelta = popOutWindow.x - previousX;
                        if (delta && Math.abs(leftDelta) > Math.abs(leftDelta + delta)) {
                            callWidth = Math.max(popOutWindow.minimumCallWidth, callWidth + delta);
                            closedWidth = Math.max(popOutWindow.minimumCallWidth, closedWidth + delta);
                        }
                        previousX = popOutWindow.x;
                        previousWidth = popOutWindow.width;
                    }
                }

                Item {
                    id: popOutCallArea
                    anchors { top: parent.top; bottom: parent.bottom; left: parent.left }
                    width: !popOutChat.open ? parent.width
                        : Window.visibility === Window.Maximized ? parent.width - popOutChat.panelWidth : popOutChat.callWidth
                    HoverHandler { id: popOutHover; blocking: false }

                    Item {
                        id: popOutStageHost
                        anchors.fill: parent

                        MouseArea {
                            anchors.fill: parent
                            z: -1
                            acceptedButtons: Qt.LeftButton
                            hoverEnabled: true
                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            onPressed: mouse => mouse.accepted = popOutWindow.startSystemMove()
                        }

                        Shortcut {
                            sequences: [StandardKey.Cancel]
                            enabled: view.detached && view.focusedTile !== null
                            onActivated: root.call.clearFocus()
                        }
                    }

                    FocusScope {
                        id: popOutChrome
                        objectName: "callPopOutChrome"
                        anchors.fill: parent
                        readonly property Control focusedControl: popOutWindow.activeFocusItem as Control
                        opacity: popOutHover.hovered || popOutActions.popupOpen || popOutChatButton.visualFocus
                            || (activeFocus && (focusedControl?.visualFocus ?? false)) ? 1 : 0
                        Behavior on opacity { NumberAnimation { duration: Theme.animFast } }

                        VoiceChatButton {
                            id: popOutChatButton
                            objectName: "callPopOutChatButton"
                            visible: !root.call.privateCall && root.call.spaceChannelId <= 0
                            anchors { top: parent.top; right: parent.right; margins: Theme.space12 }
                            restColor: root.callChatOpen ? Theme.brand : Theme.overlayPanel
                            iconColor: Theme.textOnAccent
                        }

                        Rectangle {
                            anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: Theme.space8 }
                            width: presentationButtons.width + Theme.space8
                            height: presentationButtons.height + Theme.space8
                            radius: Theme.radiusSurface
                            color: Theme.overlayPanel

                            Row {
                                id: presentationButtons
                                anchors.centerIn: parent
                                spacing: Theme.space4
                                Accessible.name: qsTr("Call layout")

                                Repeater {
                                    model: [
                                        { label: qsTr("All participants"), value: App.VisibleTiles.All, icon: "qrc:/icons/users.svg" },
                                        { label: qsTr("Speaker only"), value: App.VisibleTiles.Speaker, icon: "qrc:/icons/mic.svg" },
                                        { label: qsTr("Cameras and screen"), value: App.VisibleTiles.Video, icon: "qrc:/icons/video.svg" }
                                    ]
                                    delegate: IconButton {
                                        id: layoutChoice
                                        required property var modelData
                                        objectName: "callPopOutLayout-" + modelData.value
                                        hoverEnabled: true
                                        focusPolicy: Qt.TabFocus
                                        checkable: true
                                        autoExclusive: true
                                        checked: view.popOutPresentation === modelData.value
                                        icon.source: modelData.icon
                                        restColor: checked ? Theme.brand : "transparent"
                                        iconColor: checked ? Theme.textOnAccent : Theme.textNormal
                                        Accessible.name: modelData.label
                                        onClicked: view.popOutPresentation = modelData.value
                                        Loader {
                                            active: layoutChoice.hovered || layoutChoice.visualFocus
                                            sourceComponent: PlainToolTip {
                                                objectName: "callPopOutTooltip"
                                                parent: layoutChoice
                                                visible: true
                                                text: layoutChoice.modelData.label
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Item {
                            anchors { fill: parent; margins: Theme.space8 }
                            visible: stage.columnCanScrollUp || stage.columnCanScrollDown

                            Repeater {
                                model: 2
                                delegate: IconButton {
                                    id: scrollChoice
                                    required property int index
                                    readonly property bool previous: index === 0
                                    readonly property string label: stage.horizontalPage
                                        ? (previous ? qsTr("Scroll left") : qsTr("Scroll right"))
                                        : (previous ? qsTr("Scroll up") : qsTr("Scroll down"))
                                    objectName: previous ? "callPopOutScrollUp" : "callPopOutScrollDown"
                                    enabled: previous ? stage.columnCanScrollUp : stage.columnCanScrollDown
                                    x: stage.horizontalPage && previous ? 0 : parent.width - width
                                    y: (parent.height - height) / 2 + (stage.horizontalPage ? 0
                                        : (previous ? -1 : 1) * (height + Theme.space4) / 2)
                                    opacity: enabled ? 1 : 0.45
                                    hoverEnabled: true
                                    focusPolicy: Qt.TabFocus
                                    icon.source: "qrc:/icons/chevron-down.svg"
                                    rotation: (previous ? 180 : 0) - (stage.horizontalPage ? 90 : 0)
                                    restColor: Theme.overlayPanel
                                    iconColor: Theme.textOnAccent
                                    Accessible.name: label
                                    onClicked: stage.scrollColumn(previous ? -1 : 1)
                                    Loader {
                                        active: scrollChoice.hovered || scrollChoice.visualFocus
                                        sourceComponent: PlainToolTip {
                                            objectName: "callPopOutTooltip"
                                            parent: scrollChoice
                                            visible: true
                                            text: scrollChoice.label
                                        }
                                    }
                                }
                            }
                        }

                        CallActionBar {
                            id: popOutActions
                            objectName: "callPopOutControls"
                            anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: Theme.space8 }
                            width: Math.min(parent.width - Theme.space16, Theme.dp(340))
                            height: Theme.touchTarget
                            radius: Theme.radiusSurface
                            color: Theme.overlayPanel
                            audio: root.audio
                            media: root.media
                            call: root.call
                            soundboard: root.session.soundboard
                            statisticsAvailable: view.streamStatsAvailable
                            statisticsVisible: view.showStreamStats
                            returnToCallVisible: true
                            returnToCallIcon: "qrc:/icons/arrow-left.svg"
                            onStatisticsToggled: view.showStreamStats = !view.showStreamStats
                            onReturnToCallRequested: view.returnFromPopOut()
                            onCameraRequested: {
                                view.returnFromPopOut();
                                root.cameraRequested();
                            }
                            onLeaveRequested: root.leaveCallRequested()
                        }
                    }
                }
            }

            Rectangle {
                objectName: "callHeader"
                DiscordButton {
                    id: backToSpace
                    objectName: "closeSpaceBroadcast"
                    visible: root.spaceBroadcastOpen
                    text: qsTr("Back to Space")
                    compact: true
                    variant: "neutral"
                    anchors { left: parent.left; leftMargin: Theme.space16; verticalCenter: parent.verticalCenter }
                    onClicked: root.closeSpaceBroadcast()
                }
                visible: Platform.supportsSeparateWindows || !view.fullscreen
                color: Theme.callBackground
                Layout.fillWidth: true
                Layout.preferredHeight: root.mobile ? Math.max(Theme.navigationHeaderHeight, Theme.touchTarget) : Theme.navigationHeaderHeight

                IconButton {
                    id: callBack
                    objectName: "mobileCallBack"
                    visible: root.mobile && !root.spaceBroadcastOpen
                    anchors { left: parent.left; verticalCenter: parent.verticalCenter; leftMargin: Theme.space4 }
                    implicitWidth: Theme.touchTarget
                    implicitHeight: Theme.touchTarget
                    icon.source: "qrc:/icons/arrow-left.svg"
                    Accessible.name: qsTr("Back")
                    onClicked: root.backRequested()
                }

                Text {
                    text: root.call.channelName
                    textFormat: Text.PlainText
                    color: Theme.textOnAccent
                    elide: Text.ElideRight
                    anchors {
                        left: parent.left
                        right: parent.right
                        verticalCenter: parent.verticalCenter
                        leftMargin: root.spaceBroadcastOpen ? backToSpace.width + Theme.space24
                            : callBack.visible ? callBack.width + Theme.space8 : Theme.space16
                        rightMargin: root.mobile ? (membersButton.visible ? membersButton.width + Theme.space4 : 0)
                            + (root.call.privateCall ? privateCallChatButton.width : voiceCallChatButton.visible ? voiceCallChatButton.width : 0)
                            + Theme.space8 : Theme.space16 + root.membersToggleInset
                            + (root.call.privateCall ? privateCallChatButton.implicitWidth + Theme.space8
                                : voiceCallChatButton.implicitWidth + Theme.space8)
                    }
                    font {
                        pixelSize: Theme.fontMd
                        bold: true
                    }
                }

                IconButton {
                    id: membersButton
                    objectName: "mobileCallMembersButton"
                    visible: root.mobile && !root.call.privateCall && !root.session.voiceChannelChatOpen && !root.spaceBroadcastOpen
                    anchors { right: voiceCallChatButton.visible ? voiceCallChatButton.left : parent.right; verticalCenter: parent.verticalCenter; rightMargin: Theme.space4 }
                    implicitWidth: Theme.touchTarget
                    implicitHeight: Theme.touchTarget
                    icon.source: "qrc:/icons/users.svg"
                    Accessible.name: qsTr("Members")
                    onClicked: root.membersRequested()
                }
                DiscordButton {
                    id: privateCallChatButton
                    objectName: "privateCallChatButton"
                    visible: root.call.privateCall
                    anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: root.mobile ? Theme.space4 : Theme.space16 }
                    implicitHeight: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                    text: qsTr("Chat")
                    variant: "neutral"
                    compact: true
                    onClicked: root.session.showCallChat()
                }
                VoiceChatButton {
                    id: voiceCallChatButton
                    objectName: "voiceCallChatButton"
                    visible: root.content === App.Session.Content.VoiceChannel
                    anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: root.mobile ? Theme.space4 : Theme.space16 + root.membersToggleInset }
                    implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                    implicitHeight: implicitWidth
                    iconSize: root.mobile ? Theme.dp(18) : 18
                }
            }

            Item {
                id: tilesArea
                Layout.fillWidth: true
                Layout.fillHeight: true

                Popup {
                    objectName: "callMobileFullscreenPopup"
                    enter: SurfaceEnterTransition { startScale: 1 }
                    exit: SurfaceExitTransition { startScale: 1 }
                    parent: Overlay.overlay
                    width: parent ? parent.width : 0
                    height: parent ? parent.height : 0
                    padding: 0
                    margins: 0
                    modal: true
                    focus: true
                    visible: view.inlineFullscreen
                    closePolicy: Popup.CloseOnEscape
                    background: Rectangle { color: Theme.callBackground }
                    onClosed: view.leaveFullscreen()

                    contentItem: Item {
                        id: mobileFullscreenContent
                        objectName: "mobileFullscreenContent"

                        Item {
                            id: inlineFullscreenStage
                            objectName: "mobileFullscreenStage"
                            anchors.fill: parent
                        }

                        Shortcut {
                            sequences: Platform.isMobile ? [StandardKey.Cancel, "Back"] : [StandardKey.Cancel]
                            enabled: view.inlineFullscreen
                            onActivated: view.leaveFullscreen()
                        }

                        IconButton {
                            objectName: "inlineFullscreenExitButton"
                            anchors { right: parent.right; bottom: parent.bottom; margins: Theme.space12 }
                            z: 2
                            visible: Platform.isWeb && view.inlineFullscreen && !view.enlarged
                            icon.source: "qrc:/icons/minimize.svg"
                            iconColor: Theme.textOnAccent
                            restColor: Theme.scrim
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Exit full screen")
                            Accessible.name: ToolTip.text
                            onClicked: view.leaveFullscreen()
                        }

                        CallActionBar {
                            soundboard: root.session.soundboard
                            id: fullscreenCallControls
                            objectName: "fullscreenCallControls"
                            visible: Platform.isMobile && view.fullscreenControlsVisible
                            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                            audio: root.audio
                            media: root.media
                            call: root.call
                            statisticsAvailable: view.streamStatsAvailable
                            statisticsVisible: view.showStreamStats
                            returnToCallVisible: true
                            returnToCallIcon: "qrc:/icons/minimize.svg"
                            returnToCallText: qsTr("Exit full screen")
                            bottomInset: mobileFullscreenContent.SafeArea.margins.bottom
                            leftInset: mobileFullscreenContent.SafeArea.margins.left
                            rightInset: mobileFullscreenContent.SafeArea.margins.right
                            onStatisticsToggled: view.showStreamStats = !view.showStreamStats
                            onReturnToCallRequested: view.leaveFullscreen()
                            onCameraRequested: {
                                view.leaveFullscreen();
                                root.cameraRequested();
                            }
                            onLeaveRequested: {
                                view.leaveFullscreen();
                                root.leaveCallRequested();
                            }
                        }
                    }
                }

                Item {
                    objectName: "callBackdrop"
                    anchors.fill: parent
                    clip: true

                    GlowBlob {
                        tint: Theme.brand
                        opacity: 0.16
                        scale: 5
                        from: Qt.point(0.15, 0.2)
                        to: Qt.point(0.4, 0.35)
                        period: Theme.animAmbient
                        running: root.Window.active && !stage.presentingVideo
                    }
                    GlowBlob {
                        tint: Theme.fuchsia
                        opacity: 0.1
                        scale: 5
                        from: Qt.point(0.85, 0.85)
                        to: Qt.point(0.6, 0.6)
                        period: Theme.animAmbientSlow
                        running: root.Window.active && !stage.presentingVideo
                    }
                }

                CallStage {
                    id: stage
                    parent: view.detached ? popOutStageHost : tilesArea
                    visible: true
                    anchors {
                        fill: parent
                        margins: view.inlineFullscreen ? 0 : view.detached ? Theme.space8 : Theme.space16
                    }
                    media: root.media
                    videoSinks: root.videoSinks
                    avatarTint: root.avatarTint
                    call: root.call
                    fullscreen: view.inlineFullscreen
                    fullscreenControlsVisible: view.fullscreenControlsVisible
                    bottomOverlayInset: Platform.isMobile && view.fullscreen && view.fullscreenControlsVisible
                        ? fullscreenCallControls.height : 0
                    stripOpen: view.detached || view.stripOpen
                    stripToggleAvailable: !view.detached
                    dragWindow: view.detached
                    showStreamStats: view.showStreamStats
                    presentation: view.detached ? view.popOutPresentation : App.VisibleTiles.All
                    columnMode: view.detached && view.popOutPresentation === App.VisibleTiles.All
                    onStripToggled: view.stripOpen = !view.stripOpen
                    onFullscreenToggled: view.fullscreen ? view.leaveFullscreen() : view.enterFullscreen()
                    onPictureInPictureRequested: key => root.openPictureInPicture(key)
                    onFullscreenControlsToggled: view.fullscreenControlsVisible = !view.fullscreenControlsVisible
                    onShareSettingsRequested: anchor => root.shareSettingsRequested(anchor)
                    onMenuRequested: (tile, x, y) => participantMenu.openAt(tile, x, y, {
                            kind: tile.kind,
                            key: tile.key
                        })
                }

                Text {
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, parent.width - Theme.space32)
                    visible: view.detached
                    text: qsTr("Call is open in a separate window")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                IconButton {
                    objectName: "callPopOutButton"
                    readonly property bool showButton: Platform.supportsSeparateWindows && root.voiceContent
                        && !view.fullscreen && root.call.state !== App.Call.Ended
                    readonly property Item streamSlot: showButton && !view.detached && view.enlarged
                        ? view.focusedTile?.popOutSlot ?? null : null
                    parent: streamSlot ?? tilesArea
                    implicitWidth: streamSlot ? streamSlot.width : Theme.controlHeightCompact
                    implicitHeight: implicitWidth
                    visible: showButton
                    anchors { top: parent.top; right: parent.right; margins: streamSlot ? 0 : Theme.space16 }
                    icon.source: view.detached ? "qrc:/icons/arrow-left.svg" : "qrc:/icons/picture-in-picture.svg"
                    iconColor: hovered || down ? Theme.textStrong : Theme.textOnAccent
                    restColor: Theme.scrim
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: view.detached ? qsTr("Return to call") : qsTr("Open in separate window")
                    Accessible.name: ToolTip.text
                    onClicked: view.detached ? view.returnFromPopOut() : view.openPopOut()
                }
            }

            ParticipantMenu {
                id: participantMenu
                parent: stage.Overlay.overlay
                audio: root.audio
                media: root.media
                directory: root.session.directory
                session: root.session
                call: root.call
                streamStatsVisible: view.showStreamStats
                onStreamStatsToggled: view.showStreamStats = !view.showStreamStats
                onProfileRequested: (userId, anchor) => {
                    if (view.detached) {
                        view.returnFromPopOut();
                        root.memberProfileRequested(userId, null);
                    } else {
                        root.memberProfileRequested(userId, anchor);
                    }
                }
                onKickRequested: userId => {
                    if (view.detached)
                        view.returnFromPopOut();
                    root.kickMemberRequested(userId);
                }
            }
    }

    function followCall() {
        if (root.session.call)
            root.call = root.session.call;
    }

    function toggleStreamStats() {
        const view = callView.item as CallView;
        if (view)
            view.showStreamStats = !view.showStreamStats;
    }

    function handleBack() {
        if ((chatLoader.item as ChatView)?.handleBack()) return true;
        if (root.spaceActivityOpen) {
            root.session.activities.minimize();
            return true;
        }
        const view = callView.item as CallView;
        if (!root.callShown || root.activityOpen || !view)
            return false;
        if (view.fullscreen) {
            view.leaveFullscreen();
            return true;
        }
        if (root.spaceBroadcastOpen) {
            root.closeSpaceBroadcast();
            return true;
        }
        if (view.enlarged) {
            root.call.clearFocus();
            return true;
        }
        return false;
    }
}
