pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.VideoSinks videoSinks
    property string sinkId: ""
    property bool active: true
    property bool loading: false
    property string statusText: ""
    property Component placeholder: null
    property string videoObjectName: "surfaceVideo"
    property int fillMode: App.FusedVideoOutput.PreserveAspectFit
    readonly property bool hasFrame: boundSinkId !== "" && video.hasFrame
    readonly property PictureInPicture pipWindow: root.Window.window as PictureInPicture
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property size videoSize: Qt.size(video.sourceRect.width, video.sourceRect.height)
    readonly property rect contentRect: video.contentRect
    property string boundSinkId: ""
    property App.VideoSinks boundVideoSinks: null

    signal frameArrived

    objectName: "videoSurface"
    implicitHeight: width * 9 / 16
    color: root.pipWindow ? "transparent" : Theme.bgDeepest
    radius: Theme.radiusControl
    clip: true

    onActiveChanged: updateBinding()
    onSinkIdChanged: updateBinding()
    onVideoSinksChanged: updateBinding()
    Component.onCompleted: updateBinding()
    Component.onDestruction: releaseSink()

    App.FusedVideoOutput {
        id: video
        objectName: root.videoObjectName
        anchors.fill: parent
        fillMode: root.fillMode
        cornerRadius: root.pipWindow?.videoRadius ?? root.radius
        visible: root.hasFrame
        onHasFrameChanged: {
            // Preview producer watchdogs need every arrival, including the first after a clear.
            if (root.boundSinkId.startsWith("preview:")) {
                if (hasFrame)
                    video.videoFrameChanged.connect(root.frameArrived);
                else
                    video.videoFrameChanged.disconnect(root.frameArrived);
            } else if (hasFrame) {
                root.frameArrived();
            }
        }
    }

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.max(0, parent.width - Theme.space24)
        spacing: Theme.space8
        visible: !root.hasFrame
        Loader {
            sourceComponent: root.placeholder
            Layout.alignment: Qt.AlignHCenter
        }
        BusyIndicator {
            visible: root.loading && !root.hasFrame
            running: visible && root.windowVisible
            implicitWidth: Theme.space24
            implicitHeight: implicitWidth
            Layout.alignment: Qt.AlignHCenter
        }
        Text {
            text: root.statusText
            textFormat: Text.PlainText
            visible: text !== ""
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
    function releaseSink() {
        if (root.boundVideoSinks && root.boundSinkId !== "")
            root.boundVideoSinks.unregisterSink(root.boundSinkId, video);
        root.boundSinkId = "";
        root.boundVideoSinks = null;
    }

    function updateBinding() {
        if (!video)
            return;
        const next = root.active ? root.sinkId : "";
        if (next === root.boundSinkId && root.boundVideoSinks === root.videoSinks)
            return;
        releaseSink();
        if (next !== "" && root.videoSinks) {
            root.boundSinkId = next;
            root.boundVideoSinks = root.videoSinks;
            root.boundVideoSinks.registerSink(next, video);
        }
    }
}
