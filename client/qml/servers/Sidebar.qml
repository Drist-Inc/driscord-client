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

    required property App.Session session
    property App.Call call: null
    property bool memberProfileOpen: false
    readonly property bool inVoice: root.call !== null && root.call === root.session.call
    readonly property bool callInAnotherTab: Platform.isWeb && !root.inVoice
        && typeof root.media.otherTabCall.connection === "string"
    // The dock spans the rail in MainScreen; standalone sidebars keep it inset.
    property real railWidth: 0
    property Item externalDock: null
    property bool canCollapse: false
    readonly property real footerHeight: footer.implicitHeight + Theme.space16
    property alias voiceCollapsed: channelList.voiceCollapsed

    signal settingsRequested
    signal profileEditRequested
    signal serverHomeRequested
    signal serverSettingsRequested
    signal shareRequested
    signal cameraRequested
    signal activityRequested
    signal inviteUsersRequested
    signal voiceChannelRequested
    signal callChannelRequested
    signal spaceBroadcastRequested(string key)
    signal newMessageRequested
    signal contentRequested
    signal createChannelRequested
    signal channelSettingsRequested(int channelId, string name)
    signal groupSettingsRequested(int conversationId)
    signal groupClearHistoryRequested(int conversationId)
    signal memberProfileRequested(int userId, Item anchor)
    signal kickMemberRequested(int userId)
    signal collapseRequested

    color: Theme.bgSecondary

    Component.onCompleted: root.followCall()
    Connections {
        target: root.session
        function onCallChanged() {
            root.followCall();
        }
    }

    ColumnLayout {
        id: column
        anchors.fill: parent
        spacing: 0

        Rectangle {
            color: "transparent"
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.navigationHeaderHeight

            Rectangle {
                visible: Theme.classicChrome
                anchors {
                    fill: parent
                    leftMargin: 3
                    rightMargin: 3
                    topMargin: 3
                    bottomMargin: 3
                }
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: Theme.classicTitleStart }
                    GradientStop { position: 1.0; color: Theme.classicTitleEnd }
                }
            }

            RowLayout {
                spacing: Theme.space8
                anchors {
                    fill: parent
                    leftMargin: Theme.space16
                    rightMargin: Theme.space8
                }
                ToolButton {
                    id: serverHomeButton
                    objectName: "serverHomeButton"
                    text: root.session.directory.selectedServerName || qsTr("Home")
                    Accessible.name: qsTr("Open %1 server home").arg(root.session.directory.selectedServerName || qsTr("Home"))
                    Accessible.description: qsTr("Show voice channels and invite options")
                    focusPolicy: Qt.StrongFocus
                    Layout.fillWidth: true
                    onClicked: root.serverHomeRequested()
                    contentItem: Text {
                        text: serverHomeButton.text
                        textFormat: Text.PlainText
                        color: Theme.classicChrome ? Theme.classicTitleText : Theme.textStrong
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                        font {
                            pixelSize: Theme.fontLg
                            bold: true
                        }
                    }
                    background: Rectangle {
                        color: serverHomeButton.hovered ? (Theme.classicChrome && !Theme.classicHalfLife ? Theme.classicBevelOuterDark : Theme.bgHover) : "transparent"
                        radius: Theme.cornerRadius(Theme.radiusControl)
                    }
                }
                IconButton {
                    objectName: "serverSettingsButton"
                    // Every member may at least leave the server there.
                    visible: root.session.directory.selectedServerId >= 0
                    icon.source: "qrc:/icons/settings.svg"
                    iconColor: Theme.classicChrome ? Theme.textStrong : Theme.textNormal
                    restColor: Theme.classicChrome ? Theme.neutral : "transparent"
                    hoverColor: Theme.classicChrome ? Theme.neutralHover : Theme.bgHover
                    iconSize: 18
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Settings")
                    onClicked: root.serverSettingsRequested()
                }
                IconButton {
                    visible: root.session.directory.selectedServerId >= 0 && (root.session.directory.canInviteSelectedUsers || root.session.directory.canCreateSelectedInvite)
                    objectName: "sidebarInviteButton"
                    icon.source: "qrc:/icons/plus.svg"
                    iconColor: Theme.classicChrome ? Theme.textStrong : Theme.textNormal
                    restColor: Theme.classicChrome ? Theme.neutral : "transparent"
                    hoverColor: Theme.classicChrome ? Theme.neutralHover : Theme.bgHover
                    iconSize: 18
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Invite people")
                    onClicked: root.inviteUsersRequested()
                }
            }
        }

        Divider {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
        }

        ChannelList {
            id: channelList
            avatarTint: root.avatarTint
            media: root.media
            videoSinks: root.videoSinks
            session: root.session
            streamPreviewBlocked: root.memberProfileOpen || ((memberMenu.item as ParticipantMenu)?.visible ?? false)
            Layout.fillWidth: true
            Layout.fillHeight: true
            onInviteUsersRequested: root.inviteUsersRequested()
            onVoiceChannelRequested: root.voiceChannelRequested()
            onCallChannelRequested: root.callChannelRequested()
            onSpaceBroadcastRequested: key => root.spaceBroadcastRequested(key)
            onNewMessageRequested: root.newMessageRequested()
            onContentRequested: root.contentRequested()
            onCreateChannelRequested: root.createChannelRequested()
            onChannelSettingsRequested: (channelId, name) => root.channelSettingsRequested(channelId, name)
            onGroupSettingsRequested: conversationId => root.groupSettingsRequested(conversationId)
            onGroupClearHistoryRequested: conversationId => root.groupClearHistoryRequested(conversationId)
            onMemberMenuRequested: (row, x, y, target) => (memberMenu.item as ParticipantMenu)?.openAt(row, x, y, target)
            onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
        }

        IconButton {
            id: collapseButton
            objectName: "hideChannelList"
            visible: root.canCollapse
            Layout.alignment: Qt.AlignRight
            Layout.rightMargin: Theme.space8
            focusPolicy: Qt.StrongFocus
            icon.source: "qrc:/icons/arrow-left.svg"
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: qsTr("Hide channel list")
            Accessible.name: ToolTip.text
            onClicked: root.collapseRequested()
        }

        Rectangle {
            id: footer
            parent: root.externalDock ?? column
            objectName: "sidebarDock"
            color: Theme.bgFloating
            radius: Theme.cornerRadius(Theme.radiusSurface)
            implicitHeight: footerContent.implicitHeight + Theme.space8
            Layout.fillWidth: true
            Layout.leftMargin: root.externalDock === null ? Theme.space8 - root.railWidth : Theme.space8
            Layout.rightMargin: Theme.space8
            Layout.topMargin: Theme.space8
            Layout.bottomMargin: Theme.space8

            ClassicBevel {
                anchors.fill: parent
                visible: Theme.classicChrome
                raised: true
            }

            ColumnLayout {
                id: footerContent
                anchors {
                    fill: parent
                    topMargin: Theme.space4
                    bottomMargin: Theme.space4
                }
                spacing: 0

                Loader {
                    objectName: "voiceStatusLoader"
                    active: root.inVoice
                    visible: root.inVoice
                    Layout.fillWidth: true
                    sourceComponent: VoiceStatusPanel {
                        soundboard: root.session.soundboard
                        media: root.media
                        activities: root.session.activities
                        call: root.call
                        color: "transparent"
                        onCameraRequested: root.cameraRequested()
                        onShareRequested: root.shareRequested()
                        onActivityRequested: root.activityRequested()
                        onChannelRequested: root.callChannelRequested()
                        onLeaveRequested: root.session.leaveCall()
                    }
                }

                Text {
                    objectName: "otherTabVoiceStatus"
                    visible: root.callInAnotherTab
                    text: root.callInAnotherTab && root.media.otherTabCall.screenSharing === true
                        ? qsTr("Sharing screen in another tab") : qsTr("Call open in another tab")
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.margins: Theme.space8
                }

                Divider {
                    visible: root.inVoice || root.callInAnotherTab
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space8
                    Layout.rightMargin: Theme.space8
                }

                SelfPanel {
                    audio: root.audio
                    avatarTint: root.avatarTint
                    profile: root.session.profile
                    inCall: root.inVoice
                    canSpeak: root.call ? root.call.canSpeak : false
                    color: "transparent"
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.headerHeight
                    onSettingsRequested: root.settingsRequested()
                    onProfileEditRequested: root.profileEditRequested()
                }
            }
        }
    }

    Loader {
        id: memberMenu
        active: root.session.directory.selectedServerId > 0
        sourceComponent: ParticipantMenu {
            audio: root.audio
            media: root.media
            directory: root.session.directory
            session: root.session
            call: root.inVoice ? root.call : null
            onProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor)
            onKickRequested: userId => root.kickMemberRequested(userId)
        }
    }

    function followCall() {
        if (root.session.call)
            root.call = root.session.call;
    }

    function focusCollapseButton() {
        collapseButton.forceActiveFocus();
    }
}
