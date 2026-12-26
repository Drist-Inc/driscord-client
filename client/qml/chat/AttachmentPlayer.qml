import QtQuick
import QtMultimedia
import driscord

// The chat's one player. Rows bind their controls to it while it holds their
// attachment, so music outlives the row that started it and starting another
// attachment takes the player from the previous one.
AttachmentMediaPlayer {
    id: root

    // The attachment the player holds: playing, paused or still downloading. -1 for none.
    property real attachmentId: -1
    property alias volume: output.volume
    property alias muted: output.muted
    property bool automatic: false
    property bool mobile: Platform.isMobile
    property bool scrolling: false
    property bool automaticPaused: false
    property bool manualMuted: false
    property real pendingSeekPosition: -1
    property real pendingSeekDuration: 0
    property string pendingSeekSource: ""
    readonly property bool browserVideo: Platform.isWeb && root.source.toString().startsWith("blob:")
    // Qt can retain the previous duration while loading a replacement source.
    readonly property bool timelineReady: root.source.toString() !== "" && root.mediaStatus !== MediaPlayer.NoMedia
        && root.mediaStatus !== MediaPlayer.LoadingMedia && root.mediaStatus !== MediaPlayer.InvalidMedia
    readonly property real timelinePosition: root.timelineReady || root.pendingSeekPosition >= 0 ? root.presentationPosition : 0
    readonly property real seekPosition: root.pendingSeekPosition >= 0 ? root.pendingSeekPosition : root.timelinePosition
    readonly property real seekDuration: root.pendingSeekPosition >= 0 ? root.pendingSeekDuration : (root.timelineReady ? root.duration : 0)
    property AttachmentMediaPlayer posterPlayer: AttachmentMediaPlayer {
        objectName: "videoPosterPlayer"
        onPosterReady: source => root.finishVideoPoster(source.toString())
    }
    property var videoPosters: ({})
    property var videoPosterOrder: []
    property var videoPosterQueue: []
    property real videoPosterInFlight: -1

    signal automaticAvailable
    signal videoPosterFailed(real attachmentId)

    loops: root.automatic ? MediaPlayer.Infinite : 1

    onAutomaticChanged: if (!root.automatic) root.automaticPaused = false
    // Let a visible row reclaim its clip before giving the player to a different row.
    onScrollingChanged: if (!root.scrolling && root.automaticPaused) Qt.callLater(root.releasePaused)

    onPresentationPositionChanged: root.finishPendingSeek()
    onSourceChanged: if (root.source.toString() !== root.pendingSeekSource)
        root.pendingSeekPosition = -1
    onAttachmentIdChanged: root.pendingSeekPosition = -1
    onErrorOccurred: root.pendingSeekPosition = -1

    onMediaStatusChanged: {
        if (root.mediaStatus === MediaPlayer.LoadingMedia)
            root.pauseVideoPosterForPlayback();
        else
            Qt.callLater(root.startVideoPoster);
    }

    // Muting an Android audio stream still opens AAudio and waits for it to
    // drain on teardown. Attach the output only when playback becomes manual.
    audioOutput: root.mobile && root.automatic ? null : output
    readonly property AudioOutput playbackOutput: AudioOutput {
        id: output

        onMutedChanged: {
            if (root.automatic && !output.muted)
                root.automatic = false;
            if (!root.automatic)
                root.manualMuted = output.muted;
        }
    }

    // Gives the player to an attachment and plays it. An empty file waits for
    // the download: the attachment's row calls again when the file is there.
    function open(id: real, file: string) {
        if (root.attachmentId !== id) {
            root.close();
            root.attachmentId = id;
        }
        root.automatic = false;
        output.muted = root.manualMuted;
        if (file === "")
            return;
        if (root.source.toString() === "")
            root.source = file;
        root.play();
    }

    function close() {
        root.clearSource();
        root.videoOutput = null;
        root.automatic = false;
        output.muted = root.manualMuted;
        root.attachmentId = -1;
    }

    // Automatic video never takes a player the user has selected.
    function openAutomatic(id: real, file: string): bool {
        if (root.attachmentId !== -1)
            return false;
        root.automatic = true;
        output.muted = true;
        root.attachmentId = id;
        if (file !== "") {
            root.source = file;
            root.play();
        }
        return true;
    }

    function leaveViewport() {
        if (!root.automatic)
            return;
        if (root.error !== MediaPlayer.NoError || root.source.toString() === "") {
            root.releaseAutomatic();
            return;
        }
        if (!root.automaticPaused) {
            root.automaticPaused = true;
            root.pause();
            // The first synchronous drag can move the row before movingChanged.
            if (!root.scrolling)
                Qt.callLater(root.releasePaused);
        }
    }

    function releasePaused() {
        if (root.automaticPaused && !root.scrolling)
            root.releaseAutomatic();
    }

    function releaseAutomatic() {
        if (!root.automatic)
            return;
        root.close();
        Qt.callLater(root.automaticAvailable);
    }

    function videoPoster(attachmentId: real): string {
        return root.videoPosters[String(attachmentId)] ?? "";
    }

    function queueVideoPoster(attachmentId: real, messages: var): bool {
        if (attachmentId < 0 || !messages || root.videoPoster(attachmentId) !== "")
            return false;
        if (root.videoPosterInFlight === attachmentId
                || root.videoPosterQueue.some(request => request.attachmentId === attachmentId))
            return true;
        root.videoPosterQueue = root.videoPosterQueue.concat([{attachmentId: attachmentId, messages: messages}]);
        Qt.callLater(root.startVideoPoster);
        return true;
    }

    function cancelVideoPoster(attachmentId: real) {
        root.videoPosterQueue = root.videoPosterQueue.filter(request => request.attachmentId !== attachmentId);
        if (root.videoPosterInFlight === attachmentId) {
            root.videoPosterInFlight = -1;
            root.posterPlayer.clearSource();
            Qt.callLater(root.startVideoPoster);
        }
    }

    function pauseVideoPosterForPlayback() {
        if (root.videoPosterInFlight < 0)
            return;
        root.videoPosterInFlight = -1;
        root.posterPlayer.clearSource();
    }

    function startVideoPoster() {
        if (root.videoPosterInFlight >= 0 || root.videoPosterQueue.length === 0
                || root.mediaStatus === MediaPlayer.LoadingMedia)
            return;
        const request = root.videoPosterQueue[0];
        const cached = request.messages.cachedVideoPoster(request.attachmentId);
        if (cached !== "") {
            root.videoPosterQueue = root.videoPosterQueue.slice(1);
            root.rememberVideoPoster(request.attachmentId, cached);
            Qt.callLater(root.startVideoPoster);
            return;
        }
        root.videoPosterInFlight = request.attachmentId;
        if (request.messages.requestVideoPoster(request.attachmentId, root.posterPlayer))
            return;
        root.videoPosterInFlight = -1;
        root.videoPosterQueue = root.videoPosterQueue.slice(1);
        root.videoPosterFailed(request.attachmentId);
        Qt.callLater(root.startVideoPoster);
    }

    function finishVideoPoster(url: string) {
        const attachmentId = root.videoPosterInFlight;
        if (attachmentId < 0)
            return;
        root.videoPosterInFlight = -1;
        const request = root.videoPosterQueue[0];
        root.videoPosterQueue = root.videoPosterQueue.slice(1);
        if (url !== "") {
            if (request && request.attachmentId === attachmentId)
                request.messages.storeVideoPoster(attachmentId, url);
            root.rememberVideoPoster(attachmentId, url);
        } else {
            root.videoPosterFailed(attachmentId);
        }
        Qt.callLater(root.startVideoPoster);
    }

    function rememberVideoPoster(attachmentId: real, url: string) {
        const key = String(attachmentId);
        const posters = Object.assign({}, root.videoPosters);
        const order = root.videoPosterOrder.filter(item => item !== key);
        posters[key] = url;
        order.push(key);
        while (order.length > 32)
            delete posters[order.shift()];
        root.videoPosters = posters;
        root.videoPosterOrder = order;
    }

    function requestSeek(position: real) {
        root.automatic = false;
        root.pendingSeekSource = root.source.toString();
        if (root.pendingSeekPosition < 0)
            root.pendingSeekDuration = root.duration;
        const target = Math.max(0, Math.min(root.seekDuration, position));
        root.pendingSeekPosition = (root.hasVideo || root.pendingSeekPosition >= 0) && root.error === MediaPlayer.NoError
                ? target : -1;
        root.seekTo(target);
        root.finishPendingSeek();
    }

    function finishPendingSeek() {
        // The browser reports the exact seek target immediately. The native
        // decoder confirms with the timestamp of a rendered frame.
        const tolerance = root.browserVideo ? 1 : 500;
        if (root.pendingSeekPosition >= 0
                && Math.abs(root.presentationPosition - root.pendingSeekPosition) <= tolerance)
            root.pendingSeekPosition = -1;
    }

    function toggle() {
        root.automatic = false;
        if (root.playing)
            root.pause();
        else
            root.playFromControl();
    }
}
