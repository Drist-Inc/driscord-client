pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

// Seek, time and volume of the chat's player, for the attachment it holds.
RowLayout {
    id: root

    required property AttachmentPlayer player

    // A video bar reads "0:14 / 0:52" before the slider; a music card puts
    // the two times around it.
    property bool combinedTime: false
    readonly property bool browserVideo: root.combinedTime && root.player.browserVideo
    readonly property bool keyboardFocus: seek.visualFocus || mute.visualFocus || volume.visualFocus || (root.browserVideo && seek.pressed)
    readonly property real displayedPosition: (seek.browserScrubbing || (seek.pressed && !root.combinedTime)) && seek.attachmentAtPress === root.player.attachmentId
        ? seek.requestedPosition : root.browserVideo ? root.player.seekPosition : root.player.timelinePosition

    spacing: Theme.space8

    Text {
        objectName: "playbackTime"
        textFormat: Text.PlainText
        text: root.combinedTime ? qsTr("%1 / %2").arg(root.clock(root.displayedPosition)).arg(root.clock(root.player.seekDuration)) : root.clock(root.displayedPosition)
        color: Theme.textNormal
        font.pixelSize: Theme.fontCaption
        // The width of the longest reading, so the slider does not breathe with the digits.
        Layout.minimumWidth: timeWidth.width

        TextMetrics {
            id: timeWidth
            font.pixelSize: Theme.fontCaption
            text: root.combinedTime ? qsTr("%1 / %2").arg(root.clock(root.player.seekDuration)).arg(root.clock(root.player.seekDuration)) : root.clock(root.player.seekDuration)
        }
    }
    Track {
        id: seek
        objectName: "playbackSeek"
        property real requestedPosition: 0
        property real attachmentAtPress: -1
        property bool movedDuringPress: false
        property bool browserScrubbing: false
        from: 0
        to: Math.max(1, root.player.seekDuration)
        stepSize: root.browserVideo ? 0 : 1000
        enabled: (root.player.seekable || (root.browserVideo && root.player.seekDuration > 0))
            && (root.player.timelineReady || root.player.pendingSeekPosition >= 0)
        Layout.fillWidth: true
        Accessible.name: qsTr("Seek")
        Keys.onPressed: event => {
            if (!root.browserVideo || (event.key !== Qt.Key_Left && event.key !== Qt.Key_Right)) {
                event.accepted = false;
                return;
            }
            const forwards = (event.key === Qt.Key_Right) !== seek.mirrored;
            root.seekTo(root.player.seekPosition + (forwards ? 1000 : -1000));
            event.accepted = true;
        }
        Binding {
            target: seek
            property: "value"
            value: root.player.seekPosition
            when: !seek.pressed && !seek.browserScrubbing
            restoreMode: Binding.RestoreNone
        }
        onPressedChanged: {
            if (pressed) {
                requestedPosition = value;
                attachmentAtPress = root.player.attachmentId;
                movedDuringPress = false;
                browserScrubbing = root.browserVideo;
            } else {
                if (movedDuringPress && enabled && attachmentAtPress === root.player.attachmentId)
                    root.seekTo(requestedPosition);
                // Follow playback only after submitting the new pointer position.
                browserScrubbing = false;
            }
        }
        onMoved: {
            if (pressed) {
                requestedPosition = value;
                movedDuringPress = true;
            } else {
                root.seekTo(value);
            }
        }
    }
    Text {
        objectName: "playbackDuration"
        textFormat: Text.PlainText
        visible: !root.combinedTime
        text: root.clock(root.player.seekDuration)
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
    }
    IconButton {
        id: mute
        objectName: "playbackMute"
        implicitWidth: 28
        implicitHeight: 28
        iconSize: 16
        icon.source: root.player.muted ? "qrc:/icons/volume-x.svg" : "qrc:/icons/volume.svg"
        ToolTip.visible: hovered
        ToolTip.text: root.player.muted ? qsTr("Unmute") : qsTr("Mute")
        Accessible.name: ToolTip.text
        onClicked: root.player.muted = !root.player.muted
    }
    Track {
        id: volume
        objectName: "playbackVolume"
        from: 0
        to: 1
        value: root.player.muted ? 0 : root.player.volume
        Layout.preferredWidth: 56
        Accessible.name: qsTr("Volume")
        onMoved: {
            root.player.muted = false;
            root.player.volume = value;
        }
    }

    component Track: DiscordSlider {
        id: track
        background: Rectangle {
            x: track.leftPadding
            y: track.topPadding + track.availableHeight / 2 - height / 2
            implicitWidth: 56
            implicitHeight: 4
            width: track.availableWidth
            height: implicitHeight
            radius: height / 2
            color: Theme.neutral
            Rectangle {
                width: track.visualPosition * parent.width
                height: parent.height
                radius: height / 2
                color: Theme.brand
            }
        }
    }

    function seekTo(position: real) {
        root.player.requestSeek(position);
    }

    function clock(milliseconds: int): string {
        const seconds = Math.floor(Math.max(0, milliseconds) / 1000);
        const minutes = Math.floor(seconds / 60);
        const tail = String(seconds % 60).padStart(2, "0");
        if (minutes < 60)
            return minutes + ":" + tail;
        return Math.floor(minutes / 60) + ":" + String(minutes % 60).padStart(2, "0") + ":" + tail;
    }
}
