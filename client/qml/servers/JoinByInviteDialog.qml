import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Directory directory
    required property App.AvatarTint avatarTint

    property bool fromLink: false
    readonly property var preview: root.directory.invitePreview
    readonly property bool previewReady: !!root.preview.serverName && root.directory.invitePreviewCode !== "" && root.directory.invitePreviewError === ""
    readonly property string appearanceAccent: root.previewReady && !Theme.simpleAppearance ? root.preview.appearanceAccent ?? "" : ""
    readonly property var fontDecoration: Theme.displayNameDecoration("", root.previewReady ? root.preview.appearanceFont || "" : "", "")

    objectName: "joinByInviteDialog"
    title: qsTr("Server invitation")
    preferredWidth: Overlay.overlay ? Math.max(1, Math.min(420, Overlay.overlay.width - Theme.space16)) : 420
    preferredHeight: Math.min(implicitHeight, Overlay.overlay ? Overlay.overlay.height - Theme.space32 : implicitHeight)
    header: null
    topPadding: Theme.space16
    bottomPadding: Theme.space16
    acceptText: qsTr("Accept invite")
    rejectText: qsTr("Cancel")
    acceptObjectName: "joinByInviteButton"
    acceptEnabled: root.previewReady && !root.directory.invitePreviewLoading

    onAccepted: {
        if (root.previewReady)
            root.directory.acceptInvite(root.directory.invitePreviewCode);
    }
    onClosed: {
        root.directory.previewInvite("");
        codeField.text = "";
        root.fromLink = false;
    }
    onAboutToShow: root.requestPreview(true)
    onOpened: {
        if (!root.fromLink)
            codeField.forceActiveFocus();
    }

    function openFor(code: string) {
        root.fromLink = true;
        codeField.text = code;
        root.open();
    }

    function requestPreview(force: bool): void {
        root.directory.previewInvite(force || root.directory.canAcceptInvite(codeField.text) ? codeField.text : "");
    }

    PublicServersDialog {
        id: publicServers
        avatarTint: root.avatarTint
        parent: Overlay.overlay
        directory: root.directory
    }

    contentItem: ScrollView {
        id: inviteContent
        implicitHeight: Math.max(root.directory.invitePreviewError !== "" ? inviteBody.implicitHeight : inviteEntryLayout.implicitHeight, root.previewReady || root.fromLink ? Theme.space32 * 7 + Theme.space16 : Theme.space32 * 5 + Theme.space16)
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: DiscordScrollBar {}

        ColumnLayout {
            id: inviteBody
            width: inviteContent.availableWidth
            height: Math.max(implicitHeight, inviteContent.availableHeight)
            spacing: Theme.space16

            ColumnLayout {
                id: inviteEntryLayout
                objectName: "inviteEntry"
                visible: !root.previewReady && !root.fromLink
                spacing: Theme.space12
                Layout.fillWidth: true

                Text {
                    objectName: "joinServerHeading"
                    text: qsTr("Join a server")
                    color: Theme.textStrong
                    font {
                        pixelSize: Theme.fontTitle
                        weight: Font.DemiBold
                    }
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("Paste an invite code or a link to see where you're invited.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                DiscordTextField {
                    id: codeField
                    objectName: "inviteCodeField"
                    placeholderText: qsTr("Invite code or link")
                    Layout.fillWidth: true
                    onTextChanged: {
                        if (root.visible)
                            root.requestPreview(false);
                    }
                    Keys.onReturnPressed: event => {
                        root.requestPreview(true);
                        event.accepted = true;
                    }
                    Keys.onEnterPressed: event => {
                        root.requestPreview(true);
                        event.accepted = true;
                    }
                }
                DiscordButton {
                    objectName: "findPublicServerButton"
                    touch: Platform.isMobile
                    text: qsTr("Find a public server by @username")
                    variant: "neutral"
                    leftPadding: Theme.space12
                    rightPadding: Theme.space12
                    Layout.fillWidth: true
                    onClicked: {
                        root.close();
                        publicServers.open();
                    }
                }
            }

            ColumnLayout {
                objectName: "invitePreviewLoading"
                visible: root.directory.invitePreviewLoading
                spacing: Theme.space12
                Layout.fillWidth: true
                Layout.topMargin: Theme.space8
                Layout.bottomMargin: Theme.space8
                BusyIndicator {
                    running: root.directory.invitePreviewLoading
                    Layout.alignment: Qt.AlignHCenter
                }
                Text {
                    text: qsTr("Loading your invitation...")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
            }

            Item {
                id: previewCard
                objectName: "invitePreviewCard"
                readonly property real artworkInset: previewOrnament.frameVisible ? Theme.space8 : 0
                visible: root.previewReady
                implicitHeight: previewContent.implicitHeight + 2 * artworkInset
                Layout.fillWidth: true
                Layout.topMargin: Theme.space8
                Layout.bottomMargin: Theme.space8

                ColumnLayout {
                    id: previewContent
                    anchors.fill: parent
                    anchors.margins: previewCard.artworkInset
                    spacing: Theme.space12

                    RoundedClip {
                        id: previewCover
                        visible: previewOrnament.effectVisible || coverImage.source.toString() !== "" && coverImage.status !== Image.Error
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.space32 * 3
                        radius: Theme.cornerRadius(Theme.radiusControl)

                        Rectangle {
                            anchors.fill: parent
                            color: Theme.bgSelected
                        }
                        Image {
                            id: coverImage
                            objectName: "invitePreviewCover"
                            anchors.fill: parent
                            visible: source.toString() !== "" && status !== Image.Error
                            source: root.preview.coverUrl || ""
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            retainWhileLoading: true
                            cache: false
                            clip: true
                        }
                    }

                    Rectangle {
                        visible: root.appearanceAccent !== ""
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: Theme.space32
                        Layout.preferredHeight: Theme.space4
                        radius: Theme.space2
                        color: root.appearanceAccent !== "" ? root.appearanceAccent : Theme.divider
                    }
                    AvatarBox {
                        objectName: "inviteServerIcon"
                        avatarTint: root.avatarTint
                        avatarUrl: root.preview.avatarUrl || ""
                        displayName: root.preview.serverName || ""
                        size: Theme.space32 * 2
                        Layout.alignment: Qt.AlignHCenter
                    }
                    ColumnLayout {
                        spacing: Theme.space8
                        Layout.fillWidth: true
                        Text {
                            text: qsTr("You've been invited to")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        DisplayNameText {
                            objectName: "inviteServerName"
                            text: root.preview.serverName || ""
                            textFormat: Text.PlainText
                            decoration: root.fontDecoration
                            font {
                                pixelSize: Theme.fontH1
                                weight: Font.Bold
                            }
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Text {
                            objectName: "inviteServerDescription"
                            visible: text !== ""
                            text: root.preview.serverDescription || ""
                            textFormat: Text.PlainText
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        DisplayNameText {
                            objectName: "inviteGreeting"
                            visible: (root.preview.greeting || "") !== ""
                            text: root.preview.greeting || ""
                            textFormat: Text.PlainText
                            baseColor: Theme.textNormal
                            decoration: root.fontDecoration
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                    }
                    RowLayout {
                        spacing: Theme.space24
                        Layout.alignment: Qt.AlignHCenter
                        RowLayout {
                            spacing: Theme.space8
                            Rectangle {
                                Layout.preferredWidth: Theme.space8
                                Layout.preferredHeight: Theme.space8
                                radius: width / 2
                                color: Theme.green
                            }
                            Text {
                                objectName: "inviteOnlineCount"
                                textFormat: Text.PlainText
                                text: qsTr("%1 online").arg(root.preview.onlineCount ?? 0)
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                            }
                        }
                        RowLayout {
                            spacing: Theme.space8
                            Rectangle {
                                Layout.preferredWidth: Theme.space8
                                Layout.preferredHeight: Theme.space8
                                radius: width / 2
                                color: Theme.textFaint
                            }
                            Text {
                                objectName: "inviteMemberCount"
                                textFormat: Text.PlainText
                                text: qsTr("%1 members").arg(root.preview.memberCount ?? 0)
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                            }
                        }
                    }
                }

                ProfileOrnament {
                    id: previewOrnament
                    anchors.fill: parent
                    effect: Theme.decorationById(Theme.profileEffectDefinitions, root.preview.appearanceEffect || "")
                    frame: Theme.decorationById(Theme.profileFrameDefinitions, root.preview.appearanceFrame || "")
                    effectHeight: previewCover.visible ? previewCover.height + previewCard.artworkInset : 0
                    motionActive: root.opened
                }
            }

            ColumnLayout {
                objectName: "invitePreviewFailure"
                visible: root.directory.invitePreviewError !== ""
                spacing: Theme.space12
                Layout.fillWidth: true
                Text {
                    objectName: "invitePreviewError"
                    text: root.directory.invitePreviewError
                    textFormat: Text.PlainText
                    color: Theme.red
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: Theme.fontBody
                    Layout.fillWidth: true
                }
                ColumnLayout {
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    DiscordButton {
                        objectName: "retryInvitePreviewButton"
                        Layout.fillWidth: true
                        text: qsTr("Try again")
                        variant: "neutral"
                        onClicked: root.requestPreview(true)
                    }
                    DiscordButton {
                        objectName: "changeInviteButton"
                        Layout.fillWidth: true
                        visible: root.fromLink
                        text: qsTr("Use another invite")
                        variant: "neutral"
                        onClicked: {
                            root.fromLink = false;
                            codeField.text = "";
                            root.directory.previewInvite("");
                            codeField.forceActiveFocus();
                        }
                    }
                }
            }
        }
    }
}
