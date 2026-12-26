pragma ComponentBehavior: Bound
import QtQuick
import QtMultimedia
import driscord
import driscord as App

Item {
    id: root

    required property App.Session session
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property int channelId
    required property int serverId
    required property string activityId
    property bool active: true
    property bool continuous: false
    property real radius: Theme.radiusControl
    property int fillMode: VideoOutput.PreserveAspectFit
    property string loadingText: qsTr("Загружаем превью…")
    property string unavailableText: qsTr("Превью недоступно")
    property bool timedOut: false
    property int producer: 0
    property string producerKey: ""
    property App.Session requestedSession: null
    readonly property bool previewActive: root.active && root.visible && root.activityId !== "" && root.channelId >= 0 && (root.Window.window === null || (root.Window.window.visible && root.Window.window.visibility !== Window.Minimized))
    readonly property bool hasFrame: surface.hasFrame
    readonly property size videoSize: surface.videoSize
    readonly property rect contentRect: surface.contentRect
    readonly property bool framesRequested: root.previewActive && (root.continuous || !root.timedOut) && (root.continuous || !root.media.dynamicStreamPreviewDisabled || !root.hasFrame)

    objectName: "activityPreviewContent"
    implicitHeight: width * 9 / 16

    onPreviewActiveChanged: {
        if (previewActive)
            timedOut = false;
        else
            producer = 0;
        requestFrames();
    }
    onActivityIdChanged: {
        timedOut = false;
        producer = 0;
        requestFrames();
    }
    onChannelIdChanged: requestFrames()
    onServerIdChanged: requestFrames()
    onSessionChanged: requestFrames()
    onFramesRequestedChanged: requestFrames()
    Component.onCompleted: requestFrames()
    Component.onDestruction: releasePreview()

    VideoSurface {
        id: surface
        objectName: "activityPreviewFrame"
        anchors.fill: parent
        radius: root.radius
        fillMode: root.fillMode
        videoSinks: root.videoSinks
        sinkId: "preview:activity:" + root.activityId
        active: root.previewActive
        videoObjectName: "activityPreviewVideo"
        loading: root.framesRequested && !root.hasFrame
        statusText: root.timedOut ? root.unavailableText : root.loadingText
        onFrameArrived: {
            root.timedOut = false;
            if (previewTimeout && root.framesRequested)
                previewTimeout.restart();
        }
    }

    Timer {
        id: previewTimeout
        objectName: "activityPreviewFirstFrameTimeout"
        interval: 5000
        running: root.framesRequested
        onTriggered: {
            const next = root.session.setRoomActivityPreview(root, root.serverId, root.channelId, root.activityId, root.producer + 1);
            if (next !== "") {
                root.producer += 1;
                root.producerKey = next;
                restart();
            } else {
                root.timedOut = true;
                if (root.continuous) {
                    root.producer = 0;
                    root.requestFrames();
                    restart();
                } else {
                    surface.releaseSink();
                    surface.updateBinding();
                }
            }
        }
    }

    // Keep the chosen producer current when a participant leaves the activity.
    Timer {
        interval: 1000
        repeat: true
        running: root.framesRequested
        onTriggered: root.requestFrames()
    }

    function requestFrames() {
        const next = root.framesRequested ? root.session : null;
        if (root.requestedSession && root.requestedSession !== next)
            root.requestedSession.setRoomActivityPreview(root, -1, -1, "");
        root.requestedSession = next;
        let key = next ? next.setRoomActivityPreview(root, root.serverId, root.channelId, root.activityId, root.producer) : "";
        if (next && key === "" && root.producer > 0) {
            root.producer = 0;
            key = next.setRoomActivityPreview(root, root.serverId, root.channelId, root.activityId, 0);
        }
        if (root.producerKey !== key) {
            root.producerKey = key;
            if (previewTimeout && root.framesRequested)
                previewTimeout.restart();
        }
    }

    function releasePreview() {
        surface.releaseSink();
        if (root.requestedSession)
            root.requestedSession.setRoomActivityPreview(root, -1, -1, "");
        root.requestedSession = null;
        root.producerKey = "";
    }
}
