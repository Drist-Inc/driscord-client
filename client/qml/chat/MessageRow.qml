pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// One message of the list, with the date and NEW dividers that stand above it.
// A system message (membership or call history) is one compact line.
// A reply shows its original in a line above, joined to the avatar.
Item {
    id: root

    required property App.Messages messages
    required property App.Directory directory
    required property App.AvatarTint avatarTint
    required property AttachmentPlayer player
    property bool mobile: Platform.isMobile

    required property real id
    required property int authorId
    required property string displayName
    required property string forwardedAuthor
    required property string avatarUrl
    required property string avatarFrame
    required property string displayNameStyle
    required property string displayNameFont
    required property string displayNameColor
    required property string roleColor
    required property string serverTag
    required property string serverTagIcon
    required property string serverTagColor
    required property string serverTagServerName
    required property string html
    required property string text
    required property string time
    required property string clockTime
    required property string day
    required property bool firstUnread
    required property bool grouped
    required property bool edited
    required property bool mine
    required property string sendState
    required property bool pending
    required property bool canEdit
    required property bool canDelete
    required property var attachments
    required property string kind
    required property bool missedCall
    required property var reactions
    required property real replyId
    required property int replyAuthorId
    required property string replyAuthorName
    required property string replyAvatar
    required property string replyColor
    required property string replyExcerpt
    required property string replyAttachment
    required property bool replyDeleted
    required property string replyKind
    // The clip of the replied-to GIF link, for its thumbnail; empty otherwise.
    required property string replyGif
    required property real threadRootId
    required property int threadReplyCount
    required property bool threadUnread
    // A message that is only a link to a provider's GIF: {url, kind, width, height}, url empty otherwise.
    required property var linked
    // A message that is only a link to a channel of ours: {serverId, channelId}, -1 otherwise.
    required property var channelLink
    // A message that is only a server invite link: its code, empty otherwise.
    required property string inviteCode
    // The voice channel of our call, -1 outside one.
    property int callChannelId: -1

    readonly property bool bubble: root.mobile && !root.system
    readonly property int avatarSize: root.mobile ? Theme.space32 : Theme.dp(40)
    readonly property bool system: root.kind !== ""
    readonly property bool replying: root.replyId >= 0
    readonly property bool showAuthor: !root.grouped && !root.system && (!root.mobile || !root.mine)
    readonly property bool textOnly: root.attachments.length === 0
        && root.linked.url === "" && root.channelLink.serverId < 0 && root.inviteCode === ""
    readonly property bool compactFooter: {
        if (root.mobile && !root.bubble)
            return false;
        if (reactionRow.visible)
            return reactionRow.fitsClock;
        if (root.textOnly)
            return block.shortClock || bodyText.fitsClock;
        if (root.mobile)
            return false;
        // The last preview may be narrower than the message column.
        const preview = files.visible ? attachmentSlots.itemAt(attachmentSlots.count - 1)
            : inviteSlot.visible ? inviteSlot : channelSlot.visible ? channelSlot : linkedSlot;
        return preview !== null && preview.visible && preview.width > 0 && preview.height >= footer.implicitHeight
            && preview.width + Theme.space8 + footer.implicitWidth <= body.width;
    }
    property bool targeted: false
    property bool contextSelected: false
    property real contextMediaId: -1
    property bool selecting: false
    property bool selected: false
    readonly property alias selectedText: bodyText.selectedText
    readonly property alias textEditor: bodyText
    property bool canReply: false
    property bool canThread: false
    // The part of the list in sight, in this row's coordinates.
    property real viewTop: 0
    property real viewBottom: root.height
    property bool windowActive: true
    property bool pooled: false
    required property bool listMoving

    // Keep an already visible clip playing. Rows passing through the viewport
    // during a flick only display stills, even when a delegate is reused.
    readonly property bool mediaInView: root.windowActive && (root.linked.url !== "" || root.attachments.length > 0)
        && root.viewBottom > 0 && root.viewTop < root.height
    property real settledMediaId: -1
    readonly property bool mediaActive: root.windowActive && (!root.listMoving
        || (root.settledMediaId >= 0 && root.settledMediaId === root.id))
    function updateSettledMedia() {
        if (!root.mediaInView)
            root.settledMediaId = -1;
        else if (!root.listMoving)
            root.settledMediaId = root.id;
    }
    onMediaInViewChanged: root.updateSettledMedia()
    onListMovingChanged: if (!root.listMoving && root.mediaInView) root.settledMediaId = root.id

    readonly property bool controlsFocused: root.activeFocus || ((threadButtonLoader.item as Item)?.activeFocus ?? false)
    readonly property bool lit: !root.mobile && (rowHover.hovered || root.controlsFocused)
    // What a slot shows for the moment between its attachment's removal and its own.
    readonly property var blank: ({
            id: -1,
            kind: "",
            name: "",
            sizeText: "",
            bytes: 0,
            width: 0,
            height: 0,
            preview: "",
            source: "",
            progress: -1,
            title: "",
            artist: ""
        })

    signal linkRequested(string url)
    signal menuRequested(real x, real y)
    signal replyRequested
    signal threadRequested
    signal editRequested
    signal deleteRequested
    signal originalRequested
    signal imageOpened(int index)
    // Where to open the emoji picker for a reaction, in this row's coordinates.
    signal reactionRequested(real x, real y)
    signal profileRequested(Item anchor)
    signal memberProfileRequested(int userId, Item anchor)
    signal selectionToggled()
    signal textSelectionRequested(Item owner)

    objectName: "messageRow"
    implicitHeight: column.height
    z: root.lit ? 2 : 1
    activeFocusOnTab: true
    Accessible.role: Accessible.ListItem
    Accessible.name: qsTr("%1, %2: %3").arg(root.displayName).arg(root.time).arg(root.linked.url !== "" ? qsTr("GIF") : root.text)
    Accessible.description: !root.mine || root.system ? "" : root.sendState === "read" ? qsTr("Read")
        : root.sendState === "unread" ? qsTr("Not read") : root.pending ? qsTr("Sending") : qsTr("Sent")
    Keys.onMenuPressed: root.menuRequested(block.x + body.x, block.y)
    onIdChanged: {
        root.clearTextSelection();
        root.updateSettledMedia();
    }
    // BottomToTop places a recycled delegate by its bottom edge. Resolve the
    // nested positioners before ListView measures it with the previous row's height.
    ListView.onReused: {
        root.pooled = false;
        if (files.visible)
            files.forceLayout();
        if (reactionRow.visible)
            reactionRow.forceLayout();
        body.forceLayout();
        column.forceLayout();
    }
    ListView.onPooled: {
        root.pooled = true;
        flashing.stop();
        flashFill.opacity = 0;
        root.clearTextSelection();
    }

    component AuthorHeader: RowLayout {
        readonly property real authorWidth: author.implicitWidth
            + (tagBadgeLoader.visible ? Theme.space8 + tagBadgeLoader.implicitWidth : 0)

        function deselect(): void {
            author.deselect();
        }

        spacing: Theme.space8

        SelectableLabel {
            id: author
            activeFocusOnPress: !root.mobile
            selectionEnabled: !root.selecting
            objectName: "messageAuthor"
            activateImmediately: true
            text: root.mobile && (root.grouped || root.mine) ? "" : root.displayName
            textFormat: Text.PlainText
            color: root.roleColor !== "" ? root.roleColor : Theme.textStrong
            decoration: text === "" ? null : Theme.displayNameDecoration(root.displayNameStyle, root.displayNameFont, root.displayNameColor)
            surfaceColor: block.surfaceColor.a > 0 ? block.surfaceColor : Theme.bgPrimary
            elide: Text.ElideRight
            font {
                pixelSize: Theme.fontLg
                weight: Font.DemiBold
            }
            Layout.maximumWidth: Math.max(0, body.width - (tagBadgeLoader.visible ? tagBadgeLoader.implicitWidth : 0)
                - (root.mobile ? (tagBadgeLoader.visible ? Theme.space8 : 0) : Theme.space16))
            Layout.alignment: Qt.AlignBaseline

            onActivated: {
                if (root.selecting)
                    root.selectionToggled();
                else
                    root.profileRequested(author);
            }
            onContextMenuRequested: (x, y) => root.openMenuFrom(author, x, y)
            onPressAndHold: (x, y) => root.holdText(author, x, y)
            onSelectionActivated: if (!root.mobile) root.textSelectionRequested(author)
            onSelectionStarted: root.textSelectionRequested(author)
            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }
        }
        Loader {
            id: tagBadgeLoader
            active: root.serverTag !== ""
            visible: active
            baselineOffset: (tagBadgeLoader.item as Item)?.baselineOffset ?? 0
            Layout.alignment: Qt.AlignBaseline
            sourceComponent: ServerTagBadge {
                objectName: "messageAuthorServerTag"
                tagText: root.serverTag
                icon: root.serverTagIcon
                tagColor: root.serverTagColor
                serverName: root.serverTagServerName
            }
        }
        Item {
            visible: !root.mobile
            Layout.fillWidth: true
        }
    }

    Column {
        id: column
        width: parent.width

        Loader {
            id: dividerLoader
            objectName: "messageDivider"
            active: root.day !== "" || root.firstUnread
            visible: active
            width: parent.width
            height: active ? Theme.dp(28) : 0

            sourceComponent: Item {
                anchors.fill: parent

                RowLayout {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                        leftMargin: Theme.space16
                        rightMargin: Theme.space16
                    }
                    height: 16
                    spacing: Theme.space8

                    Rectangle {
                        color: root.firstUnread ? Theme.red : Theme.divider
                        Layout.fillWidth: true
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 1
                    }
                    Text {
                        objectName: "messageDay"
                        visible: root.day !== ""
                        text: root.day
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font {
                            pixelSize: Theme.fontCaption
                            weight: Font.DemiBold
                        }
                    }
                    Rectangle {
                        visible: root.day !== ""
                        color: root.firstUnread ? Theme.red : Theme.divider
                        Layout.fillWidth: !root.firstUnread
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 1
                    }
                    Rectangle {
                        objectName: "messageNewBadge"
                        visible: root.firstUnread
                        radius: Theme.radiusSmall
                        color: Theme.red
                        Layout.preferredWidth: newText.implicitWidth + 10
                        Layout.preferredHeight: newText.implicitHeight + 2

                        Text {
                            id: newText
                            anchors.centerIn: parent
                            text: qsTr("NEW")
                            color: Theme.textOnAccent
                            font {
                                pixelSize: Theme.fontXs
                                bold: true
                            }
                        }
                    }
                }
            }
        }

        Item {
            visible: root.mobile || !root.grouped
            width: parent.width
            height: root.mobile ? (root.grouped ? Theme.space4 : Theme.space8)
                                : (Theme.compactLayout ? Theme.space2 : Theme.space4)
        }

        Rectangle {
            id: block
            objectName: "messageBlock"
            readonly property int selectionSpace: !root.selecting ? 0 : root.bubble ? Theme.space32 : Theme.dp(40)
            readonly property int avatarSpace: !root.mine && root.bubble ? root.avatarSize + Theme.space8 : 0
            readonly property int sidePadding: Theme.dp(10)
            // Use the existing gutter first. Subtracting the check from the
            // width cap rewraps every row below the finger in a bottom-up list.
            readonly property int maxBubbleWidth: Math.max(0, Math.min(Math.floor(root.width * 0.88),
                root.width - avatarSpace - selectionSpace) - Theme.space16)
            readonly property int maxBodyWidth: Math.max(0, maxBubbleWidth - 2 * sidePadding)
            readonly property bool shortClock: root.bubble && root.textOnly && lineWidth <= maxBodyWidth
            // Measure the unwrapped lines independently of the bubble's assigned width.
            readonly property real lineWidth: {
                if (!root.bubble || !root.textOnly)
                    return 0;
                const textWidth = Math.ceil(bodyText.implicitWidth);
                const clockWidth = Theme.space8 + footer.implicitWidth;
                if (!reactionRow.visible)
                    return textWidth + clockWidth;
                let reactionsWidth = 0;
                for (let i = 0; i < chips.count && reactionsWidth + clockWidth < maxBodyWidth; ++i) {
                    const chip = chips.itemAt(i);
                    if (chip)
                        reactionsWidth += chip.implicitWidth + (i ? reactionRow.spacing : 0);
                }
                return Math.max(textWidth, reactionsWidth + clockWidth);
            }
            readonly property real authorWidth: root.bubble && root.showAuthor
                ? ((headerLoader.item as AuthorHeader)?.authorWidth ?? 0) : 0
            x: !root.bubble ? 0 : root.mine ? root.width - width - Theme.space8 - selectionSpace
                : Theme.space8 + avatarSpace
            width: !root.bubble ? root.width - selectionSpace
                : root.textOnly && !root.replying && root.forwardedAuthor === ""
                    ? Math.min(maxBubbleWidth, Math.ceil(Math.max(authorWidth, lineWidth)) + 2 * sidePadding)
                    : maxBubbleWidth
            radius: root.bubble || (root.mobile && root.selecting) ? Theme.radiusSurface : 0
            readonly property int contentPadding: root.bubble ? (Theme.compactLayout ? Theme.space4 : Theme.dp(6))
                : root.mobile || root.grouped || root.system || Theme.compactLayout ? Theme.space2 : Theme.space4
            height: Math.max(body.y + Math.max(body.height + (root.compactFooter ? 0 : (body.height > 0 ? body.spacing : 0) + footer.height),
                                               root.compactFooter ? footer.height : 0,
                                               !root.mobile ? Theme.dp(20) : 0) + contentPadding,
                             !root.mobile && avatarLoader.visible ? avatarLoader.y + avatarLoader.height + block.contentPadding : 0,
                             systemIconLoader.visible ? systemIconLoader.y + systemIconLoader.height + contentPadding : 0)
            readonly property color surfaceColor: root.targeted || root.selected ? Theme.brandFaint
                   : root.mobile && root.contextSelected ? Theme.bgSelected
                   : root.lit ? Theme.bgCard
                   : root.missedCall ? Theme.yellowSoft
                   : root.bubble ? (root.mine ? Theme.brandSoft : Theme.bgCard) : "transparent"
            color: root.selecting && !root.mobile ? "transparent" : surfaceColor

            Rectangle {
                objectName: "messageSelectionBackground"
                visible: root.selecting && !root.mobile
                width: root.width
                height: parent.height
                color: block.surfaceColor
            }

            Rectangle {
                objectName: "messageTargetMark"
                visible: root.targeted
                width: 2
                height: parent.height
                color: Theme.brand
            }
            Rectangle {
                objectName: "messageMissedCallMark"
                visible: root.missedCall && !root.targeted
                width: 2
                height: parent.height
                color: Theme.yellow
            }
            Rectangle {
                id: flashFill
                objectName: "messageFlash"
                anchors.fill: parent
                color: Theme.brandSoft
                opacity: 0
            }
            SequentialAnimation {
                id: flashing
                OpacityAnimator {
                    target: flashFill
                    from: 0
                    to: 1
                    duration: Theme.animNormal
                    easing.type: Theme.easeStandard
                }
                PauseAnimation {
                    duration: Theme.animAttentionHold
                }
                OpacityAnimator {
                    target: flashFill
                    from: 1
                    to: 0
                    duration: Theme.animAttentionFade
                    easing.type: Theme.easeExit
                }
            }

            HoverHandler {
                id: rowHover
            }
            TapHandler {
                enabled: root.selecting
                onTapped: eventPoint => {
                    if (!block.contains(eventPoint.position))
                        return;
                    const point = avatarLoader.mapFromItem(block, eventPoint.position.x, eventPoint.position.y);
                    if (!avatarLoader.visible || !avatarLoader.contains(point))
                        root.selectionToggled();
                }
            }

            TapHandler {
                acceptedButtons: Qt.RightButton
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onTapped: point => root.menuRequested(block.x + point.position.x, block.y + point.position.y)
            }
            // Observe the press before an attachment or text editor accepts it.
            // A passive TapHandler still lets those controls and the list handle taps and drags.
            Item {
                anchors.fill: parent
                z: 1
                TapHandler {
                    id: touchHold
                    objectName: "messageTouchHold"
                    acceptedDevices: PointerDevice.TouchScreen
                    onLongPressed: root.holdAt(block.x + touchHold.point.position.x, block.y + touchHold.point.position.y)
                    onTapped: eventPoint => {
                        if (!root.mobile || root.selecting)
                            return;
                        const p = eventPoint.position;
                        const target = body.childAt(p.x - body.x, p.y - body.y);
                        if (p.y < replyLine.height || target)
                            return;
                        if (threadButtonLoader.visible && threadButtonLoader.contains(threadButtonLoader.mapFromItem(block, p)))
                            return;
                        root.menuRequested(block.x + p.x, block.y + p.y);
                    }
                }
            }

            Loader {
                id: replyLine
                objectName: "messageReply"
                active: root.replying
                visible: active
                width: parent.width
                height: root.replying ? Theme.dp(root.bubble ? 26 : 22) : 0

                sourceComponent: Item {
                    Item {
                        objectName: "messageReplySpine"
                        visible: !root.bubble
                        x: Theme.space16 + 19
                        y: replyLine.height / 2
                        width: 72 - Theme.space4 - x
                        height: replyLine.height / 2 + Theme.space4 - 1
                        clip: true

                        Rectangle {
                            width: parent.width + Theme.space16
                            height: parent.height + Theme.space16
                            radius: 6
                            color: "transparent"
                            border {
                                width: 2
                                color: Theme.replySpine
                            }
                        }
                    }
                    Row {
                        id: replyRow
                        x: root.bubble ? block.sidePadding : Theme.dp(72)
                        width: parent.width - x - (root.bubble ? block.sidePadding : Theme.space16)
                        height: parent.height
                        spacing: Theme.space4

                        AvatarBox {
                            objectName: "messageReplyAvatar"
                            visible: !root.replyDeleted
                            anchors.verticalCenter: parent.verticalCenter
                            avatarTint: root.avatarTint
                            avatarUrl: root.replyAvatar
                            displayName: root.replyAuthorName
                            size: 16
                        }
                        Rectangle {
                            visible: root.replyDeleted
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            height: 16
                            radius: 8
                            color: Theme.bgCard

                            IconBox {
                                anchors.centerIn: parent
                                source: "qrc:/icons/reply.svg"
                                color: Theme.textMuted
                                size: 10
                            }
                        }
                        Text {
                            id: replyName
                            objectName: "messageReplyAuthor"
                            visible: !root.replyDeleted && root.replyKind === ""
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth, replyRow.width / 2)
                            text: root.replyAuthorName
                            textFormat: Text.PlainText
                            color: root.replyColor !== "" ? root.replyColor : Theme.textNormal
                            elide: Text.ElideRight
                            font {
                                pixelSize: Theme.fontBody
                                weight: Font.DemiBold
                            }
                        }
                        Loader {
                            objectName: "messageReplyGif"
                            active: root.replyGif !== "" && !root.replyDeleted
                            visible: active
                            anchors.verticalCenter: parent.verticalCenter
                            sourceComponent: GifThumb {
                                url: root.replyGif
                                implicitWidth: 24
                                implicitHeight: 18
                            }
                        }
                        Text {
                            objectName: "messageReplyText"
                            anchors.verticalCenter: parent.verticalCenter
                            width: replyRow.width - x
                            text: root.replyDeleted ? qsTr("Original message was deleted") : root.replyExcerpt
                            textFormat: Text.PlainText
                            color: replyHover.hovered && !root.replyDeleted ? Theme.textNormal : Theme.textMuted
                            elide: Text.ElideRight
                            maximumLineCount: 1
                            font {
                                pixelSize: Theme.fontBody
                                italic: root.replyDeleted || (root.replyAttachment !== "" && root.replyKind === "")
                            }
                        }

                        HoverHandler {
                            id: replyHover
                            cursorShape: root.replyDeleted ? Qt.ArrowCursor : Qt.PointingHandCursor
                        }
                        TapHandler {
                            objectName: "messageReplyTap"
                            enabled: !root.replyDeleted && !root.selecting
                            onTapped: root.originalRequested()
                        }
                    }
                }
            }

            Loader {
                id: avatarLoader
                parent: root.mobile ? root : block
                active: root.showAuthor
                visible: active
                x: root.mobile ? Theme.space8 : Theme.space16
                y: root.mobile ? block.y + block.contentPadding : replyLine.height + Theme.space8
                width: root.avatarSize
                height: root.avatarSize
                sourceComponent: AvatarBox {
                    id: avatar
                    objectName: "messageAvatar"
                    avatarTint: root.avatarTint
                    avatarUrl: root.avatarUrl
                    displayName: root.displayName
                    decoration: root.avatarFrame
                    size: root.avatarSize

                    TapHandler {
                        objectName: "messageAvatarTap"
                        margin: root.mobile ? Theme.space4 : 0
                        onTapped: root.selecting ? root.selectionToggled() : root.profileRequested(avatar)
                    }
                    HoverHandler {
                        cursorShape: Qt.PointingHandCursor
                    }
                }
            }
            Loader {
                id: selectionCheckLoader
                active: root.selecting
                visible: active
                x: root.bubble ? root.width - block.x - Theme.space12 - width : parent.width + Theme.space8
                y: Math.max(0, footer.y + (footer.height - height) / 2)
                width: Theme.dp(20)
                height: width
                sourceComponent: Rectangle {
                    objectName: "messageSelectionCheck"
                    anchors.fill: parent
                    radius: width / 2
                    color: root.selected ? Theme.brand : "transparent"
                    border.width: root.selected ? 0 : 1
                    border.color: Theme.textMuted
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: root.displayName + ": " + root.text
                    Accessible.checked: root.selected
                    Accessible.onPressAction: root.selectionToggled()
                    TapHandler {
                        onTapped: root.selectionToggled()
                    }
                    IconBox {
                        anchors.centerIn: parent
                        visible: root.selected
                        source: "qrc:/icons/check.svg"
                        color: Theme.textOnAccent
                        size: 14
                    }
                }
            }
            Loader {
                id: systemIconLoader
                active: root.system
                visible: active
                x: Theme.space16 + (40 - width) / 2
                y: replyLine.height + (root.mobile ? Theme.space4 : Theme.space2)
                width: 18
                height: 18
                sourceComponent: IconBox {
                    objectName: "messageSystemIcon"
                    anchors.fill: parent
                    size: 18
                    source: root.kind === "call" ? root.missedCall ? "qrc:/icons/phone-off.svg" : "qrc:/icons/phone.svg"
                          : root.kind === "group_join" ? "qrc:/icons/arrow-right.svg"
                          : root.kind === "group_leave" ? "qrc:/icons/arrow-left.svg"
                          : root.kind === "join" ? "qrc:/icons/user-plus.svg"
                          : root.kind === "kick" ? "qrc:/icons/user-x.svg" : "qrc:/icons/user-minus.svg"
                    color: root.kind === "call" ? root.missedCall ? Theme.textMuted : Theme.green
                         : root.kind === "join" || root.kind === "group_join" ? Theme.green
                         : root.kind === "group_leave" ? Theme.textMuted
                         : root.kind === "kick" ? Theme.red : Theme.textMuted
                }
            }

            Column {
                id: body
                objectName: "messageContent"
                x: root.bubble ? block.sidePadding : Theme.dp(72)
                y: replyLine.height + block.contentPadding
                width: Math.max(0, parent.width - x - (root.bubble ? block.sidePadding : Theme.space16))
                spacing: Theme.space2

                Loader {
                    id: forwardedLoader
                    active: root.forwardedAuthor !== ""
                    visible: active
                    width: parent.width
                    sourceComponent: SelectableLabel {
                        id: forwardedLabel
                        width: forwardedLoader.width
                        activeFocusOnPress: !root.mobile
                        selectionEnabled: !root.selecting
                        objectName: "messageForwardedAuthor"
                        text: root.forwardedAuthor === "" ? "" : qsTr("Forwarded from %1").arg(root.forwardedAuthor)
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        elide: Text.ElideRight
                        onContextMenuRequested: (x, y) => root.openMenuFrom(forwardedLabel, x, y)
                        onPressAndHold: (x, y) => root.holdText(forwardedLabel, x, y)
                        onActivated: if (root.selecting) root.selectionToggled()
                        onSelectionActivated: if (!root.mobile) root.textSelectionRequested(forwardedLabel)
                        onSelectionStarted: root.textSelectionRequested(forwardedLabel)
                    }
                }

                Loader {
                    id: headerLoader
                    objectName: "messageHeader"
                    active: root.showAuthor
                    visible: active
                    width: root.bubble ? Math.min(parent.width, Math.ceil(block.authorWidth)) : parent.width
                    sourceComponent: AuthorHeader {}
                }

                SelectableText {
                    id: bodyText
                    objectName: "messageBody"
                    // Measure only the final visual line, keeping the wrapped body at full width.
                    readonly property rect lastLine: !root.pooled && (!root.mobile || root.bubble) && root.textOnly && !reactionRow.visible && !block.shortClock
                        && width > 0 && text !== "" && contentHeight > 0
                        ? positionToRectangle(length) : Qt.rect(0, 0, 0, 0)
                    readonly property real lastLineRight: {
                        if (root.pooled || lastLine.height <= 0)
                            return width;
                        const right = positionAt(width, lastLine.y + lastLine.height / 2);
                        return Math.max(lastLine.x, positionToRectangle(right).x,
                                        positionToRectangle(Math.min(length, right + 1)).x);
                    }
                    readonly property bool fitsClock: lastLine.height > 0
                        && Math.ceil(lastLineRight) + Theme.space8 + footer.implicitWidth <= width
                    visible: root.html !== "" || root.edited
                    width: Math.max(0, parent.width - (block.shortClock && !reactionRow.visible ? footer.implicitWidth + Theme.space8 : 0))
                    // Switching RichText to PlainText on a recycled editor can show
                    // Qt's serialized HTML. Keep the format fixed for the whole list.
                    textFormat: root.mobile ? TextEdit.AutoText : TextEdit.RichText
                    text: {
                        if (!bodyText.hasLinks) {
                            if (!root.mobile)
                                return bodyText.line;
                            if (root.bubble && !root.edited && !root.html.includes("<") && !root.html.includes("&"))
                                return root.html;
                            return "<span>" + bodyText.line + "</span>";
                        }
                        const markup = root.system ? bodyText.line.replace(/<\/?a\b[^>]*>/g, "")
                            : bodyText.line.replace(/(<a\b[^>]*>)/g, "$1<font color=\"" + Theme.linkText + "\">")
                                           .replace(/<\/a>/g, "</font></a>");
                        // AutoText also needs to recognize entities and tags after a line break.
                        return root.mobile ? "<span>" + markup + "</span>" : markup;
                    }
                    color: root.system ? Theme.textMuted : Theme.textNormal
                    wrapMode: Text.Wrap
                    // Stacked diacritics must not paint over the rows around.
                    clip: true
                    readOnly: true
                    // Android opens its word selector on a focused editor during a hold.
                    // Only the explicit Select text action should focus a message.
                    activeFocusOnPress: !root.mobile
                    selectByMouse: !root.mobile && !root.selecting
                    selectByKeyboard: !root.selecting
                    activeFocusOnTab: false
                    persistentSelection: true
                    selectionColor: Theme.brand
                    selectedTextColor: Theme.textOnAccent
                    font.pixelSize: Math.round(Theme.fontLg * Theme.chatTextScale)
                    onLinkActivated: link => {
                        if (!root.selecting)
                            root.linkRequested(link);
                    }
                    onTextChanged: deselect()
                    Keys.onEscapePressed: deselect()
                    onContextMenuRequested: (x, y) => root.openMenuFrom(bodyText, x, y)
                    onPressAndHold: (x, y) => root.holdText(bodyText, x, y)
                    onSelectionActivated: if (!root.mobile && !root.selecting) root.textSelectionRequested(bodyText)
                    onSelectionStarted: if (root.mobile || !root.selecting) root.textSelectionRequested(bodyText)

                    readonly property string line: root.system ? root.html : root.edited ? root.html + " <font size=\"2\" color=\"" + Theme.textMuted + "\">" + qsTr("(edited)") + "</font>" : root.html
                    readonly property bool hasLinks: bodyText.line.indexOf("<a") >= 0
                    // A system name keeps its text styling. Its anchor copy
                    // supplies the profile hitbox without changing that layout.
                    readonly property string nameLink: root.system && bodyText.hasLinks && nameHover.hovered
                        ? ((nameProbeLoader.item as Text)?.linkAt(nameHover.point.position.x, nameHover.point.position.y) ?? "") : ""

                    HoverHandler {
                        id: nameHover
                        cursorShape: bodyText.hasLinks && (bodyText.linkAt(point.position.x, point.position.y) !== "" || bodyText.nameLink !== "")
                            ? Qt.PointingHandCursor : Qt.IBeamCursor
                    }
                    onTapped: (x, y) => {
                        if (root.selecting) {
                            root.selectionToggled();
                            return;
                        }
                        const probe = nameProbeLoader.item as SystemNameProbe;
                        const link = !bodyText.hasLinks ? "" : probe ? probe.linkAt(x, y) : bodyText.linkAt(x, y);
                        const match = /^user:(\d+)$/.exec(link);
                        if (probe && match)
                            root.memberProfileRequested(Number(match[1]), probe.anchorAt(x, y, link));
                        else if (root.mobile && !link)
                            root.openMenuFrom(bodyText, x, y);
                    }
                    Loader {
                        id: nameProbeLoader
                        active: root.system
                        visible: false
                        width: bodyText.width
                        sourceComponent: SystemNameProbe {}
                    }
                    component SystemNameProbe: Text {
                        id: nameProbe
                        objectName: "messageSystemNameProbe"
                        enabled: false
                        visible: false
                        width: bodyText.width
                        textFormat: Text.StyledText
                        text: root.system ? bodyText.line : ""
                        wrapMode: Text.Wrap
                        font.pixelSize: bodyText.font.pixelSize

                        Item { id: profileAnchor }

                        // Only the tapped name on this visual line anchors the profile.
                        function anchorAt(x: real, y: real, link: string): Item {
                            let left = x;
                            let right = x;
                            while (left >= 1 && nameProbe.linkAt(left - 1, y) === link)
                                --left;
                            while (right < nameProbe.width && nameProbe.linkAt(right, y) === link)
                                ++right;
                            profileAnchor.x = left;
                            profileAnchor.width = right - left;
                            profileAnchor.y = bodyText.positionToRectangle(bodyText.wordPositionAt(x, y)).y;
                            return profileAnchor;
                        }
                    }
                }

                Loader {
                    id: linkedSlot
                    objectName: "messageLinkedGif"
                    enabled: !root.selecting

                    readonly property real offset: block.y + body.y + linkedSlot.y

                    active: root.linked.url !== ""
                    visible: linkedSlot.active
                    sourceComponent: LinkedGif {
                        messages: root.messages
                        linked: root.linked
                        available: !root.pending
                        active: root.mediaActive && linkedSlot.offset + linkedSlot.height > root.viewTop && linkedSlot.offset < root.viewBottom
                        maxWidth: body.width
                    }
                }

                Loader {
                    id: channelSlot
                    objectName: "messageChannelCard"
                    enabled: !root.selecting

                    active: root.channelLink.serverId >= 0
                    visible: channelSlot.active
                    sourceComponent: ChannelCard {
                        directory: root.directory
                        avatarTint: root.avatarTint
                        serverId: root.channelLink.serverId
                        channelId: root.channelLink.channelId
                        spaceRoomId: root.channelLink.roomId ?? 0
                        callChannelId: root.callChannelId
                        maxWidth: body.width
                        onOpenRequested: root.linkRequested(root.text.trim())
                    }
                }

                Loader {
                    id: inviteSlot
                    objectName: "messageInviteCard"
                    enabled: !root.selecting

                    active: root.inviteCode !== ""
                    visible: inviteSlot.active
                    sourceComponent: InviteCard {
                        avatarTint: root.avatarTint
                        directory: root.directory
                        code: root.inviteCode
                        maxWidth: body.width
                        onOpenRequested: root.linkRequested(root.text.trim())
                    }
                }

                Column {
                    id: files
                    objectName: "messageAttachments"
                    enabled: !root.selecting
                    visible: root.attachments.length > 0
                    width: parent.width
                    topPadding: Theme.space4
                    bottomPadding: Theme.space2
                    spacing: 6

                    Repeater {
                        id: attachmentSlots
                        // Counted, not listed: an attachment's progress replaces the
                        // list, and its picture or player must outlive that.
                        model: root.attachments.length

                        delegate: Loader {
                            id: slot

                            objectName: "messageAttachmentSlot" + slot.index

                            required property int index

                            readonly property var attachment: root.attachments[slot.index] ?? root.blank
                            readonly property bool available: !root.pending && root.messages.canFetchAttachments
                            readonly property real offset: block.y + body.y + files.y + slot.y
                            readonly property bool inView: slot.offset + slot.height > root.viewTop && slot.offset < root.viewBottom

                            sourceComponent: {
                                switch (slot.attachment.kind) {
                                case "image":
                                case "gif":
                                    return picture;
                                case "animation":
                                    return animation;
                                case "video":
                                    return video;
                                case "audio":
                                    return audio;
                                case "file":
                                    return file;
                                }
                                return null;
                            }

                            Rectangle {
                                objectName: "messageMediaContextShade"
                                anchors.fill: parent
                                visible: root.contextMediaId >= 0 && root.contextMediaId === slot.attachment.id
                                radius: Theme.radiusControl
                                color: Theme.dropShadow
                                opacity: 0.16
                                z: 1
                            }

                            Component {
                                id: picture
                                ImageAttachment {
                                    messages: root.messages
                                    inView: !root.pooled && slot.inView
                                    retainPaused: !root.mobile && !root.pooled
                                    attachment: slot.attachment
                                    available: slot.available
                                    active: slot.inView && root.mediaActive
                                    mobile: root.mobile
                                    maxWidth: files.width
                                    onOpened: root.imageOpened(slot.index)
                                }
                            }
                            Component {
                                id: animation
                                AnimationAttachment {
                                    messages: root.messages
                                    inView: !root.pooled && slot.inView
                                    retainPaused: root.mobile ? root.windowActive && root.listMoving : !root.pooled
                                    attachment: slot.attachment
                                    available: slot.available
                                    active: slot.inView && root.mediaActive
                                    mobile: root.mobile
                                    maxWidth: files.width
                                    onOpened: root.imageOpened(slot.index)
                                }
                            }
                            Component {
                                id: video
                                VideoAttachment {
                                    messages: root.messages
                                    mobile: root.mobile
                                    player: root.player
                                    attachment: slot.attachment
                                    available: slot.available
                                    inView: !root.pooled && slot.inView
                                    windowActive: root.mediaActive
                                    maxWidth: files.width
                                }
                            }
                            Component {
                                id: audio
                                AudioAttachment {
                                    messages: root.messages
                                    player: root.player
                                    attachment: slot.attachment
                                    available: slot.available
                                    inView: !root.pooled && slot.inView
                                    maxWidth: files.width
                                }
                            }
                            Component {
                                id: file
                                FileAttachment {
                                    messages: root.messages
                                    attachment: slot.attachment
                                    enabled: slot.available
                                    maxWidth: files.width
                                }
                            }
                        }
                    }
                }

                Flow {
                    id: reactionRow
                    objectName: "messageReactions"
                    readonly property Item lastChip: chips.count ? chips.itemAt(chips.count - 1) : null
                    readonly property bool fitsClock: lastChip !== null
                        && lastChip.x + lastChip.width + Theme.space8 + footer.implicitWidth <= width
                    enabled: !root.selecting
                    visible: root.reactions.length > 0 && root.kind !== "call"
                    width: parent.width
                    topPadding: Theme.space2
                    bottomPadding: root.mobile && !root.bubble ? Theme.space2 : 0
                    spacing: Theme.space4

                    Repeater {
                        id: chips
                        model: root.reactions

                        delegate: AbstractButton {
                            id: chip

                            required property var modelData

                            objectName: "reactionChip"
                            implicitWidth: chip.implicitContentWidth + chip.leftPadding + chip.rightPadding
                            height: 26
                            leftPadding: Theme.space8
                            rightPadding: Theme.space8
                            hoverEnabled: true
                            Accessible.name: qsTr("%1, %2").arg(chip.modelData.emoji).arg(chip.modelData.count)
                            onClicked: root.messages.react(root.id, chip.modelData.emoji, !chip.modelData.mine)
                            onPressAndHold: {
                                if (root.mobile && !touchHold.pressed)
                                    root.openMenuFrom(chip, chip.width / 2, chip.height / 2);
                            }

                            background: Rectangle {
                                objectName: "reactionChipFrame"
                                radius: Theme.cornerRadius(Theme.radiusControl)
                                color: Theme.classicChrome
                                    ? (chip.modelData.mine ? Theme.bgSelected : chip.hovered ? Theme.neutralHover : Theme.neutral)
                                    : (chip.modelData.mine ? Theme.brandSoft : chip.hovered ? Theme.bgHover : Theme.bgCard)
                                border {
                                    width: Theme.classicChrome ? 0 : 1
                                    color: chip.modelData.mine ? Theme.brand : chip.hovered ? Theme.popupBorder : "transparent"
                                }

                                ClassicBevel {
                                    anchors.fill: parent
                                    visible: Theme.classicChrome
                                    raised: !chip.down && !chip.modelData.mine
                                    singleLine: true
                                }
                            }
                            contentItem: Row {
                                spacing: Theme.space4
                                transform: Translate {
                                    x: Theme.classicChrome && (chip.down || chip.modelData.mine) ? 1 : 0
                                    y: Theme.classicChrome && (chip.down || chip.modelData.mine) ? 1 : 0
                                }

                                Image {
                                    objectName: "reactionChipImage"
                                    visible: chip.modelData.graphic !== ""
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 16
                                    height: 16
                                    sourceSize: Qt.size(32, 32)
                                    asynchronous: true
                                    source: chip.modelData.graphic
                                }
                                Text {
                                    visible: chip.modelData.graphic === ""
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: chip.modelData.emoji
                                    textFormat: Text.PlainText
                                    font.pixelSize: Theme.fontBody
                                }
                                Text {
                                    objectName: "reactionChipCount"
                                    textFormat: Text.PlainText
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: chip.modelData.count
                                    color: chip.modelData.mine ? Theme.textStrong : Theme.textMuted
                                    font {
                                        pixelSize: Theme.fontCaption
                                        weight: Font.DemiBold
                                    }
                                }
                            }

                            Loader {
                                active: !root.mobile && chip.hovered
                                sourceComponent: ToolTip {
                                    objectName: "reactionChipTip"
                                    parent: chip
                                    delay: 300
                                    visible: true
                                    // Names are their owners' text: shown, never obeyed.
                                    contentItem: Text {
                                        text: qsTr("%1 reacted with %2").arg(chip.modelData.who).arg(chip.modelData.emoji)
                                        textFormat: Text.PlainText
                                        color: Theme.textStrong
                                        font.pixelSize: Theme.fontBody
                                    }
                                }
                            }
                        }
                    }

                }
            }

            RowLayout {
                id: footer
                objectName: "messageFooter"
                readonly property int rightInset: root.mobile ? 0 : Theme.space8
                x: root.compactFooter ? block.width - (root.bubble ? block.sidePadding : Theme.space16) - width : body.x
                y: !root.compactFooter ? body.y + (body.height > 0 ? body.height + body.spacing : 0)
                    : reactionRow.visible && reactionRow.lastChip
                    ? body.y + reactionRow.y + reactionRow.lastChip.y + (reactionRow.lastChip.height - height) / 2
                    : body.y + Math.max(0, body.height - height)
                width: root.compactFooter ? Math.min(implicitWidth, body.width) : body.width
                spacing: Theme.space8
                Item { Layout.fillWidth: true; Layout.minimumWidth: 0 }
                Loader {
                    id: threadButtonLoader
                    active: root.canThread && root.threadReplyCount > 0
                    visible: active
                    sourceComponent: AbstractButton {
                        id: threadButton
                        objectName: "messageThreadButton"
                        enabled: !root.selecting
                        implicitWidth: threadContent.implicitWidth + Theme.space8
                        implicitHeight: Theme.dp(20)
                        Accessible.name: qsTr("Open thread with %n replies", "", root.threadReplyCount)
                        onClicked: root.threadRequested()
                        background: Rectangle {
                            radius: Theme.radiusSmall
                            color: threadButton.hovered ? Theme.bgHover : "transparent"
                        }
                        contentItem: RowLayout {
                            id: threadContent
                            spacing: Theme.space4
                            IconBox {
                                source: "qrc:/icons/reply.svg"
                                color: root.threadUnread ? Theme.brand : Theme.textMuted
                                size: 14
                            }
                            Text {
                                objectName: "messageThreadCount"
                                textFormat: Text.PlainText
                                text: root.threadReplyCount
                                color: root.threadUnread ? Theme.brand : Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                    }
                }
                Text {
                    id: timeText
                    objectName: "messageTime"
                    text: root.clockTime
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    elide: Text.ElideRight
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: Math.max(0, footer.width - (deliveryStatus.visible ? deliveryStatus.implicitWidth + footer.spacing + footer.rightInset : footer.rightInset))
                    Layout.rightMargin: deliveryStatus.visible ? 0 : footer.rightInset
                    HoverHandler { id: timeHover }
                    Loader {
                        active: timeHover.hovered
                        sourceComponent: PlainToolTip {
                            objectName: "messageTimeTooltip"
                            parent: timeText
                            visible: true
                            x: root.mobile ? (timeText.width - width) / 2 : timeText.width - width
                            text: root.time
                        }
                    }
                }
                IconBox {
                    id: deliveryStatus
                    objectName: "messageDeliveryStatus"
                    visible: root.mine && !root.system
                    Layout.rightMargin: footer.rightInset
                    size: 14
                    source: root.sendState === "sending" ? "qrc:/icons/clock.svg"
                        : root.sendState === "read" ? "qrc:/icons/check-check.svg" : "qrc:/icons/check.svg"
                    color: root.sendState === "read" ? Theme.brand : Theme.textMuted
                    HoverHandler { id: deliveryHover }
                    ToolTip.visible: deliveryHover.hovered
                    ToolTip.text: root.sendState === "read" ? qsTr("Read")
                        : root.sendState === "unread" ? qsTr("Not read")
                        : root.sendState === "sending" ? qsTr("Sending") : qsTr("Sent")
                    Accessible.name: ToolTip.text
                }
            }

        }
    }

    function textPositionAt(x: real, y: real): int {
        if (!bodyText.visible || !bodyText.length)
            return -1;
        const point = bodyText.mapFromItem(root, x, y);
        return bodyText.contains(point) ? bodyText.wordPositionAt(point.x, point.y) : -1;
    }

    function selectWord(position: int) {
        if (!bodyText.visible || position < 0 || position >= bodyText.length)
            return;
        bodyText.forceActiveFocus(Qt.OtherFocusReason);
        bodyText.selectWord(position);
    }

    function holdAt(x: real, y: real) {
        if (!root.mobile || root.reactionAt(x, y) !== "") {
            root.menuRequested(x, y);
            return;
        }
        if (root.selected) {
            const position = root.textPositionAt(x, y);
            if (position >= 0) {
                root.selectWord(position);
                return;
            }
        }
        root.selectionToggled();
    }

    function reactionAt(x: real, y: real): string {
        if (!reactionRow.visible || root.selecting)
            return "";
        const point = reactionRow.mapFromItem(root, x, y);
        const chip = reactionRow.childAt(point.x, point.y);
        if (chip) {
            for (let i = 0; i < chips.count; ++i) {
                if (chips.itemAt(i) === chip)
                    return root.reactions[i].emoji;
            }
        }
        return "";
    }

    function mediaAt(x: real, y: real): real {
        let single = -1;
        let count = 0;
        for (let index = 0; index < attachmentSlots.count; ++index) {
            const slot = attachmentSlots.itemAt(index) as Loader;
            const attachment = root.attachments[index] ?? root.blank;
            if (!slot || !slot.item || attachment.id < 0 || attachment.kind === "file")
                continue;
            const point = slot.mapFromItem(root, x, y);
            if (slot.contains(point))
                return attachment.id;
            single = attachment.id;
            ++count;
        }
        return count === 1 ? single : -1;
    }

    function clearTextSelection() {
        if (bodyText)
            bodyText.deselect();
        const header = headerLoader.item as AuthorHeader;
        if (header)
            header.deselect();
        const forwarded = forwardedLoader.item as SelectableLabel;
        if (forwarded)
            forwarded.deselect();
    }

    // TextInput and TextEdit can take the touch before the block sees it.
    function holdText(item: Item, x: real, y: real) {
        if (root.mobile && !touchHold.pressed) {
            const point = item.mapToItem(root, x, y);
            root.holdAt(point.x, point.y);
        }
    }

    function openMenuFrom(item: Item, x: real, y: real) {
        const point = item.mapToItem(root, x, y);
        root.menuRequested(point.x, point.y);
    }

    function flash() {
        flashing.restart();
    }
}
