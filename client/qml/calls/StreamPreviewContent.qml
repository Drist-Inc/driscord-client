pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    required property App.Call call
    required property App.Session session
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.AvatarTint avatarTint
    required property string key
    required property string label
    required property string avatarUrl
    required property bool isYou
    property QtObject previewOwner: root
    property bool active: true
    property bool inCall: true
    property int channelId: -1
    property bool timedOut: false
    readonly property bool previewActive: active && visible && (inCall ? call !== null && call.connected : channelId >= 0 && session !== null) && (root.Window.window === null || (root.Window.window.visible && root.Window.window.visibility !== Window.Minimized))
    readonly property bool hasFrame: surface.hasFrame
    readonly property bool framesRequested: previewActive && !timedOut && (!media.dynamicStreamPreviewDisabled || !hasFrame)
    readonly property string boundSinkId: surface.boundSinkId
    property App.Call requestedCall: null
    property App.Session requestedSession: null

    signal watchRequested
    signal joinRequested

    spacing: Theme.space8

    onPreviewActiveChanged: {
        if (previewActive)
            timedOut = false;
        updatePreview();
    }
    onKeyChanged: {
        timedOut = false;
        updatePreview();
    }
    onInCallChanged: updatePreview()
    onChannelIdChanged: updatePreview()
    onCallChanged: requestFrames()
    onSessionChanged: requestFrames()
    onFramesRequestedChanged: requestFrames()
    Component.onCompleted: updatePreview()
    Component.onDestruction: releasePreview()

    Timer {
        objectName: "previewFirstFrameTimeout"
        interval: 5000
        running: root.framesRequested && !root.hasFrame
        onTriggered: root.timedOut = true
    }

    RowLayout {
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            text: qsTr("Сейчас стримит")
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                weight: Font.Medium
            }
            Layout.fillWidth: true
        }
        LivePill {}
    }

    VideoSurface {
        id: surface
        objectName: "streamPreviewFrame"
        Layout.fillWidth: true
        Layout.preferredHeight: width * 9 / 16
        videoSinks: root.videoSinks
        sinkId: "preview:" + root.key
        active: root.previewActive
        videoObjectName: "streamPreviewVideo"
        loading: root.framesRequested && !root.hasFrame
        statusText: !root.inCall || (root.call && root.call.connected) ? root.timedOut ? qsTr("Превью недоступно") : qsTr("Загружаем превью…") : qsTr("Подключаемся…")
        placeholder: Component {
            AvatarBox {
                avatarTint: root.avatarTint
                size: Math.round(Theme.serverIconSize / 1.5)
                displayName: root.label
                avatarUrl: root.avatarUrl
            }
        }
    }

    DiscordButton {
        id: watchButton
        objectName: "previewWatchButton"
        variant: root.inCall ? "neutral" : "primary"
        text: !root.inCall ? qsTr("Войти в комнату") : root.isYou ? qsTr("Открыть свой стрим") : qsTr("Смотреть стрим")
        enabled: !root.inCall || (root.call !== null && root.call.connected)
        implicitHeight: Theme.controlHeightCompact
        font.pixelSize: Theme.fontCaption
        Layout.fillWidth: true
        contentItem: RowLayout {
            spacing: Theme.space8
            Item {
                Layout.fillWidth: true
            }
            IconBox {
                source: "qrc:/icons/monitor.svg"
                color: watchButton.enabled ? Theme.textOnAccent : Theme.textFaint
                size: Theme.space16
            }
            Text {
                text: watchButton.text
                textFormat: Text.PlainText
                font: watchButton.font
                color: watchButton.enabled ? Theme.textOnAccent : Theme.textFaint
                elide: Text.ElideRight
                Layout.maximumWidth: Math.max(0, watchButton.availableWidth - Theme.space32)
            }
            Item {
                Layout.fillWidth: true
            }
        }
        background: Rectangle {
            radius: Theme.radiusControl
            color: watchButton.enabled ? Theme.green : Theme.divider
            opacity: watchButton.down ? 0.75 : watchButton.hovered ? 0.85 : 1
        }
        onClicked: {
            if (root.inCall) {
                root.call.openStream(root.key);
                root.watchRequested();
            } else {
                root.joinRequested();
            }
        }
    }

    function requestFrames() {
        const nextCall = root.framesRequested && root.inCall ? root.call : null;
        const nextSession = root.framesRequested && !root.inCall ? root.session : null;
        if (root.requestedCall && root.requestedCall !== nextCall)
            root.requestedCall.setStreamPreview(root.previewOwner, "");
        if (root.requestedSession && root.requestedSession !== nextSession)
            root.requestedSession.setRoomStreamPreview(root.previewOwner, -1, "");
        root.requestedCall = nextCall;
        root.requestedSession = nextSession;
        if (nextCall)
            nextCall.setStreamPreview(root.previewOwner, root.key);
        if (nextSession)
            nextSession.setRoomStreamPreview(root.previewOwner, root.channelId, root.key);
    }

    function updatePreview() {
        requestFrames();
    }

    function releasePreview() {
        surface.releaseSink();
        if (root.requestedCall)
            root.requestedCall.setStreamPreview(root.previewOwner, "");
        if (root.requestedSession)
            root.requestedSession.setRoomStreamPreview(root.previewOwner, -1, "");
        root.requestedCall = null;
        root.requestedSession = null;
    }
}
