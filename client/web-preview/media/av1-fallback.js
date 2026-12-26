// Two-level AV1 subscriber fallback for browsers without hardware AV1 decoding.
// Level 1 probes MediaCapabilities.decodingInfo on call join and removes video/AV1
// from subscriber codec preferences when hardware decode is unavailable.
// Level 2 monitors inbound-rtp and video playback quality stats during active streams
// and switches to non-AV1 codecs (LiveKit H.264 backup) on sustained decode degradation.

export const av1DecodeProbeProfile = Object.freeze({
    type: "webrtc",
    video: Object.freeze({
        contentType: "video/AV1",
        width: 1920,
        height: 1080,
        bitrate: 8_000_000,
        framerate: 60,
    }),
});

export const defaultDegradationConfig = Object.freeze({
    intervalMs: 2000,
    requiredIntervals: 3,
    maxElapsedMs: 15000,
    highFpsThreshold: 45,
    highFpsDecodeMs: 16,
    standardDecodeMs: 25,
    minDecodedFramesForDecodeMs: 5,
    minDropRatio: 0.15,
    minDroppedFrames: 3,
    minPlaybackDropRatio: 0.25,
    minPlaybackDroppedFrames: 5,
    minReceivedFpsForLowFps: 20,
    maxDecodedToReceivedRatio: 0.65,
    maxLowDecodedFps: 18,
    resubscribeDelayMs: 150,
    statsTimeoutMs: 1500,
    watchdogWindowMs: 3000,
    watchdogPollMs: 500,
    watchdogReconnectTimeoutMs: 8000,
    networkCongestionNackPerSec: 15,
    networkCongestionLossRatio: 0.03,
    minPacketsForNetworkLoss: 15,
});

const auxiliaryVideoCodecs = new Set([
    "video/rtx",
    "video/red",
    "video/ulpfec",
    "video/flexfec-03",
]);

const auxiliarySdpCodecNames = new Set(["rtx", "red", "ulpfec", "flexfec-03"]);

function counterDelta(current, previous, name) {
    if (!Number.isFinite(current?.[name]) || !Number.isFinite(previous?.[name])) return;
    const delta = current[name] - previous[name];
    if (delta >= 0) return delta;
}

function inboundVideoRtpStats(report) {
    if (!report) return;
    const candidates = [...report.values()].filter(
        item => item.type === "inbound-rtp" && (item.kind ?? item.mediaType) === "video",
    );
    return candidates.find(item => item.active !== false) ?? candidates[0];
}

function findVideoSections(sdp, mid) {
    if (typeof sdp !== "string" || !sdp) return [];
    const sections = sdp.split(/\r?\nm=/).slice(1);
    const videoSections = sections.filter(section => section.startsWith("video "));
    if (!videoSections.length) return [];

    if (mid !== undefined && mid !== null && mid !== "") {
        const midLine = `a=mid:${mid}`;
        const matched = videoSections.find(section => section.split(/\r?\n/).includes(midLine));
        return matched ? [matched] : [];
    }
    return videoSections;
}

function isCodecUnsupportedError(reason) {
    return reason === 1 || reason === "SE_CODEC_UNSUPPORTED";
}

async function getTrackStatsWithTimeout(track, timeoutMs) {
    if (typeof track?.getRTCStatsReport !== "function") return undefined;
    let statsPromise;
    try {
        statsPromise = Promise.resolve(track.getRTCStatsReport()).catch(() => undefined);
    } catch {
        return undefined;
    }
    let timer = null;
    try {
        return await Promise.race([
            statsPromise,
            new Promise(resolve => {
                timer = setTimeout(() => resolve(undefined), timeoutMs);
            }),
        ]);
    } finally {
        if (timer !== null) clearTimeout(timer);
    }
}

// Inspect LiveKit TrackInfo codecs to determine whether a published video track
// advertises video/AV1. Returns:
//   true  -> video/AV1 is advertised
//   false -> only non-AV1 video codecs are advertised (e.g., H.264-only)
//   null  -> codec metadata is unavailable
export function publicationHasAv1VideoCodec(publication) {
    const info = publication?.trackInfo ?? publication;
    if (!info || typeof info !== "object") return null;

    if (Array.isArray(info.codecs) && info.codecs.length > 0) {
        let foundVideoCodec = false;
        for (const codec of info.codecs) {
            const mime = codec?.mimeType?.toLowerCase();
            if (!mime || !mime.startsWith("video/") || auxiliaryVideoCodecs.has(mime)) continue;
            foundVideoCodec = true;
            if (mime === "video/av1") return true;
        }
        if (foundVideoCodec) return false;
    }

    if (typeof info.mimeType === "string" && info.mimeType) {
        const mime = info.mimeType.toLowerCase();
        if (mime === "video/av1") return true;
        if (mime.startsWith("video/") && !auxiliaryVideoCodecs.has(mime)) return false;
    }

    return null;
}

export async function probeHardwareAv1Decode({
    mediaCapabilities = globalThis.navigator?.mediaCapabilities,
    timeoutMs = 400,
} = {}) {
    if (typeof mediaCapabilities?.decodingInfo !== "function")
        return { avoidAv1: false, reason: "unavailable" };

    let timeout;
    try {
        const info = await Promise.race([
            mediaCapabilities.decodingInfo({
                type: av1DecodeProbeProfile.type,
                video: { ...av1DecodeProbeProfile.video },
            }),
            new Promise(resolve => { timeout = setTimeout(() => resolve(undefined), timeoutMs); }),
        ]);
        if (!info || typeof info !== "object")
            return { avoidAv1: false, reason: "timeout" };
        if (info.supported === false) {
            return {
                avoidAv1: true,
                supported: false,
                smooth: info.smooth,
                powerEfficient: info.powerEfficient,
                reason: "unsupported",
            };
        }
        if (info.powerEfficient === false) {
            return {
                avoidAv1: true,
                supported: info.supported,
                smooth: info.smooth,
                powerEfficient: false,
                reason: "software",
            };
        }
        if (info.smooth === false) {
            return {
                avoidAv1: true,
                supported: info.supported,
                smooth: false,
                powerEfficient: info.powerEfficient,
                reason: "unsmooth",
            };
        }
        return {
            avoidAv1: false,
            supported: info.supported,
            smooth: info.smooth,
            powerEfficient: info.powerEfficient,
            reason: "hardware",
        };
    } catch {
        return { avoidAv1: false, reason: "error" };
    } finally {
        clearTimeout(timeout);
    }
}

