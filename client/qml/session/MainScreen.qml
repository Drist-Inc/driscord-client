pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQml.Models
import driscord
import driscord as App

Item {
    id: root
    objectName: "mainScreen"

    required property App.AuthManager authManager
    required property App.Audio audio
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.UpdateManager updateManager
    required property App.LogExporter logExporter
    required property App.Tray tray
    required property App.AvatarTint avatarTint
    required property App.Keybinds keybinds
    required property App.SleepBlocker sleepBlocker
    required property App.OverlaySettings overlaySettings
    required property App.LanguageSettings languageSettings

    property bool mobile: Platform.isMobile
    required property App.Session session
    property App.Application application: null
    property string pendingInvite: ""
    signal invitePresented

    enum SettingsTarget { None, Account, Server, Group, ClearGroupHistory, ProfileAppearance }
    property int pendingSettings: MainScreen.SettingsTarget.None

    onPendingInviteChanged: Qt.callLater(root.presentInvite)
    Component.onCompleted: {
        root.restoreLayout();
        root.restoreMembersWidth();
        root.layoutLive = true;
        Qt.callLater(root.presentInvite);
        root.followOverlayCall();
        root.session.setSpaceVoice(root.audio.announcedVoice);
        if (root.mobile) root.session.showHome();
    }
    Component.onDestruction: {
        if (sidebarSaveTimer.running) {
            sidebarSaveTimer.stop();
            root.saveLayout();
        }
        if (membersSaveTimer.running) {
            membersSaveTimer.stop();
            root.saveMembersWidth();
        }
        root.overlaySettings.editing = false;
        root.audio.setPushToTalk(false, false);
    }
    Connections {
        target: root.audio
        function onOwnVoiceChanged() { root.session.setSpaceVoice(root.audio.announcedVoice) }
    }

    readonly property int sidebarDefaultWidth: 240
    readonly property int sidebarMinimumWidth: 160
    readonly property int sidebarMaximumWidth: sidebarDefaultWidth * 3 / 2
    property real sidebarWidth: sidebarDefaultWidth
    property bool sidebarCollapsed: false
    readonly property int membersDefaultWidth: Theme.membersPanelWidth
    readonly property int membersMinimumWidth: 160
    readonly property int membersMaximumWidth: root.sidebarMaximumWidth
    property real membersWidth: membersDefaultWidth
    property bool membersOpen: true
    property bool groupMembersOpen: true
    readonly property bool groupContent: root.session.content === App.Session.Content.Group
        && root.session.messages.groupId > 0
    readonly property bool membersAvailable: root.session.directory.selectedServerId >= 0 || root.groupContent
    readonly property bool voiceChannelChatOpen: root.session.voiceChannelChatOpen && !contentPanel.popOutChatHost
    readonly property int currentGroupId: root.session.messages.groupId
    onGroupContentChanged: if (root.mobile && !root.groupContent) membersDrawer.close()
    onCurrentGroupIdChanged: if (root.mobile) membersDrawer.close()
    onVoiceChannelChatOpenChanged: if (root.mobile && root.voiceChannelChatOpen) membersDrawer.close()
    property alias voiceCollapsed: sidebar.voiceCollapsed
    readonly property bool compactLayout: root.mobile

    // These layout values are kept separately for each Server.
    readonly property int layoutServerId: root.session.directory.selectedServerId
    readonly property bool channelListCollapsed: !root.mobile && root.layoutServerId >= 0 && root.sidebarCollapsed
    // False while the screen is being built or a stored layout is being
    // applied: those changes are not the user's and must not be saved.
    property bool layoutLive: false
    property App.Call overlayCall: null
    onLayoutServerIdChanged: {
        if (root.layoutLive)
            root.restoreLayout();
    }
    onApplicationChanged: {
        if (root.layoutLive) {
            root.restoreLayout();
            root.restoreMembersWidth();
        }
    }
    Timer {
        id: sidebarSaveTimer
        interval: 250
        onTriggered: root.saveLayout()
    }
    Timer {
        id: membersSaveTimer
        interval: 250
        onTriggered: root.saveMembersWidth()
    }

    onSidebarWidthChanged: {
        if (resizeDrag.active) {
            sidebarSaveTimer.restart();
        } else {
            sidebarSaveTimer.stop();
            root.saveLayout();
        }
    }
    onSidebarCollapsedChanged: root.saveLayout()
    onMembersWidthChanged: {
        if (membersResizeDrag.active) {
            membersSaveTimer.restart();
        } else {
            membersSaveTimer.stop();
            root.saveMembersWidth();
        }
    }
    onMembersOpenChanged: root.saveLayout()
    onVoiceCollapsedChanged: root.saveLayout()

    function followOverlayCall() {
        if (root.overlayCall !== null && root.session.call === null)
            root.overlaySettings.editing = false;
        root.overlayCall = root.session.call;
    }

    function openCamera() {
        cameraDialogLoader.openWith(item => (item as CameraDialog).open());
    }

    Connections {
        target: root.session
        function onCallChanged() { root.followOverlayCall() }
        function onInviteVoiceUnavailable(message: string) {
            inviteVoiceUnavailableLoader.message = message;
            inviteVoiceUnavailableLoader.active = true;
            (inviteVoiceUnavailableLoader.item as DiscordDialog)?.open();
        }
    }

    Connections {
        target: root.overlayCall
        function onStateChanged() {
            if (root.overlayCall !== null && root.overlayCall === root.session.call
                    && root.overlayCall.state === App.Call.Ended)
                root.overlaySettings.editing = false;
        }
    }

    Loader {
        objectName: "voiceOverlayLoader"
        active: Platform.supportsSeparateWindows && (root.overlaySettings.editing || (root.overlaySettings.enabled
            && root.overlayCall !== null && root.overlayCall === root.session.call))
        sourceComponent: VoiceOverlay {
            call: root.overlayCall
            settings: root.overlaySettings
            avatarTint: root.avatarTint
            ownerItem: root
            shown: !root.overlaySettings.applicationActive
            previewName: root.session.profile.displayName || root.session.profile.username
            previewAvatarUrl: root.session.profile.avatarUrl
        }
    }

    Binding {
        target: root.keybinds
        property: "window"
        value: root.Window.window
    }

    Instantiator {
        model: root.keybinds
        delegate: QtObject {
            required property int action
            required property var keys
            readonly property bool actionEnabled: root.shortcutEnabled(action)
            onActionEnabledChanged: root.keybinds.setActionEnabled(action, actionEnabled)
            onKeysChanged: if (action === App.Keybinds.PushToTalk) root.audio.setPushToTalk(keys.length > 0, false)
            Component.onCompleted: {
                root.keybinds.setActionEnabled(action, actionEnabled);
                if (action === App.Keybinds.PushToTalk)
                    root.audio.setPushToTalk(keys.length > 0, false);
            }
        }
    }

    Connections {
        target: root.keybinds
        function onTriggered(action) {
            if (root.shortcutEnabled(action))
                root.runShortcut(action)
        }
        function onReleased(action) {
            if (action === App.Keybinds.PushToTalk)
                root.audio.setPushToTalk(true, false)
        }
    }

    Connections {
        id: settingsKeyboardGuard
        target: InputMethod
        enabled: root.mobile && root.Window.active
            && (((settingsDialogLoader.item as SettingsDialog)?.visible ?? false)
                || ((serverSettingsDialogLoader.item as ServerSettingsDialog)?.visible ?? false))
        function onVisibleChanged() {
            // Android can replay an earlier IME show after the modal takes focus.
            if (InputMethod.visible && !root.settingsEditorFocused())
                InputMethod.hide();
        }
    }

    Drawer {
        id: membersDrawer
        objectName: "mobileMembersDrawer"
        parent: root
        edge: Qt.RightEdge
        width: Math.min(root.width - Theme.space32, Theme.membersPanelWidth + Theme.space32)
        height: root.height - Keyboard.bottomInset(root)
        padding: 0
        interactive: root.mobile && root.membersAvailable && !root.voiceChannelChatOpen
        dragMargin: interactive ? Math.min(root.width / 3, Theme.space32 * 2) : 0
        modal: true
        focus: true
        Overlay.modal: Rectangle { color: Theme.modalScrim }
        onAboutToShow: InputMethod.hide()
        onClosed: Qt.callLater(root.presentSettings)
        contentItem: Item {
            id: membersDrawerContent
            Shortcut {
                sequence: "Back"
                enabled: root.mobile && membersDrawer.visible
                onActivated: membersDrawer.close()
            }
            IconButton {
                implicitWidth: Theme.touchTarget
                implicitHeight: Theme.touchTarget
                anchors {
                    right: parent.right
                    top: parent.top
                    rightMargin: Theme.space4
                    topMargin: Math.max(0, (Theme.navigationHeaderHeight - height) / 2)
                }
                z: 1
                icon.source: "qrc:/icons/x.svg"
                Accessible.name: qsTr("Close members")
                onClicked: membersDrawer.close()
            }
        }
        background: Rectangle { color: Theme.bgSecondary }
    }

    AppearanceWallpaper {
        id: clientWallpaper
        objectName: "clientWallpaper"
        anchors.fill: parent
        sourceUrl: Theme.clientWallpaperEnabled ? Theme.wallpaperSource : ""
        tintOpacity: 0
    }

    Rectangle {
        anchors.fill: parent
        visible: root.mobile && !clientWallpaper.ready
        color: root.voiceChannelChatOpen ? Theme.bgPrimary : contentPanel.callShown ? Theme.callBackground
            : root.session.content === App.Session.Content.Home || root.session.content === App.Session.Content.ServerHome
                ? Theme.bgSecondary : Theme.bgPrimary
    }

    ColumnLayout {
        objectName: "mainViewport"
        anchors {
            fill: parent
            bottomMargin: Keyboard.bottomInset(root)
        }
        spacing: 0

        Repeater {
            model: root.session.privateCalls
            delegate: Rectangle {
                id: incomingCall
                required property var modelData
                readonly property bool narrow: width < Theme.dp(400)
                objectName: "incomingPrivateCall"
                visible: incomingCall.modelData.incoming && !incomingCall.modelData.current && !root.session.profile.doNotDisturb
                color: "transparent"
                implicitHeight: incomingCard.implicitHeight + Theme.space16
                Layout.fillWidth: true

                Rectangle {
                    id: incomingCard
                    anchors {
                        fill: parent
                        leftMargin: incomingCall.narrow ? Theme.space8 : Theme.space12
                        rightMargin: incomingCall.narrow ? Theme.space8 : Theme.space12
                        topMargin: Theme.space8
                        bottomMargin: Theme.space8
                    }
                    implicitHeight: callContent.implicitHeight + Theme.space16
                    color: Theme.brandFaint
                    radius: Theme.radiusSurface
                    border { width: 1; color: Theme.serverTagBorder(Theme.brand) }
                    clip: true

                    RowLayout {
                        id: callContent
                        anchors {
                            fill: parent
                            leftMargin: incomingCall.narrow ? Theme.space8 : Theme.space16
                            rightMargin: incomingCall.narrow ? Theme.space8 : Theme.space12
                            topMargin: Theme.space8
                            bottomMargin: Theme.space8
                        }
                        spacing: incomingCall.narrow ? Theme.space8 : Theme.space12

                        Rectangle {
                            Layout.preferredWidth: Theme.controlHeightCompact
                            Layout.preferredHeight: Theme.controlHeightCompact
                            radius: width / 2
                            color: Theme.brand
                            IconBox {
                                anchors.centerIn: parent
                                source: "qrc:/icons/phone.svg"
                                color: Theme.textOnAccent
                                size: 18
                            }
                        }

                        ColumnLayout {
                            spacing: Theme.space2
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0

                            Text {
                                text: qsTr("Incoming call")
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                color: Theme.textMuted
                                font { pixelSize: Theme.fontCaption; bold: true }
                            }
                            Text {
                                text: incomingCall.modelData.title
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                font { pixelSize: Theme.fontMd; bold: true }
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                        }

                        DiscordButton {
                            objectName: "acceptPrivateCallButton"
                            variant: "primary"
                            text: qsTr("Accept")
                            enabled: !root.session.callPending
                            compact: true
                            leftPadding: incomingCall.narrow ? Theme.space8 : Theme.space12
                            onClicked: root.session.acceptCall(incomingCall.modelData.id)
                        }
                        DiscordButton {
                            objectName: "declinePrivateCallButton"
                            text: qsTr("Decline")
                            enabled: !root.session.callPending
                            variant: "neutral"
                            compact: true
                            leftPadding: incomingCall.narrow ? Theme.space8 : Theme.space12
                            onClicked: root.session.declineCall(incomingCall.modelData.id)
                        }
                    }
                }
            }
        }

        Banner {
            objectName: "updateBanner"
            color: Theme.green
            visible: root.updateManager.noticeVisible
            closable: true
            text: {
                const updates = root.updateManager;
                if (!updates.installOnRestart)
                    return qsTr("Update %1 is available - click to view").arg(updates.latestVersion);
                if (updates.canApply)
                    return qsTr("Update %1 is ready and will be installed on restart").arg(updates.latestVersion);
                return qsTr("Update %1 is available and will be installed on restart").arg(updates.latestVersion);
            }
            Layout.fillWidth: true
            onActivated: root.ensureSettingsDialog()?.openAdvanced()
            onClosed: root.updateManager.dismissNotice()
        }

        Banner {
            objectName: "mobileOngoingCall"
            visible: root.compactLayout && root.session.call !== null && !contentPanel.callShown
            text: qsTr("Return to call: %1").arg(root.session.call?.channelName ?? "")
            color: Theme.green
            Layout.fillWidth: true
            onActivated: root.session.showCallChannel()
        }

        RowLayout {
            id: mainRow
            spacing: 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            transform: MobileSlide {
                objectName: "mobileNavigationSlide"
                depth: {
                    if (!root.mobile) return -1;
                    if (root.voiceChannelChatOpen) return 3;
                    switch (root.session.content) {
                    case App.Session.Content.Home: return 0;
                    case App.Session.Content.ServerHome:
                    case App.Session.Content.Direct:
                    case App.Session.Content.Group:
                    case App.Session.Content.PrivateCall: return 1;
                    default: return 2;
                    }
                }
            }

            ServerColumn {
                id: serverCol
                color: clientWallpaper.ready ? Theme.clientWallpaperSurface(Theme.bgTertiary) : Theme.bgTertiary
                directory: root.session.directory
                messages: root.session.messages
                voiceChannels: root.session.voiceChannels
                avatarTint: root.avatarTint
                spaceRosters: root.session.spaceRosters
                visible: !root.compactLayout
                Layout.preferredWidth: Theme.railWidth
                Layout.fillHeight: true
                bottomInset: root.channelListCollapsed ? 0 : sidebar.footerHeight
                onDirectRequested: userId => {
                    root.session.openDirect(userId);
                    root.showConversation();
                }
                onCreateServerRequested: createServerDialogLoader.openWith(item => (item as CreateServerDialog).open())
                onJoinServerRequested: root.openJoinInviteDialog(dialog => dialog.open())
            }

            Sidebar {
                id: sidebar
                color: clientWallpaper.ready ? Theme.clientWallpaperSurface(Theme.bgSecondary) : Theme.bgSecondary
                audio: root.audio
                media: root.media
                videoSinks: root.videoSinks

                avatarTint: root.avatarTint
                session: root.session
                visible: !root.compactLayout && !root.channelListCollapsed
                canCollapse: root.layoutServerId >= 0
                externalDock: root.channelListCollapsed ? collapsedSidebarDockLayout : null
                memberProfileOpen: (serverMemberDialogLoader.item as ServerMemberDialog)?.visible ?? false
                railWidth: serverCol.width
                z: 1
                Layout.preferredWidth: root.sidebarWidth
                Layout.fillHeight: true
                onSettingsRequested: {
                    root.requestSettings(MainScreen.SettingsTarget.Account);
                }
                onProfileEditRequested: root.requestSettings(MainScreen.SettingsTarget.ProfileAppearance)
                onServerHomeRequested: root.session.directory.selectChannel(-1)
                // Server selection restores a channel too; only explicit
                // channel or conversation requests close mobile navigation.
                onContentRequested: root.showConversation()
                onVoiceChannelRequested: {
                    root.session.activities.minimize();
                    root.showConversation();
                }
                onActivityRequested: root.session.showCallChannel()
                onCallChannelRequested: {
                    root.session.activities.minimize();
                    root.session.showCallChannel();
                    root.showConversation();
                }
                onSpaceBroadcastRequested: key => {
                    root.session.activities.minimize();
                    root.session.showCallChannel();
                    contentPanel.openSpaceStream(key);
                    root.showConversation();
                }
                onNewMessageRequested: newDirectDialogLoader.openWith(item => (item as NewDirectDialog).open())
                onServerSettingsRequested: {
                    root.requestSettings(MainScreen.SettingsTarget.Server);
                }
                onShareRequested: {
                    const dialog = root.ensureShareDialog();
                    if (root.media.sharing)
                        dialog?.openForEditing();
                    else
                        dialog?.open();
                }
                onCameraRequested: root.openCamera()
                onInviteUsersRequested: inviteUsersDialogLoader.openWith(item => (item as InviteUsersDialog).open())
                onCreateChannelRequested: createChannelDialogLoader.openWith(item => (item as CreateChannelDialog).open())
                onChannelSettingsRequested: (channelId, name) => channelSettingsDialogLoader.openWith(item => (item as ChannelSettingsDialog).openFor(channelId, name))
                onGroupSettingsRequested: conversationId => {
                    root.session.openGroup(conversationId);
                    root.requestSettings(MainScreen.SettingsTarget.Group);
                }
                onGroupClearHistoryRequested: conversationId => {
                    clearGroupHistoryLoader.conversationId = conversationId;
                    root.requestSettings(MainScreen.SettingsTarget.ClearGroupHistory);
                }
                onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
                onKickMemberRequested: userId => root.ensureServerMemberDialog()?.confirmKick(userId)
                onCollapseRequested: {
                    root.sidebarCollapsed = true;
                    showChannels.forceActiveFocus();
                }

                // The border with the call view: drag to resize, double-click to reset.
                Item {
                    objectName: "sidebarResizeHandle"
                    visible: !root.compactLayout
                    width: 8
                    anchors {
                        top: parent.top
                        bottom: parent.bottom
                        right: parent.right
                        rightMargin: -width / 2
                    }

                    MouseArea {
                        id: resizeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.SplitHCursor
                        Accessible.role: Accessible.Grip
                        Accessible.name: qsTr("Resize the channel list")
                        onDoubleClicked: root.sidebarWidth = root.sidebarDefaultWidth

                        // Inside the area, so it sees the press before the area
                        // takes it and takes the gesture over once it drags.
                        DragHandler {
                            id: resizeDrag
                            property real startWidth: 0
                            target: null
                            yAxis.enabled: false
                            cursorShape: Qt.SplitHCursor
                            onActiveChanged: {
                                if (resizeDrag.active) {
                                    resizeDrag.startWidth = root.sidebarWidth;
                                } else if (sidebarSaveTimer.running) {
                                    sidebarSaveTimer.stop();
                                    root.saveLayout();
                                }
                            }
                            xAxis.onActiveValueChanged: root.resizeSidebar(resizeDrag.startWidth + resizeDrag.xAxis.activeValue)
                        }
                    }

                    Rectangle {
                        width: 2
                        color: Theme.brand
                        opacity: resizeArea.containsMouse || resizeDrag.active ? 1 : 0
                        anchors {
                            top: parent.top
                            bottom: parent.bottom
                            horizontalCenter: parent.horizontalCenter
                        }
                        Behavior on opacity {
                            NumberAnimation {
                                duration: Theme.animFast
                                easing.type: Theme.easeStandard
                            }
                        }
                    }
                }
            }

            Rectangle {
                visible: root.channelListCollapsed
                color: clientWallpaper.ready ? Theme.clientWallpaperSurface(Theme.bgSecondary) : Theme.bgSecondary
                Layout.preferredWidth: Theme.headerHeight
                Layout.fillHeight: true

                IconButton {
                    id: showChannels
                    objectName: "showChannelList"
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: (Theme.navigationHeaderHeight - height) / 2
                    focusPolicy: Qt.StrongFocus
                    icon.source: "qrc:/icons/arrow-right.svg"
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: qsTr("Show channel list")
                    Accessible.name: ToolTip.text
                    onClicked: {
                        root.sidebarCollapsed = false;
                        sidebar.focusCollapseButton();
                    }
                }
            }

            ContentPanel {
                id: contentPanel
                clientWallpaperVisible: clientWallpaper.ready
                audio: root.audio
                media: root.media

                videoSinks: root.videoSinks
                avatarTint: root.avatarTint
                objectName: "contentPanel"
                mobile: root.mobile
                onBackRequested: root.handleBack()
                onSettingsRequested: root.requestSettings(MainScreen.SettingsTarget.Account)
                onServerSettingsRequested: root.requestSettings(MainScreen.SettingsTarget.Server)
                onChannelSettingsRequested: (channelId, name) => channelSettingsDialogLoader.openWith(item => (item as ChannelSettingsDialog).openFor(channelId, name))
                session: root.session
                membersVisible: membersPanel.visible
                onMembersRequested: if (root.mobile) membersDrawer.open()
                onCameraRequested: root.openCamera()
                onShareSettingsRequested: anchor => root.ensureShareDialog()?.openForEditing(anchor.Window.window.contentItem)
                onLeaveCallRequested: root.session.leaveCall()
                onNewMessageRequested: newDirectDialogLoader.openWith(item => (item as NewDirectDialog).open())
                onGroupClearHistoryRequested: conversationId => {
                    clearGroupHistoryLoader.conversationId = conversationId;
                    root.requestSettings(MainScreen.SettingsTarget.ClearGroupHistory);
                }
                onCreateServerRequested: createServerDialogLoader.openWith(item => (item as CreateServerDialog).open())
                onJoinServerRequested: root.openJoinInviteDialog(dialog => dialog.open())
                onInviteUsersRequested: inviteUsersDialogLoader.openWith(item => (item as InviteUsersDialog).open())
                onCreateChannelRequested: createChannelDialogLoader.openWith(item => (item as CreateChannelDialog).open())
                onKickMemberRequested: userId => root.ensureServerMemberDialog()?.confirmKick(userId)
                onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
                visible: !(root.mobile && root.voiceChannelChatOpen)
                Layout.fillWidth: true
                Layout.fillHeight: true
            }

            VoiceChatPanel {
                id: voiceChannelChatPanel
                objectName: "voiceChannelChatPanel"
                visible: root.voiceChannelChatOpen
                mobile: root.mobile
                readonly property int availableWidth: Math.max(0, mainRow.width - contentPanel.x)
                minimumChatWidth: Math.min(Theme.dp(280), Math.floor(availableWidth * 0.4))
                maximumChatWidth: availableWidth - Math.min(Theme.dp(340), Math.floor(availableWidth / 2))
                defaultChatWidth: Math.min(Theme.dp(360), root.width * 0.4)
                Layout.fillWidth: root.mobile
                Layout.fillHeight: true
                Layout.preferredWidth: root.mobile ? 0 : panelWidth

                Loader {
                    id: voiceChannelChatLoader
                    objectName: "voiceChannelChatLoader"
                    parent: contentPanel.popOutChatHost ?? voiceChannelChatPanel
                    anchors.fill: parent
                    anchors.leftMargin: root.mobile ? 0 : 1
                    active: root.session.voiceChannelChatOpen
                    asynchronous: true
                    sourceComponent: ChatView {
                        mobile: root.mobile
                        voiceChannelChat: true
                        movableHeader: contentPanel.popOutChatHost !== null
                        showPanelCloseButton: !root.mobile
                        messages: root.session.messages
                        directory: root.session.directory
                        callChannelId: root.session.call?.channelId ?? -1
                        avatarTint: root.avatarTint
                        onBackRequested: root.handleBack()
                        onPanelCloseRequested: root.session.closeVoiceChannelChat()
                        onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
                    }
                }
            }

            Item {
                id: membersPanel
                objectName: "membersPanel"
                parent: root.mobile ? membersDrawerContent : mainRow
                states: State {
                    name: "mobileMembers"
                    when: root.mobile
                    AnchorChanges {
                        target: membersPanel
                        anchors {
                            left: membersDrawerContent.left
                            right: membersDrawerContent.right
                            top: membersDrawerContent.top
                            bottom: membersDrawerContent.bottom
                        }
                    }
                }
                visible: !root.voiceChannelChatOpen && root.membersAvailable
                    && (root.mobile ? membersDrawer.visible : root.groupContent ? root.groupMembersOpen : root.membersOpen)
                Layout.minimumWidth: root.membersMinimumWidth
                Layout.preferredWidth: root.membersWidth
                Layout.fillHeight: true

                Loader {
                    anchors.fill: parent
                    active: membersPanel.visible
                    sourceComponent: root.groupContent ? groupMembers : serverMembers
                }
                Component {
                    id: serverMembers
                    ServerMembersPanel {
                        color: clientWallpaper.ready && !root.mobile ? Theme.clientWallpaperSurface(Theme.bgSecondary) : Theme.bgSecondary
                        directory: root.session.directory
                        avatarTint: root.avatarTint
                        onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
                    }
                }
                Component {
                    id: groupMembers
                    GroupMembersPanel {
                        color: clientWallpaper.ready && !root.mobile ? Theme.clientWallpaperSurface(Theme.bgSecondary) : Theme.bgSecondary
                        messages: root.session.messages
                        avatarTint: root.avatarTint
                        onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
                    }
                }

                Item {
                    objectName: "membersResizeHandle"
                    visible: !root.compactLayout && membersPanel.visible
                    width: 8
                    z: 1
                    anchors {
                        top: parent.top
                        bottom: parent.bottom
                        left: parent.left
                        leftMargin: -width / 2
                    }

                    MouseArea {
                        id: membersResizeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.SplitHCursor
                        Accessible.role: Accessible.Grip
                        Accessible.name: qsTr("Resize the members list")
                        onDoubleClicked: root.resizeMembers(root.membersDefaultWidth)

                        DragHandler {
                            id: membersResizeDrag
                            property real startWidth: 0
                            target: null
                            yAxis.enabled: false
                            cursorShape: Qt.SplitHCursor
                            onActiveChanged: {
                                if (membersResizeDrag.active) {
                                    membersResizeDrag.startWidth = root.membersWidth;
                                } else if (membersSaveTimer.running) {
                                    membersSaveTimer.stop();
                                    root.saveMembersWidth();
                                }
                            }
                            xAxis.onActiveValueChanged: root.resizeMembers(membersResizeDrag.startWidth - membersResizeDrag.xAxis.activeValue)
                        }
                    }

                    Rectangle {
                        width: 2
                        color: Theme.brand
                        opacity: membersResizeArea.containsMouse || membersResizeDrag.active ? 1 : 0
                        anchors {
                            top: parent.top
                            bottom: parent.bottom
                            horizontalCenter: parent.horizontalCenter
                        }
                        Behavior on opacity {
                            NumberAnimation {
                                duration: Theme.animFast
                                easing.type: Theme.easeStandard
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            objectName: "collapsedSidebarDock"
            visible: root.channelListCollapsed
            color: clientWallpaper.ready ? Theme.clientWallpaperSurface(Theme.bgTertiary) : Theme.bgTertiary
            Layout.fillWidth: true
            Layout.preferredHeight: sidebar.footerHeight

            ColumnLayout {
                id: collapsedSidebarDockLayout
                width: root.sidebarWidth + Theme.railWidth
                anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            }
        }

        CallActionBar {
            soundboard: root.session.soundboard
            objectName: "mobileCallControls"
            compact: true
            visible: root.compactLayout && contentPanel.callShown && root.overlayCall !== null
                && root.overlayCall === root.session.call
            Layout.fillWidth: true
            audio: root.audio
            media: root.media
            call: root.overlayCall
            statisticsAvailable: contentPanel.streamStatsAvailable
            statisticsVisible: contentPanel.streamStatsVisible
            returnToCallVisible: !contentPanel.callShown
            onStatisticsToggled: contentPanel.toggleStreamStats()
            onCameraRequested: root.openCamera()
            onReturnToCallRequested: root.session.showCallChannel()
            onLeaveRequested: root.session.leaveCall()
        }
    }

    IconButton {
        objectName: "membersToggleButton"
        anchors {
            right: parent.right
            rightMargin: Theme.space16
        }
        y: mainRow.y + (Theme.navigationHeaderHeight - height) / 2
        visible: !root.compactLayout && !root.voiceChannelChatOpen && contentPanel.membersToggleShown
        checkable: true
        checked: membersPanel.visible
        icon.source: "qrc:/icons/users.svg"
        iconColor: checked ? Theme.textStrong : Theme.textMuted
        restColor: checked ? Theme.bgSelected : "transparent"
        ToolTip.visible: hovered
        ToolTip.text: checked ? qsTr("Hide members") : qsTr("Show members")
        Accessible.name: ToolTip.text
        onClicked: {
            if (root.groupContent)
                root.groupMembersOpen = !root.groupMembersOpen;
            else
                root.membersOpen = !root.membersOpen;
        }
    }

    Connections {
        target: root.tray
        function onUpdatesRequested() {
            root.ensureSettingsDialog()?.openAdvanced();
        }
    }
    Connections {
        target: root.session.messages
        function onGroupOpened() {
            root.showConversation();
        }
        function onInviteLinkOpened(code: string) {
            root.openJoinInviteDialog(dialog => dialog.openFor(code));
        }
    }

    Loader {
        id: settingsDialogLoader
        active: false
        sourceComponent: SettingsDialog {
            mobile: root.mobile
            deferContent: true
            application: root.application
            spaceScene: root.session.spaceScene
            authManager: root.authManager
            audio: root.audio
            activities: root.session.activities

            media: root.media
            updateManager: root.updateManager
            logExporter: root.logExporter

            avatarTint: root.avatarTint
            keybinds: root.keybinds
            sleepBlocker: root.sleepBlocker
            overlaySettings: root.overlaySettings
            languageSettings: root.languageSettings
            tray: root.tray
            objectName: "settingsDialog"
            profile: root.session.profile
            messages: root.session.messages
            directory: root.session.directory
            inCall: root.session.call !== null
        }
    }
    function ensureSettingsDialog(): SettingsDialog {
        settingsDialogLoader.active = true;
        return settingsDialogLoader.item as SettingsDialog;
    }
    Loader {
        id: shareDialogLoader
        active: false
        sourceComponent: ShareDialog {
            parent: root
            media: root.media
            publicationAllowed: root.session.call !== null && root.session.call.canStream
            maxHeight: root.session.call !== null ? root.session.call.streamMaxHeight : 0
            maxFps: root.session.call !== null ? root.session.call.streamMaxFps : 0
        }
    }
    function ensureShareDialog(): ShareDialog {
        shareDialogLoader.active = true;
        return shareDialogLoader.item as ShareDialog;
    }
    component AsyncDialogLoader: Loader {
        id: dialogLoader
        property var pendingAction: null
        active: false
        asynchronous: true
        onLoaded: {
            const action = dialogLoader.pendingAction;
            dialogLoader.pendingAction = null;
            if (typeof action === "function" && dialogLoader.item)
                action(dialogLoader.item);
        }
        function openWith(action: var): void {
            if (dialogLoader.status === Loader.Ready && dialogLoader.item) {
                if (typeof action === "function")
                    action(dialogLoader.item);
                return;
            }
            dialogLoader.pendingAction = action;
            dialogLoader.active = true;
        }
    }

    AsyncDialogLoader {
        id: cameraDialogLoader
        sourceComponent: CameraDialog {
            media: root.media
            videoSinks: root.videoSinks
            publicationAllowed: root.session.call !== null && root.session.call.canVideo
        }
    }
    Loader {
        id: activityPickerLoader
        property bool loadedOnce: false
        active: root.session.activities.view === App.Activities.Picker || loadedOnce
        onStatusChanged: if (status === Loader.Ready) loadedOnce = true
        sourceComponent: ActivityPicker {
            activities: root.session.activities
        }
    }
    AsyncDialogLoader {
        id: createServerDialogLoader
        sourceComponent: CreateServerDialog {
            directory: root.session.directory
        }
    }
    AsyncDialogLoader {
        id: createChannelDialogLoader
        sourceComponent: CreateChannelDialog {
            directory: root.session.directory
        }
    }
    AsyncDialogLoader {
        id: channelSettingsDialogLoader
        sourceComponent: ChannelSettingsDialog {
            directory: root.session.directory
            languageSettings: root.languageSettings
        }
    }
    AsyncDialogLoader {
        id: serverSettingsDialogLoader
        sourceComponent: ServerSettingsDialog {
            languageSettings: root.languageSettings
            directory: root.session.directory
            avatarTint: root.avatarTint
            messages: root.session.messages
            onMemberProfileRequested: (userId, anchor) => root.ensureServerMemberDialog()?.toggleAt(userId, anchor)
        }
    }
    Loader {
        id: serverMemberDialogLoader
        active: false
        sourceComponent: ServerMemberDialog {
            parent: anchorItem ? anchorItem.Overlay.overlay : root.Overlay.overlay
            directory: root.session.directory
            messages: root.session.messages
            avatarTint: root.avatarTint
            onJoinRequested: channelId => {
                root.session.joinVoiceChannel(root.session.directory.selectedServerId, channelId);
                root.showConversation();
            }
            onMessageRequested: userId => {
                root.session.openDirect(userId);
                root.showConversation();
            }
            canInviteToCall: root.session.call !== null
            invitingToSpaceRoom: root.session.call !== null && root.session.call.spaceRoomId > 0
            onInviteToCallRequested: userId => root.session.inviteToCall(userId)
        }
    }
    function ensureServerMemberDialog(): ServerMemberDialog {
        serverMemberDialogLoader.active = true;
        return serverMemberDialogLoader.item as ServerMemberDialog;
    }
    AsyncDialogLoader {
        id: newDirectDialogLoader
        sourceComponent: NewDirectDialog {
            session: root.session
            avatarTint: root.avatarTint
            onConversationOpened: root.showConversation()
        }
    }
    Loader {
        id: inviteVoiceUnavailableLoader
        active: false
        property string message: ""
        sourceComponent: DiscordDialog {
            objectName: "inviteVoiceUnavailableDialog"
            title: qsTr("Voice channel unavailable")
            preferredWidth: Math.min(Theme.dp(480), root.width - Theme.space32)
            acceptText: qsTr("Close")
            acceptVariant: "neutral"
            acceptObjectName: "closeInviteVoiceUnavailableButton"
            Text {
                objectName: "inviteVoiceUnavailableMessage"
                width: parent.width
                text: inviteVoiceUnavailableLoader.message
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
            }
        }
    }
    Loader {
        id: clearGroupHistoryLoader
        active: false
        property int conversationId: -1
        sourceComponent: DiscordDialog {
            id: clearGroupHistoryDialog
            objectName: "clearGroupHistoryDialog"
            readonly property int conversationId: clearGroupHistoryLoader.conversationId
            property bool submitted: false
            title: qsTr("Clear chat history")
            preferredWidth: 440
            acceptText: root.session.messages.groupHistoryClearing ? qsTr("Clearing...") : qsTr("Clear history")
            rejectText: qsTr("Cancel")
            acceptVariant: "danger"
            acceptKeepsOpen: true
            acceptEnabled: !root.session.messages.groupHistoryClearing
            acceptObjectName: "confirmClearGroupHistoryButton"
            onAboutToShow: clearGroupHistoryDialog.submitted = false
            onAcceptAction: {
                clearGroupHistoryDialog.submitted = true;
                root.session.messages.clearGroupHistory(clearGroupHistoryDialog.conversationId);
            }
            ColumnLayout {
                width: parent.width
                spacing: Theme.space12
                Text {
                    text: qsTr("Clear this group's chat history only for you on this device? Other members will keep their messages.")
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "clearGroupHistoryError"
                    visible: clearGroupHistoryDialog.submitted && root.session.messages.groupHistoryError !== ""
                    text: root.session.messages.groupHistoryError
                    textFormat: Text.PlainText
                    color: Theme.dangerText
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
            Connections {
                target: root.session.messages
                function onGroupHistoryChanged() {
                    if (clearGroupHistoryDialog.visible && clearGroupHistoryDialog.submitted
                            && !root.session.messages.groupHistoryClearing && root.session.messages.groupHistoryError === "")
                        clearGroupHistoryDialog.close();
                }
            }
        }
    }
    Loader {
        id: joinInviteDialogLoader
        property bool requested: false
        property var pendingAction: null
        active: requested || root.pendingInvite !== ""
        asynchronous: true
        onLoaded: {
            const action = joinInviteDialogLoader.pendingAction;
            joinInviteDialogLoader.pendingAction = null;
            if (typeof action === "function" && joinInviteDialogLoader.item)
                action(joinInviteDialogLoader.item as JoinByInviteDialog);
        }
        sourceComponent: JoinByInviteDialog {
            directory: root.session.directory
            avatarTint: root.avatarTint
        }
    }
    AsyncDialogLoader {
        id: inviteUsersDialogLoader
        sourceComponent: InviteUsersDialog {
            avatarTint: root.avatarTint
            directory: root.session.directory
        }
    }

    function openJoinInviteDialog(action: var): void {
        if (joinInviteDialogLoader.status === Loader.Ready && joinInviteDialogLoader.item) {
            action(joinInviteDialogLoader.item as JoinByInviteDialog);
            return;
        }
        joinInviteDialogLoader.pendingAction = action;
        joinInviteDialogLoader.requested = true;
    }
    function handleBack(): bool {
        if ((settingsDialogLoader.item as SettingsDialog)?.handleBack()) return true;
        if (membersDrawer.visible) {
            membersDrawer.close();
            return true;
        }
        if (root.voiceChannelChatOpen) {
            if (!(voiceChannelChatLoader.item as ChatView)?.handleBack()) {
                if (root.mobile) InputMethod.hide();
                root.session.closeVoiceChannelChat();
            }
            return true;
        }
        if (contentPanel.handleBack()) return true;
        if (!root.mobile) return false;
        InputMethod.hide();
        switch (root.session.content) {
        case App.Session.Content.TextChannel:
        case App.Session.Content.VoiceChannel:
        case App.Session.Content.VoiceChannelPreview:
        case App.Session.Content.SpaceChannel:
        case App.Session.Content.OpeningChannel:
            root.session.openServer(root.session.directory.selectedServerId);
            return true;
        case App.Session.Content.ServerHome:
        case App.Session.Content.Direct:
        case App.Session.Content.Group:
        case App.Session.Content.PrivateCall:
            root.session.showHome();
            return true;
        case App.Session.Content.Home:
            return false;
        }
        return false;
    }

    function showConversation() {
        if (root.mobile) membersDrawer.close();
    }

    function openUpdateSettings() {
        root.showConversation();
        root.ensureSettingsDialog()?.openAdvanced();
    }

    function requestSettings(target: int) {
        root.pendingSettings = target;
        root.showConversation();
        root.presentSettings();
    }

    function presentSettings() {
        if (root.pendingSettings === MainScreen.SettingsTarget.None
                || (root.mobile && membersDrawer.visible))
            return;
        const target = root.pendingSettings;
        root.pendingSettings = MainScreen.SettingsTarget.None;
        if (root.mobile)
            root.forceActiveFocus(Qt.PopupFocusReason);
        switch (target) {
        case MainScreen.SettingsTarget.Account:
        case MainScreen.SettingsTarget.ProfileAppearance: {
            const dialog = root.ensureSettingsDialog();
            if (!dialog)
                return;
            if (target === MainScreen.SettingsTarget.ProfileAppearance)
                dialog.openProfileAppearance();
            else
                dialog.open();
            root.focusSettings(dialog.contentItem);
            return;
        }
        case MainScreen.SettingsTarget.Server: {
            serverSettingsDialogLoader.openWith(item => {
                const dialog = item as ServerSettingsDialog;
                dialog.openSettings();
                root.focusSettings(dialog.contentItem);
            });
            return;
        }
        case MainScreen.SettingsTarget.Group:
            contentPanel.openGroupSettings();
            return;
        case MainScreen.SettingsTarget.ClearGroupHistory:
            clearGroupHistoryLoader.active = true;
            (clearGroupHistoryLoader.item as DiscordDialog)?.open();
            return;
        case MainScreen.SettingsTarget.None:
            return;
        }
    }

    function focusSettings(content: Item) {
        if (root.mobile) {
            content.forceActiveFocus(Qt.PopupFocusReason);
            InputMethod.hide();
        }
    }

    function settingsEditorFocused(): bool {
        const window = root.Window.window;
        const focusItem = window ? window.activeFocusItem : null;
        const input = focusItem as TextInput;
        const edit = focusItem as TextEdit;
        const editable = (input !== null && !input.readOnly && input.enabled && input.visible)
            || (edit !== null && !edit.readOnly && edit.enabled && edit.visible);
        if (!editable)
            return false;
        // Nested popup editors share the overlay with the settings dialogs.
        for (let item = focusItem; item !== null; item = item.parent) {
            if (item === root.Overlay.overlay)
                return true;
        }
        return false;
    }

    function presentInvite() {
        if (root.pendingInvite === "")
            return;
        const code = root.pendingInvite;
        root.openJoinInviteDialog(dialog => dialog.openFor(code));
        root.invitePresented();
    }

    function resizeSidebar(width: real) {
        root.sidebarWidth = Math.round(Math.max(root.sidebarMinimumWidth, Math.min(root.sidebarMaximumWidth, width)));
    }

    function resizeMembers(width: real) {
        root.membersWidth = Math.round(Math.max(root.membersMinimumWidth, Math.min(root.membersMaximumWidth, width)));
    }

    function restoreMembersWidth() {
        if (root.application === null || root.application.membersWidth <= 0)
            return;
        root.resizeMembers(root.application.membersWidth);
    }

    function saveMembersWidth() {
        if (!root.layoutLive || root.application === null)
            return;
        root.application.membersWidth = root.membersWidth;
    }

    function restoreLayout() {
        if (root.application === null || root.layoutServerId < 0)
            return;
        const stored = root.application.serverLayout(root.layoutServerId);
        root.layoutLive = false;
        root.resizeSidebar(stored.sidebarWidth ?? root.sidebarDefaultWidth);
        root.sidebarCollapsed = stored.sidebarCollapsed ?? false;
        root.membersOpen = stored.membersOpen ?? true;
        root.voiceCollapsed = stored.voiceCollapsed ?? false;
        root.layoutLive = true;
    }

    function saveLayout() {
        if (!root.layoutLive || root.application === null || root.layoutServerId < 0)
            return;
        root.application.saveServerLayout(root.layoutServerId, {
            sidebarWidth: root.sidebarWidth,
            sidebarCollapsed: root.sidebarCollapsed,
            membersOpen: root.membersOpen,
            voiceCollapsed: root.voiceCollapsed
        });
    }

    function shortcutEnabled(action: int): bool {
        switch (action) {
        case App.Keybinds.ToggleMute:
        case App.Keybinds.PushToTalk:
            return root.session.call === null || root.session.call.canSpeak;
        case App.Keybinds.ToggleDeafen:
            return true;
        case App.Keybinds.Disconnect:
            return root.session.call !== null;
        case App.Keybinds.PreviousServer:
        case App.Keybinds.NextServer:
        case App.Keybinds.CreateServer:
        case App.Keybinds.OpenSettings:
        case App.Keybinds.ShowKeybinds:
        case App.Keybinds.ToggleOverlayEdit:
            return true;
        }
        return false;
    }

    function runShortcut(action: int) {
        switch (action) {
        case App.Keybinds.ToggleMute:
            if (root.session.call === null || root.session.call.canSpeak)
                root.audio.toggleMute();
            return;
        case App.Keybinds.PushToTalk:
            root.audio.setPushToTalk(true, true);
            return;
        case App.Keybinds.ToggleDeafen:
            root.audio.toggleDeafen();
            return;
        case App.Keybinds.Disconnect:
            root.session.leaveCall();
            return;
        case App.Keybinds.PreviousServer:
            root.session.directory.selectAdjacentServer(-1);
            return;
        case App.Keybinds.NextServer:
            root.session.directory.selectAdjacentServer(1);
            return;
        case App.Keybinds.CreateServer:
            createServerDialogLoader.openWith(item => (item as CreateServerDialog).open());
            return;
        case App.Keybinds.OpenSettings:
            root.ensureSettingsDialog()?.open();
            return;
        case App.Keybinds.ShowKeybinds:
            root.ensureSettingsDialog()?.openKeybinds();
            return;
        case App.Keybinds.ToggleOverlayEdit:
            root.overlaySettings.editing = !root.overlaySettings.editing;
            return;
        }
    }
}
