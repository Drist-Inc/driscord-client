pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtMultimedia
import driscord
import driscord as App

// A video plays through the chat's one player on the surface of this row.
Item {
    id: root

    required property App.Messages messages
    required property AttachmentPlayer player
    required property var attachment

    // In sight in the list: the picture lives here, so a video out of sight pauses.
    property bool inView: true
    property bool mobile: Platform.isMobile
    property bool windowActive: true
    property bool available: true
    property real maxWidth: 400
    property bool fullscreen: false
    property bool automaticAttempted: false
    property real automaticAttachment: -1
    property bool initialized: false
    property bool posterAttempted: false
    property real posterRequestedId: -1
    property bool loadFailed: false

    readonly property bool current: root.player.attachmentId === root.attachment.id
    readonly property bool downloading: root.attachment.progress >= 0
    readonly property bool loaded: root.current && root.player.source.toString() !== ""
    readonly property bool loading: root.loaded && root.player.mediaStatus === MediaPlayer.LoadingMedia
    readonly property bool browserReady: Platform.isWeb && root.current && root.attachment.source !== ""
    readonly property bool browserDownloading: Platform.isWeb && root.current && !root.loaded && root.downloading
    readonly property bool failed: root.current && (root.loadFailed || root.player.error !== MediaPlayer.NoError)
    readonly property bool seeking: root.loaded && root.player.pendingSeekPosition >= 0
    readonly property bool automaticWanted: root.available && root.inView && root.windowActive && root.visible
        && root.messages.autoPlayMedia && !Theme.reducedMotion
    readonly property bool posterWanted: root.available && root.inView && root.windowActive && root.visible
    readonly property string posterUrl: Platform.isWeb ? root.attachment.preview : root.player.videoPoster(root.attachment.id)
    readonly property int barHeight: 36

    objectName: "videoAttachment"
    implicitWidth: Math.min(400, root.maxWidth)
    implicitHeight: Math.round(implicitWidth * 9 / 16)
    enabled: root.available

    HoverHandler {
        id: hover
    }
    Timer {
        interval: 10000
        running: root.loading
        onTriggered: {
            root.player.clearSource();
            root.loadFailed = root.current;
        }
    }
    Keys.onSpacePressed: if (root.loaded) root.player.toggle()

    Component.onCompleted: {
        root.initialized = true;
        root.syncAutomatic();
        root.syncPoster();
    }
    Component.onDestruction: {
        if (!root.player)
            return;
        if (root.posterRequestedId >= 0)
            root.player.cancelVideoPoster(root.posterRequestedId);
        if (!root.current)
            return;
        if (root.player.automatic)
            root.player.leaveViewport();
        else if (Platform.isWeb)
            root.player.close();
        else if (root.loaded)
            root.player.pause();
    }
    onAutomaticWantedChanged: {
        if (!root.automaticWanted)
            root.automaticAttempted = false;
        root.syncAutomatic();
    }
    onAttachmentChanged: {
        root.posterAttempted = false;
        root.syncAutomatic();
        root.syncPoster();
        root.startBrowserVideo();
    }
    onCurrentChanged: {
        if (!root.current)
            root.loadFailed = false;
        root.syncPoster();
    }
    onPosterWantedChanged: root.syncPoster()
    onPosterUrlChanged: {
        if (!Platform.isWeb && root.posterUrl !== "" && root.posterRequestedId === root.attachment.id)
            root.posterRequestedId = -1;
    }
    onFailedChanged: if (root.failed && root.player.automatic)
        root.player.releaseAutomatic()
    onLoadedChanged: {
        if (!root.loaded)
            root.fullscreen = false;
    }
    onFullscreenChanged: if (root.fullscreen && root.current)
        root.player.automatic = false
    onInViewChanged: if (!root.inView && root.loaded && !root.fullscreen && !root.player.automatic)
        root.player.pause()

    Connections {
        target: root.player
        function onAutomaticAvailable() {
            root.syncAutomatic();
            root.syncPoster();
        }
        function onAttachmentIdChanged() { Qt.callLater(root.syncPoster); }
        function onMediaStatusChanged() { Qt.callLater(root.syncPoster); }
        function onVideoPosterFailed(attachmentId) {
            if (attachmentId === root.attachment.id) {
                root.posterRequestedId = -1;
                root.posterAttempted = true;
            }
        }
    }

    RoundedClip {
        anchors.fill: parent

        Rectangle {
            anchors.fill: parent
            color: Theme.callBackground
        }

        Item {
            id: picture
            anchors {
                fill: parent
            }

            Rectangle {
                objectName: "videoPlaceholder"
                visible: !root.loaded || (root.loading && !root.seeking) || root.failed
                anchors.fill: parent
                color: Theme.bgSecondary

                    Image {
                        objectName: "videoPoster"
                        anchors.fill: parent
                        source: root.inView && visible && (Window.window === null || (Window.window.visible && Window.window.visibility !== Window.Minimized)) ? root.posterUrl : ""
                        sourceSize: Qt.size(400 * Screen.devicePixelRatio, 225 * Screen.devicePixelRatio)
                        cache: false
                        visible: root.posterUrl !== ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                    }

                IconButton {
                    objectName: "videoLoadButton"
                    anchors.centerIn: parent
                    implicitWidth: 56
                    implicitHeight: 56
                    surfaceRadius: height / 2
                    iconSize: 24
                    iconColor: Theme.textOnAccent
                    restColor: Theme.overlayPanel
                    hoverColor: Theme.scrim
                    pressedColor: Theme.scrim
                    icon.source: root.loading || root.browserDownloading ? "qrc:/icons/x.svg" : "qrc:/icons/play.svg"
                    ToolTip.visible: hovered
                    ToolTip.text: root.loading || root.browserDownloading ? qsTr("Cancel loading")
                        : root.failed ? qsTr("Retry video") : qsTr("Play video")
                    Accessible.name: ToolTip.text
                    onClicked: root.activate()
                }
                Text {
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.verticalCenter
                        topMargin: 36
                        margins: Theme.space8
                    }
                    visible: root.failed
                    text: qsTr("Couldn't play this video. Try again or download it.")
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
                Rectangle {
                    objectName: "videoProgress"
                    visible: root.downloading
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 4
                    color: Theme.neutral

                    Rectangle {
                        objectName: "videoProgressFill"
                        width: parent.width * Math.max(0, Math.min(1, root.attachment.progress))
                        height: parent.height
                        color: Theme.brand
                    }
                }
            }

            Loader {
                id: surface
                anchors.fill: parent
                active: Platform.isWeb ? root.browserReady : root.loaded
                visible: (!root.loading || root.seeking) && !root.failed
                onLoaded: root.startBrowserVideo()
                sourceComponent: root.mobile ? surface.phoneSurface : surface.windowSurface

                // A phone has no separate fullscreen window or second video sink.
                readonly property Component phoneSurface: VideoOutput {
                    id: phoneOutput
                    objectName: "videoOutput"
                    endOfStreamPolicy: root.seeking ? VideoOutput.KeepLastFrame : VideoOutput.ClearOutput
                    Component.onCompleted: root.player.videoOutput = phoneOutput
                    Component.onDestruction: if (root.player && root.player.videoOutput === phoneOutput)
                        root.player.videoOutput = null

                    MouseArea {
                        objectName: "videoSurface"
                        anchors.fill: parent
                        onClicked: root.player.toggle()
                    }
                }

                readonly property Component windowSurface: Item {
                    id: stage

                    Component.onCompleted: root.player.videoOutput = inlineOutput
                    Component.onDestruction: {
                        if (!root)
                            return;
                        if (Platform.isWeb && root.fullscreen)
                            wide.setBrowserFullscreen(false);
                        if (root.player && (root.player.videoOutput === inlineOutput || root.player.videoOutput === wideOutput))
                            root.player.videoOutput = null;
                    }

                    Connections {
                        target: root
                        function onFullscreenChanged() {
                            if (Platform.isWeb)
                                wide.setBrowserFullscreen(root.fullscreen);
                            else
                                root.player.videoOutput = root.fullscreen ? wideOutput : inlineOutput;
                        }
                    }

                    VideoOutput {
                        id: inlineOutput
                        objectName: "videoOutput"
                        anchors.fill: parent
                        visible: Platform.isWeb || !root.fullscreen
                        endOfStreamPolicy: root.seeking ? VideoOutput.KeepLastFrame : VideoOutput.ClearOutput
                        states: State {
                            name: "browserFullscreen"
                            when: Platform.isWeb && root.fullscreen
                            ParentChange {
                                target: inlineOutput
                                parent: fullscreenStage
                            }
                        }
                    }
                    MouseArea {
                        objectName: "videoSurface"
                        anchors.fill: parent
                        anchors.bottomMargin: Platform.isWeb ? root.barHeight : 0
                        onClicked: root.player.toggle()
                        onDoubleClicked: {
                            root.player.toggle();
                            root.enterFullscreen();
                        }
                    }

                    Popup {
                        objectName: "videoBrowserFullscreen"
                        parent: Overlay.overlay
                        width: parent ? parent.width : 0
                        height: parent ? parent.height : 0
                        padding: 0
                        margins: 0
                        modal: true
                        focus: true
                        visible: Platform.isWeb && root.fullscreen
                        closePolicy: Popup.CloseOnEscape
                        background: Rectangle { color: Theme.callBackground }
                        contentItem: Item { id: browserFullscreenStage }
                        onClosed: root.leaveFullscreen()
                    }

                    StreamWindow {
                        id: wide
                        objectName: "videoFullscreenWindow"
                        title: root.attachment.name
                        color: Theme.callBackground
                        transientParent: root.Window.window
                        flags: Qt.Window | Qt.FramelessWindowHint
                        fullscreenVisible: Platform.supportsSeparateWindows && root.fullscreen
                        videoPlaying: root.fullscreen && root.player.playing
                        onDismissed: root.leaveFullscreen()
                        onBrowserFullscreenExited: root.leaveFullscreen()

                        Item {
                            id: fullscreenStage
                            anchors.fill: parent
                            states: State {
                                name: "browserFullscreen"
                                when: Platform.isWeb && root.fullscreen
                                ParentChange {
                                    target: fullscreenStage
                                    parent: browserFullscreenStage
                                }
                            }
                            VideoOutput {
                                id: wideOutput
                                objectName: "videoFullscreenOutput"
                                anchors.fill: parent
                                visible: !Platform.isWeb
                                endOfStreamPolicy: root.seeking ? VideoOutput.KeepLastFrame : VideoOutput.ClearOutput
                            }
                            HoverHandler { id: wideHover }
                            MouseArea {
                                objectName: "videoFullscreenSurface"
                                anchors.fill: parent
                                anchors.bottomMargin: Platform.isWeb ? Theme.headerHeight : 0
                                onClicked: root.player.toggle()
                                onDoubleClicked: {
                                    root.player.toggle();
                                    root.leaveFullscreen();
                                }
                            }
                            Shortcut {
                                sequences: [StandardKey.Cancel]
                                enabled: root.fullscreen
                                onActivated: root.leaveFullscreen()
                            }
                            Rectangle {
                                objectName: "videoFullscreenControls"
                                z: Platform.isWeb ? 1 : 0
                                opacity: wideHover.hovered || wideBar.keyboardFocus ? 1 : 0
                                anchors {
                                    left: parent.left
                                    right: parent.right
                                    bottom: parent.bottom
                                }
                                height: Theme.headerHeight
                                color: Theme.overlayPanel

                                Bar {
                                    id: wideBar
                                    anchors {
                                        fill: parent
                                        leftMargin: Theme.space12
                                        rightMargin: Theme.space12
                                    }
                                    player: root.player
                                    wide: true
                                    onFullscreenToggled: root.leaveFullscreen()
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            objectName: "videoControlPanel"
            opacity: !root.loaded || hover.hovered || (controls.item as Bar)?.keyboardFocus ? 1 : 0
            anchors {
                left: parent.left
                right: parent.right
                bottom: parent.bottom
            }
            height: root.barHeight
            color: root.loaded ? Theme.overlayPanel : Theme.bgSecondary

            RowLayout {
                visible: !root.loaded
                anchors {
                    fill: parent
                    leftMargin: Theme.space12
                    rightMargin: Theme.space12
                }
                spacing: Theme.space12

                Text {
                    objectName: "videoName"
                    text: root.attachment.name
                    textFormat: Text.PlainText
                    color: Theme.textNormal
                    elide: Text.ElideMiddle
                    font.pixelSize: Theme.fontCaption
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "videoSize"
                    text: root.downloading ? qsTr("%1%").arg(Math.round(root.attachment.progress * 100)) : root.attachment.sizeText
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }
            Loader {
                id: controls
                anchors {
                    fill: parent
                    leftMargin: Theme.space8
                    rightMargin: Theme.space8
                }
                active: root.loaded
                sourceComponent: Bar {
                    objectName: "videoControls"
                    player: root.player
                    onFullscreenToggled: root.enterFullscreen()
                }
            }
        }
    }

    SaveAttachmentButton {
        anchors {
            top: parent.top
            right: parent.right
            margins: Theme.space8
        }
        messages: root.messages
        attachment: root.attachment
    }

    component Bar: RowLayout {
        id: bar

        required property AttachmentPlayer player
        property bool wide: false
        readonly property bool keyboardFocus: playButton.visualFocus || playback.keyboardFocus || fullscreenButton.visualFocus

        signal fullscreenToggled

        spacing: Theme.space8

        IconButton {
            id: playButton
            objectName: "videoPlayButton"
            implicitWidth: 28
            implicitHeight: 28
            iconSize: 16
            iconColor: Theme.textStrong
            icon.source: bar.player.playing ? "qrc:/icons/pause.svg" : "qrc:/icons/play.svg"
            ToolTip.visible: hovered
            ToolTip.text: bar.player.playing ? qsTr("Pause") : qsTr("Play")
            Accessible.name: ToolTip.text
            onClicked: bar.player.toggle()
        }
        PlaybackControls {
            id: playback
            player: bar.player
            combinedTime: true
            Layout.fillWidth: true
        }
        IconButton {
            id: fullscreenButton
            objectName: "videoFullscreenButton"
            visible: Platform.supportsSeparateWindows || Platform.isWeb
            implicitWidth: 28
            implicitHeight: 28
            iconSize: 16
            iconColor: Theme.textStrong
            icon.source: bar.wide ? "qrc:/icons/minimize.svg" : "qrc:/icons/maximize.svg"
            ToolTip.visible: hovered
            ToolTip.text: bar.wide ? qsTr("Exit full screen") : qsTr("Full screen")
            Accessible.name: ToolTip.text
            onClicked: bar.fullscreenToggled()
        }
    }

    function activate() {
       if (!root.available)
            return;
        if (root.loading || root.browserDownloading) {
            if (root.browserDownloading)
                root.messages.cancel(root.attachment.id, false);
            root.player.close();
            return;
        }
        if (root.failed)
            root.player.close();
        if (Platform.isWeb) {
            root.player.open(root.attachment.id, "");
            if (root.attachment.source === "")
                root.messages.fetch(root.attachment.id, false);
            else
                root.startBrowserVideo();
            return;
        }
        root.player.open(root.attachment.id, root.attachment.source);
        if (root.attachment.source === "")
            root.messages.stream(root.attachment.id, root.player);
    }

    function syncAutomatic() {
        if (!root.initialized)
            return;
        if (root.automaticAttachment !== root.attachment.id) {
            if (root.player.automatic && root.player.attachmentId === root.automaticAttachment)
                root.player.leaveViewport();
            root.automaticAttachment = root.attachment.id;
            root.automaticAttempted = false;
        }
        if (!root.automaticWanted) {
            if (root.current && root.player.automatic)
                root.player.leaveViewport();
            return;
        }
        if (root.current && root.player.automaticPaused) {
            root.automaticAttempted = true;
            root.player.automaticPaused = false;
            root.player.play();
            return;
        }
        if (root.automaticAttempted || root.attachment.id < 0 || root.player.attachmentId !== -1)
            return;
        if (root.player.openAutomatic(root.attachment.id, Platform.isWeb ? "" : root.attachment.source)) {
            root.automaticAttempted = true;
            if (root.attachment.source === "") {
                if (Platform.isWeb)
                    root.messages.fetch(root.attachment.id, false);
                else
                    root.messages.stream(root.attachment.id, root.player);
            } else if (Platform.isWeb) {
                root.startBrowserVideo();
            }
        }
    }

    function startBrowserVideo() {
        if (root.browserReady && surface.item && !root.loadFailed && root.player.source.toString() === ""
                && !root.player.openBrowserVideo(root.attachment.source))
            root.loadFailed = true;
    }

    function syncPoster() {
        if (!root.initialized || !root.player)
            return;
        const attachmentId = root.attachment.id;
        if (Platform.isWeb) {
            if (root.posterWanted && !root.current && attachmentId > 0
                    && root.posterRequestedId !== attachmentId && root.attachment.preview === "") {
                root.posterRequestedId = attachmentId;
                root.messages.fetch(attachmentId, true);
            }
            return;
        }
        if (root.posterRequestedId >= 0
                && (root.posterRequestedId !== attachmentId || !root.posterWanted || root.current)) {
            root.player.cancelVideoPoster(root.posterRequestedId);
            root.posterRequestedId = -1;
            root.posterAttempted = false;
        }
        if (!root.posterWanted) {
            root.posterAttempted = false;
            return;
        }
        if (root.current || root.posterAttempted || root.posterRequestedId >= 0 || root.posterUrl !== "")
            return;
        if (root.player.queueVideoPoster(attachmentId, root.messages)) {
            root.posterRequestedId = attachmentId;
        } else {
            root.posterAttempted = true;
        }
    }

    function enterFullscreen() {
        if (root.loaded && (Platform.supportsSeparateWindows || Platform.isWeb))
            root.fullscreen = true;
    }

    function leaveFullscreen() {
        if (!root.fullscreen)
            return;
        root.fullscreen = false;
        if (!Platform.isWeb && root.Window.window)
            root.Window.window.requestActivate();
    }
}
