import { participantKey } from "./video-targets.js";
import { createScreenPictureInPicture } from "./picture-in-picture.js";

export function createTracks(session, targets, audioIO, previews, camera) {
    let container = null;
    const screenSurfaces = new Set();
    const monitorScreens = new Set();
    let localScreenPreviewFps = 0;
    const screenViewports = new Set();
    const screenViewportHidden = new Set();
    let pendingPictureInPicture = null;
    const screenPictureInPicture = createScreenPictureInPicture();
    const disabledCameras = new Set();
    const sounds = new Map();
    const tracks = new Map();
    const guardedElements = new Set();
    const sdkGuardedBySid = new Map();
    const audioContainer = document.createElement("div");
    audioContainer.hidden = true;
    let elementVolumeWritable = null;
    let voiceProtection = null;

    function setVoiceProtection(controller) {
        voiceProtection = controller;
    }

    function isScreenVoiceProtected(trackSid) {
        return Boolean(trackSid && voiceProtection?.isTrackPaused?.(trackSid));
    }

    function isVoiceTrackAudible(entry) {
        if (!entry || entry.local || entry.publication?.source !== "microphone") return false;
        if (entry.publication.isMuted === true) return false;
        if (session.voiceMode === "deafened" || audioIO.microphoneTest) return false;
        const sound = sounds.get(`${entry.participant.identity}:voice`) || { volume: 1, muted: false };
        if (sound.muted) return false;
        const gain = sound.volume * audioIO.masterVolume;
        return Number.isFinite(gain) && gain > 0;
    }

    function isElementVolumeWritable() {
        if (elementVolumeWritable !== null) return elementVolumeWritable;
        try {
            const probe = document.createElement("audio");
            probe.volume = 0.5;
            elementVolumeWritable = Math.abs(probe.volume - 0.5) < 0.01;
        } catch {
            elementVolumeWritable = false;
        }
        return elementVolumeWritable;
    }

    function setElementVolume(element, value) {
        try {
            element.volume = value;
        } catch {
            // Platforms with read-only media volume ignore volume writes.
        }
    }

    function sinkId(publication, participant, local) {
        if (publication.source === "camera")
            return local ? "cam:self" : `cam:${participantKey(participant.identity)}`;
        return participantKey(participant.identity);
    }

    function detachAudioBoost(entry) {
        if (!entry?.boost) return;
        const { source, gain } = entry.boost;
        entry.boost = null;
        try { source.disconnect(); } catch { /* Ignore already-disconnected boost source. */ }
        try { gain.disconnect(); } catch { /* Ignore already-disconnected boost gain. */ }
    }

    function isElementAttachedToRoom(element, selectedRoom) {
        if (!selectedRoom?.remoteParticipants) return false;
        for (const peer of selectedRoom.remoteParticipants.values()) {
            const pubs = peer?.audioTrackPublications?.values?.() ?? peer?.audioTrackPublications ?? [];
            for (const pub of pubs) {
                const els = pub?.track?.attachedElements ?? pub?.audioTrack?.attachedElements ?? [];
                if (els.includes(element)) return true;
            }
        }
        return false;
    }

    function restoreElementSinkId(element) {
        guardedElements.delete(element);
        const guard = element?.setSinkId?.__driscordSinkGuard;
        if (!guard) return;
        if (guard.sid) {
            const group = sdkGuardedBySid.get(guard.sid);
            group?.delete(element);
            if (group?.size === 0) sdkGuardedBySid.delete(guard.sid);
            guard.sid = null;
        }
        guard.room = null;
        guard.entry = null;
        if (guard.hadOwn) element.setSinkId = guard.raw;
        else delete element.setSinkId;
    }

    function pruneDetachedSdkGuards(selectedRoom = session.room) {
        for (const element of [...guardedElements]) {
            const guard = element?.setSinkId?.__driscordSinkGuard;
            if (!guard || guard.entry) continue;
            if (guard.room !== selectedRoom || !isElementAttachedToRoom(element, selectedRoom))
                restoreElementSinkId(element);
        }
    }

    function guardElementSinkId(element, selectedRoom = session.room, entry = null, sid = null) {
        if (!element || typeof element.setSinkId !== "function")
            return;
        const trackSid = entry ? null : sid;
        const existing = element.setSinkId.__driscordSinkGuard;
        if (existing) {
            if (existing.sid && existing.sid !== trackSid) {
                const prevGroup = sdkGuardedBySid.get(existing.sid);
                prevGroup?.delete(element);
                if (prevGroup?.size === 0) sdkGuardedBySid.delete(existing.sid);
            }
            existing.room = selectedRoom;
            if (entry || existing.entry?.room !== selectedRoom) existing.entry = entry;
            existing.sid = trackSid;
            if (trackSid) {
                if (!sdkGuardedBySid.has(trackSid)) sdkGuardedBySid.set(trackSid, new Set());
                sdkGuardedBySid.get(trackSid).add(element);
            }
            guardedElements.add(element);
            return;
        }
        const hadOwn = Object.prototype.hasOwnProperty.call(element, "setSinkId");
        const rawSetSinkId = element.setSinkId;
        const state = { room: selectedRoom, entry, sid: trackSid, raw: rawSetSinkId, hadOwn };
        const guarded = function guardedSetSinkId(targetId) {
            const expected = targetId === "default" ? "" : (targetId ?? "");
            const result = rawSetSinkId.call(element, targetId);
            if (!result || typeof result.then !== "function") return result;
            const onSettled = succeeded => {
                const activeGuard = element.setSinkId?.__driscordSinkGuard;
                const activeRoom = activeGuard?.room;
                if (!activeRoom || activeRoom !== session.room) return;
                const activeEntry = activeGuard.entry;
                if (activeEntry && tracks.get(activeEntry.publication.trackSid) !== activeEntry) return;
                if (!activeEntry && !isElementAttachedToRoom(element, activeRoom)) {
                    restoreElementSinkId(element);
                    return;
                }
                const latest = audioIO.effectiveAudioOutputDevice ?? audioIO.audioOutputDevice ?? "default";
                const latestSink = latest === "default" ? "" : latest;
                if (expected !== latestSink && (succeeded || element.sinkId !== latestSink)) {
                    audioIO.reconcileAudioOutput?.(activeRoom, expected);
                }
            };
            result.then(() => onSettled(true), () => onSettled(false));
            return result;
        };
        guarded.__driscordSinkGuard = state;
        element.setSinkId = guarded;
        if (trackSid) {
            if (!sdkGuardedBySid.has(trackSid)) sdkGuardedBySid.set(trackSid, new Set());
            sdkGuardedBySid.get(trackSid).add(element);
        }
        guardedElements.add(element);
    }

    function guardAudioElements(selectedRoom = session.room) {
        pruneDetachedSdkGuards(selectedRoom);
        for (const entry of tracks.values()) {
            if (entry.track.kind === "audio" && entry.room === selectedRoom)
                guardElementSinkId(entry.element, selectedRoom, entry);
        }
        if (selectedRoom?.remoteParticipants) {
            for (const peer of selectedRoom.remoteParticipants.values()) {
                const pubs = peer?.audioTrackPublications;
                if (typeof pubs?.entries === "function" && typeof pubs?.get === "function") {
                    for (const [key, pub] of pubs.entries()) {
                        const sid = pub?.trackSid ?? key;
                        const els = pub?.track?.attachedElements ?? pub?.audioTrack?.attachedElements ?? [];
                        for (const el of els) guardElementSinkId(el, selectedRoom, null, sid);
                    }
                } else {
                    for (const pub of pubs ?? []) {
                        const sid = pub?.trackSid ?? null;
                        const els = pub?.track?.attachedElements ?? pub?.audioTrack?.attachedElements ?? [];
                        for (const el of els) guardElementSinkId(el, selectedRoom, null, sid);
                    }
                }
            }
        }
    }

    function applyElementSink(element, deviceId, entry = null, isCurrent = null) {
        guardElementSinkId(element, entry?.room ?? session.room, entry);
        if (typeof element?.setSinkId !== "function") return;
        const sink = deviceId === "default" ? "" : deviceId;
        if (element.sinkId === sink) return;
        if (isCurrent && !isCurrent()) return;
        return element.setSinkId(sink);
    }

    function removeTrack(sid, { preserveAttachedSdkGuards = false } = {}) {
        const sdkElements = sdkGuardedBySid.get(sid);
        if (sdkElements) {
            for (const element of [...sdkElements]) {
                if (preserveAttachedSdkGuards && isElementAttachedToRoom(element, session.room))
                    continue;
                restoreElementSinkId(element);
            }
            if (sdkElements.size === 0) sdkGuardedBySid.delete(sid);
        }
        pruneDetachedSdkGuards(session.room);
        const entry = tracks.get(sid);
        if (!entry)
            return;
        entry.element.removeEventListener?.("loadeddata", entry.onLoadedData);
        closePictureInPicture(entry);
        detachAudioBoost(entry);
        if (entry.onVolumeChange) {
            entry.element.removeEventListener?.("volumechange", entry.onVolumeChange);
            entry.onVolumeChange = null;
        }
        restoreElementSinkId(entry.element);
        if (entry.previewTrack) {
            entry.previewTrack.stop();
            entry.element.srcObject = null;
        } else {
            entry.track.detach(entry.element);
        }
        if (entry.sinkId) {
            targets.videoOutput?.(entry.sinkId, null);
            if (entry.local && entry.publication.source === "screen_share")
                targets.videoOutput?.(`preview:${entry.sinkId}`, null);
        }
        entry.element.remove();
        entry.card?.remove();
        tracks.delete(sid);
    }

    function clearTracks() {
        monitorScreens.clear();
        screenViewportHidden.clear();
        for (const sid of [...tracks.keys()])
            removeTrack(sid);
        for (const element of [...guardedElements])
            restoreElementSinkId(element);
        sdkGuardedBySid.clear();
    }

    function constrainLocalScreenPreview(entry) {
        const constraints = { ...entry.previewConstraints };
        if (localScreenPreviewFps > 0) constraints.frameRate = { max: localScreenPreviewFps };
        return entry.previewTrack.applyConstraints(constraints);
    }

    function setLocalScreenPreviewFps(fps) {
        if (localScreenPreviewFps === fps) return;
        localScreenPreviewFps = fps;
        for (const entry of tracks.values()) {
            if (entry.previewTrack) void constrainLocalScreenPreview(entry).catch(() => {});
        }
    }

    async function attachLocalScreenPreview(entry, limits) {
        const preview = entry.previewTrack = entry.track.mediaStreamTrack.clone();
        entry.previewConstraints = {
            width: { max: limits.width }, height: { max: limits.height }, resizeMode: "crop-and-scale",
        };
        try {
            await constrainLocalScreenPreview(entry);
            if (tracks.get(entry.publication.trackSid) !== entry) return;
            entry.element.srcObject = new MediaStream([preview]);
            // The offscreen video host may defer muted autoplay until explicitly played.
            await entry.element.play();
        } catch {
            preview.stop();
            entry.previewTrack = null;
            if (tracks.get(entry.publication.trackSid) === entry) entry.track.attach(entry.element);
        }
    }

    function attachTrack(selected, track, publication, participant, local = false, previewLimits) {
        if (selected !== session.room || (local && track.kind === "audio"))
            return;
        removeTrack(publication.trackSid, { preserveAttachedSdkGuards: true });
        const element = document.createElement(track.kind === "video" ? "video" : "audio");
        element.autoplay = true;
        element.playsInline = true;
        element.muted = local || track.kind === "video";
        element.dataset.trackSid = publication.trackSid;
        const entry = {
            room: selected, track, publication, participant, element, local,
            card: null, sinkId: null, boost: null,
            applyingSound: false, expectedMuted: element.muted, expectedVolume: element.volume, onVolumeChange: null,
            onLoadedData() {
                if (selected !== session.room || selected.state === "disconnected" || tracks.get(publication.trackSid) !== entry) return;
                session.changed();
                if (track.kind === "video")
                    session.diagnostics?.firstFrame(track, participant?.identity, publication.source === "camera" ? "camera" : "screen", selected, local ? "out" : "in");
            },
        };
        element.addEventListener("loadeddata", entry.onLoadedData);
        if (!local && publication.source === "screen_share") {
            const updatePictureInPicture = () => {
                if (selected === session.room) updateScreenVideoEnabled(participant.identity);
            };
            element.addEventListener("enterpictureinpicture", updatePictureInPicture);
            element.addEventListener("leavepictureinpicture", updatePictureInPicture);
        }
        if (track.kind === "video") {
            const card = document.createElement("figure");
            card.style.cssText = "margin:0;min-width:0;background:#111318;border-radius:8px;overflow:hidden";
            element.style.cssText = "display:block;width:100%;height:100%;max-height:360px;object-fit:contain;background:#090a0d";
            const label = document.createElement("figcaption");
            label.textContent = `${participant.name || participant.identity}${local ? " (You)" : ""}, ${publication.source}`;
            label.style.cssText = "padding:6px 10px;color:#e5e7eb;font:13px sans-serif";
            card.append(element, label);
            entry.card = card;
            entry.sinkId = sinkId(publication, participant, local);
            mountCard(entry);
        } else {
            if (!audioContainer.isConnected)
                document.body.append(audioContainer);
            audioContainer.append(element);
        }
        tracks.set(publication.trackSid, entry);
        if (track.kind === "audio") guardElementSinkId(element, selected, entry);
        if (local && publication.source === "screen_share" && previewLimits)
            void attachLocalScreenPreview(entry, previewLimits);
        else
            track.attach(element);
        if (track.kind === "audio") {
            guardElementSinkId(element, selected, entry);
            if (Array.isArray(track.attachedElements)) {
                for (const el of track.attachedElements) {
                    if (el !== element) {
                        guardElementSinkId(el, selected, null, publication.trackSid);
                        if (typeof el.sinkId === "string")
                            audioIO.reconcileAudioOutput?.(selected, el.sinkId);
                    }
                }
            }
            const outputDevice = audioIO.effectiveAudioOutputDevice ?? audioIO.audioOutputDevice;
            if (outputDevice && outputDevice !== "default") {
                try {
                    const stillCurrent = () => entry.room === session.room
                        && (audioIO.effectiveAudioOutputDevice ?? audioIO.audioOutputDevice) === outputDevice;
                    const routing = applyElementSink(element, outputDevice, entry, stillCurrent);
                    if (routing && typeof routing.catch === "function") routing.catch(() => {});
                } catch {
                    // Output device may no longer be available; retain default output.
                }
            }
            applySound(entry);
            const onVolumeChange = () => {
                if (entry.applyingSound || tracks.get(publication.trackSid) !== entry) return;
                const mutedMismatch = Boolean(entry.element.muted) !== Boolean(entry.expectedMuted);
                const volumeMismatch = !entry.expectedMuted
                    && typeof entry.element.volume === "number"
                    && Math.abs(entry.element.volume - entry.expectedVolume) > 1e-4
                    && isElementVolumeWritable();
                if (mutedMismatch || volumeMismatch) applySound(entry);
            };
            entry.onVolumeChange = onVolumeChange;
            element.addEventListener("volumechange", onVolumeChange);
        }
        if (entry.sinkId) exposeVideoOutput(entry);
        session.changed();
    }

    // A monitor's video must not replace the call's "Watch" placeholder.
    function mountCard(entry) {
        if (!entry.local && entry.publication.source === "screen_share" &&
            session.manualSubscriptions && !session.watching.has(entry.participant.identity)) {
            entry.card.remove();
            return;
        }
        if (!container && !targets.videoHost.isConnected)
            document.body.append(targets.videoHost);
        (container || targets.videoHost).append(entry.card);
    }

    function updateWatch(identity) {
        if (!session.watching.has(identity)) screenViewportHidden.delete(identity);
        for (const entry of tracks.values()) {
            if (entry.participant.identity !== identity) continue;
            if (entry.publication.source === "screen_share") mountCard(entry);
            if (entry.publication.source === "screen_share_audio") applySound(entry);
        }
    }

    function exposeVideoOutput(entry) {
        const screen = entry.publication.source === "screen_share";
        targets.videoOutput?.(entry.sinkId, entry.element, entry.local && screen);
        if (entry.local && screen && targets.screenPreviews.has(entry.participant.identity))
            targets.videoOutput?.(`preview:${entry.sinkId}`, entry.element, false, true);
    }

    function setNativeAudioState(entry, muted, volume) {
        entry.expectedMuted = muted;
        entry.expectedVolume = volume;
        entry.applyingSound = true;
        try {
            setElementVolume(entry.element, volume);
            entry.track.setVolume?.(volume);
            entry.element.muted = muted;
        } finally {
            entry.applyingSound = false;
        }
    }

    function applySound(entry) {
        const kind = entry.publication.source === "microphone" ? "voice" : "screen";
        const sound = sounds.get(`${entry.participant.identity}:${kind}`) || { volume: 1, muted: false };
        const unwatched = entry.publication.source === "screen_share_audio" &&
            session.manualSubscriptions && !session.watching.has(entry.participant.identity);
        const rawGain = (unwatched || sound.muted || session.voiceMode === "deafened" || audioIO.microphoneTest)
            ? 0 : sound.volume * audioIO.masterVolume;
        const gain = Number.isFinite(rawGain) ? Math.max(0, Math.min(4, rawGain)) : 0;

        if (gain <= 0) {
            detachAudioBoost(entry);
            setNativeAudioState(entry, true, 0);
            return;
        }

        const needsAttenuation = gain < 1 && !isElementVolumeWritable();
        const needsWebAudio = gain > 1 || needsAttenuation;
        if (!needsWebAudio) {
            detachAudioBoost(entry);
            setNativeAudioState(entry, false, gain);
            return;
        }

        const roomAudio = audioIO.roomAudio;
        const context = roomAudio?.context;
        const mediaStreamTrack = entry.track.mediaStreamTrack;
        const sinkCompatible = typeof audioIO.canUsePlaybackContext === "function"
            ? audioIO.canUsePlaybackContext(roomAudio)
            : (audioIO.effectiveAudioOutputDevice ?? audioIO.audioOutputDevice ?? "default") === "default";
        const webAudioCapable = Boolean(context && context.state !== "closed" && mediaStreamTrack
            && sinkCompatible
            && typeof context.createMediaStreamSource === "function"
            && typeof context.createGain === "function"
            && typeof MediaStream === "function");
        const canUseWebAudio = webAudioCapable && context.state === "running";
        // When attenuation is required on read-only volume platforms, keep native
        // <audio> muted until WebAudio runs instead of blasting at full 100%.
        const fallbackMuted = needsAttenuation;
        const fallbackVolume = needsAttenuation ? 0 : Math.min(1, gain);
        if (!canUseWebAudio) {
            detachAudioBoost(entry);
            setNativeAudioState(entry, fallbackMuted, fallbackVolume);
            if (webAudioCapable && context.state === "suspended") {
                context.resume().then(() => {
                    if (audioIO.roomAudio?.context === context && context.state === "running"
                        && tracks.get(entry.publication.trackSid) === entry)
                        applySound(entry);
                }).catch(() => {});
            }
            return;
        }

        if (entry.boost && entry.boost.context === context && entry.boost.mediaStreamTrack === mediaStreamTrack) {
            entry.boost.gain.gain.value = gain;
        } else {
            detachAudioBoost(entry);
            let source = null;
            let gainNode = null;
            try {
                source = context.createMediaStreamSource(new MediaStream([mediaStreamTrack]));
                gainNode = context.createGain();
                gainNode.gain.value = gain;
                source.connect(gainNode);
                gainNode.connect(context.destination);
                entry.boost = { context, mediaStreamTrack, source, gain: gainNode };
            } catch {
                try { source?.disconnect(); } catch { /* Ignore partial boost cleanup errors. */ }
                try { gainNode?.disconnect(); } catch { /* Ignore partial boost cleanup errors. */ }
                setNativeAudioState(entry, fallbackMuted, fallbackVolume);
                return;
            }
        }

        // Keep the <audio> element attached and playing muted so Chromium continues
        // decoding WebRTC RTP frames into MediaStreamAudioSourceNode without double audio.
        setNativeAudioState(entry, true, 0);
    }

    function setPeerSound(identity, kind, volume, muted) {
        const key = `${identity}:${kind}`;
        if (volume === 1 && !muted)
            sounds.delete(key);
        else
            sounds.set(key, { volume, muted });
        if (kind === "screen") screenPictureInPicture.updateSound(identity, volume, muted);
        for (const entry of tracks.values()) {
            if (entry.track.kind === "audio" && entry.participant.identity === identity)
                applySound(entry);
        }
        if (kind === "voice") voiceProtection?.onAudibilityChanged?.(session.room);
    }

    function setCameraDisabled(identity, disabled) {
        if (disabled) disabledCameras.add(identity);
        else disabledCameras.delete(identity);
        session.reconcileSubscriptions();
    }

    function nativePictureInPictureSupported() {
        return document.pictureInPictureEnabled && typeof window.HTMLVideoElement?.prototype.requestPictureInPicture === "function";
    }

    function pictureInPictureSupported() {
        return screenPictureInPicture.supported() || nativePictureInPictureSupported();
    }

    function screenPublication(identity) {
        return session.room?.remoteParticipants.get(identity)?.getTrackPublication("screen_share");
    }

    function floatingScreen(publication) {
        const entry = tracks.get(publication?.trackSid);
        return !!entry && (entry === pendingPictureInPicture || document.pictureInPictureElement === entry.element ||
            screenPictureInPicture.isActive(entry));
    }

    function pictureInPictureActive(identity) {
        return floatingScreen(screenPublication(identity));
    }

    function updateScreenVideoEnabled(identity) {
        const publication = screenPublication(identity);
        if (!publication || publication.isDesired === false) return;
        const wanted = screenViewports.has(identity) ||
            monitorScreens.has(identity) ||
            floatingScreen(publication) ||
            (session.watching.has(identity) && !screenViewportHidden.has(identity));
        publication.setEnabled?.(wanted && !isScreenVoiceProtected(publication.trackSid));
    }

    function closePictureInPicture(entry) {
        if (!entry) return;
        screenPictureInPicture.close(entry);
        if (pendingPictureInPicture === entry) pendingPictureInPicture = null;
        if (document.pictureInPictureElement === entry.element)
            document.exitPictureInPicture().catch(() => {});
    }

    function openNativePictureInPicture(entry, onError) {
        const identity = entry.participant.identity;
        if (document.pictureInPictureElement === entry.element) {
            closePictureInPicture(entry);
            return true;
        }
        if (!nativePictureInPictureSupported()) return false;
        const request = entry.element.requestPictureInPicture();
        pendingPictureInPicture = entry;
        updateScreenVideoEnabled(identity);
        request.then(() => {
            if (tracks.get(entry.publication.trackSid) !== entry || !session.watching.has(identity))
                closePictureInPicture(entry);
        }).catch(error => {
            console.warn("Could not open browser picture-in-picture");
            if (pendingPictureInPicture === entry) onError?.();
        }).finally(() => {
            if (pendingPictureInPicture === entry) pendingPictureInPicture = null;
            if (tracks.get(entry.publication.trackSid) === entry) updateScreenVideoEnabled(identity);
        });
        return true;
    }

    function openPictureInPicture(id, controls = {}) {
        if (!pictureInPictureSupported() || session.room?.state !== "connected") return false;
        const entry = [...tracks.values()].find(item => item.sinkId === id && !item.local && item.publication.source === "screen_share");
        if (!entry || !session.watching.has(entry.participant.identity) || !entry.element.videoWidth) return false;
        if (pendingPictureInPicture) return false;
        const identity = entry.participant.identity;
        if (document.pictureInPictureElement === entry.element)
            return openNativePictureInPicture(entry, controls.onError);
        if (screenPictureInPicture.supported()) {
            const sound = sounds.get(`${identity}:screen`) || {volume:1, muted:false};
            const opened = screenPictureInPicture.open(entry, {
                label: controls.label || entry.participant.name || identity,
                sound,
                attachVideo: video => {
                    video.muted = true;
                    entry.track.attach(video);
                },
                detachVideo: video => entry.track.detach(video),
                setSound: (volume, muted) => controls.setSound ? controls.setSound(volume, muted) : setPeerSound(identity, "screen", volume, muted),
                onStop: () => controls.stop ? controls.stop() : void session.watch(identity, false),
                onReturn: () => controls.returnToCall?.(),
                onClosed: () => updateScreenVideoEnabled(identity),
                onFallback: error => {
                    console.warn("Could not open Document Picture-in-Picture");
                    if (tracks.get(entry.publication.trackSid) === entry && session.watching.has(identity) &&
                        !openNativePictureInPicture(entry, controls.onError)) controls.onError?.();
                },
            });
            if (opened) updateScreenVideoEnabled(identity);
            return opened;
        }
        return openNativePictureInPicture(entry, controls.onError);
    }

    function screenPreviewElement(identity, handle) {
        if (handle) return previews.detachedScreenPreviews.get(handle)?.element ?? null;
        const preview = previews.joinedScreenPreviews.get(identity)?.element;
        if (preview) return preview;
        for (const entry of tracks.values())
            if ((entry.local || session.watching.has(identity)) && entry.participant.identity === identity &&
                entry.publication.source === "screen_share") return entry.element;
        return null;
    }

    function setScreenPreview(identity, enabled) {
        if (enabled === targets.screenPreviews.has(identity)) return;
        if (enabled) targets.screenPreviews.add(identity);
        else targets.screenPreviews.delete(identity);
        previews.reconcileJoinedScreenPreviews(session.room);
        for (const entry of tracks.values()) {
            if (entry.local && entry.sinkId && entry.participant.identity === identity &&
                entry.publication.source === "screen_share")
                targets.videoOutput?.(`preview:${entry.sinkId}`, enabled ? entry.element : null, false, true);
        }
    }

    // A monitor owns only the screen video. Watching in the call separately
    // controls sound, the public viewer list, notifications and picture in picture.
    function setMonitorScreens(identities) {
        const changed = [];
        for (const id of monitorScreens) {
            if (identities.has(id)) continue;
            monitorScreens.delete(id);
            changed.push(id);
        }
        for (const id of identities) {
            if (monitorScreens.has(id)) continue;
            monitorScreens.add(id);
            changed.push(id);
        }
        if (!changed.length) return;
        session.reconcileSubscriptions();
        for (const id of changed) updateScreenVideoEnabled(id);
    }

    function monitorStream(identity) {
        // A republished screen can arrive before the previous track detaches.
        const local = session.room?.localParticipant;
        const publication = local?.identity === identity ? local.getTrackPublication("screen_share") : screenPublication(identity);
        return tracks.get(publication?.trackSid)?.element.srcObject ?? null;
    }

    function setViewport(identity, source, width, height) {
        const visible = width > 0 && height > 0;
        if (source === "screen_share") {
            if (visible) {
                screenViewports.add(identity);
                screenViewportHidden.delete(identity);
            } else {
                screenViewports.delete(identity);
                screenViewportHidden.add(identity);
            }
            updateScreenVideoEnabled(identity);
            return;
        }
        const publication = session.room?.remoteParticipants.get(identity)?.getTrackPublication(source);
        if (publication?.kind === "video") {
            publication.setEnabled(visible);
            if (visible && source === "camera")
                publication.setVideoDimensions({ width, height });
        }
    }

    function videoElement(id) {
        if (id === "cam:preview") return camera.cameraPreview?.element ?? null;
        return [...tracks.values()].find(entry => entry.sinkId === id)?.element || null;
    }

    function setVideoOutput(callback) {
        if (targets.videoOutput) {
            if (camera.cameraPreview?.element) targets.videoOutput("cam:preview", null);
            for (const entry of tracks.values()) {
                if (!entry.sinkId) continue;
                targets.videoOutput(entry.sinkId, null);
                if (entry.local && entry.publication.source === "screen_share")
                    targets.videoOutput(`preview:${entry.sinkId}`, null);
            }
            for (const preview of [...previews.detachedScreenPreviews.values(), ...previews.joinedScreenPreviews.values()])
                if (preview.element) targets.videoOutput(preview.sinkId, null);
        }
        targets.videoOutput = callback;
        if (targets.videoOutput) {
            if (camera.cameraPreview?.element) targets.videoOutput("cam:preview", camera.cameraPreview.element, false);
            for (const entry of tracks.values()) {
                if (entry.sinkId) exposeVideoOutput(entry);
            }
            for (const preview of [...previews.detachedScreenPreviews.values(), ...previews.joinedScreenPreviews.values()])
                if (preview.element) targets.videoOutput(preview.sinkId, preview.element, false, true);
        }
    }

    function mount(element) {
        container = element;
        for (const entry of tracks.values()) {
            if (entry.card) mountCard(entry);
        }
        return session.snapshot();
    }

    function setVideoBounds(bounds) {
        if (!container) {
            container = document.createElement("div");
            document.body.append(container);
            mount(container);
        }
        Object.assign(container.style, {
            position: "fixed", zIndex: "10", display: bounds.width > 0 && bounds.height > 0 ? "grid" : "none",
            left: `${bounds.x}px`, top: `${bounds.y}px`, width: `${bounds.width}px`, height: `${bounds.height}px`,
            gridTemplateColumns: "repeat(auto-fit,minmax(240px,1fr))", gap: "8px", overflow: "auto",
        });
    }

    function refreshPlayback() {
        for (const entry of tracks.values()) {
            if (entry.track.kind === "audio") applySound(entry);
        }
        voiceProtection?.onAudibilityChanged?.(session.room);
    }

    function applyAudioOutput(sink, selectedRoom = session.room, isCurrent = () => selectedRoom === session.room) {
        if (!isCurrent()) return;
        const updates = [];
        for (const entry of tracks.values()) {
            if (entry.track.kind !== "audio" || entry.room !== selectedRoom) continue;
            if (!isCurrent()) break;
            const update = applyElementSink(entry.element, sink, entry, isCurrent);
            if (update) updates.push(update);
        }
        return updates.length ? Promise.all(updates) : undefined;
    }

    function hasAudioSinkSupport() {
        for (const entry of tracks.values()) {
            if (entry.track.kind === "audio" && typeof entry.element.setSinkId === "function")
                return true;
        }
        if (session.room?.remoteParticipants) {
            for (const peer of session.room.remoteParticipants.values()) {
                const pubs = peer?.audioTrackPublications?.values?.() ?? peer?.audioTrackPublications ?? [];
                for (const pub of pubs) {
                    const els = pub?.track?.attachedElements ?? pub?.audioTrack?.attachedElements ?? [];
                    if (els.some(el => typeof el?.setSinkId === "function")) return true;
                }
            }
        }
        return false;
    }

    function resumeAudioElements() {
        for (const entry of tracks.values()) {
            if (entry.track.kind !== "audio" || !entry.element.paused || typeof entry.element.play !== "function")
                continue;
            try {
                const playing = entry.element.play();
                if (playing && typeof playing.catch === "function") playing.catch(() => {
                    if (entry.room === session.room)
                        session.diagnostics?.lifecycle("playback_blocked", entry.publication.source === "microphone" ? "voice"
                            : entry.publication.source === "camera" ? "camera" : "screen", "in", entry.participant?.identity, entry.room);
                });
            } catch {
                // Autoplay may still be restricted until another user gesture.
            }
        }
    }

    function clearPeerSounds() {
        sounds.clear();
    }

    return {
        monitorScreens, setMonitorScreens, monitorStream, updateWatch, updateScreenVideoEnabled,
        setVoiceProtection, isScreenVoiceProtected, isVoiceTrackAudible,
        tracks, disabledCameras, screenSurfaces, screenViewports, screenViewportHidden, attachTrack, removeTrack,
        clearTracks, closePictureInPicture, setScreenPreview, setPeerSound, setCameraDisabled,
        setViewport, videoElement, setVideoOutput, setLocalScreenPreviewFps, screenPreviewElement,
        pictureInPictureSupported, pictureInPictureActive, openPictureInPicture, mount, setVideoBounds, refreshPlayback,
        applyAudioOutput, guardAudioElements, hasAudioSinkSupport, resumeAudioElements, clearPeerSounds,
    };
}
