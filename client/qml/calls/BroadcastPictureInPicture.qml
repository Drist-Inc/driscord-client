pragma ComponentBehavior: Bound
import QtQuick
import QtMultimedia
import driscord
import driscord as App

PictureInPicture {
    id: root
    required property App.Call call
    required property App.VideoSinks videoSinks
    property BroadcastSurface tile: null
    audioMuted: false
    layout: "video"
    property real volumePercent: 100
    presentation: ({ token: "broadcast", mediaId: root.call.pictureInPictureKey,
        volume: { value: root.volumePercent, maximum: 200, muted: root.audioMuted } })
    volumeCallback: (token, mediaId, value, muted) => {
        if (!root.call || mediaId !== root.call.pictureInPictureKey) return;
        root.call.setStreamVolume(mediaId, value / 100);
        root.call.setStreamMuted(mediaId, muted);
    }
    signal returnRequested()

    objectName: "broadcastPictureInPicture"
    label: root.tile ? qsTr("%1's stream").arg(root.tile.label) : ""
    muteText: root.audioMuted ? qsTr("Unmute stream") : qsTr("Mute stream")
    stopText: qsTr("Stop watching")
    videoPlaying: root.tile?.hasFrame ?? false
    contentDraggable: true
    contentAspectRatio: 16 / 9
    returnCallback: () => root.returnRequested()
    muteCallback: muted => root.call.setStreamMuted(root.call.pictureInPictureKey, muted)
    stopCallback: () => root.call.leaveStream(root.call.pictureInPictureKey)
    closeCallback: () => { if (root.call) root.call.pictureInPictureKey = ""; }

    Component.onCompleted: root.refreshSound()
    Connections {
        target: root.call
        function onStreamSoundChanged() { root.refreshSound() }
        function onPictureInPictureChanged() { root.refreshSound() }
    }
    function refreshSound() {
        root.audioMuted = root.call ? root.call.streamMuted(root.call.pictureInPictureKey) : false;
        root.volumePercent = root.call ? root.call.streamVolume(root.call.pictureInPictureKey) * 100 : 100;
    }

    videoContent: Component {
        Item {
            Repeater {
                id: tiles
                onItemAdded: (index, item) => root.tile = item as BroadcastSurface
                onItemRemoved: (index, item) => {
                    if (root.tile === item) root.tile = null;
                }
                model: App.BroadcastTiles {
                    tiles: root.call.tiles
                    key: root.call.pictureInPictureKey
                }
                delegate: BroadcastSurface {
                    objectName: "pictureInPictureTile"
                    anchors.fill: parent
                }
            }
        }
    }

    component BroadcastSurface: VideoSurface {
        id: surface
        required property string key
        required property string label
        required property bool screenPaused
        // sinkId is supplied by the filtered tile model, as in the call stage.
        required sinkId
        onVideoSizeChanged: {
            if (surface.videoSize.width > 0 && surface.videoSize.height > 0)
                root.contentAspectRatio = surface.videoSize.width / surface.videoSize.height;
        }
        videoSinks: root.videoSinks
        active: root.presenting
        radius: 0
        fillMode: VideoOutput.PreserveAspectCrop
        loading: !surface.hasFrame && !surface.screenPaused
        statusText: surface.screenPaused ? qsTr("Stream paused")
            : root.call.state === App.Call.Reconnecting ? qsTr("Reconnecting…") : qsTr("Loading stream…")
        onActiveChanged: reportViewport()
        onWidthChanged: viewportReport.restart()
        onHeightChanged: viewportReport.restart()
        onKeyChanged: reportViewport()
        Connections {
            target: root
            function onDevicePixelRatioChanged() { surface.reportViewport() }
        }
        Timer {
            id: viewportReport
            interval: Theme.animSlow
            onTriggered: surface.reportViewport()
        }
        Component.onCompleted: reportViewport()
        Component.onDestruction: {
            if (root.call) root.call.setTileViewport(surface, App.TileKind.Stream, surface.key, 0, 0);
        }
        function reportViewport() {
            if (!root.call) return;
            root.call.setTileViewport(surface, App.TileKind.Stream, surface.key,
                surface.active ? Math.ceil(surface.width * root.devicePixelRatio) : 0,
                surface.active ? Math.ceil(surface.height * root.devicePixelRatio) : 0);
        }
    }
}
