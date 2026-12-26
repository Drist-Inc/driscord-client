pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

// A message that is only a server invite link: the server's icon, name,
// description and how many are online, with a button that opens the join
// dialog. The card keeps its size while the preview loads.
Rectangle {
    id: root

    property App.AvatarTint avatarTint: null
    required property App.Directory directory
    required property string code
    property real maxWidth: 400
    property var previewData: null

    signal openRequested

    // Method snapshots need an explicit refresh when the directory changes.
    property var snapshot: ({})
    property bool completed: false
    readonly property var card: root.previewData ?? root.snapshot
    readonly property bool previewOnly: root.previewData !== null
    readonly property string phase: root.card.state ?? "loading"
    readonly property bool ready: root.phase === "ready"
    readonly property bool invalid: root.phase === "invalid"
    readonly property string appearanceAccent: root.ready && !Theme.simpleAppearance ? root.card.appearanceAccent ?? "" : ""
    readonly property color accent: root.appearanceAccent || Theme.brand
    readonly property var effect: Theme.decorationById(Theme.profileEffectDefinitions, root.ready ? root.card.appearanceEffect || "" : "")
    readonly property var frame: Theme.decorationById(Theme.profileFrameDefinitions, root.ready ? root.card.appearanceFrame || "" : "")
    readonly property var fontDecoration: Theme.displayNameDecoration("", root.ready ? root.card.appearanceFont || "" : "", "")

    objectName: "inviteCard"
    implicitWidth: Math.min(360, root.maxWidth)
    implicitHeight: content.implicitHeight + 2 * Theme.space12
    radius: Theme.cornerRadius(Theme.radiusControl)
    color: Theme.bgSelected
    border.width: ornament.frameVisible ? 0 : Theme.popupOutlineWidth
    border.color: root.appearanceAccent !== "" ? root.appearanceAccent : Theme.divider
    Accessible.role: Accessible.Grouping
    Accessible.name: root.ready ? qsTr("Invitation to %1").arg(root.card.serverName) : qsTr("Server invitation")

    onDirectoryChanged: {
        if (root.completed)
            root.loadCard();
    }
    onCodeChanged: {
        if (root.completed)
            root.loadCard();
    }
    Component.onCompleted: {
        root.completed = true;
        root.loadCard();
    }
    Connections {
        target: root.directory
        enabled: !root.previewOnly
        function onCardsChanged() {
            root.refreshCard();
        }
    }
    HoverHandler {
        id: cardHover
        enabled: !root.previewOnly
        onHoveredChanged: {
            if (hovered && root.directory)
                root.directory.loadInviteCard(root.code);
        }
    }

    ColumnLayout {
        id: content
        anchors {
            fill: parent
            margins: Theme.space12
        }
        spacing: Theme.space8

        RoundedClip {
            id: cover
            visible: root.ready && (root.previewOnly || ornament.effectVisible || coverImage.source.toString() !== "" && coverImage.status !== Image.Error)
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(0, Math.round((root.width - 2 * Theme.space12) / 3))
            radius: Theme.cornerRadius(Theme.radiusSmall)

            Rectangle {
                anchors.fill: parent
                color: Theme.rgbaColor(root.accent.r, root.accent.g, root.accent.b, 0.18)
            }

            Image {
                id: coverImage
                objectName: root.previewOnly ? "managedInviteCover" : "inviteCardCover"
                anchors.fill: parent
                visible: source.toString() !== "" && status !== Image.Error
                source: root.ready ? root.card.coverUrl ?? "" : ""
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                retainWhileLoading: true
                cache: false
                clip: true
            }
        }

        Text {
            text: qsTr("Invitation to a server")
            color: root.appearanceAccent !== "" ? Theme.withContrast(root.appearanceAccent, root.color) : Theme.textMuted
            font {
                pixelSize: Theme.fontSm
                weight: Font.DemiBold
                capitalization: Font.AllUppercase
            }
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        RowLayout {
            spacing: Theme.space12
            Layout.fillWidth: true

            ServerIcon {
                avatarTint: root.avatarTint
                objectName: "inviteCardServerIcon"
                name: root.card.serverName ?? ""
                avatarUrl: root.card.avatarUrl ?? ""
                Layout.preferredWidth: 48
                Layout.preferredHeight: 48
                Layout.alignment: Qt.AlignTop
            }
            ColumnLayout {
                spacing: Theme.space2
                Layout.fillWidth: true

                DisplayNameText {
                    objectName: "inviteCardServerName"
                    text: root.ready ? root.card.serverName
                          : root.invalid ? qsTr("Server invitation")
                          : root.phase === "unavailable" ? qsTr("Couldn't load this invitation")
                          : qsTr("Loading invitation...")
                    textFormat: Text.PlainText
                    baseColor: root.ready ? Theme.textStrong : Theme.textMuted
                    decoration: root.fontDecoration
                    font {
                        pixelSize: Theme.fontXl
                        weight: Font.Bold
                    }
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "inviteCardDescription"
                    text: root.invalid ? (root.card.error || qsTr("This invitation is invalid")) : root.card.serverDescription ?? ""
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideRight
                    wrapMode: Text.WordWrap
                    maximumLineCount: root.invalid ? 2147483647 : 1
                    Layout.fillWidth: true
                }
            }
        }

        // The counts, a line tall before they arrive.
        RowLayout {
            objectName: "inviteCardCounts"
            visible: !root.invalid
            opacity: root.ready ? 1 : 0
            spacing: Theme.space16
            Layout.preferredHeight: 20

            RowLayout {
                spacing: Theme.space8
                Rectangle {
                    Layout.preferredWidth: Theme.space8
                    Layout.preferredHeight: Theme.space8
                    radius: width / 2
                    color: Theme.green
                }
                Text {
                    objectName: "inviteCardOnline"
                    textFormat: Text.PlainText
                    text: qsTr("%1 online").arg(root.card.onlineCount ?? 0)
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
                    objectName: "inviteCardMembers"
                    textFormat: Text.PlainText
                    text: qsTr("%1 members").arg(root.card.memberCount ?? 0)
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontBody
                }
            }
        }

        DisplayNameText {
            objectName: "inviteCardGreeting"
            visible: root.ready && (root.card.greeting || "") !== ""
            text: root.card.greeting || ""
            textFormat: Text.PlainText
            baseColor: Theme.textNormal
            decoration: root.fontDecoration
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        DiscordButton {
            objectName: "inviteCardButton"
            variant: "primary"
            visible: !root.invalid
            enabled: !root.invalid && !root.previewOnly
            compact: true
            text: qsTr("Join")
            Layout.fillWidth: true
            onClicked: root.openRequested()
        }
    }

    ProfileOrnament {
        id: ornament
        anchors.fill: parent
        effect: root.effect
        frame: root.frame
        effectHeight: cover.visible ? cover.height + Theme.space12 : 0
        cornerRadius: root.radius
        motionActive: root.previewOnly || cardHover.hovered
    }

    function refreshCard(): void {
        root.snapshot = root.directory ? root.directory.inviteCard(root.code) : ({});
    }

    function loadCard(): void {
        if (root.previewOnly)
            return;
        root.refreshCard();
        if (root.directory)
            root.directory.loadInviteCard(root.code);
    }
}