// Inspect LiveKit TrackInfo codecs to determine whether a published video track
// actually has a non-AV1 codec (e.g., H.264 backup). Returns:
//   true  -> at least one non-AV1 video codec is advertised
//   false -> only video/AV1 is advertised (no backup codec; never strip AV1)
//   null  -> codec metadata is unavailable
export function publicationHasNonAv1VideoCodec(publication) {
    const info = publication?.trackInfo ?? publication;
    if (!info || typeof info !== "object") return null;

    if (Array.isArray(info.codecs) && info.codecs.length > 0) {
        let foundVideoCodec = false;
        for (const codec of info.codecs) {
            const mime = codec?.mimeType?.toLowerCase();
            if (!mime || !mime.startsWith("video/") || auxiliaryVideoCodecs.has(mime)) continue;
            foundVideoCodec = true;
            if (mime !== "video/av1") return true;
        }
        if (foundVideoCodec) return false;
    }

    if (typeof info.mimeType === "string" && info.mimeType) {
        const mime = info.mimeType.toLowerCase();
        if (mime === "video/av1") return false;
        if (mime.startsWith("video/") && !auxiliaryVideoCodecs.has(mime)) return true;
    }

    return null;
}

// Extract the track identifier (LiveKit trackSid) from a video m-section's a=msid
// or a=ssrc msid attribute for the given mid.
export function remoteMediaTrackSid(sdp, mid) {
    const sections = findVideoSections(sdp, mid);
    for (const section of sections) {
        for (const line of section.split(/\r?\n/)) {
            const msidMatch = /^a=msid:\S+\s+(\S+)/.exec(line);
            if (msidMatch) return msidMatch[1];
            const ssrcMatch = /^a=ssrc:\d+\s+msid:\S+\s+(\S+)/.exec(line);
            if (ssrcMatch) return ssrcMatch[1];
        }
    }
    return undefined;
}

// Keep H.264/VP9/VP8 and their RTX/FEC companions, removing only video/AV1.
// Media codecs stay ahead of auxiliary entries (video/rtx, red, ulpfec).
// Returns null if no non-AV1 media video codec remains.
export function filterNonAv1VideoCodecs(codecs) {
    if (!Array.isArray(codecs) || !codecs.length) return null;
    const media = [];
    const auxiliary = [];
    for (const codec of codecs) {
        const mime = codec?.mimeType?.toLowerCase();
        if (!mime || mime === "video/av1") continue;
        if (auxiliaryVideoCodecs.has(mime)) auxiliary.push(codec);
        else if (mime.startsWith("video/")) media.push(codec);
    }
    return media.length ? [...media, ...auxiliary] : null;
}

// Check whether the remote offer for a video m-line includes at least one
// non-AV1 video codec. If the server only offers AV1 (no backup codec),
// caller must leave AV1 enabled so playback does not break.
export function remoteMediaHasNonAv1Video(sdp, mid) {
    if (typeof sdp !== "string" || !sdp) return true;
    const target = findVideoSections(sdp, mid);
    if (!target.length) return true;

    let foundMediaCodec = false;
    for (const section of target) {
        for (const line of section.split(/\r?\n/)) {
            const match = /^a=rtpmap:\d+\s+([^/\s]+)\/\d+/i.exec(line);
            if (!match) continue;
            const codec = match[1].toLowerCase();
            if (auxiliarySdpCodecNames.has(codec)) continue;
            foundMediaCodec = true;
            if (codec !== "av1") return true;
        }
    }
    return !foundMediaCodec;
}

export function clearSubscriberCodecPreferences(subscriber) {
    if (!subscriber) return;
    const transceivers = subscriber.getTransceivers?.() ?? subscriber.pc?.getTransceivers?.() ?? [];
    for (const transceiver of transceivers) {
        if (!transceiver || transceiver.direction === "stopped" || typeof transceiver.setCodecPreferences !== "function")
            continue;
        const kind = transceiver.receiver?.track?.kind ?? transceiver.sender?.track?.kind;
        if (kind !== "video") continue;
        try {
            transceiver.setCodecPreferences([]);
        } catch {
            // Ignore browsers that reject clearing codec preferences on this transceiver.
        }
    }
}

export function applySubscriberCodecPreferences(
    subscriber,
    { avoidAv1, capabilities, getPublicationByTrackSid } = {},
) {
    if (!avoidAv1 || !subscriber) return [];
    const transceivers = subscriber.getTransceivers?.() ?? subscriber.pc?.getTransceivers?.() ?? [];
    if (!transceivers.length) return [];

    const codecs = capabilities ?? globalThis.RTCRtpReceiver?.getCapabilities?.("video")?.codecs ?? [];
    const preferred = filterNonAv1VideoCodecs(codecs);
    if (!preferred) return [];

    const remoteSdp = subscriber.getRemoteDescription?.()?.sdp ?? subscriber.pc?.remoteDescription?.sdp;
    const modified = [];
    for (const transceiver of transceivers) {
        if (!transceiver || transceiver.direction === "stopped" || typeof transceiver.setCodecPreferences !== "function")
            continue;
        const kind = transceiver.receiver?.track?.kind ?? transceiver.sender?.track?.kind;
        if (kind !== "video") continue;

        let trackHasBackup = true;
        if (typeof getPublicationByTrackSid === "function") {
            const trackSid = remoteMediaTrackSid(remoteSdp, transceiver.mid) ?? transceiver.receiver?.track?.id;
            const publication = trackSid ? getPublicationByTrackSid(trackSid) : undefined;
            if (publication && publicationHasNonAv1VideoCodec(publication) === false)
                trackHasBackup = false;
        }

        if (!trackHasBackup || !remoteMediaHasNonAv1Video(remoteSdp, transceiver.mid)) {
            // Graceful fallback: publisher or server has AV1 only, keep default so playback continues.
            try { transceiver.setCodecPreferences([]); } catch { /* ignore */ }
            continue;
        }
        try {
            transceiver.setCodecPreferences(preferred);
            modified.push(transceiver);
        } catch {
            // Ignore browsers that reject setCodecPreferences on this transceiver.
        }
    }
    return modified;
}

