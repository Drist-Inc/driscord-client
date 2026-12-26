pragma ComponentBehavior: Bound
import QtQuick
import QtMultimedia
import driscord

AttachmentFrame {
    id: root

    objectName: "animationAttachment"
    openLabel: qsTr("Open GIF %1").arg(root.attachment.name)
    mediaActive: root.available && root.loaded && root.playbackRequested
    moving: root.mediaItem !== null && (root.mediaItem as AnimationStage).shown
    onMediaStopping: {
        const animation = root.mediaItem as AnimationStage;
        if (animation)
            animation.pause();
    }
    media: AnimationStage {}

    component AnimationStage: Item {
        id: surface

        property bool shown: false

        function pause() {
            player.pause();
        }

        MediaPlayer {
            id: player
            objectName: "animationPlayer"

            readonly property bool wanted: root.available && root.active && root.loaded && root.playbackRequested

            source: root.attachment.source
            loops: MediaPlayer.Infinite
            videoOutput: output
            onWantedChanged: player.sync()
            onMediaStatusChanged: player.sync()
            onPlaybackStateChanged: {
                if (player.playbackState === MediaPlayer.PlayingState)
                    surface.shown = true;
            }
            Component.onCompleted: player.sync()

            function sync() {
                if (!player.wanted)
                    player.pause();
                else if (player.mediaStatus !== MediaPlayer.NoMedia && player.mediaStatus !== MediaPlayer.InvalidMedia)
                    player.play();
            }
        }
        VideoOutput {
            id: output
            objectName: "animationOutput"
            anchors.fill: parent
            visible: surface.shown
            fillMode: VideoOutput.PreserveAspectFit
        }
    }
}
