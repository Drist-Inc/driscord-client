pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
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
    readonly property bool hasFrame: boundSinkId !== "" && frameReceived && video.hasFrame
    property bool frameReceived: false
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property size videoSize: Qt.size(video.sourceRect.width, video.sourceRect.height)
    readonly property rect contentRect: video.contentRect
    property string boundSinkId: ""
    property App.VideoSinks boundVideoSinks: null

    signal frameArrived

    objectName: "videoSurface"
    implicitHeight: width * 9 / 16
    color: Theme.bgDeepest
    radius: Theme.radiusControl
    clip: true
    layer.enabled: root.hasFrame && root.radius > 0 && GraphicsInfo.api !== GraphicsInfo.Software
    layer.effect: MultiEffect {
        maskEnabled: true
        maskSource: frameMask
        maskThresholdMin: 0.5
        maskSpreadAtMin: 1.0
    }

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
        visible: root.hasFrame
    }

    Connections {
        target: video
        function onVideoFrameChanged() {
            root.frameReceived = video.hasFrame;
            if (video.hasFrame)
                root.frameArrived();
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
    Item {
        visible: false
        Rectangle {
            id: frameMask
            width: root.width
            height: root.height
            radius: root.radius
            color: Theme.mask
            layer.enabled: root.layer.enabled
        }
    }

    function releaseSink() {
        root.frameReceived = false;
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
