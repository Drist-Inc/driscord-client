pragma ComponentBehavior: Bound
import QtQuick
import QtMultimedia
import driscord
import driscord as App

// A message that is only a link to a GIF of the search provider, played
// straight from the provider while in sight in an active window. The frame
// takes the size the link carries, so the row keeps its height while the
// media loads.
Item {
    id: root

    required property var linked
    required property App.Messages messages

    // In sight, in an active window: the GIF plays only then.
    property bool active: true
    property bool available: true
    property real maxWidth: 400
    property bool manuallyRequested: false
    property string displayedUrl: ""
    property bool initialized: false

    readonly property bool sized: root.linked.width > 0 && root.linked.height > 0
    readonly property real boxWidth: Math.min(400, root.maxWidth)
    readonly property real fit: root.sized ? Math.min(1, root.boxWidth / root.linked.width, 300 / root.linked.height) : 1
    readonly property bool shown: ((stage.item as Movie)?.shown ?? false) || ((stage.item as AnimatedImage)?.status === AnimatedImage.Ready)
    readonly property bool wanted: root.available && root.active
        && (root.manuallyRequested || (root.messages.autoPlayMedia && !Theme.reducedMotion))

    objectName: "linkedGif"
    implicitWidth: root.sized ? Math.max(1, Math.round(root.linked.width * root.fit)) : Math.min(320, root.boxWidth)
    implicitHeight: root.sized ? Math.max(1, Math.round(root.linked.height * root.fit)) : 180
    enabled: root.available
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: qsTr("Play GIF")
    Accessible.onPressAction: root.play()
    Keys.onReturnPressed: root.play()
    Keys.onSpacePressed: root.play()
    Component.onCompleted: {
        root.initialized = true;
        root.sync();
    }
    Component.onDestruction: root.stopMedia()
    onWantedChanged: root.sync()
    onLinkedChanged: {
        if (root.displayedUrl !== root.linked.url) {
            root.displayedUrl = root.linked.url;
            root.manuallyRequested = false;
        }
    }

    RoundedClip {
        anchors.fill: parent

        Rectangle {
            objectName: "linkedGifPlaceholder"
            anchors.fill: parent
            visible: !root.shown
            color: Theme.bgSecondary
        }
        // Until the clip plays, the still the link carries stands in for it.
        Image {
            objectName: "linkedGifStill"
            anchors.fill: parent
            visible: !root.shown
            source: root.linked.still ?? ""
            sourceSize: Qt.size(400 * Screen.devicePixelRatio, 300 * Screen.devicePixelRatio)
            fillMode: Image.PreserveAspectFit
            asynchronous: true
        }
        Loader {
            id: stage
            anchors.fill: parent
            active: false
            sourceComponent: root.linked.kind === "picture" ? picture : movie
        }
        Rectangle {
            objectName: "linkedGifPlayButton"
            visible: !root.wanted
            anchors.centerIn: parent
            width: 48
            height: 48
            radius: height / 2
            color: Theme.overlayPanel

            IconBox {
                anchors.centerIn: parent
                source: "qrc:/icons/play.svg"
                color: Theme.textOnAccent
                size: 24
            }
        }
        Component {
            id: picture
            AnimatedImage {
                objectName: "linkedGifPicture"
                source: root.linked.url
                playing: root.wanted
                fillMode: Image.PreserveAspectFit
                // Keeping every decoded frame of a long GIF costs more than decoding it again.
                cache: false
            }
        }
        Component {
            id: movie
            Movie {}
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.play()
    }
    Rectangle {
        anchors.fill: parent
        visible: root.activeFocus
        radius: Theme.radiusControl
        color: "transparent"
        border {
            width: 2
            color: Theme.focusRing
        }
    }

    function play() {
        if (root.available)
            root.manuallyRequested = true;
    }

    function sync() {
        if (!root.initialized)
            return;
        // Stop before Loader invalidates the current item's bindings.
        if (!root.wanted)
            root.stopMedia();
        stage.active = root.wanted;
    }

    function stopMedia() {
        if (!stage)
            return;
        const picture = stage.item as AnimatedImage;
        if (picture)
            picture.playing = false;
        const movie = stage.item as Movie;
        if (movie)
            movie.pause();
    }

    component Movie: Item {
        id: surface

        property bool shown: false

        function pause() {
            player.pause();
        }

        MediaPlayer {
            id: player
            objectName: "linkedGifPlayer"
            source: root.linked.url
            loops: MediaPlayer.Infinite
            videoOutput: output
            onMediaStatusChanged: player.sync()
            onPlaybackStateChanged: {
                if (player.playbackState === MediaPlayer.PlayingState)
                    surface.shown = true;
            }
            Component.onCompleted: player.sync()

            function sync() {
                if (!root.wanted)
                    player.pause();
                else if (player.mediaStatus !== MediaPlayer.NoMedia && player.mediaStatus !== MediaPlayer.InvalidMedia)
                    player.play();
            }
        }
        Connections {
            target: root
            function onWantedChanged() {
                player.sync();
            }
        }
        VideoOutput {
            id: output
            objectName: "linkedGifOutput"
            anchors.fill: parent
            visible: surface.shown
            fillMode: VideoOutput.PreserveAspectFit
        }
    }
}
