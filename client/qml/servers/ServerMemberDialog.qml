pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Popup {
    id: root
    enter: SurfaceEnterTransition {}
    exit: SurfaceExitTransition {}

    required property App.Directory directory
    required property App.Messages messages
    required property App.AvatarTint avatarTint
    property int userId: -1
    property int kickServerId: -1
    property int pendingKickUserId: -1
    property int pendingMessageUserId: -1
    property var member: ({})
    property Item anchorItem: null
    property int pressedUserId: -1
    property bool overlayPressed: false
    property int pressRevision: 0
    property real openedHeight: 320
    property int sizingFrames: 0
    property bool rolesExpanded: false
    property bool blocked: false
    property bool canInviteToCall: false
    property bool invitingToSpaceRoom: false
    readonly property bool canMessage: root.member.id !== undefined && !root.member.isYou
    readonly property bool rolesSupported: root.member.rolesSupported === undefined ? root.directory.selectedServerOwnerId > 0 : !!root.member.rolesSupported
    readonly property color nameColor: root.member.roleColor || Theme.textStrong
    readonly property var nameDecoration: Theme.displayNameDecoration(root.member.displayNameStyle || "",
        root.member.displayNameFont || "", root.member.displayNameColor || "")
    readonly property string statusLabel: root.member.status === "online" ? qsTr("Online") : root.member.status === "dnd" ? qsTr("Do not disturb") : root.member.status === "invisible" ? qsTr("Invisible") : root.member.status === "offline" ? qsTr("Offline") : qsTr("Status unavailable")
    readonly property var activity: root.member.activity || ({})
    readonly property bool available: root.member.status === "online" || root.member.status === "dnd" || root.member.status === "unknown"
    readonly property bool inVoice: root.available && !!root.member.inVoice
    readonly property var availableRoles: root.directory.canManageSelectedRoles ? (root.member.assignableRoles || []).filter(role => !role.assigned && role.canAssign) : []
    readonly property bool canKick: !!root.member.canKick && !root.member.isYou && !root.member.isOwner

    signal joinRequested(int channelId)
    signal messageRequested(int userId)
    signal inviteToCallRequested(int userId)

    objectName: "serverMemberDialog"
    parent: Overlay.overlay
    width: Math.min(308, parent ? parent.width - Theme.space32 : 308)
    height: Math.min(root.openedHeight > 0 ? root.openedHeight : Math.min(560, Math.ceil(profileContent.implicitHeight)), parent ? parent.height - Theme.space32 : 560)
    padding: 0
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    // Remember the profile before an outside press closes it, until that click finishes.
    Overlay.onPressed: {
        ++root.pressRevision;
        root.pressedUserId = root.visible ? root.userId : -1;
        root.overlayPressed = true;
    }
    Overlay.onReleased: root.deferClearPressedUser()
    onWidthChanged: {
        if (visible)
            positionCard();
    }
    onHeightChanged: {
        if (visible)
            positionCard();
    }
    onAboutToShow: {
        positionCard();
    }
    onClosed: {
        const kickUserId = root.pendingKickUserId;
        const messageUserId = root.pendingMessageUserId;
        root.pendingKickUserId = -1;
        root.pendingMessageUserId = -1;
        root.sizingFrames = 0;
        profileName.deselect();
        profileName.focus = false;
        profileUsername.deselect();
        rolePicker.close();
        kickConfirmation.close();
        root.anchorItem = null;
        if (messageUserId >= 0)
            root.messageRequested(messageUserId);
        else if (kickUserId >= 0 && root.kickServerId === root.directory.selectedServerId)
            root.confirmKick(kickUserId);
    }
    onMemberChanged: {
        root.syncRoleChips();
        root.syncBlocked();
    }

    ListModel {
        id: memberRoles
    }
    FontMetrics {
        id: roleCountMetrics
        font.pixelSize: Theme.fontCaption
    }
    Timer {
        id: pressedUserClear
        property int revision: 0
        // Qt's QML type metadata exposes the public QStyleHints API as QObject.
        // qmllint disable missing-property
        interval: Qt.styleHints.mouseDoubleClickInterval + Theme.animFast
        // qmllint enable missing-property
        onTriggered: {
            if (pressedUserClear.revision === root.pressRevision)
                root.clearPressedUser()
        }
    }

    Item {
        parent: root.parent && root.parent.Window.window ? root.parent.Window.window.contentItem : null
        anchors.fill: parent
        z: root.parent ? root.parent.z + 1 : 1
        PointHandler {
            acceptedButtons: Qt.LeftButton
            onActiveChanged: {
                if (active) {
                    ++root.pressRevision;
                    if (!root.overlayPressed)
                        root.clearPressedUser();
                }
                root.overlayPressed = false;
                if (!active)
                    root.deferClearPressedUser();
            }
        }
    }

    background: Rectangle {
        objectName: "memberProfileBackground"
        color: Theme.bgFloating
        radius: Theme.cornerRadius(Theme.radiusSurface)
        border {
            width: Theme.classicChrome && memberProfileFrameOrnament.frameVisible ? 0 : Theme.popupOutlineWidth
            color: Theme.popupBorder
        }
    }

    ProfileOrnament {
        id: memberProfileFrameOrnament
        objectName: "memberProfileFrameOrnament"
        parent: profileScroll
        anchors.fill: parent
        z: 2
        frame: Theme.decorationById(Theme.profileFrameDefinitions, root.member.profileFrame || "")
    }

    contentItem: ScrollView {
        id: profileScroll
        objectName: "memberProfileScroll"
        clip: true
        contentWidth: availableWidth
        rightPadding: profileBar.reservesSpace ? profileBar.width + Theme.space8 : 0
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: DiscordScrollBar {
            id: profileBar
            parent: profileScroll
            x: profileScroll.width - width
            y: profileScroll.topPadding
            height: profileScroll.availableHeight
        }

        ColumnLayout {
            id: profileContent
            objectName: "memberProfileContent"
            width: profileScroll.availableWidth
            spacing: 0
            onImplicitHeightChanged: {
                if (root.visible && root.sizingFrames === 0)
                    root.openedHeight = Math.max(root.openedHeight, Math.min(560, Math.ceil(implicitHeight)));
            }

            Rectangle {
                id: memberProfileBanner
                objectName: "memberProfileBanner"
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.space32 * 3 + Theme.space8
                color: Theme.neutral
                radius: Theme.cornerRadius(Theme.radiusSurface)
                bottomLeftRadius: 0
                bottomRightRadius: 0

                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius
                    bottomLeftRadius: 0
                    bottomRightRadius: 0
                    color: !Theme.simpleAppearance && root.member.appearanceAccent
                        ? root.member.appearanceAccent : root.member.roleColor || Theme.brand
                    opacity: !Theme.simpleAppearance && root.member.appearanceAccent ? 0.55 : 0.2
                }
                RoundedClip {
                    width: parent.width
                    height: parent.height + radius
                    radius: Theme.cornerRadius(Theme.radiusSurface)
                    visible: bannerImage.source.toString() !== ""
                    Image {
                        id: bannerImage
                        objectName: "memberProfileBannerImage"
                        width: parent.width
                        height: memberProfileBanner.height
                        readonly property string imageUrl: Theme.simpleAppearance ? "" : root.member.profileBannerUrl || ""
                        source: imageUrl === "" ? "" : (root.avatarTint.images
                            ? root.avatarTint.images.source(imageUrl, String(root.avatarTint.images.epoch)) : imageUrl)
                        fillMode: Image.PreserveAspectCrop
                        clip: true
                        asynchronous: true
                    }
                }
                ProfileOrnament {
                    objectName: "memberProfileEffectOrnament"
                    anchors.fill: parent
                    effect: Theme.decorationById(Theme.profileEffectDefinitions, root.member.profileEffect || "")
                    motionActive: root.opened
                }
                IconButton {
                    objectName: "closeMemberProfileButton"
                    anchors {
                        top: parent.top
                        right: parent.right
                        margins: Theme.space12
                    }
                    icon.source: "qrc:/icons/x.svg"
                    restColor: Theme.bgFloating
                    surfaceRadius: width / 2
                    Accessible.name: qsTr("Close profile")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Close profile")
                    onClicked: root.close()
                }
                Rectangle {
                    objectName: "memberProfileAvatarFrame"
                    anchors {
                        left: parent.left
                        bottom: parent.bottom
                        leftMargin: Theme.space16
                        bottomMargin: -Theme.space32
                    }
                    width: Theme.space32 * 2 + Theme.space24
                    height: width
                    radius: Theme.cornerRadius(width / 2)
                    color: Theme.bgFloating
                    AvatarBox {
                        id: profileAvatar
                        objectName: "memberProfileAvatar"
                        anchors.centerIn: parent
                        avatarTint: root.avatarTint
                        displayName: root.member.displayName || ""
                        avatarUrl: root.member.avatarUrl || ""
                        animating: root.visible && !avatarView.visible
                        decoration: root.member.avatarFrame || ""
                        status: root.member.status || "unknown"
                        statusBackground: Theme.bgFloating
                        size: Theme.space32 * 2 + Theme.space16
                        statusIndicatorSize: Theme.space16
                        statusIndicatorInset: Theme.space4

                        MouseArea {
                            anchors.fill: parent
                            enabled: profileAvatar.pictureUrl !== ""
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                avatarView.attachment = avatarView.avatar(profileAvatar);
                                avatarView.open();
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: Theme.space16
                Layout.topMargin: Theme.space32 + Theme.space12
                spacing: Theme.space12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space4
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8
                        Item {
                            Layout.fillWidth: true
                            implicitHeight: profileName.implicitHeight
                            DisplayNameText {
                                id: styledName
                                anchors.fill: parent
                                visible: currentDecoration !== null && !profileName.activeFocus
                                Accessible.ignored: true
                                text: profileName.text
                                decoration: root.nameDecoration
                                baseColor: root.nameColor
                                surfaceColor: Theme.bgFloating
                                font { pixelSize: Theme.fontTitle; weight: Font.Bold }
                                wrapMode: Text.Wrap
                            }
                            TextEdit {
                                id: profileName
                                objectName: "memberProfileName"
                                anchors.fill: parent
                                readOnly: true
                                selectByMouse: !Platform.isMobile
                                selectByKeyboard: true
                                activeFocusOnTab: false
                                selectionColor: Theme.brand
                                selectedTextColor: Theme.textOnAccent
                                text: root.member.displayName || ""
                                textFormat: Text.PlainText
                                color: styledName.visible ? "transparent" : styledName.primaryColor
                                font: styledName.font
                                wrapMode: Text.Wrap
                                onTextChanged: {
                                    deselect();
                                    focus = false;
                                }
                            }
                        }
                        ServerTagBadge {
                            objectName: "memberProfileServerTag"
                            visible: (root.member.serverTag || "") !== ""
                            tagText: root.member.serverTag || ""
                            icon: root.member.serverTagIcon || "shield"
                            tagColor: root.member.serverTagColor || Theme.brand
                            serverName: root.member.serverTagServerName || ""
                        }
                    }
                    SelectableLabel {
                        id: profileUsername
                        objectName: "memberProfileUsername"
                        selectionKey: String(root.userId)
                        visible: text !== "" && text !== root.member.displayName
                        text: root.member.username || ""
                        textFormat: Text.PlainText
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        objectName: "memberProfilePronouns"
                        visible: text !== ""
                        text: root.member.pronouns || ""
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8
                        Text {
                            objectName: "memberProfileStatus"
                            textFormat: Text.PlainText
                            text: root.statusLabel
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                        }
                        Text {
                            objectName: "memberProfileOwner"
                            visible: !!root.member.isOwner
                            text: qsTr("Server owner")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                    }
                }

                SelectableText {
                    objectName: "memberProfileBio"
                    visible: text !== ""
                    text: root.member.bio || ""
                    textFormat: TextEdit.PlainText
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontBody
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    Layout.fillWidth: true
                }

                Rectangle {
                    objectName: "memberProfileVoiceCard"
                    visible: root.inVoice || (root.available && (!!root.activity.streaming || !!root.activity.watching))
                    Layout.fillWidth: true
                    implicitHeight: voiceContent.implicitHeight + Theme.space24
                    color: Theme.bgSelected
                    radius: Theme.cornerRadius(Theme.radiusSurface)

                    ColumnLayout {
                        id: voiceContent
                        objectName: "memberProfileVoiceContent"
                        anchors {
                            left: parent.left
                            right: parent.right
                            top: parent.top
                            margins: Theme.space12
                        }
                        spacing: Theme.space12
                        Text {
                            objectName: "memberProfileVoiceHeading"
                            text: root.inVoice ? qsTr("In voice chat") : qsTr("Activity")
                            color: Theme.textNormal
                            font {
                                pixelSize: Theme.fontBody
                                weight: Font.DemiBold
                            }
                        }
                        RowLayout {
                            objectName: "memberProfileVoiceRow"
                            visible: root.inVoice
                            Layout.fillWidth: true
                            spacing: Theme.space8
                            IconBox {
                                source: "qrc:/icons/volume.svg"
                                size: Theme.fontTitle
                                color: Theme.green
                            }
                            Text {
                                objectName: "memberProfileVoiceChannel"
                                text: root.member.channelName || qsTr("In voice chat")
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                font {
                                    pixelSize: Theme.fontMd
                                    weight: Font.DemiBold
                                }
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        RowLayout {
                            objectName: "memberProfileStreamingRow"
                            visible: root.available && !!root.activity.streaming
                            Layout.fillWidth: true
                            spacing: Theme.space8
                            IconBox {
                                source: "qrc:/icons/monitor.svg"
                                size: Theme.fontTitle
                                color: Theme.green
                            }
                            Text {
                                objectName: "memberProfileStreamingLabel"
                                text: qsTr("Streaming")
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                                Layout.fillWidth: true
                            }
                        }
                        RowLayout {
                            objectName: "memberProfileWatchingRow"
                            visible: root.available && !!root.activity.watching
                            Layout.fillWidth: true
                            spacing: Theme.space8
                            IconBox {
                                source: "qrc:/icons/eye.svg"
                                size: Theme.fontTitle
                                color: Theme.textMuted
                            }
                            Text {
                                objectName: "memberProfileWatchingLabel"
                                text: qsTr("Watching a stream")
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                                Layout.fillWidth: true
                            }
                        }
                        DiscordButton {
                            objectName: "joinMemberVoiceButton"
                            visible: root.inVoice && root.member.channelId > 0 && !root.member.isYou && !root.member.inCurrentCall
                            enabled: visible && root.directory.canConnectChannel(root.member.channelId)
                            text: qsTr("Join voice channel")
                            variant: "neutral"
                            compact: true
                            Layout.fillWidth: true
                            onClicked: {
                                const channelId = root.member.channelId;
                                root.close();
                                root.joinRequested(channelId);
                            }
                        }
                    }
                }

                ColumnLayout {
                    objectName: "memberProfileRoles"
                    visible: root.rolesSupported
                    Layout.fillWidth: true
                    spacing: Theme.space8
                    Text {
                        text: qsTr("Roles")
                        color: Theme.textMuted
                        font {
                            pixelSize: Theme.fontCaption
                            weight: Font.DemiBold
                        }
                    }
                    Flow {
                        id: roleChips
                        objectName: "memberRoleChips"
                        Layout.fillWidth: true
                        spacing: Theme.space4
                        property int layoutRevision: 0
                        readonly property int collapsedCount: root.rolesForTwoRows(layoutRevision)
                        readonly property int hiddenCount: memberRoles.count - collapsedCount
                        Repeater {
                            id: roleBadges
                            model: memberRoles
                            onItemAdded: ++roleChips.layoutRevision
                            onItemRemoved: ++roleChips.layoutRevision
                            delegate: Rectangle {
                                id: badge
                                required property int index
                                required property int roleId
                                required property string roleName
                                required property string roleColor
                                objectName: "memberRoleChip_" + badge.roleId
                                visible: root.rolesExpanded || badge.index < roleChips.collapsedCount
                                height: Theme.space24
                                width: Math.min(roleChips.width, Math.ceil(roleLabel.implicitWidth) + Theme.space32
                                                + (root.canChangeRole(badge.roleId) ? Theme.space24 : 0))
                                radius: Theme.cornerRadius(height / 2)
                                color: Theme.bgCard
                                border {
                                    width: 1
                                    color: Theme.popupBorder
                                }
                                RowLayout {
                                    id: chipRow
                                    anchors {
                                        fill: parent
                                        leftMargin: Theme.space8
                                        rightMargin: Theme.space8
                                    }
                                    spacing: Theme.space4
                                    Rectangle {
                                        objectName: "memberRoleDot_" + badge.roleId
                                        Layout.minimumWidth: Theme.space8 + Theme.space2
                                        Layout.preferredWidth: Theme.space8 + Theme.space2
                                        Layout.maximumWidth: Theme.space8 + Theme.space2
                                        Layout.preferredHeight: Theme.space8 + Theme.space2
                                        radius: Theme.cornerRadius(width / 2)
                                        color: badge.roleColor || Theme.textMuted
                                    }
                                    Text {
                                        id: roleLabel
                                        objectName: "memberRoleLabel_" + badge.roleId
                                        text: badge.roleName
                                        textFormat: Text.PlainText
                                        color: Theme.textNormal
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        Layout.preferredWidth: Math.ceil(implicitWidth)
                                    }
                                    IconButton {
                                        id: removeRole
                                        objectName: "removeMemberRole_" + badge.roleId
                                        visible: root.canChangeRole(badge.roleId)
                                        enabled: visible && !root.directory.roleSaving
                                        icon.source: "qrc:/icons/x.svg"
                                        iconSize: Theme.fontCaption
                                        implicitWidth: Theme.space16 + Theme.space4
                                        implicitHeight: Theme.space16 + Theme.space4
                                        Layout.minimumWidth: implicitWidth
                                        Layout.preferredWidth: implicitWidth
                                        Layout.maximumWidth: implicitWidth
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("Remove role")
                                        Accessible.name: ToolTip.text
                                        onClicked: {
                                            if (removeRole.enabled && root.canChangeRole(badge.roleId) && !root.directory.roleSaving)
                                                root.directory.setMemberRole(root.userId, badge.roleId, false);
                                        }
                                    }
                                }
                            }
                        }
                        DiscordButton {
                            id: expandRoles
                            objectName: "expandMemberRolesButton"
                            visible: !root.rolesExpanded && roleChips.hiddenCount > 0
                            text: "+" + roleChips.hiddenCount
                            variant: "neutral"
                            compact: true
                            padding: 0
                            leftPadding: Theme.space8
                            rightPadding: Theme.space8
                            implicitWidth: root.roleCountButtonWidth(roleChips.hiddenCount)
                            implicitHeight: Theme.space24
                            font.pixelSize: Theme.fontCaption
                            font.weight: Font.Normal
                            textColor: Theme.textNormal
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("View all roles")
                            Accessible.name: ToolTip.text
                            onClicked: root.toggleRoles()
                        }
                        IconButton {
                            objectName: "collapseMemberRolesButton"
                            visible: root.rolesExpanded && roleChips.hiddenCount > 0
                            implicitWidth: Theme.space24
                            implicitHeight: Theme.space24
                            restColor: Theme.bgCard
                            surfaceRadius: Theme.radiusControl
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Show fewer roles")
                            Accessible.name: ToolTip.text
                            onClicked: root.toggleRoles()
                            contentItem: Item {
                                IconBox {
                                    anchors.centerIn: parent
                                    source: "qrc:/icons/chevron-down.svg"
                                    size: Theme.fontMd
                                    rotation: 90
                                }
                            }
                        }
                        IconButton {
                            objectName: "addMemberRoleButton"
                            visible: root.availableRoles.length > 0
                            enabled: !root.directory.roleSaving
                            icon.source: "qrc:/icons/plus.svg"
                            iconSize: Theme.fontMd
                            implicitWidth: Theme.space24
                            implicitHeight: Theme.space24
                            restColor: Theme.bgCard
                            surfaceRadius: width / 2
                            Accessible.name: qsTr("Add a role")
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Add a role")
                            onClicked: {
                                roleSearch.text = "";
                                rolePicker.open();
                            }
                        }
                    }
                    Text {
                        objectName: "memberProfileNoRoles"
                        visible: (root.member.roles || []).length === 0
                        text: qsTr("No custom roles")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                }
                Text {
                    id: roleErrorText
                    objectName: "memberProfileRoleError"
                    textFormat: Text.PlainText
                    text: root.directory.roleError
                    visible: text !== ""
                    color: Theme.danger
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.maximumHeight: Theme.headerHeight
                    clip: true
                    HoverHandler {
                        id: roleErrorHover
                    }
                    Loader {
                        active: roleErrorText.text !== "" && roleErrorHover.hovered
                        sourceComponent: PlainToolTip {
                            objectName: "memberProfileRoleErrorTooltip"
                            parent: roleErrorText
                            visible: true
                            text: roleErrorText.text
                        }
                    }
                }
                RowLayout {
                    visible: root.canMessage
                    spacing: Theme.space8
                    Layout.fillWidth: true

                    DiscordButton {
                        objectName: "messageMemberButton"
                        text: qsTr("Message")
                        compact: true
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        onClicked: {
                            // Opening a direct chat removes the member row anchoring this popup.
                            root.pendingMessageUserId = root.userId;
                            root.close();
                        }
                    }
                    DiscordButton {
                        objectName: "blockMemberButton"
                        text: root.blocked ? qsTr("Unblock") : qsTr("Block")
                        variant: root.blocked ? "neutral" : "danger"
                        compact: true
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        onClicked: root.blocked ? root.messages.unblock(root.userId) : root.messages.block(root.userId)
                    }
                }
                DiscordButton {
                    objectName: "inviteMemberToCallButton"
                    visible: root.canMessage && root.canInviteToCall && !root.member.inCurrentCall && !root.blocked
                    text: root.invitingToSpaceRoom ? qsTr("Invite to Space room") : qsTr("Invite to voice channel")
                    variant: "neutral"
                    compact: true
                    Layout.fillWidth: true
                    onClicked: {
                        root.inviteToCallRequested(root.userId);
                        root.close();
                    }
                }
                DiscordButton {
                    objectName: "kickMemberButton"
                    visible: root.canKick
                    enabled: visible && !root.directory.memberKicking && !root.directory.roleSaving
                    text: root.directory.memberKicking ? qsTr("Kicking...") : qsTr("Kick from server")
                    variant: "danger"
                    compact: true
                    Layout.fillWidth: true
                    onClicked: {
                        if (enabled) {
                            root.kickServerId = root.directory.selectedServerId;
                            kickConfirmation.open();
                        }
                    }
                }
                Text {
                    objectName: "memberProfileKickError"
                    text: root.directory.kickError
                    textFormat: Text.PlainText
                    visible: text !== ""
                    color: Theme.danger
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
        }
    }

    Popup {
        id: rolePicker
        objectName: "memberRolePicker"
        enter: SurfaceEnterTransition {}
        exit: SurfaceExitTransition {}
        parent: root.contentItem
        x: Theme.space16
        y: Math.max(Theme.space16, root.availableHeight - height - Theme.space16)
        width: root.availableWidth - Theme.space16 * 2
        height: Math.min(rolePickerContent.implicitHeight + Theme.space24, 280, root.availableHeight - Theme.space32)
        padding: Theme.space12
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: roleSearch.forceActiveFocus()
        background: Rectangle {
            color: Theme.bgSecondary
            radius: Theme.radiusControl
            border {
                width: Theme.popupOutlineWidth
                color: Theme.popupBorder
            }
        }
        contentItem: ColumnLayout {
            id: rolePickerContent
            spacing: Theme.space8
            DiscordTextField {
                id: roleSearch
                objectName: "memberRoleSearchField"
                placeholderText: qsTr("Find a role")
                Layout.fillWidth: true
            }
            ListView {
                id: availableRolesList
                objectName: "memberRolePickerList"
                model: root.availableRoles.filter(role => role.name.toLowerCase().includes(roleSearch.text.toLowerCase()))
                clip: true
                boundsBehavior: Flickable.DragAndOvershootBounds
                implicitHeight: contentHeight
                Layout.fillWidth: true
                Layout.fillHeight: true
                ScrollBar.vertical: DiscordScrollBar {
                    id: rolePickerBar
                }
                delegate: Item {
                    id: roleChoice
                    required property var modelData
                    width: availableRolesList.width
                    height: Theme.controlHeightCompact
                    DiscordButton {
                        id: assignRoleButton
                        objectName: "assignMemberRole_" + roleChoice.modelData.id
                        anchors {
                            left: parent.left
                            right: parent.right
                            rightMargin: rolePickerBar.reservesSpace ? rolePickerBar.width + Theme.space8 : 0
                        }
                        height: Theme.controlHeightCompact
                        text: roleChoice.modelData.name
                        textColor: roleChoice.modelData.color || Theme.textNormal
                        variant: "neutral"
                        compact: true
                        enabled: root.canAssignRole(roleChoice.modelData.id) && !root.directory.roleSaving
                        contentItem: Text {
                            text: assignRoleButton.text
                            textFormat: Text.PlainText
                            font: assignRoleButton.font
                            color: assignRoleButton.enabled ? assignRoleButton.textColor : Theme.textFaint
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        onClicked: {
                            if (!assignRoleButton.enabled || !root.canAssignRole(roleChoice.modelData.id) || root.directory.roleSaving)
                                return;
                            root.directory.setMemberRole(root.userId, roleChoice.modelData.id, true);
                            rolePicker.close();
                        }
                    }
                }
            }
            Text {
                visible: availableRolesList.count === 0
                text: qsTr("No roles found")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                Layout.fillWidth: true
            }
        }
    }

    DiscordDialog {
        id: kickConfirmation
        parent: root.parent
        objectName: "kickMemberConfirmation"
        title: qsTr("Kick member")
        preferredWidth: 420
        acceptText: qsTr("Kick")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmKickMemberButton"
        acceptEnabled: root.canKick && root.kickServerId === root.directory.selectedServerId && !root.directory.memberKicking && !root.directory.roleSaving
        onAccepted: {
            if (acceptEnabled)
                root.directory.kickMember(root.userId);
        }
        Text {
            objectName: "kickMemberConfirmationText"
            width: parent.width
            text: qsTr("Kick %1 from this server? They can join again with an invitation.").arg(root.member.displayName || "")
            textFormat: Text.PlainText
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }

    Connections {
        // Opening attaches the popup to its window. Keep the first layouts live,
        // then hold the measured height while roles change.
        target: root.parent ? root.parent.Window.window : null
        enabled: root.sizingFrames > 0
        function onFrameSwapped() {
            if (!root.visible || root.sizingFrames === 0)
                return;
            if (root.sizingFrames > 1) {
                --root.sizingFrames;
                root.parent.Window.window.update();
                return;
            }
            root.openedHeight = Math.min(560, Math.ceil(profileContent.implicitHeight));
            root.positionCard();
            root.sizingFrames = 0;
        }
    }

    Connections {
        target: root.messages
        function onBlocksChanged() {
            root.syncBlocked();
        }
    }

    Connections {
        target: root.directory
        function onRolesChanged() {
            root.refresh();
        }
        function onMembersChanged() {
            root.refresh();
        }
        function onServerMembersChanged() {
            root.refresh();
        }
        function onSelectionChanged() {
            root.pendingKickUserId = -1;
            root.pendingMessageUserId = -1;
            root.close();
            kickConfirmation.close();
        }
    }

    function syncBlocked() {
        root.blocked = root.canMessage && root.messages.blocked(root.userId);
    }

    function canChangeRole(roleId: int): bool {
        return root.directory.canManageSelectedRoles && (root.member.assignableRoles || []).some(role => role.id === roleId && role.canAssign);
    }

    function canAssignRole(roleId: int): bool {
        return root.directory.canManageSelectedRoles && (root.member.assignableRoles || []).some(role => role.id === roleId && !role.assigned && role.canAssign);
    }

    function syncRoleChips() {
        const roles = root.member.roles || [];
        for (let at = 0; at < roles.length; ++at) {
            const role = roles[at];
            let existing = at;
            while (existing < memberRoles.count && memberRoles.get(existing).roleId !== role.id)
                ++existing;
            if (existing === memberRoles.count)
                memberRoles.insert(at, { roleId: role.id, roleName: role.name || "", roleColor: role.color || "" });
            else if (existing !== at)
                memberRoles.move(existing, at, 1);
            const previous = memberRoles.get(at);
            if (previous.roleName !== (role.name || "") || previous.roleColor !== (role.color || ""))
                memberRoles.set(at, { roleName: role.name || "", roleColor: role.color || "" });
        }
        if (memberRoles.count > roles.length)
            memberRoles.remove(roles.length, memberRoles.count - roles.length);
    }

    function roleCountButtonWidth(count: int): real {
        return Math.max(Theme.space24, Math.ceil(roleCountMetrics.advanceWidth("+" + count)) + Theme.space16);
    }

    function roleRowsFit(count: int, overflowWidth: real): bool {
        let row = 1;
        let usedWidth = 0;
        const widths = [];
        for (let at = 0; at < count; ++at) {
            const badge = roleBadges.itemAt(at);
            if (!badge)
                return false;
            widths.push(badge.width);
        }
        if (overflowWidth > 0)
            widths.push(overflowWidth);
        if (root.availableRoles.length > 0)
            widths.push(Theme.space24);
        for (const width of widths) {
            const spacing = usedWidth > 0 ? roleChips.spacing : 0;
            if (usedWidth > 0 && usedWidth + spacing + width > roleChips.width) {
                ++row;
                usedWidth = width;
            } else {
                usedWidth += spacing + width;
            }
            if (row > 2)
                return false;
        }
        return true;
    }

    function rolesForTwoRows(revision: int): int {
        if (root.roleRowsFit(memberRoles.count, 0))
            return memberRoles.count;
        for (let count = memberRoles.count - 1; count >= 0; --count) {
            if (root.roleRowsFit(count, root.roleCountButtonWidth(memberRoles.count - count)))
                return count;
        }
        return 0;
    }

    function toggleRoles() {
        root.openedHeight = 0;
        root.rolesExpanded = !root.rolesExpanded;
        if (!root.rolesExpanded) {
            const content = profileScroll.contentItem as Flickable;
            if (content)
                content.contentY = 0;
        }
    }

    function refresh() {
        if (!root.visible && !kickConfirmation.visible)
            return;
        root.member = root.directory.memberProfile(root.userId);
        if (root.member.id === undefined) {
            root.close();
            kickConfirmation.close();
        }
    }

    function positionCard() {
        const overlay = root.parent;
        if (!overlay)
            return;
        if (!root.anchorItem) {
            root.x = Math.max(Theme.space16, (overlay.width - root.width) / 2);
            root.y = Math.max(Theme.space16, (overlay.height - root.height) / 2);
            return;
        }
        const position = root.anchorItem.mapToItem(overlay, 0, 0);
        const right = position.x + root.anchorItem.width + Theme.space8;
        root.x = right + root.width <= overlay.width - Theme.space16 ? right : position.x - root.width - Theme.space8;
        root.x = Math.max(Theme.space16, Math.min(root.x, overlay.width - root.width - Theme.space16));
        root.y = Math.max(Theme.space16, Math.min(position.y, overlay.height - root.height - Theme.space16));
    }

    function openFor(userId: int) {
        openAt(userId, null);
    }

    function confirmKick(userId: int) {
        root.pendingMessageUserId = -1;
        rolePicker.close();
        kickConfirmation.close();
        if (root.visible) {
            root.pendingKickUserId = userId;
            root.kickServerId = root.directory.selectedServerId;
            root.close();
            return;
        }
        root.pendingKickUserId = -1;
        root.close();
        root.userId = userId;
        root.member = root.directory.memberProfile(userId);
        if (!root.canKick || root.directory.memberKicking || root.directory.roleSaving)
            return;
        root.kickServerId = root.directory.selectedServerId;
        kickConfirmation.open();
    }

    function clearPressedUser() {
        pressedUserClear.stop();
        root.pressedUserId = -1;
        root.overlayPressed = false;
    }

    function deferClearPressedUser() {
        // Selectable names defer activation while a double-click can still select a word.
        pressedUserClear.revision = root.pressRevision;
        pressedUserClear.restart();
    }

    function toggleAt(userId: int, anchor: Item) {
        const toggleClosed = root.userId === userId && (root.visible || root.pressedUserId === userId);
        root.clearPressedUser();
        if (toggleClosed) {
            root.close();
            return;
        }
        root.openAt(userId, anchor);
    }

    Lightbox {
        id: avatarView
        objectName: "memberAvatarView"
        avatarTint: root.avatarTint
        messages: root.messages
        onClosed: avatarView.attachment = null
    }

    function openAt(userId: int, anchor: Item) {
        root.pendingKickUserId = -1;
        root.pendingMessageUserId = -1;
        root.clearPressedUser();
        root.close();
        rolePicker.close();
        kickConfirmation.close();
        root.userId = userId;
        root.member = root.directory.memberProfile(userId);
        if (root.member.id === undefined)
            return;
        const content = profileScroll.contentItem as Flickable;
        if (content)
            content.contentY = 0;
        root.anchorItem = anchor || null;
        root.rolesExpanded = false;
        root.openedHeight = 0;
        root.sizingFrames = 2;
        root.open();
    }
}
