pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// The open channel or direct conversation: header, messages, composer.
Rectangle {
    id: root

    property bool mobile: Platform.isMobile
    property bool voiceChannelChat: false
    property bool showPanelCloseButton: false
    property bool clientWallpaperVisible: false
    required property App.Messages messages
    required property App.Directory directory
    required property App.AvatarTint avatarTint

    enum Panel { Closed, Search, Pins }
    property int panel: ChatView.Panel.Closed
    property int pinIndex: 0
    readonly property bool browsing: root.panel === ChatView.Panel.Pins ? root.messages.loadingPins : root.messages.searching
    readonly property bool browseError: root.panel === ChatView.Panel.Pins ? root.messages.pinsFailed : root.messages.browseFailed
    readonly property var pins: root.messages.pinnedMessages
    readonly property var currentPin: root.pins.length ? root.pins[Math.min(root.pinIndex, root.pins.length - 1)] : null
    property real headerInset: 0
    property bool movableHeader: false
    property bool membersAvailable: false
    // The voice channel of our call, -1 outside one: its invitation cards read "Joined".
    property int callChannelId: -1
    // Follows the window; a host that covers the chat can turn it off.
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    property bool windowActive: root.visible && root.Window.active

    readonly property bool savedMessages: root.messages.savedMessages
    readonly property bool direct: root.messages.place === App.Messages.Place.Direct
    readonly property bool group: root.messages.place === App.Messages.Place.Group
    property bool callPending: false
    property bool callActive: false
    readonly property bool channel: root.messages.place === App.Messages.Place.Channel
    readonly property bool inThread: root.messages.inThread
    readonly property bool blocking: root.messages.composer === App.Messages.Composer.Blocked
    readonly property bool callable: (root.direct && !root.savedMessages) || root.group
    // Count the expanded actions without consulting their responsive visibility.
    readonly property int headerActionCount: (root.callable ? 1 : 0) + (!root.savedMessages ? 1 : 0) + 1
                                            + (root.channel && root.messages.hasUnreadThreads ? 1 : 0)
                                            + (root.showPanelCloseButton && !root.mobile ? 1 : 0)
                                            + (root.mobile ? 2 + (root.membersAvailable ? 1 : 0)
                                               : 1 + (root.group ? 1 : 0) + (root.direct && !root.savedMessages ? 2 : 0))
    readonly property real headerIdentityWidth: Theme.controlHeight * 4 + Theme.space8
                                               + (root.inThread ? Theme.controlHeightCompact : Theme.space24)
                                               + (root.direct && !root.savedMessages && root.messages.peerServerTag !== ""
                                                  ? peerServerTag.implicitWidth + Theme.space8 : 0)
    readonly property bool compactHeader: headerRow.width < root.headerIdentityWidth
        + root.headerActionCount * (root.mobile ? Theme.touchTarget + Theme.space4 : Theme.controlHeightCompact + Theme.space8)
    // The place's own notifier also tells of a new title or status.
    readonly property string placeKey: root.messages.place + ":" + root.messages.peerId
                                       + ":" + root.messages.channelId + ":" + root.messages.groupId
                                       + ":" + root.inThread + ":" + (root.messages.threadRoot.id ?? -1)
    property real newestId: -1
    property real seenId: -1
    // One request for older messages per approach to the oldest one loaded.
    property bool olderAsked: false
    property MessageRow shownRow: null
    property int shownIndex: -1
    property var shownAvatar: null
    property MessageRow menuRow: null
    property Item textSelectionOwner: null
    property real textSelectionId: -1
    property var pausedSelection: null
    property var selectedMessages: []
    readonly property bool selecting: root.selectedMessages.length > 0
    readonly property var selectedMessageIds: root.selectedMessages.map(message => message.id)
    readonly property var selectedMessageMap: {
        const map = ({});
        for (const message of root.selectedMessages)
            map[message.id] = true;
        return map;
    }
    readonly property bool lightboxVisible: (lightboxLoader.item as Lightbox)?.visible ?? false
    readonly property bool linkDialogVisible: (linkDialogLoader.item as LinkConfirmDialog)?.visible ?? false
    readonly property bool deleteDialogVisible: (deleteDialogLoader.item as DeleteMessageDialog)?.visible ?? false
    readonly property bool forwardDialogVisible: (forwardDialogLoader.item as ForwardMessageDialog)?.visible ?? false
    readonly property bool deleteSelectedDialogVisible: (deleteSelectedDialogLoader.item as DiscordDialog)?.visible ?? false
    readonly property bool emojiPickerVisible: (emojiPickerLoader.item as ChatEmojiPicker)?.visible ?? false
    readonly property bool menuVisible: (menuLoader.item as MessageMenu)?.visible ?? false
    readonly property bool notificationSettingsVisible: (notificationSettingsLoader.item as DiscordDialog)?.visible ?? false
    readonly property bool canDeleteSelected: root.selecting && root.selectedMessages.every(message => message.canDelete)
    readonly property bool attachable: root.messages.canAttach && composer.writable

    // An author's avatar or name was clicked.
    signal memberProfileRequested(int userId, Item anchor)
    signal backRequested()
    signal membersRequested()
    signal callRequested()
    signal groupSettingsRequested()
    signal panelCloseRequested()

    objectName: "chatView"
    color: root.clientWallpaperVisible ? "transparent" : Theme.bgPrimary

    AppearanceWallpaper {
        objectName: "chatWallpaper"
        anchors.fill: parent
        sourceUrl: Theme.clientWallpaperEnabled ? "" : Theme.wallpaperSource
    }

    onPlaceKeyChanged: {
        root.releaseTextSelection();
        root.panel = ChatView.Panel.Closed;
        root.selectedMessages = [];
        root.pinIndex = 0;
        searchInput.clear();
        searchDelay.stop();
        sharedPlayer.close();
        root.closeOverlays();
        mobileActions.close();
        composer.resetScope();
        root.newestId = -1;
        root.seenId = -1;
        root.olderAsked = false;
        list.positionViewAtBeginning();
        Qt.callLater(root.focusComposer);
    }
    // A search lives only while its panel is open: the core asks again on
    // every edit in the place while it holds a query.
    onPanelChanged: {
        if (root.panel === ChatView.Panel.Search)
            return;
        searchDelay.stop();
        if (searchInput.text !== "") {
            searchInput.clear();
            root.messages.search("");
        }
    }
    onNewestIdChanged: root.reportSeen()
    onSelectingChanged: root.releaseTextSelection()
    onWindowActiveChanged: root.reportSeen()
    onWidthChanged: mobileActions.close()
    onCompactHeaderChanged: mobileActions.close()
    onVisibleChanged: {
        root.reportSeen();
        if (visible) {
            Qt.callLater(root.focusComposer);
            return;
        }
        root.releaseTextSelection();
        root.panel = ChatView.Panel.Closed;
        searchDelay.stop();
        sharedPlayer.close();
        root.closeOverlays();
        mobileActions.close();
    }
    Component.onCompleted: Qt.callLater(root.focusComposer)

    function handleBack(): bool {
        if (root.mobile && (root.textSelectionOwner || root.pausedSelection)) {
            root.releaseTextSelection();
            return true;
        }
        if (root.selecting) {
            root.selectedMessages = [];
            return true;
        }
        if (root.panel !== ChatView.Panel.Closed) {
            root.panel = ChatView.Panel.Closed;
            return true;
        }
        if (root.inThread) {
            root.messages.closeThread();
            return true;
        }
        return false;
    }

    Connections {
        target: root.Window.window
        function onActiveFocusItemChanged() {
            const window = root.Window.window;
            if (!window)
                return;
            const item = window.activeFocusItem;
            if ((!root.textSelectionOwner && !root.pausedSelection) || (!(item as TextInput) && !(item as TextEdit)))
                return;
            for (let parent = item; parent; parent = parent.parent) {
                if (parent === root.textSelectionOwner)
                    return;
            }
            root.releaseTextSelection();
        }
    }

    Connections {
        target: root.messages
        function onJumped(messageId: real) {
            Qt.callLater(() => root.jumpTo(messageId));
        }
        function onConversationChanged() {
            Qt.callLater(root.askForOlder);
            Qt.callLater(root.reportSeen);
        }
        // What we sent is the newest row by now: show it.
        function onSent() {
            Qt.callLater(list.positionViewAtBeginning);
        }
        function onQueued() {
            Qt.callLater(list.positionViewAtBeginning);
        }
    }

    // Let editors handle their own paste. A click in history can leave the
    // message list or a read-only message focused when returning from a snip.
    Keys.onPressed: event => {
        if (!composer.isPaste(event) || !root.attachable || composer.editing || !root.canFocusComposer())
            return;
        const item = root.Window.window?.activeFocusItem;
        if (item instanceof TextInput || (item instanceof TextEdit && !item.readOnly))
            return;
        if (root.messages.attachClipboard()) {
            event.accepted = true;
            composer.focusInput();
        }
    }

    Shortcut {
        sequences: [StandardKey.Copy]
        enabled: root.visible && root.selecting && !root.menuVisible && !root.forwardDialogVisible && !root.deleteSelectedDialogVisible
        onActivated: root.copySelectedMessages()
    }

    Shortcut {
        sequence: "Back"
        enabled: root.visible && root.inThread && !root.selecting && root.panel === ChatView.Panel.Closed
                 && !root.lightboxVisible && !root.menuVisible && !root.linkDialogVisible && !root.deleteDialogVisible && !root.emojiPickerVisible
        onActivated: root.messages.closeThread()
    }

    Shortcut {
        sequence: "Escape"
        enabled: root.visible && root.selecting && !root.menuVisible && !root.forwardDialogVisible && !root.deleteSelectedDialogVisible
        onActivated: root.handleBack()
    }

    Shortcut {
        sequences: [StandardKey.Find]
        enabled: root.visible
        onActivated: root.openSearch()
    }
    Timer {
        id: searchDelay
        interval: 300
        onTriggered: root.messages.search(searchInput.text)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            objectName: "chatHeader"
            Layout.fillWidth: true
            Layout.preferredHeight: root.mobile ? Math.max(Theme.navigationHeaderHeight, Theme.touchTarget) : Theme.navigationHeaderHeight

            Loader {
                anchors.fill: parent
                active: Theme.classicChrome
                z: -2
                sourceComponent: Rectangle {
                    color: Theme.bgSecondary
                    ClassicBevel {
                        anchors.fill: parent
                        raised: true
                        singleLine: true
                    }
                }
            }

            MouseArea {
                objectName: "chatHeaderMoveArea"
                anchors.fill: parent
                z: -1
                visible: root.movableHeader
                acceptedButtons: Qt.LeftButton
                onPressed: mouse => mouse.accepted = (root.Window.window as StreamWindow)?.startSystemMove() ?? false
            }

            RowLayout {
                id: headerRow
                anchors {
                    fill: parent
                    leftMargin: root.mobile ? Theme.space4 : Theme.space16
                    rightMargin: (root.mobile ? Theme.space4 : Theme.space16) + root.headerInset
                }
                spacing: root.mobile ? Theme.space4 : Theme.space8

                component HeaderAction: IconButton {
                    implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                    implicitHeight: implicitWidth
                }
                HeaderAction {
                    objectName: "mobileChatBack"
                    visible: root.mobile && !root.inThread
                    icon.source: "qrc:/icons/arrow-left.svg"
                    Accessible.name: qsTr("Back")
                    onClicked: root.backRequested()
                }

                HeaderAction {
                    objectName: "threadBackButton"
                    visible: root.inThread
                    icon.source: "qrc:/icons/reply.svg"
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Back to conversation")
                    Accessible.name: ToolTip.text
                    onClicked: root.messages.closeThread()
                }

                IconBox {
                    visible: !root.mobile && !root.direct && !root.inThread
                    source: root.group ? "qrc:/icons/users.svg" : root.voiceChannelChat ? "qrc:/icons/chat.svg" : "qrc:/icons/hash.svg"
                    color: Theme.textMuted
                    size: 20
                }
                IconBox {
                    visible: root.savedMessages
                    source: "qrc:/icons/star.svg"
                    color: Theme.brand
                    size: 24
                }
                AvatarBox {
                    objectName: "chatPeerAvatar"
                    visible: root.direct && !root.savedMessages
                    avatarTint: root.avatarTint
                    avatarUrl: root.messages.peerAvatarUrl
                    displayName: root.messages.title
                    status: root.messages.peerStatus
                    statusBackground: root.color
                    size: 24
                }
                Text {
                    objectName: "chatTitle"
                    visible: !root.inThread
                    text: root.messages.title
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    elide: Text.ElideRight
                    font {
                        pixelSize: Theme.fontXl
                        weight: Font.DemiBold
                    }
                    Layout.maximumWidth: root.compactHeader || root.mobile ? parent.width : parent.width / 2
                    Layout.fillWidth: root.compactHeader || root.mobile
                    Layout.minimumWidth: 0
                }
                Text {
                    objectName: "threadTitle"
                    visible: root.inThread
                    text: qsTr("Thread")
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    elide: Text.ElideRight
                    font {
                        pixelSize: Theme.fontXl
                        weight: Font.DemiBold
                    }
                    Layout.maximumWidth: root.compactHeader || root.mobile ? parent.width : parent.width / 2
                    Layout.fillWidth: root.compactHeader || root.mobile
                    Layout.minimumWidth: 0
                }
                ServerTagBadge {
                    id: peerServerTag
                    objectName: "chatPeerServerTag"
                    visible: !root.compactHeader && root.direct && !root.savedMessages && root.messages.peerServerTag !== ""
                    tagText: root.messages.peerServerTag
                    icon: root.messages.peerServerTagIcon
                    tagColor: root.messages.peerServerTagColor
                    serverName: root.messages.peerServerTagServerName
                }
                Text {
                    objectName: "chatSubtitle"
                    visible: !root.compactHeader && (root.inThread || (!root.mobile && root.direct))
                    text: root.inThread ? (root.voiceChannelChat ? root.messages.title : "#" + root.messages.title)
                        : root.messages.subtitle
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    elide: Text.ElideRight
                    font.pixelSize: Theme.fontBody
                    Layout.maximumWidth: parent.width / 3
                }
                Item {
                    visible: !root.compactHeader && !root.mobile
                    Layout.fillWidth: true
                }
                IconButton {
                    objectName: "chatCallButton"
                    visible: root.callable
                    Layout.preferredWidth: root.mobile ? Theme.touchTarget : root.compactHeader ? Theme.controlHeight : implicitWidth
                    Layout.preferredHeight: Layout.preferredWidth
                    enabled: !root.callPending && !root.blocking
                    icon.source: "qrc:/icons/phone.svg"
                    iconColor: enabled ? Theme.textOnAccent : Theme.textFaint
                    restColor: enabled ? Theme.green : Theme.divider
                    hoverColor: enabled ? Qt.darker(Theme.green, 1.08) : Theme.divider
                    pressedColor: enabled ? Qt.darker(Theme.green, 1.18) : Theme.divider
                    ToolTip.visible: hovered
                    ToolTip.text: root.callActive ? qsTr("Return to call") : qsTr("Call")
                    Accessible.name: ToolTip.text
                    onClicked: root.callRequested()
                }
                HeaderAction {
                    objectName: "chatNotificationsButton"
                    visible: !root.compactHeader && !root.savedMessages
                    icon.source: "qrc:/icons/bell.svg"
                    iconColor: Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Message notifications")
                    Accessible.name: ToolTip.text
                    onClicked: root.ensureNotificationSettings().open()
                }
                HeaderAction {
                    objectName: "chatSearchButton"
                    visible: !root.compactHeader
                    icon.source: "qrc:/icons/search.svg"
                    iconColor: Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Search messages (Ctrl+F)")
                    Accessible.name: ToolTip.text
                    onClicked: root.openSearch()
                }
                HeaderAction {
                    objectName: "nextUnreadThreadButton"
                    visible: !root.compactHeader && root.channel && root.messages.hasUnreadThreads
                    icon.source: "qrc:/icons/reply.svg"
                    iconColor: Theme.brand
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Next unread thread")
                    Accessible.name: ToolTip.text
                    onClicked: root.messages.openNextUnreadThread()
                }
                IconButton {
                    objectName: "chatPinsButton"
                    visible: !root.compactHeader && !root.mobile
                    icon.source: "qrc:/icons/pin.svg"
                    iconColor: Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Pins")
                    Accessible.name: ToolTip.text
                    onClicked: root.togglePins()
                }
                IconButton {
                    objectName: "groupSettingsButton"
                    visible: !root.compactHeader && root.group && !root.mobile
                    icon.source: "qrc:/icons/settings.svg"
                    iconColor: Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Group settings")
                    Accessible.name: ToolTip.text
                    onClicked: root.groupSettingsRequested()
                }
                IconButton {
                    objectName: "chatMuteButton"
                    visible: !root.compactHeader && root.direct && !root.savedMessages && !root.mobile
                    icon.source: root.messages.peerMuted ? "qrc:/icons/volume-x.svg" : "qrc:/icons/volume.svg"
                    iconColor: root.messages.peerMuted ? Theme.red : Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: root.messages.peerMuted ? qsTr("Unmute conversation") : qsTr("Mute conversation")
                    Accessible.name: ToolTip.text
                    onClicked: root.messages.mute(root.messages.peerId, !root.messages.peerMuted)
                }
                IconButton {
                    objectName: "chatBlockButton"
                    visible: !root.compactHeader && root.direct && !root.savedMessages && !root.mobile
                    icon.source: "qrc:/icons/user-x.svg"
                    iconColor: root.blocking ? Theme.red : Theme.textMuted
                    ToolTip.visible: hovered
                    ToolTip.text: root.blocking ? qsTr("Unblock user") : qsTr("Block user")
                    Accessible.name: ToolTip.text
                    onClicked: root.blocking ? root.messages.unblock(root.messages.peerId) : root.messages.block(root.messages.peerId)
                }
                HeaderAction {
                    objectName: "chatMembersButton"
                    visible: !root.compactHeader && root.mobile && root.membersAvailable
                    icon.source: "qrc:/icons/users.svg"
                    iconColor: Theme.textMuted
                    Accessible.name: qsTr("Members")
                    onClicked: root.membersRequested()
                }
                IconButton {
                    id: mobileActionsButton
                    objectName: "chatActionsButton"
                    visible: root.compactHeader || root.mobile
                    Layout.preferredWidth: root.mobile ? Theme.touchTarget : root.compactHeader ? Theme.controlHeight : implicitWidth
                    Layout.preferredHeight: Layout.preferredWidth
                    icon.source: "qrc:/icons/more-horizontal.svg"
                    iconColor: Theme.textMuted
                    Accessible.name: qsTr("Conversation actions")
                    background: Rectangle {
                        color: mobileActionsButton.down ? mobileActionsButton.pressedColor : mobileActionsButton.hovered ? mobileActionsButton.hoverColor : mobileActionsButton.restColor
                        radius: Theme.radiusControl
                        border.width: mobileActionsButton.visualFocus ? 2 : 0
                        border.color: Theme.focusRing
                    }
                    onClicked: mobileActions.open()

                    Menu {
                        id: mobileActions
                        objectName: "chatActionsMenu"
                        enter: SurfaceEnterTransition {}
                        exit: SurfaceExitTransition {}
                        x: mobileActionsButton.width - width
                        y: mobileActionsButton.height
                        width: Math.min(Theme.membersPanelWidth, root.width - Theme.space32)
                        padding: Theme.space4
                        palette.windowText: Theme.textNormal
                        palette.buttonText: Theme.textNormal
                        palette.highlightedText: Theme.textStrong
                        palette.highlight: Theme.bgHover
                        background: Rectangle {
                            color: Theme.popup
                            radius: Theme.radiusControl
                            border.color: Theme.popupBorder
                            border.width: Theme.popupOutlineWidth
                        }
                        component Action: MenuItem {
                            id: action
                            implicitHeight: root.mobile ? Math.max(Theme.touchTarget, contentItem.implicitHeight + Theme.space8) : Theme.controlHeight
                            height: visible ? implicitHeight : 0
                            leftPadding: Theme.space12
                            rightPadding: Theme.space12
                            hoverEnabled: true
                            contentItem: Text {
                                text: action.text
                                textFormat: Text.PlainText
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontMd
                                verticalAlignment: Text.AlignVCenter
                                wrapMode: root.mobile ? Text.Wrap : Text.NoWrap
                                maximumLineCount: root.mobile ? 2 : 1
                                elide: Text.ElideRight
                            }
                            background: Rectangle {
                                radius: Theme.radiusControl
                                color: action.down || action.highlighted ? Theme.bgSelected : action.hovered ? Theme.bgHover : "transparent"
                            }
                        }
                        Action {
                            objectName: "mobileNotificationsAction"
                            visible: root.compactHeader && !root.savedMessages
                            text: qsTr("Message notifications")
                            onTriggered: {
                                mobileActions.close();
                                root.ensureNotificationSettings().open();
                            }
                        }
                        Action {
                            objectName: "mobileSearchAction"
                            visible: root.compactHeader
                            text: qsTr("Search messages")
                            onTriggered: {
                                mobileActions.close();
                                root.openSearch();
                            }
                        }
                        Action {
                            objectName: "mobileUnreadThreadAction"
                            visible: root.compactHeader && root.channel && root.messages.hasUnreadThreads
                            text: qsTr("Next unread thread")
                            onTriggered: {
                                mobileActions.close();
                                root.messages.openNextUnreadThread();
                            }
                        }
                        Action {
                            objectName: "mobilePinsAction"
                            text: qsTr("Pins")
                            onTriggered: {
                                mobileActions.close();
                                root.togglePins();
                            }
                        }
                        Action {
                            objectName: "mobileGroupSettingsAction"
                            visible: root.group
                            text: qsTr("Group settings")
                            onTriggered: {
                                mobileActions.close();
                                root.groupSettingsRequested();
                            }
                        }
                        Action {
                            objectName: "mobileMuteAction"
                            visible: root.direct && !root.savedMessages
                            text: root.messages.peerMuted ? qsTr("Unmute conversation") : qsTr("Mute conversation")
                            onTriggered: {
                                mobileActions.close();
                                root.messages.mute(root.messages.peerId, !root.messages.peerMuted);
                            }
                        }
                        Action {
                            objectName: "mobileBlockAction"
                            visible: root.direct && !root.savedMessages
                            text: root.blocking ? qsTr("Unblock user") : qsTr("Block user")
                            onTriggered: {
                                mobileActions.close();
                                root.blocking ? root.messages.unblock(root.messages.peerId) : root.messages.block(root.messages.peerId);
                            }
                        }
                        Action {
                            objectName: "mobileMembersAction"
                            visible: root.compactHeader && root.membersAvailable
                            text: qsTr("Members")
                            onTriggered: {
                                mobileActions.close();
                                root.membersRequested();
                            }
                        }
                    }
                }
                IconButton {
                    objectName: "closeChatPanelButton"
                    visible: root.showPanelCloseButton && !root.mobile
                    icon.source: "qrc:/icons/x.svg"
                    iconColor: Theme.textMuted
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: qsTr("Close")
                    Accessible.name: ToolTip.text
                    onClicked: root.panelCloseRequested()
                }
            }
            Rectangle {
                objectName: "chatHeaderDivider"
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
            objectName: "pinnedMessageBar"
            visible: root.currentPin !== null && (!root.mobile || root.panel === ChatView.Panel.Closed)
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            spacing: Theme.space8
            DiscordButton {
                Layout.fillWidth: true
                id: pinButton
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                text: root.currentPin ? qsTr("Pinned - %1: %2").arg(root.currentPin.author).arg(root.currentPin.text) : ""
                contentItem: Text {
                    text: pinButton.text
                    textFormat: Text.PlainText
                    color: Theme.textNormal
                    elide: Text.ElideRight
                    font.pixelSize: Math.round(Theme.fontBody * Theme.chatTextScale)
                    verticalAlignment: Text.AlignVCenter
                }
                variant: "neutral"
                compact: true
                Layout.minimumHeight: root.mobile ? Theme.touchTarget : 0
                onClicked: if (root.currentPin) root.messages.jump(root.currentPin.id)
            }
            DiscordButton {
                visible: root.pins.length > 1
                text: (Math.min(root.pinIndex, root.pins.length - 1) + 1) + "/" + root.pins.length
                variant: "neutral"
                compact: true
                Layout.minimumHeight: root.mobile ? Theme.touchTarget : 0
                Accessible.name: qsTr("Next pinned message")
                onClicked: root.pinIndex = (root.pinIndex + 1) % root.pins.length
            }
        }

        Pane {
            id: browsePanel
            objectName: "messageSearchPanel"
            visible: root.panel !== ChatView.Panel.Closed
            Layout.fillWidth: true
            Layout.fillHeight: root.mobile && (root.panel === ChatView.Panel.Pins
                                                     || root.browsing || searchInput.text.length > 0
                                                     || results.count > 0)
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.topMargin: root.panel === ChatView.Panel.Pins ? Theme.space12
                : root.panel === ChatView.Panel.Search ? Theme.space8 : 0
            Layout.bottomMargin: root.panel === ChatView.Panel.Pins ? Theme.space12
                : root.panel === ChatView.Panel.Search ? Theme.space8 : 0
            padding: root.panel === ChatView.Panel.Pins ? Theme.space16 : 0
            background: Rectangle {
                visible: root.panel === ChatView.Panel.Pins
                color: Theme.bgSecondary
                radius: Theme.radiusSurface
                border.color: Theme.popupBorder
                border.width: Theme.popupOutlineWidth
            }
            contentItem: ColumnLayout {
                spacing: root.panel === ChatView.Panel.Pins ? Theme.space8 : Theme.space4
                RowLayout {
                    objectName: "messageSearchRow"
                    Layout.fillWidth: true
                    IconBox {
                        visible: root.panel === ChatView.Panel.Pins
                        source: "qrc:/icons/star.svg"
                        color: Theme.textMuted
                        size: 20
                    }
                    DiscordTextField {
                        id: searchInput
                        objectName: "messageSearchInput"
                        visible: root.panel === ChatView.Panel.Search
                        Layout.fillWidth: true
                        placeholderText: qsTr("Search in this conversation")
                        maximumLength: 256
                        onTextEdited: searchDelay.restart()
                        onAccepted: { searchDelay.stop(); root.messages.search(text); }
                        Keys.onEscapePressed: root.panel = ChatView.Panel.Closed
                    }
                    Text {
                        visible: root.panel === ChatView.Panel.Pins
                        Layout.fillWidth: true
                        text: qsTr("Pinned messages")
                        color: Theme.textStrong
                        font {
                            pixelSize: Theme.fontMd
                            weight: Font.DemiBold
                        }
                    }
                    IconButton {
                        objectName: "closeMessageBrowseButton"
                        implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                        implicitHeight: implicitWidth
                        icon.source: "qrc:/icons/x.svg"
                        Accessible.name: root.panel === ChatView.Panel.Pins ? qsTr("Close pins") : qsTr("Close search")
                        onClicked: root.closeBrowse()
                    }
                }
                ListView {
                    id: results
                    objectName: "messageSearchResults"
                    visible: root.panel === ChatView.Panel.Pins ? results.count > 0 : root.browsing || results.count > 0
                    Layout.fillWidth: true
                    Layout.fillHeight: root.mobile && results.visible
                    Layout.preferredHeight: results.visible ? 200 : 0
                    spacing: root.panel === ChatView.Panel.Pins ? Theme.space4 : 0
                    clip: true
                    acceptedButtons: Qt.NoButton
                    model: root.panel === ChatView.Panel.Pins ? root.messages.pinnedMessages : root.messages.searchResults
                    ScrollBar.vertical: DiscordScrollBar {
                        id: resultsBar
                    }

                    delegate: ItemDelegate {
                        id: hit
                        required property var modelData
                        width: results.width
                        height: root.panel === ChatView.Panel.Pins ? Theme.controlHeight + Theme.space24 : 56
                        rightPadding: resultsBar.reservesSpace ? resultsBar.width + Theme.space8 : Theme.space12
                        Accessible.name: hit.modelData.author + ": " + hit.modelData.text
                        onClicked: {
                            root.messages.jump(hit.modelData.id);
                            if (root.mobile)
                                root.closeBrowse();
                        }
                        Rectangle {
                            objectName: "pinnedResultSurface"
                            anchors.fill: parent
                            z: -0.5
                            visible: root.panel === ChatView.Panel.Pins
                            radius: Theme.radiusControl
                            color: hit.down ? Theme.bgSelected : hit.hovered ? Theme.bgHover : Theme.bgCard
                        }
                        contentItem: Row {
                            spacing: Theme.space8

                            Loader {
                                id: hitGif
                                objectName: "messageBrowseGif"
                                active: (hit.modelData.gif ?? "") !== ""
                                visible: hitGif.active
                                anchors.verticalCenter: parent.verticalCenter
                                sourceComponent: GifThumb {
                                    url: hit.modelData.gif
                                    implicitWidth: 40
                                    implicitHeight: 32
                                }
                            }
                            Column {
                                width: parent.width - (hitGif.active ? hitGif.width + parent.spacing : 0)

                                Text {
                                    width: parent.width
                                    text: hit.modelData.author + " - " + hit.modelData.time
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    width: parent.width
                                    text: hit.modelData.text
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: Theme.textNormal
                                    font.pixelSize: Math.round(Theme.fontBody * Theme.chatTextScale)
                                }
                            }
                        }
                    }
                }
                Text {
                    objectName: "messageBrowseStatus"
                    visible: root.browsing || root.browseError || results.count === 0
                             && (root.panel === ChatView.Panel.Pins || searchInput.text.length > 0)
                    Layout.fillWidth: true
                    Layout.fillHeight: root.mobile && root.panel === ChatView.Panel.Pins && !results.visible
                    Layout.preferredHeight: !visible ? 0 : root.panel === ChatView.Panel.Pins && !results.visible ? 200 : 20
                    text: root.browsing ? qsTr("Loading…") : root.browseError ? qsTr("Could not load messages. Try again.") : results.count > 0 ? "" : root.panel === ChatView.Panel.Pins ? qsTr("No pinned messages") : searchInput.text.length ? qsTr("No messages found") : ""
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    horizontalAlignment: (root.mobile || root.panel === ChatView.Panel.Pins) && !results.visible ? Text.AlignHCenter : Text.AlignLeft
                    verticalAlignment: root.mobile || root.panel === ChatView.Panel.Pins ? Text.AlignVCenter : Text.AlignTop
                    wrapMode: root.mobile || root.panel === ChatView.Panel.Pins ? Text.Wrap : Text.NoWrap
                }
                DiscordButton {
                    visible: root.panel === ChatView.Panel.Pins ? root.messages.hasMorePins : root.messages.hasMoreResults
                    enabled: !root.browsing
                    text: qsTr("Load more")
                    variant: "neutral"
                    compact: true
                    onClicked: root.panel === ChatView.Panel.Pins ? root.messages.refreshPins(true) : root.messages.moreResults()
                }
                Shortcut {
                    sequence: "Back"
                    enabled: root.mobile && root.visible && root.panel !== ChatView.Panel.Closed
                    onActivated: root.closeBrowse()
                }
            }
        }

        ColumnLayout {
            objectName: "chatConversationPane"
            visible: !root.mobile || root.panel === ChatView.Panel.Closed
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                id: threadRootCard
                objectName: "threadRootPreview"
                visible: root.inThread
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: Theme.space16
                Layout.topMargin: Theme.space8
                Layout.bottomMargin: Theme.space8
                implicitHeight: rootPreview.implicitHeight + Theme.space16
                color: Theme.bgSecondary
                radius: Theme.radiusControl
                onHeightChanged: Qt.callLater(root.reportSeen)

                RowLayout {
                    id: rootPreview
                    anchors {
                        fill: parent
                        leftMargin: Theme.space12
                        rightMargin: Theme.space12
                        topMargin: Theme.space8
                        bottomMargin: Theme.space8
                    }
                    spacing: Theme.space8

                    AvatarBox {
                        avatarTint: root.avatarTint
                        avatarUrl: root.messages.threadRoot.avatarUrl ?? ""
                        displayName: root.messages.threadRoot.displayName ?? ""
                        size: 32
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space2

                        Text {
                            objectName: "threadRootAuthor"
                            Layout.fillWidth: true
                            text: root.messages.threadRoot.displayName ?? ""
                            textFormat: Text.PlainText
                            color: (root.messages.threadRoot.roleColor ?? "") !== ""
                                   ? root.messages.threadRoot.roleColor : Theme.textStrong
                            elide: Text.ElideRight
                            font {
                                pixelSize: Theme.fontBody
                                weight: Font.DemiBold
                            }
                        }
                        Text {
                            objectName: "threadRootText"
                            Layout.fillWidth: true
                            text: root.messages.threadRoot.text ?? ""
                            textFormat: Text.PlainText
                            color: Theme.textNormal
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                            font.pixelSize: Theme.fontBody
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: list
                    objectName: "messageList"

                    readonly property bool loading: root.messages.history === App.Messages.History.Loading
                    readonly property bool failed: root.messages.history === App.Messages.History.Failed
                    // The view before its height changes: a list that showed the
                    // newest message keeps showing it when the composer grows or shrinks.
                    property real lastY: 0
                    property real lastHeight: 0

                    anchors.fill: parent
                    // Rows wait for the list's width: a positioner skips what has
                    // no width, and rows of no height would all be built at once.
                    model: list.width > 0 ? root.messages.messages : null
                    verticalLayoutDirection: ListView.BottomToTop
                    // A second swipe can reverse the first one immediately, including
                    // at the newest message. Don't run a rebound under the new touch.
                    boundsBehavior: root.mobile ? Flickable.StopAtBounds : Flickable.DragAndOvershootBounds
                    synchronousDrag: root.mobile
                    // Mouse drags belong to the message; touch flicks still scroll the list.
                    acceptedButtons: Qt.NoButton
                    // Keep a lean offscreen buffer so channel switches recycle fewer rows while scrolling stays smooth.
                    cacheBuffer: Math.max(320, Math.ceil(list.height))
                    reuseItems: true
                    clip: true
                    DiscordListScrollBar {
                        id: historyBar
                        view: list
                        mobile: root.mobile
                        objectName: "messageScrollBar"
                    }

                    // Consume the tap that dismisses a word before it reaches the
                    // bubble. As a child of the list this still yields to a swipe.
                    MouseArea {
                        parent: list.contentItem
                        z: 3
                        visible: root.mobile && (root.textSelectionOwner !== null || root.pausedSelection !== null)
                        y: visible ? list.contentY : 0
                        width: list.width
                        height: list.height
                        onClicked: root.releaseTextSelection()
                    }

                    Timer {
                        id: resumeSelection
                        interval: 120
                        onTriggered: root.restoreSelectionControls()
                    }

                    // Dragging the thumb seeks directly, without setting Flickable.moving.
                    // Keep the same grace period across wheel reversals and touch flicks.
                    readonly property bool scrolling: list.moving || historyBar.pressed
                    readonly property bool mediaVisible: list.visible && root.windowVisible && !root.lightboxVisible
                    property bool deferMedia: false
                    // Share one stepped viewport during flicks. Restore exact edges on release.
                    readonly property real mediaY: list.scrolling
                        ? Math.round(list.contentY / Theme.space32) * Theme.space32 : list.contentY
                    Timer {
                        id: resumeMedia
                        interval: 120
                        onTriggered: list.deferMedia = false
                    }
                    onScrollingChanged: {
                        if (list.scrolling) {
                            if (root.mobile && root.textSelectionOwner)
                                root.pauseSelectionControls();
                            resumeMedia.stop();
                            list.deferMedia = true;
                        } else if (list.deferMedia) {
                            resumeMedia.restart();
                            if (root.pausedSelection)
                                resumeSelection.restart();
                        }
                    }

                    onContentYChanged: {
                        list.lastY = list.contentY;
                        if (!list.moving && root.mobile && (root.textSelectionOwner || root.pausedSelection)) {
                            root.pauseSelectionControls();
                            resumeSelection.restart();
                        }
                        if (root.messages.hasMore)
                            Qt.callLater(root.askForOlder);
                        if (!list.moving || list.atYEnd)
                            Qt.callLater(root.reportSeen);
                    }
                    onMovementEnded: {
                        Qt.callLater(root.askForOlder);
                        Qt.callLater(root.reportSeen);
                    }
                    onOriginYChanged: Qt.callLater(root.askForOlder)
                    onContentHeightChanged: Qt.callLater(root.askForOlder)
                    onHeightChanged: {
                        if (list.lastY + list.lastHeight >= list.originY + list.contentHeight - 1)
                            list.positionViewAtBeginning();
                        list.lastHeight = list.height;
                        Qt.callLater(root.askForOlder);
                        Qt.callLater(root.reportSeen);
                    }
                    onCountChanged: {
                        root.olderAsked = false;
                        Qt.callLater(root.askForOlder);
                        Qt.callLater(root.reportSeen);
                    }
                    onAtYEndChanged: root.reportSeen()
                    onVisibleChanged: Qt.callLater(root.reportSeen)

                    delegate: MessageRow {
                        id: row

                        required property int index

                        width: list.width
                        mobile: root.mobile
                        messages: root.messages
                        directory: root.directory
                        avatarTint: root.avatarTint
                        callChannelId: root.callChannelId
                        player: sharedPlayer
                        targeted: root.messages.composing !== App.Messages.Composing.New && root.messages.aimed.id === row.id
                        contextSelected: row.mobile && root.menuVisible && root.menuRow === row
                        contextMediaId: root.menuVisible && root.menuRow === row ? ((menuLoader.item as MessageMenu)?.mediaId ?? -1) : -1
                        selecting: root.selecting
                        selected: root.selectedMessageMap[row.id] === true
                        onSelectionToggled: root.toggleMessage(row)
                        onTextSelectionRequested: owner => root.claimTextSelection(owner, row.id)
                        canReply: !row.pending && composer.writable
                        canThread: !row.pending && root.channel && !root.inThread && row.threadRootId < 0 && row.kind === ""
                                   && row.threadReplyCount >= 0
                                   && (row.threadReplyCount > 0 || composer.writable)
                        readonly property bool tracksViewport: list.mediaVisible && !row.pooled && (row.attachments.length > 0 || row.linked.url !== "")
                        viewTop: row.tracksViewport ? Math.min(row.height, Math.max(0, list.mediaY - row.y)) : 0
                        viewBottom: row.tracksViewport ? Math.max(0, Math.min(row.height, list.mediaY + list.height - row.y)) : 0
                        windowActive: root.windowActive && list.mediaVisible && !row.pooled
                        listMoving: list.deferMedia

                        onIndexChanged: row.noteNewest()
                        ListView.onReused: row.noteNewest()
                        Component.onCompleted: row.noteNewest()
                        onLinkRequested: url => {
                            const userId = root.messages.mentionUser(url);
                            if (userId > 0)
                                root.memberProfileRequested(userId, row);
                            else if (!root.messages.openInternal(url))
                                root.ensureLinkDialog().openFor(url);
                        }
                        onMenuRequested: (x, y) => {
                            if (row.pending)
                                return;
                            const selection = row.selectedText;
                            if (root.mobile || root.textSelectionId !== row.id)
                                root.releaseTextSelection();
                            root.menuRow = row;
                            const menu = root.ensureMenu();
                            menu.reactionFilter = row.reactionAt(x, y);
                            menu.textPosition = root.mobile ? row.textPositionAt(x, y) : -1;
                            menu.hasText = row.text.trim() !== "" || row.kind !== "";
                            menu.openAt(row, x, y, row.id, row.canReply, row.canEdit, row.canDelete,
                                        row.canThread, row.threadReplyCount, row.kind, selection);
                            menu.mediaId = row.mediaAt(x, y);
                            menu.selectedCount = root.selectedMessages.length;
                            menu.canDeleteSelection = root.canDeleteSelected;
                            menu.canForwardSelection = root.selectedMessages.every(message => message.kind === "");
                            menu.messageTime = row.time;
                        }
                        onReplyRequested: root.messages.reply(row.id)
                        onThreadRequested: root.messages.openThread(row.id)
                        onEditRequested: root.messages.startEdit(row.id)
                        onOriginalRequested: root.jumpTo(row.replyId)
                        onDeleteRequested: root.ensureDeleteDialog().openFor(row.id, row.displayName, row.avatarUrl, row.roleColor,
                                                               row.text, row.threadReplyCount)
                        onReactionRequested: (x, y) => {
                            const picker = root.ensureEmojiPicker();
                            picker.messageId = row.id;
                            picker.gifs = false;
                            picker.openAt(row, x, y);
                        }
                        onProfileRequested: anchor => {
                            if (!root.selecting)
                                root.memberProfileRequested(row.authorId, anchor);
                        }
                        onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
                        onImageOpened: slot => {
                            root.shownRow = row;
                            root.shownIndex = slot;
                            root.ensureLightbox().open();
                        }

                        function noteNewest() {
                            if (row.index === 0)
                                root.newestId = row.id;
                        }
                    }

                    // Above the oldest message: the state of older history, or how the place began.
                    footer: Item {
                        id: head

                        readonly property bool empty: list.count === 0
                        readonly property bool status: !head.empty && (root.messages.hasMore || list.failed)
                        readonly property bool intro: !root.messages.hasMore && root.messages.history === App.Messages.History.Idle
                            && (!root.mobile || !root.voiceChannelChat || root.inThread || head.empty)

                        objectName: "historyTop"
                        width: list.width
                        height: head.status ? Theme.headerHeight : head.intro ? introColumn.height : 0

                        BusyIndicator {
                            objectName: "olderLoading"
                            visible: head.status && list.loading
                            running: visible && root.windowVisible
                            anchors.centerIn: parent
                            width: Theme.space24
                            height: Theme.space24
                        }
                        Row {
                            visible: head.status && list.failed
                            anchors.centerIn: parent
                            spacing: Theme.space12

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Older messages did not load.")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                            }
                            DiscordButton {
                                objectName: "olderRetryButton"
                                text: qsTr("Retry")
                                variant: "neutral"
                                compact: true
                                onClicked: root.messages.loadOlder()
                            }
                        }
                        Column {
                            id: introColumn
                            objectName: "historyIntro"
                            visible: head.intro
                            x: Theme.space16
                            width: parent.width - 2 * Theme.space16
                            topPadding: Theme.space16
                            bottomPadding: Theme.space8
                            spacing: Theme.space4

                            AvatarBox {
                                id: peerAvatar
                                objectName: "peerIntroAvatar"
                                visible: root.direct && !root.savedMessages
                                avatarTint: root.avatarTint
                                avatarUrl: root.messages.peerAvatarUrl
                                displayName: root.messages.title
                                size: 64

                                MouseArea {
                                    anchors.fill: parent
                                    enabled: peerAvatar.pictureUrl !== ""
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const box = root.ensureLightbox();
                                        root.shownRow = null;
                                        root.shownAvatar = box.avatar(peerAvatar);
                                        box.open();
                                    }
                                }
                            }
                            Text {
                                width: parent.width
                                text: root.inThread ? qsTr("Thread") : root.direct || root.group || root.voiceChannelChat
                                    ? root.messages.title : qsTr("Welcome to #%1").arg(root.messages.title)
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                elide: Text.ElideRight
                                font {
                                    pixelSize: Theme.fontH1
                                    bold: true
                                }
                            }
                            Text {
                                objectName: "historyIntroText"
                                visible: !root.voiceChannelChat || root.inThread
                                width: parent.width
                                text: root.savedMessages ? qsTr("Keep notes, links and files here. They are available on all your devices.") : root.inThread ? head.empty ? qsTr("No replies yet. Start the conversation below.") : qsTr("This is the beginning of this thread.") : root.direct ? qsTr("This is the beginning of your direct message history with %1.").arg(root.messages.title) : root.group ? qsTr("This is the beginning of this group conversation.") : qsTr("This is the start of the #%1 channel.").arg(root.messages.title)
                                textFormat: Text.PlainText
                                color: Theme.textMuted
                                wrapMode: Text.Wrap
                                font.pixelSize: Theme.fontMd
                            }
                        }
                    }
                }

                DiscordButton {
                    objectName: "jumpToLatestButton"
                    visible: root.messages.inContext || (list.count > 0 && !list.atYEnd)
                    anchors {
                        horizontalCenter: parent.horizontalCenter
                        bottom: parent.bottom
                        bottomMargin: Theme.space24
                    }
                    text: qsTr("Jump to latest")
                    variant: "neutral"
                    compact: true
                    onClicked: { if (root.messages.inContext) root.messages.latest(); list.positionViewAtBeginning(); }
                }

                Column {
                    objectName: "historyState"
                    visible: list.count === 0 && (list.loading || list.failed)
                    anchors.centerIn: parent
                    spacing: Theme.space12

                    BusyIndicator {
                        objectName: "historyLoading"
                        visible: list.loading
                        running: visible && root.windowVisible
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        objectName: "historyStateText"
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: list.loading ? qsTr("Loading messages…") : qsTr("Messages did not load.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                    DiscordButton {
                        objectName: "historyRetryButton"
                        visible: list.failed
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("Retry")
                        variant: "neutral"
                        compact: true
                        onClicked: root.messages.loadOlder()
                    }
                }
            }
        }

        Text {
            objectName: "typingIndicator"
            visible: !root.selecting && (!root.mobile || root.panel === ChatView.Panel.Closed)
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            // Reserve one line so that typing does not shift the newest message.
            Layout.preferredHeight: Math.max(Theme.space16, implicitHeight)
            text: root.messages.typingText
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            Accessible.name: text
        }

        GridLayout {
            objectName: "messageSelectionBar"
            visible: root.selecting
            columns: root.mobile ? 6 : 5
            columnSpacing: root.mobile ? Theme.space4 : Theme.space8
            rowSpacing: Theme.space8
            Layout.fillWidth: true
            // Match the one-line composer and its reserved typing indicator.
            Layout.margins: Theme.space16
            Layout.leftMargin: root.mobile ? Theme.space8 : Theme.space16
            Layout.rightMargin: root.mobile ? Theme.space8 : Theme.space16
            Text {
                textFormat: Text.PlainText
                text: root.mobile ? String(root.selectedMessages.length)
                                  : qsTr("Selected: %1 / %2").arg(root.selectedMessages.length).arg(root.messages.maxForwardMessages)
                color: Theme.textNormal
                font.pixelSize: root.mobile ? Theme.fontLg : Theme.fontBody
                Layout.fillWidth: true
                Layout.minimumWidth: root.mobile ? Theme.space32 : 0
                horizontalAlignment: root.mobile ? Text.AlignHCenter : Text.AlignLeft
            }
            IconButton {
                objectName: "replySelectedMessage"
                visible: root.mobile && root.selectedMessages.length === 1 && composer.writable
                implicitWidth: Theme.touchTarget
                implicitHeight: implicitWidth
                Layout.fillWidth: true
                icon.source: "qrc:/icons/reply.svg"
                Accessible.name: root.textSelectionOwner ? qsTranslate("MessageMenu", "Reply to selection")
                                                        : qsTranslate("MessageMenu", "Reply")
                onClicked: {
                    const id = root.selectedMessages[0].id;
                    const quote = root.selectedFragment();
                    root.selectedMessages = [];
                    root.messages.reply(id, quote);
                }
            }
            IconButton {
                objectName: "copySelectedMessages"
                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                implicitHeight: implicitWidth
                Layout.fillWidth: root.mobile
                icon.source: "qrc:/icons/copy.svg"
                ToolTip.text: qsTr("Copy text")
                ToolTip.visible: hovered
                Accessible.name: ToolTip.text
                onClicked: root.copySelectedMessages()
            }
            IconButton {
                objectName: "forwardSelectedMessages"
                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                implicitHeight: implicitWidth
                Layout.fillWidth: root.mobile
                icon.source: "qrc:/icons/arrow-right.svg"
                ToolTip.text: qsTr("Forward")
                ToolTip.visible: hovered
                Accessible.name: ToolTip.text
                enabled: root.selectedMessages.every(message => message.kind === "")
                onClicked: root.forwardMessages(root.selectedMessageIds)
            }
            IconButton {
                objectName: "deleteSelectedMessages"
                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                implicitHeight: implicitWidth
                Layout.fillWidth: root.mobile
                icon.source: "qrc:/icons/trash.svg"
                ToolTip.text: qsTr("Delete messages")
                ToolTip.visible: hovered
                Accessible.name: ToolTip.text
                enabled: root.canDeleteSelected
                onClicked: root.ensureDeleteSelectedDialog().open()
            }
            IconButton {
                objectName: "cancelMessageSelection"
                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                implicitHeight: implicitWidth
                Layout.fillWidth: root.mobile
                icon.source: "qrc:/icons/x.svg"
                ToolTip.text: qsTr("Cancel selection")
                ToolTip.visible: hovered
                Accessible.name: ToolTip.text
                onClicked: root.selectedMessages = []
            }
        }

        Composer {
            avatarTint: root.avatarTint
            id: composer
            mobile: root.mobile
            visible: !root.selecting && (!root.mobile || root.panel === ChatView.Panel.Closed)
            messages: root.messages
            voiceChannelChat: root.voiceChannelChat
            onInputAvailableChanged: if (inputAvailable) Qt.callLater(root.focusComposer)
            onEmojiRequested: anchor => {
                const picker = root.ensureEmojiPicker();
                picker.messageId = -1;
                picker.gifs = root.attachable && !composer.editing;
                picker.openAbove(anchor);
            }
            onJumpRequested: messageId => root.jumpTo(messageId)
            Layout.fillWidth: true
            Layout.leftMargin: root.mobile ? Theme.space8 : Theme.space16
            Layout.rightMargin: root.mobile ? Theme.space8 : Theme.space16
            Layout.bottomMargin: Theme.space16
        }
    }

    DropArea {
        id: dropArea
        objectName: "chatDropArea"
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: drop => root.attachDropped(drop.urls)
    }
    Rectangle {
        objectName: "chatDropHint"
        visible: dropArea.containsDrag && root.attachable
        anchors.fill: parent
        color: Theme.modalScrim
        border {
            width: 2
            color: Theme.brand
        }

        Text {
            anchors.centerIn: parent
            text: qsTr("Drop files to attach them")
            color: Theme.textStrong
            font {
                pixelSize: Theme.fontTitle
                weight: Font.DemiBold
            }
        }
    }

    component ChatEmojiPicker: EmojiPicker {
        // The message it reacts to, or -1 for the composer.
        property real messageId: -1
    }

    Loader {
        id: lightboxLoader
        active: false
        sourceComponent: Lightbox {
            avatarTint: root.avatarTint
            messages: root.messages
            attachment: root.shownRow && !root.shownRow.pooled ? (root.shownRow.attachments[root.shownIndex] ?? null) : root.shownAvatar
            canPrev: root.pictureNear(-1) >= 0
            canNext: root.pictureNear(1) >= 0
            onStepped: direction => {
                const index = root.pictureNear(direction);
                if (index >= 0)
                    root.shownIndex = index;
            }
            onClosed: {
                root.shownRow = null;
                root.shownAvatar = null;
            }
        }
    }
    Loader {
        id: linkDialogLoader
        active: false
        sourceComponent: LinkConfirmDialog {
            messages: root.messages
        }
    }
    Loader {
        id: deleteDialogLoader
        active: false
        sourceComponent: DeleteMessageDialog {
            messages: root.messages
            avatarTint: root.avatarTint
        }
    }
    TextEdit {
        id: selectionClipboard
        visible: false
        textFormat: TextEdit.PlainText
    }
    Loader {
        id: forwardDialogLoader
        active: false
        sourceComponent: ForwardMessageDialog {
            messages: root.messages
            directory: root.directory
            avatarTint: root.avatarTint
            onForwarded: root.selectedMessages = []
        }
    }
    Loader {
        id: deleteSelectedDialogLoader
        active: false
        sourceComponent: DiscordDialog {
            objectName: "deleteSelectedMessagesDialog"
            title: qsTr("Delete messages")
            acceptText: qsTr("Delete")
            acceptVariant: "danger"
            onAccepted: {
                if (!root.canDeleteSelected)
                    return;
                const ids = root.selectedMessageIds;
                root.selectedMessages = [];
                for (const messageId of ids)
                    root.messages.remove(messageId);
            }
            contentItem: Text {
                textFormat: Text.PlainText
                text: qsTr("Delete %1 selected messages? This cannot be undone.").arg(root.selectedMessages.length)
                wrapMode: Text.Wrap
                color: Theme.textNormal
                font.pixelSize: Theme.fontMd
            }
        }
    }
    Loader {
        id: emojiPickerLoader
        active: false
        sourceComponent: ChatEmojiPicker {
            id: picker
            mobile: root.mobile
            messages: root.messages
            emoji: root.messages.emoji
            onPicked: chosen => {
                if (picker.messageId >= 0)
                    root.messages.react(picker.messageId, chosen, true);
                else
                    composer.insertText(chosen);
            }
        }
    }
    Loader {
        id: menuLoader
        active: false
        sourceComponent: MessageMenu {
            id: menu
            messages: root.messages
            directory: root.directory
            avatarTint: root.avatarTint
            reactions: menu.visible && root.menuRow && !root.menuRow.pooled && root.menuRow.id === menu.messageId ? root.menuRow.reactions : []
            onProfileRequested: userId => {
                const row = root.menuRow;
                root.memberProfileRequested(userId, row && row.id === menu.messageId ? row : null);
            }
            onReactionRequested: messageId => {
                const picker = root.ensureEmojiPicker();
                picker.messageId = messageId;
                picker.gifs = false;
                picker.openAt(menu.parent, menu.clickPoint.x, menu.clickPoint.y);
            }
            onReplyRequested: (messageId, quote) => {
                root.selectedMessages = [];
                root.messages.reply(messageId, quote);
            }
            onThreadRequested: messageId => root.messages.openThread(messageId)
            onEditRequested: messageId => root.messages.startEdit(messageId)
            onSelectTextRequested: messageId => {
                const row = root.menuRow;
                if (row !== null && row.id === messageId) {
                    root.selectedMessages = [];
                    row.selectWord(menu.textPosition);
                }
            }
            onSelectMessageRequested: messageId => {
                if (root.menuRow !== null && root.menuRow.id === messageId)
                    root.toggleMessage(root.menuRow);
            }
            onForwardRequested: messageId => root.forwardMessages([messageId])
            onCopySelectedRequested: root.copySelectedMessages()
            onForwardSelectedRequested: root.forwardMessages(root.selectedMessageIds)
            onDeleteSelectedRequested: if (root.canDeleteSelected) root.ensureDeleteSelectedDialog().open()
            onClearSelectionRequested: root.selectedMessages = []
            onDeleteRequested: {
                const row = root.menuRow;
                if (row !== null)
                    root.ensureDeleteDialog().openFor(row.id, row.displayName, row.avatarUrl, row.roleColor, row.text,
                                         row.threadReplyCount);
            }
        }
    }

    // After the list, which holds rows bound to it: it must outlive them.
    AttachmentPlayer {
        id: sharedPlayer
        objectName: "chatPlayer"
        mobile: root.mobile
        scrolling: list.deferMedia && root.windowActive
                   && root.messages.autoPlayMedia && !Theme.reducedMotion
    }

    Loader {
        id: notificationSettingsLoader
        active: false
        sourceComponent: DiscordDialog {
            objectName: "conversationNotificationsDialog"
            title: qsTr("Message notifications")
            preferredWidth: Overlay.overlay
                ? Math.max(1, Math.min(560, Overlay.overlay.width - Theme.space32)) : 560
            acceptText: qsTr("Close")
            acceptVariant: "neutral"
            contentItem: MessageNotificationSettings {
                mode: root.messages.notificationMode
                inheritLabel: root.channel ? qsTr("Use server setting") : qsTr("Use global setting")
                onModeSelected: mode => root.messages.notificationMode = mode
            }
        }
    }

    function ensureLightbox(): Lightbox {
        lightboxLoader.active = true;
        return lightboxLoader.item as Lightbox;
    }
    function ensureLinkDialog(): LinkConfirmDialog {
        linkDialogLoader.active = true;
        return linkDialogLoader.item as LinkConfirmDialog;
    }
    function ensureDeleteDialog(): DeleteMessageDialog {
        deleteDialogLoader.active = true;
        return deleteDialogLoader.item as DeleteMessageDialog;
    }
    function ensureForwardDialog(): ForwardMessageDialog {
        forwardDialogLoader.active = true;
        return forwardDialogLoader.item as ForwardMessageDialog;
    }
    function ensureDeleteSelectedDialog(): DiscordDialog {
        deleteSelectedDialogLoader.active = true;
        return deleteSelectedDialogLoader.item as DiscordDialog;
    }
    function ensureEmojiPicker(): ChatEmojiPicker {
        emojiPickerLoader.active = true;
        return emojiPickerLoader.item as ChatEmojiPicker;
    }
    function ensureMenu(): MessageMenu {
        menuLoader.active = true;
        return menuLoader.item as MessageMenu;
    }
    function ensureNotificationSettings(): DiscordDialog {
        notificationSettingsLoader.active = true;
        return notificationSettingsLoader.item as DiscordDialog;
    }
    function closeOverlays() {
        (lightboxLoader.item as Lightbox)?.close();
        (menuLoader.item as MessageMenu)?.close();
        (forwardDialogLoader.item as ForwardMessageDialog)?.close();
        (deleteSelectedDialogLoader.item as DiscordDialog)?.close();
        (linkDialogLoader.item as LinkConfirmDialog)?.close();
        (deleteDialogLoader.item as DeleteMessageDialog)?.close();
        (notificationSettingsLoader.item as DiscordDialog)?.close();
        (emojiPickerLoader.item as ChatEmojiPicker)?.close();
    }

    function canFocusComposer(): bool {
        return !root.mobile && root.visible && !root.selecting && composer.inputAvailable && root.panel === ChatView.Panel.Closed
                && !root.lightboxVisible && !root.menuVisible && !root.linkDialogVisible && !root.deleteDialogVisible && !root.emojiPickerVisible
                && !root.notificationSettingsVisible && !root.forwardDialogVisible && !root.deleteSelectedDialogVisible;
    }

    function focusComposer() {
        if (root.canFocusComposer())
            composer.focusInput();
    }

    function toggleMessage(row: MessageRow) {
        if (row.pending)
            return;
        if (root.mobile)
            root.releaseTextSelection();
        if (root.selectedMessageMap[row.id] === true) {
            root.selectedMessages = root.selectedMessages.filter(message => message.id !== row.id);
        } else if (root.selectedMessages.length < root.messages.maxForwardMessages) {
            root.selectedMessages = root.selectedMessages.concat([{
                id: row.id, author: row.displayName, text: row.text,
                canDelete: row.canDelete, kind: row.kind
            }]).sort((left, right) => left.id - right.id);
        }
    }

    // The Android selection toolbar stays at screen coordinates. Keep the range
    // separate from the delegate, which can be recycled while it is off screen.
    function pauseSelectionControls() {
        const editor = root.textSelectionOwner as SelectableText;
        if (!editor || !editor.hasSelection || root.pausedSelection)
            return;
        root.pausedSelection = {id: root.textSelectionId, text: editor.text, fragment: editor.selectedText,
                                start: editor.selectionStart, end: editor.selectionEnd};
        if (editor.activeFocus)
            root.forceActiveFocus(Qt.OtherFocusReason);
    }

    function restoreSelectionControls() {
        const range = root.pausedSelection;
        if (!range || list.moving || !list.visible || !root.activeFocus || root.menuVisible)
            return;
        // Inspect only instantiated rows. Looking up an absent message through
        // messages.locate() would fetch history and jump to a different position.
        for (const item of list.contentItem.children) {
            const row = item as MessageRow;
            if (!row || row.id !== range.id || !row.visible)
                continue;
            const editor = row.textEditor;
            if (editor.text !== range.text) {
                root.releaseTextSelection();
                return;
            }
            const first = editor.positionToRectangle(range.start);
            const last = editor.positionToRectangle(range.end);
            const y = editor.mapToItem(list, 0, 0).y;
            const top = y + first.y;
            const bottom = y + last.y + last.height;
            // A selection taller than the viewport can only show one end at a time.
            if (bottom - top > list.height ? bottom <= 0 || top >= list.height : top < 0 || bottom > list.height)
                return;
            root.pausedSelection = null;
            editor.forceActiveFocus(Qt.OtherFocusReason);
            editor.select(range.start, range.end);
            return;
        }
    }

    function deselectTextItem(item: Item) {
        // Deselecting alone can leave Android's handles attached to the focused editor.
        if (root.mobile && item && item.activeFocus)
            root.forceActiveFocus(Qt.OtherFocusReason);
        const label = item as SelectableLabel;
        const text = item as SelectableText;
        if (label)
            label.deselect();
        else if (text)
            text.deselect();
    }

    function releaseTextSelection() {
        const owner = root.textSelectionOwner;
        root.pausedSelection = null;
        root.textSelectionId = -1;
        root.textSelectionOwner = null;
        root.deselectTextItem(owner);
    }

    function claimTextSelection(owner: Item, messageId: real) {
        if (root.textSelectionOwner === owner && root.textSelectionId === messageId)
            return;
        const previous = root.textSelectionOwner;
        root.pausedSelection = null;
        root.textSelectionId = messageId;
        root.textSelectionOwner = owner;
        if (previous !== owner)
            root.deselectTextItem(previous);
    }

    function selectedFragment(): string {
        if (!root.mobile || !root.selectedMessageIds.includes(root.textSelectionId))
            return "";
        if (root.pausedSelection)
            return root.pausedSelection.fragment;
        const editor = root.textSelectionOwner as SelectableText;
        return editor ? editor.selectedText : "";
    }

    function copySelectedMessages() {
        if (!root.selecting)
            return;
        selectionClipboard.text = root.selectedFragment()
            || root.selectedMessages.map(message => message.author + ": " + message.text).join("\n\n");
        selectionClipboard.selectAll();
        selectionClipboard.copy();
    }

    function forwardMessages(ids) {
        root.ensureForwardDialog().openFor(ids);
    }

    function attachDropped(files) {
        if (root.attachable)
            composer.attachFiles(files);
    }

    function askForOlder() {
        if (!root.messages.hasMore || list.count === 0)
            return;
        // Check the materialized oldest row directly once layout settles,
        // avoiding a synchronous forceLayout() stall on channel switch.
        const oldest = list.itemAtIndex(list.count - 1);
        const near = oldest !== null
            && oldest.y + oldest.height > list.contentY - Math.max(list.cacheBuffer, Theme.dp(160));
        if (!near) {
            root.olderAsked = false;
            return;
        }
        if (root.olderAsked || root.messages.history !== App.Messages.History.Idle)
            return;
        root.olderAsked = true;
        root.messages.loadOlder();
    }

    // The newest message counts as seen while it is in sight in an active window.
    function openSearch() {
        root.panel = ChatView.Panel.Search;
        Qt.callLater(() => { if (root.panel === ChatView.Panel.Search) searchInput.forceActiveFocus(); });
    }

    function openPins() {
        root.panel = ChatView.Panel.Pins;
        root.messages.refreshPins();
        if (root.mobile)
            InputMethod.hide();
    }

    function togglePins() {
        if (root.panel === ChatView.Panel.Pins) {
            root.closeBrowse();
            return;
        }
        root.openPins();
    }

    function closeBrowse() {
        root.panel = ChatView.Panel.Closed;
        searchDelay.stop();
        if (root.mobile)
            InputMethod.hide();
    }

    function reportSeen() {
        if (root.messages.inContext || !root.windowActive || !root.visible || !list.visible || list.height <= 0)
            return;
        let visibleId = -1;
        if (list.count > 0 && list.atYEnd) {
            const newestId = root.messages.messages.get(0).id ?? -1;
            const newest = list.itemAtIndex(0) as MessageRow;
            if (newest && newest.id === newestId && newest.y + newest.height > list.contentY
                    && newest.y < list.contentY + list.height)
                visibleId = newestId;
        }
        if (visibleId < 0 && root.inThread && root.messages.history === App.Messages.History.Idle
                && threadRootCard && threadRootCard.visible && threadRootCard.height > 0)
            visibleId = root.messages.threadRoot.id ?? -1;
        if (visibleId <= 0 || visibleId <= root.seenId)
            return;
        root.seenId = visibleId;
        root.messages.seen(visibleId);
    }

    function jumpTo(messageId: real) {
        const index = root.messages.locate(messageId);
        if (index < 0)
            return;
        list.positionViewAtIndex(index, ListView.Center);
        const row = list.itemAtIndex(index) as MessageRow;
        if (row !== null)
            row.flash();
    }

    function pictureNear(direction: int): int {
        if (root.shownRow === null || root.shownRow.pooled)
            return -1;
        const attachments = root.shownRow.attachments;
        for (let index = root.shownIndex + direction; index >= 0 && index < attachments.length; index += direction) {
            const kind = attachments[index].kind;
            if (kind === "image" || kind === "gif" || kind === "animation")
                return index;
        }
        return -1;
    }
}
