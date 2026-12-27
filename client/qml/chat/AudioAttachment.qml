pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// A music file of a message. Only its cover is fetched until the user plays
// it; it then plays through the chat's player and keeps playing when this
// card goes away.
Rectangle {
    id: root

    required property App.Messages messages
    required property AttachmentPlayer player
    required property var attachment

    property real maxWidth: 400
    property bool available: true
    property bool inView: true
    property real previewRequested: -1
    property bool initialized: false

    readonly property bool current: root.player.attachmentId === root.attachment.id
    readonly property bool downloading: root.attachment.progress >= 0
    readonly property bool loaded: root.current && root.attachment.source !== ""
    // The second row belongs to a download or to the player; pressing play opens it.
    readonly property bool expanded: root.current || root.downloading
    // The server made a cover only when it reports its size.
    readonly property bool covered: root.attachment.width > 0
    readonly property bool coverWanted: root.available && root.visible && root.inView && root.covered
        && (Window.window === null || (Window.window.visible && Window.window.visibility !== Window.Minimized))
    readonly property bool playing: root.loaded && root.player.playing

    objectName: "audioAttachment"
    implicitWidth: Math.min(400, root.maxWidth)
    implicitHeight: root.expanded ? 114 : 76
    radius: Theme.radiusControl
    enabled: root.available
    color: Theme.bgCard
    border {
        width: 1
        color: Theme.divider
    }

    Component.onCompleted: {
        root.initialized = true;
        root.fetchCover();
        root.start();
    }
    onCoverWantedChanged: root.fetchCover()
    onAttachmentChanged: root.fetchCover()
    onLoadedChanged: root.start()

    RoundedClip {
        id: cover
        x: Theme.space12
        y: 10
        width: 56
        height: 56
        radius: Theme.radiusSmall

        Rectangle {
            anchors.fill: parent
            color: Theme.bgSecondary
        }
        IconBox {
            objectName: "audioCoverPlaceholder"
            visible: coverImage.status !== Image.Ready
            anchors.centerIn: parent
            source: "qrc:/icons/music.svg"
            color: Theme.textMuted
            size: 26
        }
        Image {
            id: coverImage
            objectName: "audioCover"
            anchors.fill: parent
            source: root.covered ? root.attachment.preview : ""
            sourceSize: Qt.size(112, 112)
            fillMode: Image.PreserveAspectCrop
            autoTransform: true
            asynchronous: true
        }
    }

    ColumnLayout {
        anchors {
            left: cover.right
            right: buttons.left
            verticalCenter: cover.verticalCenter
            leftMargin: Theme.space12
            rightMargin: Theme.space12
        }
        spacing: 0

        Text {
            objectName: "audioTitle"
            text: root.attachment.title !== "" ? root.attachment.title : root.attachment.name
            textFormat: Text.PlainText
            color: Theme.textStrong
            elide: Text.ElideRight
            font {
                pixelSize: Theme.fontMd
                weight: Font.DemiBold
            }
            Layout.fillWidth: true
        }
        Text {
            objectName: "audioDetail"
            text: root.attachment.artist !== "" ? qsTr("%1 - %2").arg(root.attachment.artist).arg(root.attachment.sizeText) : root.attachment.sizeText
            textFormat: Text.PlainText
            color: Theme.textMuted
            elide: Text.ElideRight
            font.pixelSize: Theme.fontCaption
            Layout.fillWidth: true
        }
    }

    Row {
        id: buttons
        anchors {
            right: parent.right
            rightMargin: Theme.space12
            verticalCenter: cover.verticalCenter
        }
        spacing: Theme.space8

        IconButton {
            objectName: "audioSaveButton"
            anchors.verticalCenter: parent.verticalCenter
            implicitWidth: 28
            implicitHeight: 28
            iconSize: 16
            icon.source: "qrc:/icons/download.svg"
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Save as…")
            Accessible.name: ToolTip.text
            onClicked: saveDialog.openFor(root.attachment.id, root.attachment.name)
        }
        IconButton {
            objectName: "audioPlayButton"
            implicitWidth: Theme.controlHeight
            implicitHeight: Theme.controlHeight
            surfaceRadius: height / 2
            iconColor: root.playing ? Theme.textOnAccent : Theme.textStrong
            restColor: root.playing ? Theme.brand : Theme.neutral
            hoverColor: root.playing ? Theme.brandHover : Theme.neutralHover
            pressedColor: root.playing ? Theme.brandActive : Theme.bgSelected
            icon.source: root.downloading ? "qrc:/icons/x.svg" : root.playing ? "qrc:/icons/pause.svg" : "qrc:/icons/play.svg"
            ToolTip.visible: hovered
            ToolTip.text: root.downloading ? qsTr("Cancel download") : root.playing ? qsTr("Pause") : qsTr("Play")
            Accessible.name: ToolTip.text
            onClicked: root.activate()
        }
    }

    Item {
        visible: root.expanded
        anchors {
            left: parent.left
            right: parent.right
            top: cover.bottom
            leftMargin: Theme.space12
            rightMargin: Theme.space12
            topMargin: 10
        }
        height: 28

        Loader {
            anchors.fill: parent
            active: root.loaded
            sourceComponent: PlaybackControls {
                objectName: "audioControls"
                player: root.player
            }
        }
        Rectangle {
            objectName: "audioProgress"
            visible: !root.loaded
            anchors {
                left: parent.left
                right: parent.right
                verticalCenter: parent.verticalCenter
            }
            height: 4
            radius: height / 2
            color: Theme.neutral

            Rectangle {
                objectName: "audioProgressFill"
                width: parent.width * Math.max(0, Math.min(1, root.attachment.progress))
                height: parent.height
                radius: height / 2
                color: Theme.brand
            }
        }
    }

    SaveAsDialog {
        id: saveDialog
        objectName: "audioSaveDialog"
        messages: root.messages
    }

    // Plays once the file is there, when this is what the player waits for.
    function start() {
        if (root.available && root.loaded && root.player.source.toString() === "")
            root.player.open(root.attachment.id, root.attachment.source);
    }

    function fetchCover() {
        if (!root.initialized || !root.coverWanted) {
            root.previewRequested = -1;
            return;
        }
        if (root.attachment.preview === "" && root.previewRequested !== root.attachment.id) {
            root.previewRequested = root.attachment.id;
            root.messages.fetch(root.attachment.id, true);
        }
    }

    function activate() {
        if (!root.available)
            return;
        if (root.downloading) {
            root.messages.cancel(root.attachment.id, false);
            if (root.current)
                root.player.close();
            return;
        }
        if (root.attachment.source === "") {
            root.player.open(root.attachment.id, "");
            root.messages.fetch(root.attachment.id, false);
            return;
        }
        if (root.current)
            root.player.toggle();
        else
            root.player.open(root.attachment.id, root.attachment.source);
    }
}
