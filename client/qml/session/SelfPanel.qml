pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Audio audio
    required property App.AvatarTint avatarTint

    objectName: "selfPanel"

    required property App.Profile profile
    required property bool inCall
    property bool canSpeak: true
    readonly property string selfName: root.profile.displayName
    readonly property string selfAvatarUrl: root.profile.avatarUrl
    readonly property var selfNameDecoration: Theme.displayNameDecoration(root.profile.displayNameStyle,
        root.profile.displayNameFont, root.profile.displayNameColor)
    readonly property string statusLabel: root.profile.status === "online" ? qsTr("Online")
        : root.profile.status === "invisible" ? qsTr("Invisible")
        : root.profile.status === "dnd" ? qsTr("Do not disturb")
        : root.profile.status === "unknown" ? qsTr("Status unavailable") : qsTr("Offline")
    // The call's view of us: the microphone test deafens us there.
    readonly property bool micTest: root.audio.microphoneTest === App.MicrophoneTest.On

    signal settingsRequested
    signal profileEditRequested

    color: Theme.bgFloating
    radius: Theme.cornerRadius(Theme.radiusSurface)
    implicitHeight: Theme.headerHeight

    RowLayout {
        spacing: Theme.space8
        anchors { fill: parent; leftMargin: Theme.space8; rightMargin: Theme.space8 }

        ToolButton {
            id: statusButton
            objectName: "selfStatusButton"
            readonly property color surfaceColor: hovered ? Theme.bgHover
                : root.color.a === 0 ? Theme.bgFloating : root.color
            Layout.fillWidth: true
            Layout.fillHeight: true
            padding: Theme.space4
            hoverEnabled: true
            Accessible.name: qsTr("%1, %2. Open profile").arg(root.selfName).arg(root.statusLabel)
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Open profile")
            onClicked: profileMenu.open()
            background: Rectangle {
                radius: Theme.cornerRadius(Theme.radiusControl)
                color: statusButton.hovered ? Theme.bgHover : "transparent"
                border.width: statusButton.visualFocus ? 1 : 0
                border.color: Theme.focusRing
            }
            contentItem: RowLayout {
                spacing: Theme.space8
                AvatarBox {
                    objectName: "selfPanelAvatar"
                    avatarTint: root.avatarTint
                    size: Theme.space32
                    displayName: root.selfName
                    avatarUrl: root.selfAvatarUrl
                    decoration: root.profile.avatarFrame
                    status: root.profile.status
                    statusBackground: statusButton.surfaceColor
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2
                    DisplayNameText {
                        objectName: "selfPanelName"
                        text: root.selfName
                        decoration: root.selfNameDecoration
                        compactDecoration: true
                        baseColor: Theme.textStrong
                        surfaceColor: statusButton.surfaceColor
                        font.pixelSize: Theme.fontBody
                        font.weight: root.selfNameDecoration && !Theme.simpleAppearance ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        objectName: "selfStatusLabel"
                        textFormat: Text.PlainText
                        text: root.statusLabel
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontXs
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
        IconButton {
            objectName: "selfMuteButton"
            readonly property bool muted: root.audio.announcedVoice !== App.VoiceMode.Active
            enabled: !root.inCall || root.canSpeak
            icon.source: muted ? "qrc:/icons/mic-off.svg" : "qrc:/icons/mic.svg"
            iconColor: muted ? Theme.red : Theme.textNormal
            restColor: muted ? Theme.dangerSoft : "transparent"
            hoverColor: muted ? Theme.dangerSoftHover : Theme.bgHover
            ToolTip.visible: hovered
            ToolTip.text: root.inCall && !root.canSpeak ? qsTr("Speaking is not allowed in this channel")
                : root.micTest ? qsTr("The call does not hear you during the microphone test")
                                       : muted ? qsTr("Unmute") : qsTr("Mute")
            onClicked: root.audio.toggleMute()
        }
        IconButton {
            objectName: "selfDeafenButton"
            readonly property bool deafened: root.audio.announcedVoice === App.VoiceMode.Deafened
            icon.source: deafened ? "qrc:/icons/headphones-off.svg" : "qrc:/icons/headphones.svg"
            iconColor: deafened ? Theme.red : Theme.textNormal
            restColor: deafened ? Theme.dangerSoft : "transparent"
            hoverColor: deafened ? Theme.dangerSoftHover : Theme.bgHover
            ToolTip.visible: hovered
            ToolTip.text: root.micTest ? qsTr("You do not hear the call during the microphone test")
                                       : deafened ? qsTr("Undeafen") : qsTr("Deafen")
            onClicked: root.audio.toggleDeafen()
        }
        IconButton {
            objectName: "selfSettingsButton"
            icon.source: "qrc:/icons/settings.svg"
            ToolTip.visible: hovered; ToolTip.text: qsTr("Settings")
            onClicked: root.settingsRequested()
        }
    }

    DiscordPopup {
        id: profileMenu
        objectName: "selfProfileMenu"
        x: Theme.space8
        y: -height - Theme.space8
        width: Math.max(1, Math.min(Theme.dp(304), (Overlay.overlay?.width ?? Theme.dp(320)) - 2 * margins))
        height: Math.max(1, Math.min(implicitHeight, (Overlay.overlay?.height ?? implicitHeight)
                                    - root.height - 2 * margins - Theme.space8))
        implicitHeight: menuContent.implicitHeight + topPadding + bottomPadding
        margins: Theme.space8
        padding: Theme.space12
        focus: true
        modal: true
        dim: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        contentItem: ScrollView {
            id: profileScroll
            clip: true
            contentWidth: availableWidth
            contentHeight: menuContent.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: DiscordScrollBar { thin: true }

            ColumnLayout {
                id: menuContent
                width: profileScroll.availableWidth
                spacing: Theme.space8

                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: cover.height + menuAvatar.size / 2 + Theme.space4

                    RoundedClip {
                        id: cover
                        width: parent.width
                        height: Theme.dp(76)
                        radius: Theme.cornerRadius(Theme.radiusControl)

                        Rectangle {
                            anchors.fill: parent
                            color: Theme.simpleAppearance ? Theme.bgHover : root.profile.appearanceAccent || Theme.brandSoft
                        }
                        Image {
                            objectName: "selfProfileBanner"
                            anchors.fill: parent
                            source: profileMenu.visible && !Theme.simpleAppearance ? root.profile.bannerUrl : ""
                            asynchronous: true
                            fillMode: Image.PreserveAspectCrop
                        }
                    }
                    ProfileOrnament {
                        anchors.fill: parent
                        cornerRadius: Theme.cornerRadius(Theme.radiusControl)
                        effectHeight: cover.height
                        effect: Theme.decorationById(Theme.profileEffectDefinitions, root.profile.profileEffect)
                        frame: Theme.decorationById(Theme.profileFrameDefinitions, root.profile.profileFrame)
                        motionActive: profileMenu.opened
                    }
                    Rectangle {
                        x: Theme.space12
                        y: cover.height - height / 2
                        width: menuAvatar.width + Theme.space4
                        height: width
                        radius: Theme.cornerRadius(height / 2)
                        color: Theme.popup

                        AvatarBox {
                            id: menuAvatar
                            objectName: "selfProfileAvatar"
                            anchors.centerIn: parent
                            avatarTint: root.avatarTint
                            displayName: root.selfName
                            avatarUrl: root.selfAvatarUrl
                            decoration: root.profile.avatarFrame
                            status: root.profile.status
                            statusBackground: Theme.popup
                            size: Theme.dp(52)
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space4
                    Layout.rightMargin: Theme.space4
                    spacing: Theme.space2

                    DisplayNameText {
                        objectName: "selfProfileName"
                        Layout.fillWidth: true
                        text: root.selfName
                        decoration: root.selfNameDecoration
                        surfaceColor: Theme.popup
                        font { pixelSize: Theme.fontTitle; weight: Font.DemiBold }
                        elide: Text.ElideRight
                    }
                    Text {
                        objectName: "selfProfileUsername"
                        Layout.fillWidth: true
                        visible: root.profile.username !== ""
                        text: "@" + root.profile.username
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        elide: Text.ElideRight
                    }
                }
                DiscordButton {
                    objectName: "selfProfileEditButton"
                    Layout.fillWidth: true
                    compact: true
                    text: qsTr("Edit profile")
                    onClicked: {
                        profileMenu.close();
                        root.profileEditRequested();
                    }
                }
                DiscordButton {
                    id: profileStatus
                    objectName: "selfProfileStatusButton"
                    Layout.fillWidth: true
                    compact: true
                    variant: "secondary"
                    text: root.statusLabel
                    enabled: root.profile.statusAvailable && !root.profile.statusSaving
                    Accessible.name: qsTr("%1, %2. Set status").arg(root.selfName).arg(root.statusLabel)
                    Accessible.description: root.profile.statusAvailable ? "" : qsTr("This server does not support statuses")
                    onClicked: {
                        profileMenu.close();
                        statusMenu.open();
                    }
                    contentItem: RowLayout {
                        spacing: Theme.space8

                        Rectangle {
                            implicitWidth: Theme.space8
                            implicitHeight: implicitWidth
                            radius: width / 2
                            color: root.profile.status === "online" ? Theme.green
                                : root.profile.doNotDisturb ? Theme.red : Theme.textMuted
                        }
                        Text {
                            textFormat: Text.PlainText
                            Layout.fillWidth: true
                            text: profileStatus.text
                            font: profileStatus.font
                            color: profileStatus.enabled ? Theme.textNormal : Theme.textFaint
                            elide: Text.ElideRight
                        }
                        IconBox {
                            source: "qrc:/icons/arrow-right.svg"
                            size: Theme.space12
                            color: profileStatus.enabled ? Theme.textMuted : Theme.textFaint
                        }
                    }
                }
                DiscordButton {
                    objectName: "selfProfileCopyIdButton"
                    Layout.fillWidth: true
                    compact: true
                    variant: "secondary"
                    text: qsTr("Copy user ID")
                    enabled: root.profile.id > 0
                    onClicked: {
                        idClipboard.text = String(root.profile.id);
                        idClipboard.selectAll();
                        idClipboard.copy();
                        profileMenu.close();
                    }
                }
            }
        }
    }

    TextEdit {
        id: idClipboard
        visible: false
        textFormat: TextEdit.PlainText
        Accessible.ignored: true
    }

    DiscordPopup {
        id: statusMenu
        objectName: "selfStatusMenu"
        x: Theme.space8
        y: -height - Theme.space8
        width: Theme.dp(224)
        margins: Theme.space8
        padding: Theme.space8
        focus: true
        modal: true
        dim: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        contentItem: ColumnLayout {
            spacing: Theme.space2
            StatusChoice {
                objectName: "selfOnlineStatusChoice"
                text: qsTr("Online")
                checked: root.profile.statusPreference === "online"
                statusColor: Theme.green
                onClicked: { root.profile.updateStatus("online"); statusMenu.close() }
            }
            StatusChoice {
                objectName: "selfInvisibleStatusChoice"
                text: qsTr("Invisible")
                description: qsTr("Appear offline to others")
                checked: root.profile.statusPreference === "invisible"
                statusColor: Theme.textMuted
                onClicked: { root.profile.updateStatus("invisible"); statusMenu.close() }
            }
            StatusChoice {
                objectName: "selfDoNotDisturbStatusChoice"
                text: qsTr("Do not disturb")
                description: qsTr("Suppress all notifications")
                checked: root.profile.statusPreference === "dnd"
                statusColor: Theme.red
                doNotDisturb: true
                onClicked: { root.profile.updateStatus("dnd"); statusMenu.close() }
            }
        }
    }

    component StatusChoice: Button {
        id: choice
        required property color statusColor
        property bool doNotDisturb: false
        property string description: ""
        Layout.fillWidth: true
        implicitHeight: choice.description === "" ? 40 : 52
        enabled: root.profile.statusAvailable && !root.profile.statusSaving
        padding: Theme.space8
        hoverEnabled: true
        background: Rectangle {
            radius: Theme.cornerRadius(Theme.radiusControl)
            color: choice.hovered ? Theme.bgHover : "transparent"
        }
        contentItem: RowLayout {
            spacing: Theme.space8
            Rectangle {
                implicitWidth: 10; implicitHeight: 10; radius: 5
                color: choice.statusColor
                Rectangle {
                    visible: choice.doNotDisturb
                    anchors.centerIn: parent
                    width: 6
                    height: 2
                    radius: 1
                    color: Theme.popup
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space2
                Text {
                    textFormat: Text.PlainText
                    text: choice.text
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontBody
                    Layout.fillWidth: true
                }
                Text {
                    textFormat: Text.PlainText
                    visible: choice.description !== ""
                    text: choice.description
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontXs
                    Layout.fillWidth: true
                }
            }
            IconBox {
                visible: choice.checked
                source: "qrc:/icons/check.svg"
                color: Theme.textNormal
                size: 16
            }
        }
    }
}