export function createAv1DegradationDetector(overrides = {}) {
    const config = { ...defaultDegradationConfig, ...overrides };
    const baselines = new Map();

    function sample(trackKey, report, playbackQuality, { networkCongested = false } = {}) {
        const rtp = inboundVideoRtpStats(report);
        if (!rtp) return { degraded: false, shouldFallback: false, reason: "no-rtp" };

        const codecMime = report.get(rtp.codecId)?.mimeType?.toLowerCase() ?? "";
        if (codecMime !== "video/av1") {
            baselines.delete(trackKey);
            return { degraded: false, shouldFallback: false, codec: codecMime, reason: "non-av1" };
        }

        const previous = baselines.get(trackKey);
        const snapshot = {
            rtpId: rtp.id,
            timestamp: rtp.timestamp,
            framesReceived: rtp.framesReceived,
            framesDecoded: rtp.framesDecoded,
            framesDropped: rtp.framesDropped,
            totalDecodeTime: rtp.totalDecodeTime,
            freezeCount: rtp.freezeCount,
            bytesReceived: rtp.bytesReceived,
            nackCount: rtp.nackCount,
            packetsReceived: rtp.packetsReceived,
            packetsLost: rtp.packetsLost,
            totalVideoFrames: playbackQuality?.totalVideoFrames,
            droppedVideoFrames: playbackQuality?.droppedVideoFrames,
            streak: 0,
        };

        if (!previous || previous.rtpId !== rtp.id) {
            baselines.set(trackKey, snapshot);
            return { degraded: false, shouldFallback: false, codec: codecMime, reason: "baseline" };
        }

        const elapsed = rtp.timestamp - previous.timestamp;
        if (!(elapsed > 0 && elapsed <= config.maxElapsedMs)) {
            if (!Number.isFinite(elapsed) || elapsed > 0) baselines.set(trackKey, snapshot);
            return { degraded: false, shouldFallback: false, codec: codecMime, reason: "elapsed-out-of-range" };
        }

        const deltaReceived = counterDelta(rtp, previous, "framesReceived");
        const deltaDecoded = counterDelta(rtp, previous, "framesDecoded");
        const deltaDropped = counterDelta(rtp, previous, "framesDropped");
        const deltaDecodeTime = counterDelta(rtp, previous, "totalDecodeTime");
        const deltaFreezes = counterDelta(rtp, previous, "freezeCount");
        const deltaBytes = counterDelta(rtp, previous, "bytesReceived");
        const deltaNack = counterDelta(rtp, previous, "nackCount");
        const deltaPacketsReceived = counterDelta(rtp, previous, "packetsReceived");
        const rawDeltaPacketsLost = Number.isFinite(rtp.packetsLost) && Number.isFinite(previous.packetsLost)
            ? rtp.packetsLost - previous.packetsLost : undefined;
        const deltaPacketsLost = rawDeltaPacketsLost === undefined ? undefined : Math.max(0, rawDeltaPacketsLost);
        const deltaPlaybackTotal = counterDelta(snapshot, previous, "totalVideoFrames");
        const deltaPlaybackDropped = counterDelta(snapshot, previous, "droppedVideoFrames");

        const isLive = (deltaBytes ?? 0) > 0 || (deltaReceived ?? 0) > 0 || (deltaDecoded ?? 0) > 0;
        if (!isLive) {
            baselines.set(trackKey, snapshot);
            return { degraded: false, shouldFallback: false, codec: codecMime, reason: "idle" };
        }

        const receivedFps = deltaReceived !== undefined ? deltaReceived * 1000 / elapsed : undefined;
        const decodedFps = deltaDecoded !== undefined
            ? deltaDecoded * 1000 / elapsed
            : (Number.isFinite(rtp.framesPerSecond) ? rtp.framesPerSecond : undefined);
        const avgDecodeMs = deltaDecodeTime !== undefined && (deltaDecoded ?? 0) > 0
            ? deltaDecodeTime * 1000 / deltaDecoded
            : undefined;
        const nackPerSec = deltaNack !== undefined ? deltaNack * 1000 / elapsed : undefined;
        const totalPackets = deltaPacketsReceived !== undefined && deltaPacketsLost !== undefined
            ? deltaPacketsReceived + deltaPacketsLost : undefined;
        const packetLossRatio = totalPackets !== undefined && totalPackets >= config.minPacketsForNetworkLoss
            ? deltaPacketsLost / totalPackets : undefined;
        const transportCongested = Boolean(
            networkCongested ||
            (nackPerSec !== undefined && nackPerSec >= config.networkCongestionNackPerSec) ||
            (packetLossRatio !== undefined && packetLossRatio >= config.networkCongestionLossRatio),
        );
        const totalFrames = (deltaReceived ?? 0) > 0
            ? deltaReceived
            : (deltaDropped ?? 0) + (deltaDecoded ?? 0);
        const dropRatio = deltaDropped !== undefined && totalFrames > 0 ? deltaDropped / totalFrames : 0;
        const playbackDropRatio = deltaPlaybackDropped !== undefined && (deltaPlaybackTotal ?? 0) > 0
            ? deltaPlaybackDropped / deltaPlaybackTotal
            : 0;
        const isSoftwareDecoder = rtp.powerEfficientDecoder === false ||
            /dav1d|libaom|software/i.test(rtp.decoderImplementation || "");

        const reasons = [];
        const decodeThresholdMs = (receivedFps >= config.highFpsThreshold || decodedFps >= config.highFpsThreshold)
            ? config.highFpsDecodeMs
            : config.standardDecodeMs;
        if (avgDecodeMs !== undefined && (deltaDecoded ?? 0) >= config.minDecodedFramesForDecodeMs &&
            avgDecodeMs > decodeThresholdMs) {
            reasons.push("high-decode-time");
        }
        // Under confirmed network congestion (high NACKs/loss), frame drops, low FPS, and freezes
        // are transport artifacts rather than AV1 decoder overload; only high decode time still applies.
        if (!transportCongested) {
            if ((deltaDropped ?? 0) >= config.minDroppedFrames && dropRatio >= config.minDropRatio) {
                reasons.push("high-frame-drops");
            }
            if ((deltaPlaybackDropped ?? 0) >= config.minPlaybackDroppedFrames &&
                playbackDropRatio >= config.minPlaybackDropRatio) {
                reasons.push("high-playback-drops");
            }
            if (receivedFps !== undefined && receivedFps >= config.minReceivedFpsForLowFps &&
                decodedFps !== undefined && decodedFps < receivedFps * config.maxDecodedToReceivedRatio &&
                decodedFps < config.maxLowDecodedFps) {
                reasons.push("low-fps");
            }
            if (isSoftwareDecoder && (deltaFreezes ?? 0) >= 1) {
                reasons.push("software-freeze");
            }
        }

        const degraded = reasons.length > 0;
        snapshot.streak = degraded ? previous.streak + 1 : 0;
        baselines.set(trackKey, snapshot);

        return {
            degraded,
            shouldFallback: snapshot.streak >= config.requiredIntervals,
            streak: snapshot.streak,
            reasons,
            codec: codecMime,
            avgDecodeMs,
            dropRatio,
            playbackDropRatio,
            receivedFps,
            decodedFps,
            deltaFreezes,
            decoder: rtp.decoderImplementation,
        };
    }

    function remove(trackKey) {
        baselines.delete(trackKey);
    }

    function reset() {
        baselines.clear();
    }

    return { sample, remove, reset };
}

