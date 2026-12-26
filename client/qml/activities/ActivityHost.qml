pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

Loader {
    id: root
    required property App.ActivitySession session
    required property App.ActivityBridge bridge
    required property App.Session clientSession
    required property App.Media media
    required property App.VideoSinks videoSinks
    property bool componentReady: false
    readonly property var host: root.item
    readonly property bool fullscreen: root.host ? root.host.fullscreen : false
    readonly property bool browserPresented: root.host ? root.host.browserPresented : false
    signal returnFromPictureInPictureRequested()
    readonly property url hostSource: Qt.resolvedUrl("CefActivityHost.qml")
    objectName: "activityHostLoader"
    asynchronous: true

    Connections {
        target: root.host
        function onReturnFromPictureInPictureRequested() { root.returnFromPictureInPictureRequested() }
    }

    onHostSourceChanged: if (root.componentReady) root.loadHost()
    Component.onCompleted: {
        root.componentReady = true;
        root.loadHost();
    }
    function loadHost() {
        root.setSource(root.hostSource, {session: root.session, bridge: root.bridge,
            clientSession: root.clientSession, media: root.media, videoSinks: root.videoSinks});
    }
    function canAcceptFileDialog(request) { return root.host ? root.host.canAcceptFileDialog(request) : false; }
    function canOpenExternalUrl(url, initiated) { return root.host ? root.host.canOpenExternalUrl(url, initiated) : false; }
    function presentationCancellationReason() {
        return root.host && typeof root.host.presentationCancellationReason === "function"
            ? root.host.presentationCancellationReason() : App.ActivityAuthorization.HostHidden;
    }
    function restoreFullscreen() { if (root.host) root.host.restoreFullscreen(); }
    function exitFullscreen() { if (root.host) root.host.exitFullscreen(); }
    function updateAuthorizationWindow() { if (root.host) root.host.updateAuthorizationWindow(); }
    function installRelay() {
        if (root.host && typeof root.host.installRelay === "function") root.host.installRelay();
    }
    function capturePreview() {
        if (root.host && typeof root.host.capturePreview === "function") root.host.capturePreview();
    }
    function captureVideoRect() {
        if (root.host && typeof root.host.captureVideoRect === "function") root.host.captureVideoRect();
    }
}
