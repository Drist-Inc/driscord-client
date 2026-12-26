pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// The menu of one message: what its "more" button and a right click open.
DiscordPopup {
    id: root

    required property App.Messages messages
    required property App.Directory directory
    required property App.AvatarTint avatarTint
    required property var reactions

    property string reactionFilter: ""
    property int textPosition: -1
    property bool hasText: true
    property bool showingPeople: false
    // Group only the open message, keeping the server order and all emoji per person.
    readonly property var participants: {
        const byId = new Map();
        const people = [];
        let count = 0;
        for (const reaction of root.reactions) {
            if (root.reactionFilter !== "" && root.reactionFilter !== reaction.emoji)
                continue;
            for (const userId of reaction.userIds ?? []) {
                let person = byId.get(userId);
                if (!person) {
                    person = {userId: userId, emoji: []};
                    byId.set(userId, person);
                    people.push(person);
                }
                person.emoji.push({text: reaction.emoji, graphic: reaction.graphic});
                ++count;
            }
        }
        return {people, count};
    }

    onParticipantsChanged: {
        if (root.opened && root.showingPeople && !root.participants.count)
            root.leavePeople();
    }

    property real messageId: -1
    property string kind: ""
    property bool canReply: false
    property bool canEdit: false
    property bool canDelete: false
    property bool canThread: false
    property int threadReplyCount: 0
    property bool pinned: false
    property string selectionText: ""
    property int selectedCount: 0
    property bool canDeleteSelection: false
    property bool canForwardSelection: false
    property string messageTime: ""
    property real mediaId: -1
    readonly property bool batchMode: root.selectedCount > 0
    property point clickPoint
    readonly property rect mobileBounds: root.availableBounds()
    property bool immediateClose: false
    property Transition closeTransition: SurfaceExitTransition {}

    signal profileRequested(int userId)
    signal replyRequested(real messageId, string quote)
    signal reactionRequested(real messageId)
    signal editRequested(real messageId)
    signal deleteRequested(real messageId)
    signal threadRequested(real messageId)
    signal selectTextRequested(real messageId)
    signal selectMessageRequested(real messageId)
    signal forwardRequested(real messageId)
    signal copySelectedRequested()
    signal forwardSelectedRequested()
    signal deleteSelectedRequested()
    signal clearSelectionRequested()

    objectName: "messageMenu"
    x: Platform.isMobile ? Math.round(root.mobileBounds.x + (root.mobileBounds.width - width) / 2)
                         : parent ? Math.max(8, Math.min(clickPoint.x, parent.width - width - 8)) : 0
    y: Platform.isMobile ? Math.max(root.mobileBounds.y, Math.min(clickPoint.y, root.mobileBounds.y + root.mobileBounds.height - height))
                         : parent ? Math.max(8, Math.min(clickPoint.y, parent.height - height - 8)) : 0

    parent: Overlay.overlay
    width: Platform.isMobile ? Math.min(Theme.dp(root.showingPeople ? 264 : 248), root.mobileBounds.width)
        : Math.min(parent ? parent.width - 16 : 320, root.showingPeople ? Theme.dp(272)
                   : root.batchMode || root.participants.count ? Theme.dp(240) : 200)
    height: Math.min(implicitHeight, Platform.isMobile
                     ? root.showingPeople ? root.mobileBounds.height : root.mobileBounds.height * 0.55
                     : parent ? parent.height - 16 : implicitHeight)
    margins: Platform.isMobile ? 0 : -1
    padding: Platform.isMobile || root.showingPeople ? Theme.space4 : 6
    surfaceRadius: Theme.radiusControl
    focus: true
    modal: true
    dim: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    transformOrigin: Popup.TopLeft
    exit: root.immediateClose ? null : root.closeTransition
    onAboutToShow: {
        root.immediateClose = false;
        menuScroll.contentY = 0;
        menuScroll.forceActiveFocus(Qt.PopupFocusReason);
    }

    function closeImmediately(): void {
        root.immediateClose = true;
        root.close();
    }

    contentItem: Flickable {
        id: menuScroll
        objectName: "messageMenuScroll"
        implicitHeight: root.showingPeople ? peopleHeader.height + Math.min(Theme.dp(384), peopleList.contentHeight)
                                          : menuColumn.implicitHeight
        contentWidth: width
        contentHeight: root.showingPeople ? height : menuColumn.implicitHeight
        clip: true
        interactive: !root.showingPeople && contentHeight > height
        boundsBehavior: Flickable.DragAndOvershootBounds
        focus: true
        Keys.onDownPressed: root.showingPeople ? peopleList.incrementCurrentIndex() : root.moveFocus(1)
        Keys.onUpPressed: root.showingPeople ? peopleList.decrementCurrentIndex() : root.moveFocus(-1)
        ScrollBar.vertical: DiscordScrollBar {
            thin: true
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: menuColumn
            visible: !root.showingPeople
            width: menuScroll.width
            spacing: Platform.isMobile ? 0 : Theme.space2

            RowLayout {
                objectName: "menuQuickReactions"
                visible: root.kind !== "call"
                Layout.fillWidth: true
                spacing: Platform.isMobile ? 0 : Theme.space2
                Repeater {
                    objectName: "menuQuickReactionItems"
                    model: [
                        {emoji: "❤️", graphic: "2764"},
                        {emoji: "👍", graphic: "1f44d"},
                        {emoji: "😂", graphic: "1f602"},
                        {emoji: "🔥", graphic: "1f525"}
                    ]
                    delegate: Button {
                        id: reaction
                        objectName: "menuQuickReaction"
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredWidth: Platform.isMobile ? Theme.controlHeight : implicitWidth
                        implicitHeight: Platform.isMobile ? Theme.controlHeight : Theme.controlHeightCompact
                        Accessible.name: qsTr("Add reaction") + " " + reaction.modelData.emoji
                        contentItem: Item {
                            Image {
                                objectName: "menuQuickReactionImage"
                                anchors.centerIn: parent
                                width: Theme.fontTitle
                                height: width
                                sourceSize: Qt.size(width * 2, height * 2)
                                asynchronous: true
                                source: "qrc:/emoji/svg/" + reaction.modelData.graphic + ".svg"
                            }
                        }
                        background: Rectangle {
                            radius: Theme.radiusControl
                            color: reaction.down || reaction.visualFocus || !Platform.isMobile && reaction.hovered
                                   ? Theme.bgHover : "transparent"
                        }
                        onClicked: {
                            const id = root.messageId;
                            const emoji = reaction.modelData.emoji;
                            root.closeImmediately();
                            root.messages.react(id, emoji, true);
                        }
                    }
                }
                IconButton {
                    objectName: "menuMoreReactions"
                    Layout.fillWidth: Platform.isMobile
                    Layout.preferredWidth: Platform.isMobile ? Theme.controlHeight : implicitWidth
                    Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight : implicitHeight
                    hoverEnabled: !Platform.isMobile
                    icon.source: "qrc:/icons/smile.svg"
                    Accessible.name: qsTr("Add reaction")
                    onClicked: {
                        const id = root.messageId;
                        root.closeImmediately();
                        root.reactionRequested(id);
                    }
                }
            }

            MenuRow {
                objectName: "menuReply"
                visible: root.canReply && root.kind !== "call"
                text: qsTr("Reply")
                iconSource: "qrc:/icons/reply.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.replyRequested(id, "");
                }
            }
            MenuRow {
                objectName: "menuReplyToSelection"
                visible: root.canReply && root.kind === "" && root.selectionText.trim() !== ""
                text: qsTr("Reply to selection")
                iconSource: "qrc:/icons/reply.svg"
                onTriggered: {
                    const id = root.messageId;
                    const quote = root.selectionText;
                    root.closeImmediately();
                    root.replyRequested(id, quote);
                }
            }
            MenuRow {
                objectName: "menuEditMessage"
                visible: !root.batchMode && root.canEdit
                text: qsTr("Edit message")
                iconSource: "qrc:/icons/pencil.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.editRequested(id);
                }
            }
            MenuRow {
                objectName: "menuPinMessage"
                visible: !root.batchMode && root.messages.canPin && root.kind !== "call"
                text: root.pinned ? qsTr("Unpin message") : qsTr("Pin message")
                iconSource: "qrc:/icons/pin.svg"
                onTriggered: {
                    const id = root.messageId;
                    const pinNext = !root.pinned;
                    root.closeImmediately();
                    root.messages.pin(id, pinNext);
                }
            }
            MenuRow {
                objectName: "menuCopyText"
                visible: !Platform.isMobile || root.batchMode || root.hasText
                text: root.batchMode ? qsTr("Copy selected as text") : qsTr("Copy text")
                iconSource: "qrc:/icons/copy.svg"
                onTriggered: {
                    if (root.batchMode) {
                        root.closeImmediately();
                        root.copySelectedRequested();
                    } else if (root.selectionText !== "") {
                        selectionClipboard.text = root.selectionText;
                        selectionClipboard.selectAll();
                        selectionClipboard.copy();
                        root.closeImmediately();
                    } else {
                        const id = root.messageId;
                        root.closeImmediately();
                        root.messages.copyText(id);
                    }
                }
            }
            MenuRow {
                objectName: "menuCopyMedia"
                visible: !root.batchMode && root.mediaId >= 0
                text: qsTr("Copy media")
                iconSource: "qrc:/icons/copy.svg"
                onTriggered: {
                    const id = root.mediaId;
                    root.closeImmediately();
                    root.messages.copyMedia(id);
                }
            }
            MenuRow {
                objectName: "menuForwardMessage"
                visible: !root.batchMode && root.kind === ""
                text: qsTr("Forward")
                iconSource: "qrc:/icons/arrow-right.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.forwardRequested(id);
                }
            }
            MenuRow {
                objectName: "menuForwardSelected"
                visible: root.batchMode
                enabled: root.canForwardSelection
                text: qsTr("Forward selected")
                iconSource: "qrc:/icons/arrow-right.svg"
                onTriggered: {
                    root.closeImmediately();
                    root.forwardSelectedRequested();
                }
            }
            MenuRow {
                objectName: "menuDiscussThread"
                visible: !root.batchMode && root.canThread
                text: root.threadReplyCount > 0
                      ? qsTr("Open thread (%n replies)", "", root.threadReplyCount)
                      : qsTr("Discuss")
                iconSource: "qrc:/icons/chat.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.threadRequested(id);
                }
            }
            Rectangle {
                visible: root.batchMode ? root.canDeleteSelection : root.canDelete
                color: Theme.popupBorder
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                Layout.topMargin: Theme.space4
                Layout.bottomMargin: Theme.space4
            }
            MenuRow {
                objectName: "menuDeleteMessage"
                visible: !root.batchMode && root.canDelete
                text: qsTr("Delete message")
                danger: true
                iconSource: "qrc:/icons/trash.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.deleteRequested(id);
                }
            }
            MenuRow {
                objectName: "menuSelectText"
                visible: Platform.isMobile && !root.batchMode && root.textPosition >= 0
                text: qsTr("Select text")
                iconSource: "qrc:/icons/text-cursor.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.selectTextRequested(id);
                }
            }
            MenuRow {
                objectName: "menuSelectMessage"
                visible: !root.batchMode
                text: qsTr("Select messages")
                iconSource: "qrc:/icons/circle-check.svg"
                onTriggered: {
                    const id = root.messageId;
                    root.closeImmediately();
                    root.selectMessageRequested(id);
                }
            }
            MenuRow {
                objectName: "menuDeleteSelected"
                visible: root.batchMode
                enabled: root.canDeleteSelection
                text: qsTr("Delete selected")
                danger: true
                iconSource: "qrc:/icons/trash.svg"
                onTriggered: {
                    root.closeImmediately();
                    root.deleteSelectedRequested();
                }
            }
            MenuRow {
                objectName: "menuClearSelection"
                visible: root.batchMode
                text: qsTr("Clear selection")
                iconSource: "qrc:/icons/circle-check.svg"
                onTriggered: {
                    root.closeImmediately();
                    root.clearSelectionRequested();
                }
            }
            MenuRow {
                id: reactionSummary
                objectName: "menuReactionPeople"
                visible: !root.batchMode && root.kind !== "call" && root.participants.count > 0
                text: qsTr("Reactions") + "  " + root.participants.count
                iconSource: "qrc:/icons/smile.svg"
                rightInset: previews.width + Theme.space16
                onTriggered: {
                    root.showingPeople = true;
                    menuScroll.contentY = 0;
                    peopleBack.forceActiveFocus(Qt.PopupFocusReason);
                }

                Row {
                    id: previews
                    anchors { right: parent.right; rightMargin: Theme.space8; verticalCenter: parent.verticalCenter }
                    spacing: Theme.space4
                    Row {
                        spacing: -Theme.space4
                        Repeater {
                            model: reactionSummary.visible ? root.participants.people.slice(0,
                                reactionSummary.width < Theme.dp(220) ? 1 : 3) : []
                            delegate: PersonAvatar {
                                required property var modelData
                                userId: modelData.userId
                                size: Theme.dp(20)
                            }
                        }
                    }
                    IconBox {
                        size: Theme.dp(20)
                        source: "qrc:/icons/chevron-down.svg"
                        rotation: -90
                        color: reactionSummary.lit ? Theme.textOnAccent : Theme.textMuted
                    }
                }
            }
            Text {
                objectName: "messageMenuTimestamp"
                visible: root.messageTime !== ""
                text: root.messageTime
                textFormat: Text.PlainText
                color: Theme.textFaint
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space8
                Layout.rightMargin: Theme.space8
                Layout.topMargin: Theme.space4
                Layout.bottomMargin: Theme.space4
            }
        }
        RowLayout {
            id: peopleHeader
            visible: root.showingPeople && root.reactionFilter === ""
            width: menuScroll.width
            height: !visible ? 0 : Platform.isMobile ? Theme.touchTarget : Theme.controlHeightCompact
            spacing: Theme.space4
            IconButton {
                id: peopleBack
                objectName: "reactionPeopleBack"
                implicitWidth: peopleHeader.height
                implicitHeight: implicitWidth
                icon.source: "qrc:/icons/arrow-left.svg"
                Accessible.name: qsTr("Back")
                onClicked: root.leavePeople()
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Reactions")
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                elide: Text.ElideRight
            }
            Text {
                textFormat: Text.PlainText
                Layout.rightMargin: Theme.space8
                text: root.participants.count
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }

        ListView {
            id: peopleList
            objectName: "reactionPeopleList"
            Accessible.name: root.reactionFilter || qsTr("Reactions")
            visible: root.showingPeople
            y: peopleHeader.height
            width: menuScroll.width
            height: Math.max(0, menuScroll.height - y)
            reuseItems: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: visible ? root.participants.people : []
            ScrollBar.vertical: DiscordScrollBar { thin: true }
            delegate: ItemDelegate {
                id: person
                objectName: "reactionPerson"
                required property var modelData
                width: peopleList.width
                height: Math.max(Platform.isMobile ? Theme.touchTarget : Theme.controlHeight,
                                 symbols.implicitHeight + Theme.space8)
                horizontalPadding: Theme.space8
                verticalPadding: Theme.space4
                Accessible.name: picture.displayName
                Keys.onReturnPressed: person.click()
                onClicked: {
                    const userId = person.modelData.userId;
                    root.closeImmediately();
                    root.profileRequested(userId);
                }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: person.down ? Theme.neutralHover
                        : person.visualFocus || (!Platform.isMobile && person.hovered) ? Theme.bgHover : "transparent"
                }
                contentItem: RowLayout {
                    spacing: Theme.space8
                    PersonAvatar {
                        id: picture
                        userId: person.modelData.userId
                        size: Theme.dp(28)
                        Layout.preferredWidth: size
                        Layout.preferredHeight: size
                    }
                    Text {
                        objectName: "reactionPersonName"
                        Layout.fillWidth: true
                        text: picture.displayName
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: !Platform.isMobile && person.hovered ? Theme.textStrong : Theme.textNormal
                        font.pixelSize: Theme.fontMd
                    }
                    Flow {
                        id: symbols
                        readonly property int iconSize: Theme.dp(18)
                        Layout.preferredWidth: Math.min(Math.floor(person.availableWidth * 0.4),
                            person.modelData.emoji.length * (iconSize + spacing) - spacing)
                        spacing: Theme.space4
                        layoutDirection: Qt.RightToLeft
                        Repeater {
                            model: person.modelData.emoji
                            delegate: Item {
                                id: symbol
                                objectName: "reactionPersonEmoji"
                                required property var modelData
                                width: symbols.iconSize
                                height: width
                                Accessible.name: symbol.modelData.text
                                Image {
                                    anchors.fill: parent
                                    asynchronous: true
                                    source: symbol.modelData.graphic
                                    sourceSize: Qt.size(width * 2, height * 2)
                                }
                                Text {
                                    visible: !symbol.modelData.graphic
                                    anchors.centerIn: parent
                                    text: symbol.modelData.text
                                    textFormat: Text.PlainText
                                    color: Theme.textNormal
                                    font.pixelSize: Theme.fontLg
                                }
                            }
                        }
                    }
                }
            }
        }
        Shortcut {
            sequence: "Back"
            enabled: Platform.isMobile && root.visible
            onActivated: root.showingPeople ? root.leavePeople() : root.close()
        }
    }

    component PersonAvatar: AvatarBox {
        id: face
        required property int userId
        avatarTint: root.avatarTint
        displayName: profile.displayName || profile.username || qsTr("Unknown user")
        avatarUrl: profile.avatarUrl ?? ""
        property var profile: root.directory.memberProfile(userId)
        Connections {
            target: root.directory
            function onServerMembersChanged() { face.profile = root.directory.memberProfile(face.userId); }
            function onMembersChanged() { face.profile = root.directory.memberProfile(face.userId); }
            function onRolesChanged() { face.profile = root.directory.memberProfile(face.userId); }
        }
    }

    component MenuRow: Rectangle {
        id: row

        property string text: ""
        property string iconSource: ""
        property bool danger: false
        property int rightInset: Platform.isMobile ? Theme.space8 : 10
        readonly property bool lit: row.enabled && (row.activeFocus || (Platform.isMobile ? rowMouse.containsPress : rowMouse.containsMouse))

        signal triggered

        implicitHeight: Platform.isMobile ? Math.max(Theme.controlHeight, label.implicitHeight + Theme.space8) : Theme.controlHeightCompact
        radius: Theme.radiusControl
        color: !row.lit ? "transparent" : row.danger ? Theme.danger : Theme.brand
        activeFocusOnTab: row.enabled
        Accessible.role: Accessible.MenuItem
        Accessible.name: row.text
        Accessible.onPressAction: if (row.enabled) row.triggered()
        Keys.onReturnPressed: row.triggered()
        Keys.onSpacePressed: row.triggered()
        Layout.fillWidth: true

        Text {
            id: label
            textFormat: Text.PlainText
            anchors {
                fill: parent
                leftMargin: Platform.isMobile ? Theme.space8 * 2 + actionIcon.size : 34
                rightMargin: row.rightInset
            }
            text: row.text
            wrapMode: Platform.isMobile ? Text.Wrap : Text.NoWrap
            color: !row.enabled ? Theme.textFaint : row.lit ? Theme.textOnAccent : row.danger ? Theme.dangerText : Theme.textNormal
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            font.pixelSize: Platform.isMobile ? Theme.fontMd : Theme.fontBody
        }
        IconBox {
            id: actionIcon
            anchors { left: parent.left; leftMargin: Platform.isMobile ? Theme.space8 : 10; verticalCenter: parent.verticalCenter }
            source: row.iconSource
            color: !row.enabled ? Theme.textFaint : row.lit ? Theme.textOnAccent : row.danger ? Theme.dangerText : Theme.textMuted
            size: Platform.isMobile ? Theme.space16 : 16
        }
        MouseArea {
            id: rowMouse
            anchors.fill: parent
            enabled: row.enabled
            hoverEnabled: !Platform.isMobile
            cursorShape: Qt.PointingHandCursor
            onClicked: row.triggered()
        }
    }

    TextEdit {
        id: selectionClipboard
        visible: false
        textFormat: TextEdit.PlainText
    }

    function leavePeople() {
        if (root.reactionFilter !== "") {
            root.close();
            return;
        }
        root.showingPeople = false;
        reactionSummary.forceActiveFocus(Qt.PopupFocusReason);
        menuScroll.contentY = Math.max(0, menuColumn.implicitHeight - menuScroll.height);
    }

    function availableBounds(): rect {
        if (!Platform.isMobile || !root.parent)
            return Qt.rect(0, 0, 200, root.implicitHeight);
        const overlay = root.parent;
        const safe = overlay.SafeArea.margins;
        const window = overlay.Window.window;
        const origin = overlay.mapToItem(null, 0, 0);
        const left = Math.max(safe.left, window ? window.SafeArea.margins.left - origin.x : 0);
        const top = Math.max(safe.top, window ? window.SafeArea.margins.top - origin.y : 0);
        const right = Math.max(safe.right, window ? origin.x + overlay.width - window.width + window.SafeArea.margins.right : 0);
        const bottom = Math.max(safe.bottom, window ? origin.y + overlay.height - window.height + window.SafeArea.margins.bottom : 0,
                                Keyboard.bottomInset(overlay));
        return Qt.rect(left + Theme.space8, top + Theme.space8,
                       Math.max(1, overlay.width - left - right - Theme.space16),
                       Math.max(1, overlay.height - top - bottom - Theme.space16));
    }

    function moveFocus(direction: int) {
        const rows = [];
        let current = -1;
        for (let index = 0; index < menuColumn.children.length; ++index) {
            const row = menuColumn.children[index];
            if (row.visible && row.activeFocusOnTab) {
                if (row.activeFocus)
                    current = rows.length;
                rows.push(row);
            }
        }
        if (rows.length === 0)
            return;
        const next = current < 0 ? direction > 0 ? 0 : rows.length - 1
                                : (current + direction + rows.length) % rows.length;
        rows[next].forceActiveFocus(Qt.TabFocusReason);
    }

    function openAt(anchorItem: Item, x: real, y: real, id: real, repliable: bool, editable: bool, deletable: bool,
                    threadable: bool, replies: int, kind: string, selection: string) {
        root.showingPeople = root.reactionFilter !== "";
        root.selectedCount = 0;
        root.canDeleteSelection = false;
        root.canForwardSelection = false;
        root.messageTime = "";
        root.mediaId = -1;
        root.messageId = id;
        root.kind = kind;
        root.selectionText = selection;
        root.pinned = root.messages.isPinned(id);
        root.canReply = repliable;
        root.canEdit = editable;
        root.canDelete = deletable;
        root.canThread = threadable;
        root.threadReplyCount = replies;
        root.clickPoint = anchorItem.mapToItem(root.parent, x, y);
        root.open();
    }
}