export function createAv1Fallback(session, { streams, voiceProtection, config = {}, logger = console } = {}) {
    const settings = { ...defaultDegradationConfig, ...config };
    const detector = createAv1DegradationDetector(settings);
    const wrappedEngines = new WeakSet();
    const wrappedRooms = new WeakSet();
    const wrappedSubscribers = new WeakSet();
    const resubscribeTimers = new Set();
    const loggedAv1OnlyTracks = new Set();
    const watchedDecodeTracks = new Map();
    const filteredTrackSids = new Set();
    const clearedTrackSids = new Set();
    const verifiedDecodeTracks = new Map();

    let activeRoom = null;
    let roomGeneration = 0;
    let avoidAv1 = false;
    let rolledBack = false;
    let loggedFallback = false;
    let probePromise = Promise.resolve({ avoidAv1: false, reason: "idle" });
    let monitorTimer = null;
    let activePollGen = 0;
    let watchdogPollTimer = null;
    let watchdogReconnectTimer = null;
    let activeWatchdogPollGen = 0;
    let pendingFallbackTracks = null;
    let reconnectAttemptSeq = 0;
    let pendingReconnectAttemptId = 0;
    let awaitingReconnect = false;
    let activeSubscriber = null;
    let subscriberGeneration = 0;
    let subscriberCodecFilterApplied = false;
    let hasUnidentifiedFilteredTransceiver = false;

    function logFallbackOnce(level, detail) {
        if (loggedFallback) return;
        loggedFallback = true;
        if (level === "preventive") {
            logger?.info?.("[driscord-media] Hardware AV1 decoding unavailable; preferring non-AV1 video codecs", detail);
        } else {
            logger?.warn?.("[driscord-media] AV1 decoding degraded; switching subscriber to non-AV1 backup codec", detail);
        }
    }

    function clearResubscribeTimers() {
        for (const timer of resubscribeTimers) clearTimeout(timer);
        resubscribeTimers.clear();
    }

    function clearWatchdog() {
        if (watchdogPollTimer !== null) {
            clearInterval(watchdogPollTimer);
            watchdogPollTimer = null;
        }
        if (watchdogReconnectTimer !== null) {
            clearTimeout(watchdogReconnectTimer);
            watchdogReconnectTimer = null;
        }
        pendingFallbackTracks = null;
        pendingReconnectAttemptId = 0;
        awaitingReconnect = false;
        watchedDecodeTracks.clear();
    }

    function resetSubscriberCodecFilter(subscriber = null, expectedSubGen = null) {
        if (subscriber && subscriber !== activeSubscriber) return;
        if (expectedSubGen !== null && expectedSubGen !== subscriberGeneration) return;
        subscriberCodecFilterApplied = false;
        filteredTrackSids.clear();
        clearedTrackSids.clear();
        hasUnidentifiedFilteredTransceiver = false;
    }

    function setActiveSubscriber(subscriber) {
        if (!subscriber || subscriber === activeSubscriber) return;
        activeSubscriber = subscriber;
        subscriberGeneration++;
        resetSubscriberCodecFilter();
        verifiedDecodeTracks.clear();
        watchedDecodeTracks.clear();
        if (watchdogPollTimer !== null) {
            clearInterval(watchdogPollTimer);
            watchdogPollTimer = null;
        }
    }

    function recordSubscriberCodecFilter(
        selected,
        subscriber,
        modified,
        expectedSubGen = subscriberGeneration,
        { reconcile = true } = {},
    ) {
        if (activeRoom !== selected || !subscriber ||
            subscriber !== activeSubscriber || expectedSubGen !== subscriberGeneration) {
            return false;
        }
        const remoteSdp = subscriber.getRemoteDescription?.()?.sdp ?? subscriber.pc?.remoteDescription?.sdp;
        const modifiedMids = new Set();
        for (const transceiver of modified) {
            if (!transceiver) continue;
            if (transceiver.mid !== undefined && transceiver.mid !== null)
                modifiedMids.add(transceiver.mid);
            const trackSid = remoteMediaTrackSid(remoteSdp, transceiver.mid) ?? transceiver.receiver?.track?.id;
            if (trackSid) {
                filteredTrackSids.add(trackSid);
                clearedTrackSids.delete(trackSid);
            } else {
                hasUnidentifiedFilteredTransceiver = true;
            }
        }
        const transceivers = subscriber.getTransceivers?.() ?? subscriber.pc?.getTransceivers?.() ?? [];
        for (const transceiver of transceivers) {
            if (!transceiver || transceiver.direction === "stopped") continue;
            const kind = transceiver.receiver?.track?.kind ?? transceiver.sender?.track?.kind;
            if (kind !== "video") continue;
            if (transceiver.mid !== undefined && transceiver.mid !== null && modifiedMids.has(transceiver.mid))
                continue;
            const trackSid = remoteMediaTrackSid(remoteSdp, transceiver.mid) ?? transceiver.receiver?.track?.id;
            if (trackSid && !filteredTrackSids.has(trackSid)) {
                clearedTrackSids.add(trackSid);
            }
        }
        if (modified.length > 0) {
            subscriberCodecFilterApplied = true;
        }
        if (reconcile && subscriberCodecFilterApplied) {
            registerSubscribedTracksForWatchdog(selected, { skipVerified: true });
        }
        return subscriberCodecFilterApplied;
    }

    function isPublicationActiveAndDesired(publication, { meta = null } = {}) {
        if (!publication) return true;
        if (publication.isMuted === true) return false;
        if (publication.isEnabled === false) return false;
        if (publication.isDesired === false) return false;
        if (meta && session.manualSubscriptions && !publication.isDesired) {
            const watchingScreen = meta.source === "screen_share" && session.watching?.has?.(meta.identity);
            if (!watchingScreen) return false;
        }
        return true;
    }

    function isPublicationAffectedByAv1Filter(
        publication,
        trackSid,
        { requireBackupCodec = true, checkTransceiverMatch = true } = {},
    ) {
        if (!subscriberCodecFilterApplied) return false;
        if (publication && publication.kind && publication.kind !== "video") return false;
        if (publicationHasAv1VideoCodec(publication) === false) return false;
        if (requireBackupCodec && publicationHasNonAv1VideoCodec(publication) === false) return false;
        if (requireBackupCodec && trackSid && clearedTrackSids.has(trackSid)) return false;
        if (checkTransceiverMatch && trackSid &&
            !hasUnidentifiedFilteredTransceiver && filteredTrackSids.size > 0 && !filteredTrackSids.has(trackSid)) {
            return false;
        }
        return true;
    }

    function isTrackEligibleForWatchdog(trackSid, entry) {
        if (!trackSid || !entry || entry.local || entry.track?.kind !== "video" ||
            typeof entry.track?.getRTCStatsReport !== "function")
            return false;
        return isPublicationAffectedByAv1Filter(entry.publication, trackSid, {
            requireBackupCodec: true,
            checkTransceiverMatch: true,
        });
    }

    function deleteWatchIfCurrent(trackSid, watch) {
        if (watchedDecodeTracks.get(trackSid) === watch) {
            watchedDecodeTracks.delete(trackSid);
        }
    }

    function stopMonitor() {
        if (monitorTimer !== null) {
            clearInterval(monitorTimer);
            monitorTimer = null;
        }
    }

    function hasRemoteVideoTracks() {
        for (const entry of streams.tracks.values()) {
            if (!entry.local && entry.track?.kind === "video" &&
                typeof entry.track?.getRTCStatsReport === "function")
                return true;
        }
        return false;
    }

    function findPublicationByTrackSid(selected, trackSid) {
        if (!trackSid) return undefined;
        const tracked = streams.tracks.get(trackSid)?.publication;
        if (tracked) return tracked;
        const participants = selected?.remoteParticipants?.values?.();
        if (!participants) return undefined;
        for (const participant of participants) {
            const publication = participant.getTrackPublicationBySid?.(trackSid) ??
                participant.trackPublications?.get?.(trackSid);
            if (publication) return publication;
        }
        return undefined;
    }

    function roomHasActiveAv1OnlyVideo(selected) {
        for (const entry of streams.tracks.values()) {
            if (entry.local || entry.track?.kind !== "video") continue;
            if (publicationHasNonAv1VideoCodec(entry.publication) === false) return true;
        }
        const participants = selected?.remoteParticipants?.values?.();
        if (participants) {
            for (const participant of participants) {
                const publications = participant.trackPublications?.values?.();
                if (!publications) continue;
                for (const publication of publications) {
                    if (publication?.kind !== "video") continue;
                    const active = publication.isSubscribed || publication.isDesired;
                    if (active && publicationHasNonAv1VideoCodec(publication) === false) return true;
                }
            }
        }
        return false;
    }

    function resubscribeVideoTracks(selected, triggerEntry) {
        const targets = new Map();
        for (const entry of streams.tracks.values()) {
            if (entry.local || entry.track?.kind !== "video") continue;
            if (!triggerEntry || entry.publication?.source === "screen_share" || entry === triggerEntry) {
                if (typeof entry.publication?.setSubscribed === "function")
                    targets.set(entry.publication.trackSid, entry);
            }
        }
        if (!targets.size) return;

        for (const entry of targets.values()) {
            try {
                entry.publication.setSubscribed(false);
            } catch {
                // Ignore publications that already closed.
            }
        }

        const gen = roomGeneration;
        const timer = setTimeout(() => {
            resubscribeTimers.delete(timer);
            if (gen !== roomGeneration || activeRoom !== selected || selected !== session.room ||
                selected.state !== "connected")
                return;
            if (session.manualSubscriptions) {
                session.reconcileSubscriptions();
                return;
            }
            for (const entry of targets.values()) {
                const participant = selected.remoteParticipants?.get(entry.participant?.identity);
                const publication = participant?.getTrackPublication?.(entry.publication.source);
                if (publication === entry.publication) {
                    try { publication.setSubscribed(true); } catch { /* ignore */ }
                }
            }
        }, settings.resubscribeDelayMs);
        timer?.unref?.();
        resubscribeTimers.add(timer);
    }

    function rollbackFallback(selected, reason, detail = {}) {
        if (rolledBack || !avoidAv1 || activeRoom !== selected) return;
        session.diagnostics?.lifecycle("fallback_failed", "screen", "in", undefined, selected);
        rolledBack = true;
        avoidAv1 = false;
        stopMonitor();
        clearWatchdog();
        clearResubscribeTimers();
        detector.reset();
        logger?.warn?.("[driscord-media] AV1 fallback failed; reverting to default video codecs", {
            reason,
            ...detail,
        });
        clearSubscriberCodecPreferences(selected.engine?.pcManager?.subscriber);
        subscriberGeneration++;
        resetSubscriberCodecFilter();
        verifiedDecodeTracks.clear();

        // Pion WebRTC latches negotiatedVideoCodecs per subscriber PeerConnection, so
        // restoring AV1 after a non-AV1 negotiation requires a fresh subscriber PC.
        if (typeof selected.engine?.reconnect === "function") {
            try {
                selected.engine.reconnect();
                return;
            } catch {
                // Fall back to explicit resubscribe below if reconnect throws.
            }
        }
        resubscribeVideoTracks(selected);
    }

    function ensureWatchdogPoller(selected = activeRoom) {
        if (watchdogPollTimer !== null || !watchedDecodeTracks.size) return;
        if (!selected || activeRoom !== selected || selected !== session.room ||
            selected.state !== "connected" || !avoidAv1 || rolledBack || !subscriberCodecFilterApplied)
            return;
        watchdogPollTimer = setInterval(() => { void pollWatchdog(); }, settings.watchdogPollMs);
        watchdogPollTimer?.unref?.();
    }

    function preparePendingFallbackTargets(targets) {
        clearWatchdog();
        pendingFallbackTracks = new Map();
        for (const entry of targets) {
            const trackSid = entry.publication?.trackSid;
            if (!trackSid) continue;
            pendingFallbackTracks.set(trackSid, {
                identity: entry.participant?.identity,
                source: entry.publication?.source,
            });
        }
        if (!pendingFallbackTracks.size) {
            pendingFallbackTracks = null;
            return 0;
        }
        pendingReconnectAttemptId = ++reconnectAttemptSeq;
        return pendingReconnectAttemptId;
    }

    function scheduleResubscriptionDeadline(selected, attemptId) {
        if (watchdogReconnectTimer !== null) {
            clearTimeout(watchdogReconnectTimer);
            watchdogReconnectTimer = null;
        }
        if (!attemptId || attemptId !== pendingReconnectAttemptId ||
            !pendingFallbackTracks?.size || !avoidAv1 || rolledBack)
            return;
        const gen = roomGeneration;
        watchdogReconnectTimer = setTimeout(() => {
            watchdogReconnectTimer = null;
            if (gen !== roomGeneration || activeRoom !== selected || selected !== session.room ||
                !avoidAv1 || rolledBack || attemptId !== pendingReconnectAttemptId)
                return;
            if (selected.state !== "connected") {
                // Connection is not ready yet; preserve pending targets until Reconnected.
                return;
            }
            if (!pendingFallbackTracks?.size) return;
            const missing = [];
            for (const [trackSid, meta] of pendingFallbackTracks.entries()) {
                if (streams.tracks.has(trackSid)) continue;
                const publication = findPublicationByTrackSid(selected, trackSid);
                if (!publication) continue;
                if (!isPublicationAffectedByAv1Filter(publication, trackSid, {
                    requireBackupCodec: true,
                    checkTransceiverMatch: false,
                }))
                    continue;
                if (isPublicationActiveAndDesired(publication, { meta }))
                    missing.push(trackSid);
            }
            pendingFallbackTracks = null;
            pendingReconnectAttemptId = 0;
            awaitingReconnect = false;
            if (missing.length) {
                rollbackFallback(selected, "resubscribe-timeout", { missingTrackSids: missing });
            }
        }, settings.watchdogReconnectTimeoutMs);
        watchdogReconnectTimer?.unref?.();
    }

    function registerSubscribedTracksForWatchdog(selected, { skipVerified = false } = {}) {
        if (activeRoom !== selected || !avoidAv1 || rolledBack || !subscriberCodecFilterApplied) return;
        for (const [trackSid, entry] of streams.tracks.entries()) {
            if (!isTrackEligibleForWatchdog(trackSid, entry)) continue;
            const wasPending = pendingFallbackTracks?.delete(trackSid) ?? false;
            if (skipVerified && !wasPending && verifiedDecodeTracks.get(trackSid) === entry)
                continue;
            const existing = watchedDecodeTracks.get(trackSid);
            if (existing && existing.entry === entry) {
                if (wasPending) existing.strict = true;
                continue;
            }
            watchedDecodeTracks.set(trackSid, {
                entry,
                stallStartedAt: null,
                initialDecoded: null,
                baselineBytes: 0,
                sawBytes: false,
                strict: wasPending,
            });
        }
        if (pendingFallbackTracks && pendingFallbackTracks.size === 0) {
            pendingFallbackTracks = null;
            pendingReconnectAttemptId = 0;
            awaitingReconnect = false;
            if (watchdogReconnectTimer !== null) {
                clearTimeout(watchdogReconnectTimer);
                watchdogReconnectTimer = null;
            }
        }
        ensureWatchdogPoller(selected);
    }

    async function pollWatchdog() {
        const selected = activeRoom;
        const gen = roomGeneration;
        if (!selected || selected !== session.room || selected.state !== "connected" ||
            !avoidAv1 || rolledBack || !subscriberCodecFilterApplied || !watchedDecodeTracks.size) {
            if (watchdogPollTimer !== null) {
                clearInterval(watchdogPollTimer);
                watchdogPollTimer = null;
            }
            return;
        }
        if (activeWatchdogPollGen === gen) return;

        const targets = [];
        for (const [trackSid, watch] of watchedDecodeTracks.entries()) {
            const entry = streams.tracks.get(trackSid);
            if (!isTrackEligibleForWatchdog(trackSid, entry)) {
                watchedDecodeTracks.delete(trackSid);
                continue;
            }
            targets.push([trackSid, entry, watch]);
        }
        if (!targets.length) {
            if (watchdogPollTimer !== null) {
                clearInterval(watchdogPollTimer);
                watchdogPollTimer = null;
            }
            return;
        }

        activeWatchdogPollGen = gen;
        try {
            const reports = await Promise.all(
                targets.map(([, entry]) => getTrackStatsWithTimeout(entry.track, settings.statsTimeoutMs)),
            );
            if (gen !== roomGeneration || activeRoom !== selected || selected !== session.room ||
                selected.state !== "connected" || !avoidAv1 || rolledBack || !subscriberCodecFilterApplied)
                return;

            const now = Date.now();
            for (let index = 0; index < targets.length; index++) {
                const [trackSid, entry, watch] = targets[index];
                if (watchedDecodeTracks.get(trackSid) !== watch) continue;
                if (streams.tracks.get(trackSid) !== entry || !isTrackEligibleForWatchdog(trackSid, entry)) {
                    deleteWatchIfCurrent(trackSid, watch);
                    continue;
                }
                const report = reports[index];
                const rtp = inboundVideoRtpStats(report);
                if (!isPublicationActiveAndDesired(entry.publication) ||
                    voiceProtection?.isTrackPaused?.(trackSid) ||
                    voiceProtection?.isCongested?.()) {
                    watch.stallStartedAt = null;
                    watch.sawBytes = false;
                    if (Number.isFinite(rtp?.bytesReceived)) watch.baselineBytes = rtp.bytesReceived;
                    if (Number.isFinite(rtp?.framesDecoded)) watch.initialDecoded = rtp.framesDecoded;
                    continue;
                }
                if (!report || !rtp || !Number.isFinite(rtp.framesDecoded)) {
                    watch.stallStartedAt = null;
                    continue;
                }

                const framesDecoded = rtp.framesDecoded;
                const bytesReceived = Number.isFinite(rtp.bytesReceived) ? rtp.bytesReceived : 0;
                const codecMime = report.get?.(rtp.codecId)?.mimeType?.toLowerCase() || "";

                if (watch.stallStartedAt === null) watch.stallStartedAt = now;
                if (bytesReceived > watch.baselineBytes) watch.sawBytes = true;
                if (watch.initialDecoded === null) {
                    watch.initialDecoded = framesDecoded;
                    if (framesDecoded > 0 && codecMime) {
                        deleteWatchIfCurrent(trackSid, watch);
                        verifiedDecodeTracks.set(trackSid, entry);
                        if (watch.strict) {
                            session.diagnostics?.lifecycle("fallback", "screen", "in", entry.participant?.identity, selected);
                            logger?.info?.("[driscord-media] AV1 fallback verified; remote video decoding", {
                                trackSid,
                                codec: codecMime,
                                framesDecoded,
                            });
                        }
                        continue;
                    }
                } else if (framesDecoded > watch.initialDecoded) {
                    deleteWatchIfCurrent(trackSid, watch);
                    verifiedDecodeTracks.set(trackSid, entry);
                    if (watch.strict) {
                        session.diagnostics?.lifecycle("fallback", "screen", "in", entry.participant?.identity, selected);
                        logger?.info?.("[driscord-media] AV1 fallback verified; remote video decoding", {
                            trackSid,
                            codec: codecMime,
                            framesDecoded,
                        });
                    }
                    continue;
                }

                if (now - watch.stallStartedAt >= settings.watchdogWindowMs) {
                    if (watch.sawBytes || watch.strict) {
                        rollbackFallback(
                            selected,
                            watch.sawBytes ? "bytes-without-decoded-frames" : "no-decoded-frames",
                            { trackSid, bytesReceived, framesDecoded, codec: codecMime },
                        );
                        return;
                    }
                    deleteWatchIfCurrent(trackSid, watch);
                }
            }
        } finally {
            if (activeWatchdogPollGen === gen) {
                activeWatchdogPollGen = 0;
            }
            if (gen === roomGeneration && !watchedDecodeTracks.size && watchdogPollTimer !== null) {
                clearInterval(watchdogPollTimer);
                watchdogPollTimer = null;
            }
        }
    }

    function handleCodecUnsupported(selected, trackSid, detail) {
        if (activeRoom !== selected || !avoidAv1 || rolledBack) return;
        const publication = findPublicationByTrackSid(selected, trackSid);
        if (!publication) return;
        if (!isPublicationAffectedByAv1Filter(publication, trackSid, {
            requireBackupCodec: false,
            checkTransceiverMatch: false,
        }))
            return;
        if (!isPublicationActiveAndDesired(publication)) return;
        rollbackFallback(selected, "codec-unsupported", detail);
    }

    function attachSubscriber(selected, subscriber) {
        if (!subscriber || typeof subscriber.createAndSetAnswer !== "function")
            return;
        setActiveSubscriber(subscriber);
        if (wrappedSubscribers.has(subscriber)) return;
        wrappedSubscribers.add(subscriber);
        const originalCreateAndSetAnswer = subscriber.createAndSetAnswer;
        subscriber.createAndSetAnswer = async function (...args) {
            if (activeRoom !== selected || this !== activeSubscriber) {
                return originalCreateAndSetAnswer.apply(this, args);
            }
            const subGen = subscriberGeneration;
            await probePromise;
            if (activeRoom !== selected || this !== activeSubscriber || subGen !== subscriberGeneration) {
                return originalCreateAndSetAnswer.apply(this, args);
            }
            const allowStrip = avoidAv1 && !rolledBack && !roomHasActiveAv1OnlyVideo(selected);
            let modified = [];
            if (allowStrip) {
                modified = applySubscriberCodecPreferences(this, {
                    avoidAv1: true,
                    getPublicationByTrackSid: sid => findPublicationByTrackSid(selected, sid),
                });
            } else if (avoidAv1 && !rolledBack) {
                clearSubscriberCodecPreferences(this);
                resetSubscriberCodecFilter(this, subGen);
            }
            try {
                const answer = await originalCreateAndSetAnswer.apply(this, args);
                if (allowStrip && activeRoom === selected && this === activeSubscriber &&
                    subGen === subscriberGeneration && avoidAv1 && !rolledBack) {
                    recordSubscriberCodecFilter(selected, this, modified, subGen);
                }
                return answer;
            } catch (error) {
                if (!modified.length) throw error;
                // Graceful fallback if the browser rejects the filtered codec list for this offer.
                for (const transceiver of modified) {
                    try { transceiver.setCodecPreferences([]); } catch { /* ignore */ }
                }
                if (activeRoom === selected && this === activeSubscriber && subGen === subscriberGeneration) {
                    resetSubscriberCodecFilter(this, subGen);
                }
                return originalCreateAndSetAnswer.apply(this, args);
            }
        };
    }

    function bindEngine(selected) {
        if (!selected || activeRoom !== selected) return;
        if (!wrappedRooms.has(selected) && typeof selected.on === "function") {
            wrappedRooms.add(selected);
            selected.on("trackSubscriptionFailed", (trackSid, participant, reason) => {
                if (!isCodecUnsupportedError(reason)) return;
                handleCodecUnsupported(selected, trackSid, {
                    trackSid,
                    identity: participant?.identity,
                    reason,
                });
            });
        }
        const engine = selected.engine;
        if (!engine) return;
        const subscriber = engine.pcManager?.subscriber;
        if (subscriber) attachSubscriber(selected, subscriber);
        if (wrappedEngines.has(engine) || typeof engine.on !== "function") return;
        wrappedEngines.add(engine);
        engine.on("transportsCreated", (_publisher, createdSubscriber) => {
            if (activeRoom === selected && createdSubscriber)
                attachSubscriber(selected, createdSubscriber);
        });
        engine.on("subscriptionError", response => {
            if (!isCodecUnsupportedError(response?.err)) return;
            handleCodecUnsupported(selected, response?.trackSid, {
                trackSid: response?.trackSid,
                err: response?.err,
            });
        });
    }

    function triggerDynamicFallback(selected, entry, verdict) {
        if (avoidAv1 || rolledBack || activeRoom !== selected) return;
        const trackSid = entry.publication?.trackSid;
        if (publicationHasNonAv1VideoCodec(entry.publication) === false || roomHasActiveAv1OnlyVideo(selected)) {
            if (trackSid && !loggedAv1OnlyTracks.has(trackSid)) {
                loggedAv1OnlyTracks.add(trackSid);
                logger?.info?.(
                    "[driscord-media] AV1 decoding degraded, but track has no non-AV1 backup codec; keeping AV1",
                    {
                        identity: entry.participant?.identity,
                        source: entry.publication?.source,
                        trackSid,
                        reasons: verdict.reasons,
                    },
                );
            }
            if (trackSid) detector.remove(trackSid);
            return;
        }

        avoidAv1 = true;
        stopMonitor();
        detector.reset();
        logFallbackOnce("dynamic", {
            identity: entry.participant?.identity,
            source: entry.publication?.source,
            reasons: verdict.reasons,
            avgDecodeMs: verdict.avgDecodeMs !== undefined ? Math.round(verdict.avgDecodeMs * 10) / 10 : undefined,
            dropRatio: verdict.dropRatio !== undefined ? Math.round(verdict.dropRatio * 1000) / 1000 : undefined,
            playbackDropRatio: verdict.playbackDropRatio !== undefined
                ? Math.round(verdict.playbackDropRatio * 1000) / 1000
                : undefined,
            decodedFps: verdict.decodedFps !== undefined ? Math.round(verdict.decodedFps * 10) / 10 : undefined,
            receivedFps: verdict.receivedFps !== undefined ? Math.round(verdict.receivedFps * 10) / 10 : undefined,
            deltaFreezes: verdict.deltaFreezes,
            decoder: verdict.decoder,
        });

        const targets = [];
        for (const tracked of streams.tracks.values()) {
            if (tracked.local || tracked.track?.kind !== "video") continue;
            if (publicationHasAv1VideoCodec(tracked.publication) === false) continue;
            if (publicationHasNonAv1VideoCodec(tracked.publication) === false) continue;
            if (tracked.publication?.source === "screen_share" || tracked === entry)
                targets.push(tracked);
        }
        const attemptId = preparePendingFallbackTargets(targets);

        // LiveKit SFU (Pion WebRTC MediaEngine) latches negotiatedVideoCodecs on the
        // first video answer of a subscriber PeerConnection and never removes AV1 on
        // subsequent renegotiations. A full reconnect establishes a fresh subscriber PC
        // whose initial video answer omits video/AV1 so the SFU activates H.264 backup.
        if (typeof selected.engine?.reconnect === "function") {
            if (attemptId) awaitingReconnect = true;
            try {
                selected.engine.reconnect();
                return;
            } catch {
                awaitingReconnect = false;
                // Fall back to local codec preference + resubscribe if reconnect throws.
            }
        }
        bindEngine(selected);
        const subscriber = selected.engine?.pcManager?.subscriber;
        const modified = applySubscriberCodecPreferences(subscriber, {
            avoidAv1: true,
            getPublicationByTrackSid: sid => findPublicationByTrackSid(selected, sid),
        });
        recordSubscriberCodecFilter(selected, subscriber, modified, subscriberGeneration, { reconcile: false });
        resubscribeVideoTracks(selected, entry);
        if (attemptId && subscriberCodecFilterApplied) {
            scheduleResubscriptionDeadline(selected, attemptId);
        }
    }

    async function pollVideoStats() {
        const selected = activeRoom;
        const gen = roomGeneration;
        if (!selected || selected !== session.room || selected.state !== "connected" || avoidAv1 || rolledBack) {
            stopMonitor();
            return;
        }
        if (activePollGen === gen) return;
        const entries = [...streams.tracks.values()].filter(entry =>
            !entry.local && entry.track?.kind === "video" &&
            typeof entry.track?.getRTCStatsReport === "function" &&
            entry.publication?.isEnabled !== false &&
            !voiceProtection?.isTrackPaused?.(entry.publication?.trackSid));
        if (!entries.length) {
            if (!hasRemoteVideoTracks()) stopMonitor();
            return;
        }

        activePollGen = gen;
        try {
            const reports = await Promise.all(
                entries.map(entry => getTrackStatsWithTimeout(entry.track, settings.statsTimeoutMs)),
            );
            if (gen !== roomGeneration || activeRoom !== selected || selected !== session.room ||
                selected.state !== "connected" || avoidAv1 || rolledBack)
                return;
            for (let index = 0; index < entries.length; index++) {
                const entry = entries[index];
                const report = reports[index];
                const trackSid = entry.publication?.trackSid;
                if (!report || !trackSid || streams.tracks.get(trackSid) !== entry) continue;
                if (entry.publication?.isEnabled === false || voiceProtection?.isTrackPaused?.(trackSid)) {
                    detector.remove(trackSid);
                    continue;
                }
                if (loggedAv1OnlyTracks.has(trackSid) &&
                    publicationHasNonAv1VideoCodec(entry.publication) === false)
                    continue;
                let playbackQuality;
                try {
                    playbackQuality = entry.element?.getVideoPlaybackQuality?.();
                } catch {
                    playbackQuality = undefined;
                }
                const verdict = detector.sample(trackSid, report, playbackQuality, {
                    networkCongested: Boolean(voiceProtection?.isCongested?.()),
                });
                if (verdict.shouldFallback) {
                    triggerDynamicFallback(selected, entry, verdict);
                    if (avoidAv1) return;
                }
            }
        } finally {
            if (activePollGen === gen) {
                activePollGen = 0;
            }
        }
    }

    function ensureMonitor(selected) {
        if (activeRoom !== selected || avoidAv1 || rolledBack || monitorTimer !== null || !hasRemoteVideoTracks())
            return;
        monitorTimer = setInterval(() => { void pollVideoStats(); }, settings.intervalMs);
        monitorTimer?.unref?.();
    }

    function prepareRoom(selected) {
        roomGeneration++;
        activePollGen = 0;
        activeWatchdogPollGen = 0;
        stopMonitor();
        clearWatchdog();
        clearResubscribeTimers();
        detector.reset();
        loggedAv1OnlyTracks.clear();
        activeSubscriber = null;
        subscriberGeneration++;
        resetSubscriberCodecFilter();
        verifiedDecodeTracks.clear();
        activeRoom = selected;
        avoidAv1 = false;
        rolledBack = false;
        loggedFallback = false;
        const gen = roomGeneration;
        probePromise = probeHardwareAv1Decode().then(result => {
            if (gen === roomGeneration && activeRoom === selected && result.avoidAv1 && !avoidAv1 && !rolledBack) {
                avoidAv1 = true;
                stopMonitor();
                logFallbackOnce("preventive", result);
            }
            return result;
        });
        bindEngine(selected);
    }

    function onReconnected(selected) {
        if (!selected || activeRoom !== selected || selected !== session.room) return;
        bindEngine(selected);
        detector.reset();
        if (selected.state !== "connected") return;

        if (!avoidAv1) {
            if (!rolledBack && hasRemoteVideoTracks())
                ensureMonitor(selected);
            return;
        }
        if (rolledBack) return;

        if (pendingFallbackTracks?.size || awaitingReconnect) {
            awaitingReconnect = false;
            scheduleResubscriptionDeadline(selected, pendingReconnectAttemptId);
        }

        if (subscriberCodecFilterApplied) {
            for (const [trackSid, watch] of watchedDecodeTracks.entries()) {
                const entry = streams.tracks.get(trackSid);
                if (!isTrackEligibleForWatchdog(trackSid, entry)) {
                    watchedDecodeTracks.delete(trackSid);
                    continue;
                }
                watch.stallStartedAt = null;
                watch.sawBytes = false;
            }
            registerSubscribedTracksForWatchdog(selected, { skipVerified: true });
            ensureWatchdogPoller(selected);
        }
    }

    function onVideoTrackSubscribed(selected) {
        if (activeRoom !== selected) return;
        if (avoidAv1) {
            if (!rolledBack) registerSubscribedTracksForWatchdog(selected);
            return;
        }
        if (!rolledBack) ensureMonitor(selected);
    }

    function onVideoTrackUnsubscribed(selected, trackSid) {
        if (activeRoom !== selected) return;
        detector.remove(trackSid);
        watchedDecodeTracks.delete(trackSid);
        verifiedDecodeTracks.delete(trackSid);
        loggedAv1OnlyTracks.delete(trackSid);
        if (!hasRemoteVideoTracks()) stopMonitor();
    }

    function onTrackProtectionChanged(trackSid) {
        if (!trackSid) return;
        detector.remove(trackSid);
        const watch = watchedDecodeTracks.get(trackSid);
        if (watch) {
            watch.stallStartedAt = null;
            watch.sawBytes = false;
        }
        if (activeRoom && activeRoom === session.room && activeRoom.state === "connected" && !avoidAv1 && !rolledBack) {
            ensureMonitor(activeRoom);
        }
    }

    function stop(selected) {
        if (selected && activeRoom !== selected) return;
        roomGeneration++;
        activePollGen = 0;
        activeWatchdogPollGen = 0;
        stopMonitor();
        clearWatchdog();
        clearResubscribeTimers();
        detector.reset();
        loggedAv1OnlyTracks.clear();
        activeSubscriber = null;
        subscriberGeneration++;
        resetSubscriberCodecFilter();
        verifiedDecodeTracks.clear();
        activeRoom = null;
        avoidAv1 = false;
        rolledBack = false;
        loggedFallback = false;
    }

    return {
        get avoidAv1() { return avoidAv1; },
        get rolledBack() { return rolledBack; },
        get subscriberCodecFilterApplied() { return subscriberCodecFilterApplied; },
        prepareRoom,
        bindEngine,
        onReconnected,
        onVideoTrackSubscribed,
        onVideoTrackUnsubscribed,
        onTrackProtectionChanged,
        pollVideoStats,
        pollWatchdog,
        stop,
    };
}
