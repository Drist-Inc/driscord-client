pragma ComponentBehavior: Bound
import QtQuick
import driscord

AttachmentFrame {
    id: root

    objectName: "imageAttachment"
    openLabel: qsTr("Open image %1").arg(root.attachment.name)
    mediaActive: root.available && root.gif && root.loaded && root.playbackRequested
    moving: root.mediaItem !== null && (root.mediaItem as AnimatedImage).status === AnimatedImage.Ready
    onMediaStopping: {
        const animation = root.mediaItem as AnimatedImage;
        if (animation)
            animation.playing = false;
    }
    media: AnimatedImage {
        objectName: "attachmentAnimation"
        visible: root.moving
        source: root.loaded ? root.attachment.source : ""
        playing: root.available && root.active && root.playbackRequested
        fillMode: Image.PreserveAspectFit
        autoTransform: true
        // Keeping every decoded frame of a long GIF costs more than decoding it again.
        cache: false
    }
}
