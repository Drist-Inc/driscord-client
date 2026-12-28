pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window
import QtMultimedia
import driscord
import driscord as App

Item {
    id: root
    required property App.ActivitySession session
    required property App.ActivityBridge bridge
    required property App.Session clientSession
    required property App.Media media
    required property App.VideoSinks videoSinks
    // Keep the cancellation target during component teardown. This typed
    // QObject reference becomes null if its C++ owner is destroyed.
    property App.ActivityAuthorization authorization: null
    readonly property bool fullscreen: browser.fullscreen
    readonly property App.CefActivityBrowser browserItem: browser
    property bool destroying: false
    property bool authorizationDisposalPending: false
    property bool cefSurfaceAvailable: false
    property real exportedAspectRatio: 16 / 9
    property string requestedPresentationId: ""
    readonly property real videoPixelRatio: root.presentationRoot.Screen.devicePixelRatio || 1
    readonly property string pipLayout: root.session.presentationLayout
    readonly property bool cefPictureInPicture: root.session.pictureInPicture && (root.pipLayout === "cef" || root.cefSurfaceAvailable)
    readonly property string videoPresentationMode: root.fullscreen ||
        (!root.session.pictureInPicture && root.visible && root.session.view === App.ActivitySession.Activity &&
         root.Window.window !== null && root.Window.window.visibility !== Window.Hidden && root.Window.window.visibility !== Window.Minimized)
        ? "inline" : root.session.pictureInPicture && pictureWindow.visibility !== Window.Minimized ? "picture-in-picture" : "background"
    readonly property Item presentationRoot: root.session?.pictureInPicture
        ? pictureWindow.contentItem : root
    readonly property bool browserPresented: !root.destroying &&
        root.session !== null &&
        browser.error === "" &&
        root.session.bridge === root.bridge &&
        (root.session.pictureInPicture || (root.visible && root.session.view === App.ActivitySession.Activity)) &&
        root.presentationRoot.Window.window !== null && root.presentationRoot.Window.window.visibility !== Window.Hidden &&
        root.presentationRoot.Window.window.visibility !== Window.Minimized
    signal returnFromPictureInPictureRequested()
    objectName: "activityHost"

    App.NativeResizePump {
        window: root.presentationRoot.Window.window
        enabled: root.browserPresented && !root.fullscreen && !root.session.pictureInPicture
    }
    PictureInPicture {
        id: pictureWindow
        objectName: "activityPictureInPicture"
        presentationRequested: root.session.pictureInPicture && !root.destroying
        label: root.session.presentation.title || root.session.appName
        presentation: root.session.presentation
        layout: root.pipLayout
        audioState: root.session.localAudio
        audioMuteCallback: root.session.localAudio.token
            ? (token, muted) => root.session.setLocalAudioMuted(token, muted) : null
        actionCallback: (token, mediaId, actionId) => root.session.invokePresentationAction(token, mediaId, actionId)
        seekCallback: (token, mediaId, position) => root.session.seekPresentation(token, mediaId, position)
        positionCallback: () => root.session.presentationPosition()
        volumeCallback: (token, mediaId, value, muted) => root.session.localAudio.token
            ? root.session.setLocalAudioVolume(token, value) : root.session.setPresentationVolume(token, mediaId, value, muted)
        audioMuted: root.session.audioMuted
        audioSuppressed: root.session.audioSuppressed
        muteText: root.session.audioMuted ? qsTr("Unmute activity for me") : qsTr("Mute activity for me")
        stopText: qsTr("Leave activity")
        contentAspectRatio: root.pipLayout !== "video" || root.session.localVideo.lockAspectRatio === false ? 0
            : root.cefPictureInPicture ? root.session.localVideo.aspectRatio || 16 / 9 : root.exportedAspectRatio
        aspectRatioLocked: root.pipLayout === "video" && root.session.localVideo.lockAspectRatio !== false
        contentDraggable: true
        contentClickCallback: point => root.clickVideo(point)
        videoPlaying: root.pipLayout === "video" && root.session.pictureInPicture && pictureWindow.presenting &&
            (!root.session.localVideo.kind || root.session.localVideo.kind === "video")
        videoContent: root.cefPictureInPicture ? cefPictureContent : exportedPictureContent
        onVideoItemChanged: Qt.callLater(root.updateViewport)
        onWidthChanged: Qt.callLater(root.updateVideoPresentation)
        onHeightChanged: Qt.callLater(root.updateVideoPresentation)
        returnCallback: () => {
            root.exitFullscreen();
            root.returnFromPictureInPictureRequested();
        }
        muteCallback: muted => root.session.setAudioMuted(muted)
        stopCallback: () => root.session.leave()
        closeCallback: () => {
            root.exitFullscreen();
            root.session.setPictureInPicture(false);
        }
    }
    Component {
        id: cefPictureContent
        Item { objectName: "activityPictureInPictureCefContent" }
    }
    Component {
        id: exportedPictureContent
            ActivityPreviewContent {
                objectName: "activityPictureInPictureContent"
                session: root.clientSession
                media: root.media
                videoSinks: root.videoSinks
                channelId: root.session.audioChannelId
                serverId: root.session.audioServerId
                activityId: root.session.activityId
                active: root.session.pictureInPicture && pictureWindow.presenting
                continuous: true
                radius: 0
                fillMode: VideoOutput.PreserveAspectCrop
                loadingText: qsTr("Loading video…")
                unavailableText: qsTr("Video unavailable")
                onVideoSizeChanged: {
                    if (videoSize.width > 0 && videoSize.height > 0)
                        root.exportedAspectRatio = videoSize.width / videoSize.height;
                }
            }
    }
    App.StreamWindow {
        id: fullscreenWindow
        objectName: "activityFullscreenWindow"
        transientParent: root.presentationRoot.Window.window
        flags: Qt.Window | Qt.FramelessWindowHint
        color: Theme.bgPrimary
        fullscreenVisible: root.fullscreen && !root.destroying
        onDismissed: root.exitFullscreen()
    }
    Connections {
        target: fullscreenWindow
        function onVisibilityChanged(visibility) {
            if (!root.destroying && root.fullscreen && (visibility === Window.Hidden || visibility === Window.Minimized))
                root.exitFullscreen();
        }
        function onActiveChanged() {
            if (fullscreenWindow.active && root.fullscreen)
                browser.forceActiveFocus();
        }
    }
    Connections {
        target: root.Window.window
        function onVisibilityChanged(visibility) {
            if (!root.destroying && !root.session?.pictureInPicture &&
                (visibility === Window.Hidden || visibility === Window.Minimized))
                root.cancelPresentation();
        }
    }
    Connections {
        target: pictureWindow
        function onVisibilityChanged(visibility) {
            // Hiding the old PiP window during Return is a transfer, not loss
            // of the new main-window presentation.
            if (!root.destroying && root.session?.pictureInPicture &&
                (visibility === Window.Hidden || visibility === Window.Minimized))
                root.cancelPresentation();
        }
    }
    Shortcut {
        sequence: "Esc"
        context: Qt.ApplicationShortcut
        enabled: root.fullscreen
        onActivated: root.exitFullscreen()
    }
    Item {
        id: viewport
        objectName: "activityViewport"
        anchors.fill: parent
        clip: true
    }
    App.CefActivityBrowser {
        id: browser
        objectName: "activityBrowser"
        parent: viewport
        anchors.fill: parent
        visible: root.browserPresented
        opacity: root.pipLayout === "cef" || !root.cefSurfaceAvailable || (root.videoPresentationMode === "inline" &&
            (!root.session.localVideo.sourceId || root.session.localVideo.kind === "none")) ||
            (root.session.localVideo.surfaceId === root.requestedPresentationId &&
             root.session.localVideo.surfaceMode === root.videoPresentationMode) ? 1 : 0
        activities: root.session
        bridge: root.bridge
        videoResolution: root.media.activityVideoResolution
        videoFps: root.media.activityVideoFps
        backgroundColor: Theme.bgPrimary
        audioMuted: !root.session.audioEnabled
        videoWindow: root.session.pictureInPicture ? pictureWindow : null
        onVideoProfileChanged: Qt.callLater(root.updateVideoPresentation)
        onWidthChanged: Qt.callLater(root.updateVideoPresentation)
        onHeightChanged: Qt.callLater(root.updateVideoPresentation)
    }
    App.CefActivityFileDialog {
        browser: root.browserItem
    }
    Connections {
        target: browser
        function onErrorChanged() {
            if (!root.destroying && browser.error !== "") root.cancelPresentation();
        }
        function onFullscreenChanged() {
            root.updateViewport();
            if (!browser.fullscreen)
                Qt.callLater(root.restoreBrowserFocus);
        }
    }
    Text {
        parent: viewport
        anchors.centerIn: parent
        width: parent.width - Theme.space32
        visible: browser.error !== ""
        text: browser.error
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontMd
        wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }
    // The authorization browser uses an isolated context for each request.
    Loader {
        id: authorizationLoader
        objectName: "activityAuthorizationLoader"
        active: false
        sourceComponent: Component {
            App.ActivityAuthorizationWindow {
                authorization: root.authorization
                appName: root.session ? root.session.appName : ""
                transientParent: root.presentationRoot.Window.window
            }
        }
    }
    Timer {
        id: authorizationDisposal
        interval: 0
        onTriggered: {
            authorizationLoader.active = false;
            root.authorizationDisposalPending = false;
            root.updateAuthorizationWindow();
        }
    }
    Connections {
        target: root.authorization
        function onActiveChanged() {
            if (root.authorization && root.authorization.active && !root.browserPresented)
                root.cancelAuthorization(root.presentationCancellationReason());
            root.updateAuthorizationWindow();
        }
    }
    Connections {
        target: root.session
        function onAudioEnableBlocked() {
            if (root.session.pictureInPicture) pictureWindow.showAudioMutedHint();
        }
        function onVideoChanged() {
            if (root.session.localVideo.cefSurface === true) root.cefSurfaceAvailable = true;
            root.updateVideoPresentation();
        }
        function onPresentationChanged() {
            root.updateViewport();
            root.updateVideoPresentation();
        }
        function onVideoSurfaceRequestedChanged() { root.updateVideoPresentation(); }
        function onPreviewRequestedChanged() { root.updateVideoPresentation(); }
        function onBridgeChanged() {
            root.exitFullscreen();
            root.cancelAuthorization(App.ActivityAuthorization.BridgeChanged);
        }
        function onViewChanged() {
            root.exitFullscreen();
            root.updateViewport();
            if (root.session?.pictureInPicture)
                Qt.callLater(root.restoreBrowserFocus);
            if (root.session && root.session.view !== App.ActivitySession.Activity && !root.session.pictureInPicture) {
                root.cancelAuthorization(App.ActivityAuthorization.ViewChanged);
            }
        }
    }
    onVideoPresentationModeChanged: Qt.callLater(root.updateVideoPresentation)
    onVideoPixelRatioChanged: Qt.callLater(root.updateVideoPresentation)
    onCefPictureInPictureChanged: Qt.callLater(root.updateViewport)
    function updateVideoPresentation() {
        if (root.destroying || !root.session || root.session.bridge !== root.bridge) return;
        const scale = root.videoPixelRatio;
        const exported = root.session.videoSurfaceRequested || root.session.previewRequested;
        const size = root.media.activityVideoResolution;
        const width = root.videoPresentationMode === "background" ? 0 : Math.ceil(browser.width * scale);
        const height = root.videoPresentationMode === "background" ? 0 : Math.ceil(browser.height * scale);
        root.requestedPresentationId = root.session.setVideoPresentation(root.bridge, root.videoPresentationMode,
            Math.max(width, exported ? size.width : 0), Math.max(height, exported ? size.height : 0), root.media.activityVideoFps);
    }
    onBrowserPresentedChanged: {
        // Window transfer can briefly change visibility before the destination
        // is shown. Check the settled presentation before disposing authorization.
        Qt.callLater(root.updatePresentation);
    }
    onVisibleChanged: {
        if (!root.visible && !root.session?.pictureInPicture && !root.destroying) root.cancelPresentation();
    }
    function updatePresentation() {
        if (!root || root.destroying) return;
        if (!root.browserPresented) {
            root.cancelPresentation();
            return;
        }
        root.updateAuthorizationWindow();
    }
    function updateViewport() {
        if (root.destroying || !root.session || !viewport || !browser || root.session.bridge !== root.bridge) return;
        const destination = root.fullscreen ? fullscreenWindow.contentItem :
            root.cefPictureInPicture && pictureWindow.videoItem ? pictureWindow.videoItem : root;
        if (viewport.parent === destination) return;
        // A monitor's ShaderEffectSource holds a window reference to the
        // browser. Release all mirrors before moving it to another window.
        root.session.setVideoItem(root.bridge, null);
        viewport.parent = destination;
        root.session.setVideoItem(root.bridge, browser);
        root.updateVideoPresentation();
    }
    function cancelPresentation() {
        root.exitFullscreen();
        root.cancelAuthorization(root.presentationCancellationReason());
        root.updateAuthorizationWindow();
    }
    function updateAuthorizationWindow() {
        const needed = root.authorization !== null && root.authorization.active && root.browserPresented;
        if (needed && !root.authorizationDisposalPending) {
            authorizationLoader.active = true;
        } else if (!needed && authorizationLoader.active && !root.authorizationDisposalPending) {
            root.authorizationDisposalPending = true;
            authorizationDisposal.start();
        }
    }
    function cancelAuthorization(reason) {
        if (root.session)
            root.session.cancelAuthorization(reason);
        else if (root.authorization)
            root.authorization.cancel(reason);
    }
    function presentationCancellationReason() {
        if (root.destroying)
            return App.ActivityAuthorization.HostDestroyed;
        if (!root.session)
            return App.ActivityAuthorization.OwnerUnavailable;
        if (root.session.bridge !== root.bridge)
            return App.ActivityAuthorization.BridgeChanged;
        if (root.session.view !== App.ActivitySession.Activity && !root.session.pictureInPicture)
            return App.ActivityAuthorization.ViewChanged;
        const owner = root.presentationRoot.Window.window;
        if (!owner)
            return App.ActivityAuthorization.OwnerUnavailable;
        if (owner.visibility === Window.Hidden || owner.visibility === Window.Minimized)
            return App.ActivityAuthorization.OwnerHidden;
        return App.ActivityAuthorization.HostHidden;
    }
    function canAcceptFileDialog(request) { return false; }
    function clickVideo(point) {
        if (root.pipLayout !== "video") return;
        if (root.cefPictureInPicture) {
            browser.clickVideo(Qt.point(point.x / pictureWindow.width, point.y / pictureWindow.height));
            return;
        }
        const content = pictureWindow.videoItem as ActivityPreviewContent;
        if (!content?.hasFrame) return;
        const rect = content.contentRect;
        if (rect.width <= 0 || rect.height <= 0 || point.x < rect.x || point.y < rect.y ||
            point.x >= rect.x + rect.width || point.y >= rect.y + rect.height) return;
        browser.clickVideo(Qt.point((point.x - rect.x) / rect.width, (point.y - rect.y) / rect.height));
    }
    function canOpenExternalUrl(url, initiated) {
        return initiated && root.browserPresented && root.session.allowExternalOpen(url, root.bridge);
    }
    function restoreFullscreen() {
        browser.exitFullscreen();
    }
    function restoreBrowserFocus() {
        if (!root || root.destroying || root.fullscreen || !root.browserPresented)
            return;
        const owner = root.presentationRoot.Window.window;
        if (owner && owner.visibility !== Window.Hidden && owner.visibility !== Window.Minimized) {
            owner.requestActivate();
            if (root.session.pictureInPicture)
                pictureWindow.videoItem?.forceActiveFocus();
            else
                browser.forceActiveFocus();
        }
    }
    function exitFullscreen() {
        if (root.fullscreen)
            root.restoreFullscreen();
    }
    Component.onCompleted: {
        root.authorization = root.session.authorization;
        root.session.setPresentationWindow(root.bridge, pictureWindow);
        root.updateViewport();
        root.session.setVideoItem(root.bridge, browser);
        root.cefSurfaceAvailable = root.session.localVideo.cefSurface === true;
        root.updateVideoPresentation();
        root.updateAuthorizationWindow();
    }
    Component.onDestruction: {
        root.destroying = true;
        if (root.session)
            root.session.setPresentationWindow(root.bridge, null);
        if (root.session)
            root.session.setVideoItem(root.bridge, null);
        if (viewport.parent === fullscreenWindow.contentItem)
            viewport.parent = null;
        browser.exitFullscreen();
        root.cancelAuthorization(App.ActivityAuthorization.HostDestroyed);
        if (root.session) {
            if (root.session.bridge === root.bridge)
                root.session.setPictureInPicture(false);
        }
    }
}
