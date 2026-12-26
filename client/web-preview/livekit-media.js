/* Browser media for Driscord. The Go API supplies every room token. */
import { createAudio } from "./media/audio.js";
import { audioTimeout } from "./media/audio-timeout.js";
import { createAv1Fallback } from "./media/av1-fallback.js";
import { createCommandHandler } from "./media/bridge.js";
import { createCamera } from "./media/camera.js";
import { createNotifications } from "./media/notifications.js";
import { createPreviews } from "./media/previews.js";
import { createScreenSharing } from "./media/screen.js";
import { bindRoom } from "./media/room-events.js";
import { loadSdk, liveKitSignalUrl } from "./media/sdk.js";
import { roomSnapshot } from "./media/snapshot.js";
import { createStatistics } from "./media/stats.js";
import { createMediaDiagnostics } from "./media/diagnostics.js";
import { createCallTabs } from "./media/tabs.js";
import { createTracks } from "./media/tracks.js";
import { createVideoTargets } from "./media/video-targets.js";
import { createVoiceProtection } from "./media/voice-protection.js";

function createMedia() {
    let room = null;
    let generation = 0;
    let lastError = "";
    let manualSubscriptions = false;
    let starting = false;
    let voiceDeadline;
    let voiceMode = "active";
    const activeSpeakerIdentities = new Set();
    let disconnectReason = null;
    let disconnectCause = "";
    const watching = new Set();
    let voiceOperation = 0;
    let disconnectWork = Promise.resolve();

    // All callbacks refer to this call. Async operations compare the selected room
    // or generation before publishing changes after a rejoin.
    const session = {
        get room() { return room; },
        get manualSubscriptions() { return manualSubscriptions; },
        get generation() { return generation; },
        get voiceMode() { return voiceMode; },
        get disconnectWork() { return disconnectWork; },
        afterDisconnect(task) { disconnectWork = disconnectWork.then(task); },
        clearError() { lastError = ""; },
        watching, connectedRoom, snapshot, changed, failed, disconnectMedia, reconcileSubscriptions,
        join, setVoiceMode, startAudio, watch,
    };
    const targets = createVideoTargets();
    const audioIO = createAudio(session, {
        getNotificationAudio: () => notices.notificationAudio,
        refreshPlayback: () => streams.refreshPlayback(),
        applyAudioOutput: (sink, selected, isCurrent) => streams.applyAudioOutput(sink, selected, isCurrent),
        guardAudioElements: selected => streams.guardAudioElements(selected),
        hasElementSinkId: () => streams.hasAudioSinkSupport(),
        updateScreenBitrateMode: selected => sharing.updateScreenBitrateMode(selected),
    });
    const notices = createNotifications(session, audioIO);
    const camera = createCamera(session, targets);
    const previews = createPreviews(session, targets);
    const streams = createTracks(session, targets, audioIO, previews, camera);
    let av1Fallback;
    const voiceProtection = createVoiceProtection(session, {
        streams,
        onProtectionChanged: ({ trackSid }) => av1Fallback?.onTrackProtectionChanged(trackSid),
    });
    streams.setVoiceProtection(voiceProtection);
    session.isScreenVoiceProtected = trackSid => voiceProtection.isTrackPaused(trackSid);
    av1Fallback = createAv1Fallback(session, { streams, voiceProtection });
    const sharing = createScreenSharing(session, audioIO);
    const tabControl = createCallTabs(session, streams.clearPeerSounds);
    const metrics = createStatistics(session);
    const diagnostics = createMediaDiagnostics(session, createStatistics(session, {
        diagnostics: true, maxSampleGapMs: 30000, maxParticipants: 16,
    }));
    session.diagnostics = diagnostics;
    const command = createCommandHandler({ session, previews, tabControl, audioIO, metrics, sharing, camera, streams });

    function snapshot() {
        return { ...roomSnapshot({ room, voiceMode, disconnectReason, disconnectCause, lastError,
            activeSpeakerIdentities, streams, audioIO, sharing, starting }),
            inputLevelDbfs: audioIO.inputLevelDbfs,
            inputGateOpen: audioIO.inputGateOpen,
            inputSensitivityDbfs: audioIO.inputSensitivityDbfs,
            inputSensitivityAutomatic: audioIO.inputSensitivityAutomatic,
            sensitivityGateAvailable: audioIO.sensitivityGateAvailable };
    }

    // A microphone can be silent indefinitely. Wait for attachment, never for speech.
    function waitingForMicrophone() {
        if (voiceMode === "deafened") return false;
        let expected = false;
        for (const peer of room.remoteParticipants.values()) {
            const mic = peer.getTrackPublication("microphone");
            if (mic?.source !== "microphone" || mic.isMuted || mic.permissionStatus === "not_allowed") continue;
            if (streams.tracks.has(mic.trackSid)) return false;
            expected = true;
        }
        return expected;
    }

    function finishStartup() {
        clearTimeout(voiceDeadline);
        voiceDeadline = undefined;
        starting = false;
    }

    function changed() {
        if (voiceDeadline !== undefined && room?.state === "connected" && !waitingForMicrophone())
            finishStartup();
        const detail = snapshot();
        tabControl.publishTabCall(detail);
        window.dispatchEvent(new CustomEvent("driscord-media-state", { detail }));
    }

    function disconnectMedia(notify = false) {
        const stopped = leave(notify).catch(() => {});
        disconnectWork = Promise.all([disconnectWork, stopped]).then(() => {});
    }

    window.addEventListener("pagehide", () => {
        notices.closeNotificationAudio();
        audioIO.stopMicrophoneTest();
        for (const handle of previews.detachedScreenPreviews.keys()) previews.stopDetachedScreenPreview(handle);
        disconnectMedia();
        tabControl.releaseTabCall();
    });

    function failed(error, selected = room) {
        if (selected !== room)
            return;
        lastError = String(error?.message || error).replace(/access_token=[^&\s]+/g, "access_token=<redacted>");
        changed();
    }

    async function disposeRoom(selected, audio) {
        previews.stopJoinedScreenPreviews(selected);
        previews.stopScreenPreviewPublisher(selected);
        if (selected) previews.roomPreviewAccess.delete(selected);
        try {
            await selected?.dispose();
        } finally {
            await audioIO.closeRoomAudio(audio);
        }
    }

    function unlockAudio(event) {
        if (!event.isTrusted) return;
        const context = audioIO.roomAudio?.context;
        if (context?.state === "suspended") {
            context.resume().then(() => {
                if (audioIO.roomAudio?.context === context && context.state === "running")
                    streams.refreshPlayback();
            }).catch(() => {});
        }
        audioIO.resumeInput();
        streams.resumeAudioElements();
        notices.unlockNotificationAudio();
    }

    async function runRoomStartAudio(selected, invokeStartAudio) {
        const context = audioIO.roomAudio?.context;
        let resume = null;
        if (context?.state === "suspended") {
            const resuming = context.resume().then(() => {
                if (selected === room && audioIO.roomAudio?.context === context && context.state === "running")
                    streams.refreshPlayback();
            }).catch(() => {});
            resume = audioTimeout(resuming, 250).catch(() => {});
        }
        let startError;
        let hasStartError = false;
        let result;
        try {
            const playPromise = Promise.resolve(invokeStartAudio());
            if (selected === room) streams.refreshPlayback();
            result = await playPromise;
        } catch (error) {
            startError = error;
            hasStartError = true;
        } finally {
            if (selected === room) streams.refreshPlayback();
        }
        if (resume) {
            await resume;
            if (selected === room) streams.refreshPlayback();
        }
        if (hasStartError) throw startError;
        return result;
    }

    function wrapRoomStartAudio(selected) {
        if (typeof selected?.startAudio !== "function" || selected.startAudio.__driscordWrapped)
            return;
        const originalStartAudio = selected.startAudio;
        const wrapped = function startAudioWrapped(...args) {
            return runRoomStartAudio(selected, () => originalStartAudio.apply(selected, args));
        };
        wrapped.__driscordWrapped = true;
        selected.startAudio = wrapped;
    }

    window.addEventListener("pointerup", unlockAudio, true);

    window.addEventListener("keydown", unlockAudio, true);

    function reconcileSubscriptions({ microphonesOnly = false, force = false } = {}) {
        if (!room || !manualSubscriptions)
            return;
        for (const participant of room.remoteParticipants.values()) {
            for (const publication of participant.trackPublications.values()) {
                const source = publication.source;
                if (microphonesOnly && source !== "microphone") continue;
                if (source === "microphone" && publication.isDesired && !force) continue;
                let subscribed = source !== "camera" || !streams.disabledCameras.has(participant.identity);
                if (source === "screen_share") subscribed = watching.has(participant.identity) ||
                    streams.screenSurfaces.has(participant.identity) || streams.monitorScreens.has(participant.identity);
                if (source === "screen_share_audio") subscribed = watching.has(participant.identity);
                publication.setSubscribed(subscribed);
            }
        }
    }

    function onDisconnected(selected, reason, cause) {
        diagnostics.stop();
        voiceProtection.stop(selected);
        av1Fallback.stop(selected);
        previews.stopJoinedScreenPreviews(selected);
        previews.stopScreenPreviewPublisher(selected);
        camera.cancelCamera();
        const previousAudio = audioIO.detachRoomAudio();
        finishStartup();
        disconnectReason = reason ?? null;
        disconnectCause = cause;
        activeSpeakerIdentities.clear();
        streams.clearTracks();
        void audioIO.closeRoomAudio(previousAudio);
        changed();
    }

    async function join(access, options = {}) {
        if (!access?.token || !access?.url)
            throw new Error("A LiveKit room token from the API is required");
        const request = ++generation;
        diagnostics.stop();
        finishStartup();
        camera.closeCameraPreview();
        const previous = room;
        voiceProtection.stop(previous);
        av1Fallback.stop(previous);
        previews.stopActivityPreviewsForRoom(previous);
        room = null;
        activeSpeakerIdentities.clear();
        const previousAudio = audioIO.detachRoomAudio();
        streams.clearTracks();
        lastError = "";
        disconnectReason = null;
        disconnectCause = "";
        manualSubscriptions = options.autoSubscribe === false;
        watching.clear();
        for (const identity of options.watching || []) watching.add(identity);
        streams.screenSurfaces.clear();
        for (const identity of options.screenSurfaces || []) streams.screenSurfaces.add(identity);
        targets.screenPreviews.clear();
        for (const identity of options.screenPreviews || []) targets.screenPreviews.add(identity);
        streams.screenViewports.clear();
        streams.disabledCameras.clear();
        for (const identity of options.disabledCameras || []) streams.disabledCameras.add(identity);
        let savedVoiceMode = "";
        try { savedVoiceMode = localStorage.getItem("driscord-voice-mode") || ""; } catch { /* Storage may be disabled. */ }
        const requestedVoiceMode = options.voiceMode || savedVoiceMode;
        voiceMode = ["active", "muted", "deafened"].includes(requestedVoiceMode)
            ? requestedVoiceMode : (options.microphone === false ? "muted" : "active");
        audioIO.setAudioGains(options.masterVolume ?? audioIO.masterVolume, options.inputVolume ?? audioIO.inputVolume);
        if (options.noiseSuppression !== undefined)
            audioIO.setNoiseSuppression(options.noiseSuppression, options.rnnoiseThreshold);
        changed();
        if (previous)
            await disposeRoom(previous, previousAudio);
        else
            await audioIO.closeRoomAudio(previousAudio);
        const sdk = await loadSdk();
        if (request !== generation)
            return snapshot();
        const audio = audioIO.openRoomAudio();
        let selected;
        try {
            selected = new sdk.Room({
                singlePeerConnection: false,
                adaptiveStream: options.adaptiveStream !== false,
                dynacast: true,
                webAudioMix: false,
                disconnectOnPageLeave: true,
                audioCaptureDefaults: { channelCount: 1 },
            });
        } catch (error) {
            await audioIO.closeRoomAudio(audio);
            throw error;
        }
        wrapRoomStartAudio(selected);
        room = selected;
        diagnostics.begin(selected);
        starting = true;
        audioIO.attachRoomAudio(audio, options.microphoneSampleRate);
        voiceProtection.prepareRoom(selected);
        av1Fallback.prepareRoom(selected);
        const startPlayback = bindRoom(selected, sdk, access.token, options, {
            session, streams, sharing, notices, previews, activeSpeakerIdentities, onDisconnected,
            av1Fallback, voiceProtection, audioIO,
        });
        changed();
        // The loopback adapter moves the SDK query token into the upstream Authorization header.
        try {
            const connectOptions = { autoSubscribe: !manualSubscriptions };
            if (options.handshakeTimeoutMs) {
                connectOptions.websocketTimeout = options.handshakeTimeoutMs;
                connectOptions.peerConnectionTimeout = options.handshakeTimeoutMs;
            }
            await selected.connect(liveKitSignalUrl(), access.token, connectOptions);
            if (selected !== room) {
                await disposeRoom(selected, audio);
                return snapshot();
            }
            reconcileSubscriptions();
            diagnostics.start(selected);
            if (audioIO.audioOutputDevice !== "default") await audioIO.queueRoomAudioOutput();
            else streams.guardAudioElements(selected);
            if (selected !== room || selected.state === "disconnected") return snapshot();
            startPlayback();
            // The SDK can report connected before it delivers the first remote track.
            // Bound the wait if the server never delivers the advertised microphone.
            if (waitingForMicrophone()) {
                voiceDeadline = setTimeout(() => {
                    if (selected !== room) return;
                    finishStartup();
                    changed();
                }, 3000);
            } else finishStartup();
            changed();
            previews.reconcileJoinedScreenPreviews(selected);
            notices.announcedRooms.add(selected);
            notices.playChannelNotification("channelJoin");
            if (options.microphone !== false) {
                try {
                    await audioIO.setMicrophoneEnabled(true);
                } catch (error) {
                    failed(error, selected);
                }
            }
            changed();
            return snapshot();
        } catch (error) {
            if (selected === room) diagnostics.stop("join_failed");
            failed(error, selected);
            if (selected === room) {
                voiceProtection.stop(selected);
                av1Fallback.stop(selected);
                room = null;
                finishStartup();
                audioIO.detachRoomAudio();
                streams.clearTracks();
            }
            await disposeRoom(selected, audio);
            changed();
            throw error;
        }
    }

    async function leave(notify = true) {
        ++generation;
        finishStartup();
        camera.closeCameraPreview();
        const previous = room;
        diagnostics.stop();
        voiceProtection.stop(previous);
        av1Fallback.stop(previous);
        previews.stopActivityPreviewsForRoom(previous);
        room = null;
        activeSpeakerIdentities.clear();
        const previousAudio = audioIO.detachRoomAudio();
        streams.clearTracks();
        targets.screenPreviews.clear();
        streams.screenSurfaces.clear();
        streams.screenViewports.clear();
        lastError = "";
        changed();
        if (notify && previous && (previous.state === "connected" || disconnectCause === "afk"))
            notices.playChannelNotification("channelLeave");
        if (previous)
            await disposeRoom(previous, previousAudio);
        else
            await audioIO.closeRoomAudio(previousAudio);
        return snapshot();
    }

    async function setVoiceMode(mode) {
        if (!["active", "muted", "deafened"].includes(mode))
            throw new Error("Invalid voice mode");
        const previousMode = voiceMode;
        const request = ++voiceOperation;
        voiceMode = mode;
        if (mode !== "active") audioIO.resetSpeaking();
        if (previousMode !== mode) {
            const sound = mode === "deafened" ? "deafen"
                : previousMode === "deafened" ? "undeafen"
                : mode === "muted" ? "microphoneMute" : "microphoneUnmute";
            void notices.playNotificationClip(sound);
            changed();
        }
        if (mode === "deafened") audioIO.stopSoundboard();
        streams.refreshPlayback();
        const selected = room?.state === "connected" ? room : null;
        if (!selected) {
            changed();
            return;
        }
        await audioIO.setMicrophoneEnabled(mode === "active");
        if (selected !== room || request !== voiceOperation) return;
        await selected.localParticipant.setAttributes({ voice: mode });
        changed();
    }

    async function watch(identity, enabled) {
        const wasWatching = watching.has(identity);
        const participant = room?.remoteParticipants.get(identity);
        const hasStream = notices.screenSharePublished(participant);
        if (enabled) watching.add(identity);
        else {
            watching.delete(identity);
            const publication = room?.remoteParticipants.get(identity)?.getTrackPublication("screen_share");
            streams.closePictureInPicture(streams.tracks.get(publication?.trackSid));
        }
        reconcileSubscriptions();
        if (wasWatching !== enabled) {
            diagnostics.lifecycle(enabled ? "watch" : "unwatch", "screen", "in", identity, room);
            streams.updateWatch(identity);
            voiceProtection.onWatchChanged(room, identity, enabled);
            if (hasStream) notices.playChannelNotification(enabled ? "streamJoin" : "streamLeave");
        }
        if (enabled) streams.updateScreenVideoEnabled(identity);
        if (room?.state === "connected")
            await room.localParticipant.setAttributes({ watching: JSON.stringify([...watching]) });
        changed();
    }

    function connectedRoom() {
        if (!room || room.state !== "connected")
            throw new Error("Join a voice channel first");
        return room;
    }

    async function startAudio() {
        const selected = connectedRoom();
        try {
            audioIO.resumeInput();
            if (selected.startAudio?.__driscordWrapped)
                await selected.startAudio();
            else
                await runRoomStartAudio(selected, () => selected.startAudio?.());
            changed();
        } catch (error) {
            failed(error, selected);
            throw error;
        }
    }

    return {
        join, leave, setMicrophoneEnabled: audioIO.setMicrophoneEnabled,
        setScreenShareEnabled: sharing.setScreenShareEnabled, setCameraEnabled: camera.setCameraEnabled,
        screenEncoderOptions: sharing.screenEncoderOptions,
        setVoiceMode, setAudioGains: audioIO.setAudioGains, watch, setPeerSound: streams.setPeerSound,
        setCameraDisabled: streams.setCameraDisabled, setViewport: streams.setViewport,
        videoElement: streams.videoElement, setVideoOutput: streams.setVideoOutput, command,
        watchCall: tabControl.watchCall, claimCall: tabControl.claimCall,
        releaseCall: tabControl.releaseTabCall,
        setLocalScreenPreviewFps: streams.setLocalScreenPreviewFps,
        setScreenBitrateMode: sharing.setScreenBitrateMode, setScreenPreview: streams.setScreenPreview,
        setMonitorScreens: streams.setMonitorScreens, monitorStream: streams.monitorStream,
        screenPreviewElement: streams.screenPreviewElement,
        startDetachedScreenPreview: previews.startDetachedScreenPreview,
        stopDetachedScreenPreview: previews.stopDetachedScreenPreview,
        startActivityPreview: previews.startActivityPreview,
        stopActivityPreview: previews.stopActivityPreview,
        pictureInPictureSupported: streams.pictureInPictureSupported,
        pictureInPictureActive: streams.pictureInPictureActive,
        openPictureInPicture: streams.openPictureInPicture, screenStreamStats: metrics.screenStreamStats,
        voiceConnectionStats: metrics.voiceConnectionStats,
        setNoiseSuppression: audioIO.setNoiseSuppression, startAudio, mount: streams.mount,
        setInputSensitivity: audioIO.setInputSensitivity,
        setVideoBounds: streams.setVideoBounds, snapshot, ready: loadSdk,
        observeAudioSettings: audioIO.observeAudioSettings,
        refreshAudioDevices: audioIO.refreshAudioDevices,
        setAudioInputDevice: audioIO.setAudioInputDevice,
        setAudioOutputDevice: audioIO.setAudioOutputDevice,
        setAudioProcessing: audioIO.setAudioProcessing, startMicrophoneTest: audioIO.startMicrophoneTest,
        stopMicrophoneTest: audioIO.stopMicrophoneTest,
        observeCameraSettings: camera.observeCameraSettings, setCameraDevice: camera.setCameraDevice,
        openCameraPreview: camera.openCameraPreview, closeCameraPreview: camera.closeCameraPreview,
        setCameraBackgroundMode: camera.setCameraBackgroundMode,
        setCameraBackgroundImage: camera.setCameraBackgroundImage,
        setNotificationVolume: notices.setNotificationVolume,
    };
}

if (typeof document !== "undefined") window.driscordMedia = createMedia();
