// Subscriber-side voice protection against single-layer screen-share congestion.
// LiveKit Server exempts single-layer screen shares from SFU congestion allocation,
// so an oversized stream can saturate a viewer's downlink queue and inflate voice
// NetEq jitter buffering to multiple seconds while video itself stalls.
// This controller monitors subscriber-only WebRTC stats, temporarily pauses the
// offending screen video via tracks.updateScreenVideoEnabled(), and recovers with
// fast-abort probing and exponential backoff.

export const defaultVoiceProtectionConfig = Object.freeze({
    intervalMs: 750,
    statsTimeoutMs: 1000,
    maxElapsedMs: 10000,
    triggerIntervals: 2,
    recoveryIntervals: 2,
    audioDelayHighMs: 250,
    audioTargetHighMs: 350,
    audioLossHigh: 0.05,
    audioLossRttDeltaMs: 100,
    audioDelayHealthyMs: 150,
    audioTargetHealthyMs: 200,
    audioLossHealthy: 0.06,
    minAudioPacketsForLoss: 10,
    videoMinKbps: 200,
    videoNackHighPerSec: 15,
    videoLossHigh: 0.03,
    videoDelayHighMs: 250,
    minVideoPacketsForLoss: 15,
    rttDeltaHighMs: 200,
    rttAbsoluteHighMs: 250,
    rttDeltaHealthyMs: 100,
    rttDownAlpha: 0.35,
    rttUpAlpha: 0.02,
    rttRelearnAlpha: 0.25,
    rttStableBandMs: 40,
    baselineRelearnTicks: 4,
    rttFreshWindowMs: 6500,
    initialCooldownMs: 12000,
    maxCooldownMs: 120000,
    backoffMultiplier: 2,
    stableResetMs: 15000,
    escalationCooldownMs: 3000,
    probeGraceMs: 700,
    maxProbeDurationMs: 15000,
});

function counterDelta(current, previous, name) {
    if (!Number.isFinite(current?.[name]) || !Number.isFinite(previous?.[name])) return undefined;
    const delta = current[name] - previous[name];
    return delta >= 0 ? delta : undefined;
}

function inboundRtpStats(report, kind) {
    if (!report) return undefined;
    const candidates = [...report.values()].filter(
        item => item.type === "inbound-rtp" && (item.kind ?? item.mediaType) === kind,
    );
    return candidates.find(item => item.active !== false) ?? candidates[0];
}

export function extractSubscriberCandidatePair(report) {
    if (!report) return undefined;
    const entries = [...report.values()];
    const transport = entries.find(item => item.type === "transport" && item.selectedCandidatePairId);
    const pair = transport
        ? report.get(transport.selectedCandidatePairId)
        : entries.find(item => item.type === "candidate-pair" && item.state === "succeeded" && item.nominated);
    if (!pair) return undefined;
    const rtt = pair.currentRoundTripTime;
    return {
        id: pair.id ?? null,
        rttMs: Number.isFinite(rtt) && rtt >= 0 ? rtt * 1000 : undefined,
        timestamp: Number.isFinite(pair.timestamp) ? pair.timestamp : undefined,
        responsesReceived: Number.isFinite(pair.responsesReceived) ? pair.responsesReceived : undefined,
    };
}

function evaluateCandidatePairFreshness(pair, previousPair, timestamp, lastFreshRttAt, freshWindowMs) {
    if (!pair || !Number.isFinite(pair.rttMs)) {
        return { rttFresh: false, rttUpdated: false, lastFreshRttAt };
    }
    if (!previousPair || (pair.id && previousPair.id && pair.id !== previousPair.id)) {
        return { rttFresh: true, rttUpdated: true, lastFreshRttAt: timestamp };
    }
    const hasResp = Number.isFinite(pair.responsesReceived) && Number.isFinite(previousPair.responsesReceived);
    const hasTs = Number.isFinite(pair.timestamp) && Number.isFinite(previousPair.timestamp);
    if (hasTs && pair.timestamp <= previousPair.timestamp) {
        // Identical or non-advancing stats report timestamp: stale.
        return { rttFresh: false, rttUpdated: false, lastFreshRttAt };
    }
    if (hasResp) {
        if (pair.responsesReceived > previousPair.responsesReceived) {
            return { rttFresh: true, rttUpdated: true, lastFreshRttAt: timestamp };
        }
        const withinWindow = lastFreshRttAt > 0 && (timestamp - lastFreshRttAt) <= freshWindowMs;
        return { rttFresh: withinWindow, rttUpdated: false, lastFreshRttAt };
    }
    if (hasTs && pair.timestamp > previousPair.timestamp) {
        return { rttFresh: true, rttUpdated: true, lastFreshRttAt: timestamp };
    }
    return { rttFresh: false, rttUpdated: false, lastFreshRttAt };
}

export function computeAudioIntervalMetrics(current, previous, maxElapsedMs = defaultVoiceProtectionConfig.maxElapsedMs,
    minPacketsForLoss = defaultVoiceProtectionConfig.minAudioPacketsForLoss) {
    if (!current || !previous || current.id !== previous.id) return undefined;
    const elapsedMs = current.timestamp - previous.timestamp;
    if (!(elapsedMs > 0 && elapsedMs <= maxElapsedMs)) return undefined;

    const deltaEmitted = counterDelta(current, previous, "jitterBufferEmittedCount");
    const deltaDelay = counterDelta(current, previous, "jitterBufferDelay");
    const deltaTarget = counterDelta(current, previous, "jitterBufferTargetDelay");
    const deltaMin = counterDelta(current, previous, "jitterBufferMinimumDelay");
    const deltaReceived = counterDelta(current, previous, "packetsReceived");
    const rawDeltaLost = Number.isFinite(current.packetsLost) && Number.isFinite(previous.packetsLost)
        ? current.packetsLost - previous.packetsLost : undefined;
    // Late/retransmitted packets can make cumulative packetsLost dip slightly; clamp negative deltas to 0 loss.
    const deltaLost = rawDeltaLost === undefined ? undefined : Math.max(0, rawDeltaLost);

    const actualDelayMs = deltaDelay !== undefined && deltaEmitted > 0
        ? (deltaDelay * 1000) / deltaEmitted : undefined;
    const targetDelayMs = deltaTarget !== undefined && deltaEmitted > 0
        ? (deltaTarget * 1000) / deltaEmitted : undefined;
    const minDelayMs = deltaMin !== undefined && deltaEmitted > 0
        ? (deltaMin * 1000) / deltaEmitted : undefined;
    const totalPackets = deltaReceived !== undefined && deltaLost !== undefined
        ? deltaReceived + deltaLost : undefined;
    const lossRatio = totalPackets !== undefined && totalPackets >= minPacketsForLoss
        ? deltaLost / totalPackets : undefined;

    return {
        elapsedMs,
        emitted: deltaEmitted ?? 0,
        packetsReceived: deltaReceived ?? 0,
        actualDelayMs,
        targetDelayMs,
        minDelayMs,
        lossRatio,
        hasAudioActivity: (deltaEmitted ?? 0) > 0 || (deltaReceived ?? 0) > 0,
    };
}

export function computeVideoIntervalMetrics(current, previous, maxElapsedMs = defaultVoiceProtectionConfig.maxElapsedMs,
    minPacketsForLoss = defaultVoiceProtectionConfig.minVideoPacketsForLoss) {
    if (!current || !previous || current.id !== previous.id) return undefined;
    const elapsedMs = current.timestamp - previous.timestamp;
    if (!(elapsedMs > 0 && elapsedMs <= maxElapsedMs)) return undefined;

    const deltaBytes = counterDelta(current, previous, "bytesReceived");
    const deltaEmitted = counterDelta(current, previous, "jitterBufferEmittedCount");
    const deltaDelay = counterDelta(current, previous, "jitterBufferDelay");
    const deltaNack = counterDelta(current, previous, "nackCount");
    const deltaDecoded = counterDelta(current, previous, "framesDecoded");
    const deltaReceived = counterDelta(current, previous, "packetsReceived");
    const rawDeltaLost = Number.isFinite(current.packetsLost) && Number.isFinite(previous.packetsLost)
        ? current.packetsLost - previous.packetsLost : undefined;
    const deltaLost = rawDeltaLost === undefined ? undefined : Math.max(0, rawDeltaLost);

    const kbps = deltaBytes !== undefined ? (deltaBytes * 8) / elapsedMs : undefined;
    const nackPerSec = deltaNack !== undefined ? (deltaNack * 1000) / elapsedMs : undefined;
    const decodedFps = deltaDecoded !== undefined ? (deltaDecoded * 1000) / elapsedMs : undefined;
    const delayMs = deltaDelay !== undefined && deltaEmitted > 0
        ? (deltaDelay * 1000) / deltaEmitted : undefined;
    const totalPackets = deltaReceived !== undefined && deltaLost !== undefined
        ? deltaReceived + deltaLost : undefined;
    const lossRatio = totalPackets !== undefined && totalPackets >= minPacketsForLoss
        ? deltaLost / totalPackets : undefined;

    return {
        elapsedMs,
        kbps,
        nackPerSec,
        decodedFps,
        delayMs,
        lossRatio,
    };
}

// Evaluate independent congestion signals to avoid RTT-only or static-FPS false positives.
export function evaluateCongestionSignals({
    voice,
    video,
    rttMs,
    baselineRttMs,
    hasValidAudioReport = voice !== undefined && voice !== null,
    rttFresh = Number.isFinite(rttMs),
    config = defaultVoiceProtectionConfig,
}) {
    const rttDeltaMs = Number.isFinite(rttMs) && Number.isFinite(baselineRttMs)
        ? Math.max(0, rttMs - baselineRttMs) : undefined;

    const audioActual = voice?.actualDelayMs;
    const audioTarget = voice?.targetDelayMs;
    const audioLoss = voice?.lossRatio;

    const voiceImpaired = Boolean(
        (audioActual !== undefined && audioActual >= config.audioDelayHighMs) ||
        (audioTarget !== undefined && audioTarget >= config.audioTargetHighMs) ||
        (audioLoss !== undefined && audioLoss >= config.audioLossHigh &&
            rttDeltaMs !== undefined && rttDeltaMs >= config.audioLossRttDeltaMs),
    );

    const hasVideoTraffic = video !== undefined && Number.isFinite(video.kbps) && video.kbps >= config.videoMinKbps;
    const videoImpaired = Boolean(
        hasVideoTraffic && (
            (video.nackPerSec !== undefined && video.nackPerSec >= config.videoNackHighPerSec) ||
            (video.lossRatio !== undefined && video.lossRatio >= config.videoLossHigh) ||
            (video.delayMs !== undefined && video.delayMs >= config.videoDelayHighMs)
        ),
    );

    const severeQueue = Boolean(
        rttDeltaMs !== undefined && rttDeltaMs >= config.rttDeltaHighMs &&
        Number.isFinite(rttMs) && rttMs >= config.rttAbsoluteHighMs,
    );

    const congested = Boolean(
        hasVideoTraffic && (
            (voiceImpaired && (videoImpaired || severeQueue)) ||
            (severeQueue && videoImpaired)
        ),
    );

    const rttHealthy = rttDeltaMs === undefined || rttDeltaMs < config.rttDeltaHealthyMs;
    const audioDelayHealthy = (audioActual === undefined || audioActual < config.audioDelayHealthyMs) &&
        (audioTarget === undefined || audioTarget < config.audioTargetHealthyMs);
    const audioLossHealthy = audioLoss === undefined || audioLoss < config.audioLossHealthy;
    const hasFreshEvidence = Boolean(hasValidAudioReport && (voice?.hasAudioActivity || rttFresh));
    const healthyForRecovery = Boolean(hasFreshEvidence && rttHealthy && audioDelayHealthy && audioLossHealthy);

    return {
        rttDeltaMs,
        voiceImpaired,
        hasVideoTraffic,
        videoImpaired,
        severeQueue,
        congested,
        audioDelayHealthy,
        audioLossHealthy,
        healthyForRecovery,
    };
}

async function getStatsWithTimeout(getter, timeoutMs) {
    if (typeof getter !== "function") return undefined;
    let promise;
    try {
        promise = Promise.resolve(getter()).catch(() => undefined);
    } catch {
        return undefined;
    }
    let timer = null;
    try {
        return await Promise.race([
            promise,
            new Promise(resolve => {
                timer = setTimeout(() => resolve(undefined), timeoutMs);
            }),
        ]);
    } finally {
        if (timer !== null) clearTimeout(timer);
    }
}

export function createVoiceProtection(session, {
    streams,
    onProtectionChanged,
    config = {},
    logger = console,
    now = () => Date.now(),
    timers = globalThis,
} = {}) {
    const settings = { ...defaultVoiceProtectionConfig, ...config };

    // Keyed by trackSid: { trackSid, identity, publication, track, state: "paused"|"probing",
    //   pausedAt, probeStartedAt, cooldownMs, healthyTicks, healthyAccumMs, degradedTicks, lastHealthyAt }
    const protectedTracks = new Map();
    const audioBaselines = new WeakMap();
    const videoBaselines = new WeakMap();

    let activeRoom = null;
    let roomGeneration = 0;
    let sampleEpoch = 0;
    let pollTimer = null;
    let activePollGen = 0;
    let degradedStreak = 0;
    let lastEscalationAt = 0;
    let lastPollAt = 0;
    let congestedNow = false;
    let baselineRttMs;
    let baselinePairId = null;
    let baselineSubscriber = null;
    let lastCandidatePair = null;
    let lastFreshRttAt = 0;
    let stableHealthyAudioTicks = 0;
    let lastStableRttMs;

    function resetRttBaseline() {
        baselineRttMs = undefined;
        baselinePairId = null;
        baselineSubscriber = null;
        lastCandidatePair = null;
        lastFreshRttAt = 0;
        stableHealthyAudioTicks = 0;
        lastStableRttMs = undefined;
    }

    function resetPausedRecoveryProgress() {
        for (const state of protectedTracks.values()) {
            if (state.state === "paused") {
                state.healthyTicks = 0;
                state.healthyAccumMs = 0;
            }
        }
    }

    function stopTimer() {
        if (pollTimer !== null) {
            timers.clearInterval(pollTimer);
            pollTimer = null;
        }
    }

    function activeRemoteMicrophones(selected) {
        if (!selected || selected !== session.room || selected.state !== "connected") return [];
        const result = [];
        for (const entry of streams.tracks.values()) {
            if (entry.local || entry.room !== selected || entry.publication?.source !== "microphone") continue;
            if (entry.publication.isMuted === true || entry.publication.isDesired === false) continue;
            if (typeof streams.isVoiceTrackAudible === "function" && !streams.isVoiceTrackAudible(entry)) continue;
            if (typeof entry.track?.getRTCStatsReport !== "function") continue;
            result.push(entry);
        }
        return result;
    }

    function activeRemoteScreens(selected) {
        if (!selected || selected !== session.room || selected.state !== "connected") return [];
        const result = [];
        for (const entry of streams.tracks.values()) {
            if (entry.local || entry.room !== selected || entry.publication?.source !== "screen_share") continue;
            if (entry.publication.isMuted === true || entry.publication.isDesired === false) continue;
            if (typeof entry.track?.getRTCStatsReport !== "function") continue;
            result.push(entry);
        }
        return result;
    }

    function hasLiveProtectionTarget(selected) {
        if (!selected || selected !== activeRoom || selected !== session.room || selected.state !== "connected")
            return false;
        if (protectedTracks.size > 0) return true;
        return activeRemoteMicrophones(selected).length > 0 && activeRemoteScreens(selected).length > 0;
    }

    function notifyTrackState(selected, trackSid, identity, paused) {
        try {
            streams.updateScreenVideoEnabled?.(identity);
        } catch {
            // Reconcile errors must not break room state.
        }
        try {
            onProtectionChanged?.({ room: selected, trackSid, identity, paused });
        } catch {
            // External observer errors must not break voice protection.
        }
        session.diagnostics?.lifecycle?.(paused ? "paused" : "resumed", "screen", "in", identity, selected);
        session.changed?.();
    }

    function releaseTrack(selected, trackSid, { notify = true } = {}) {
        const state = protectedTracks.get(trackSid);
        if (!state) return false;
        const wasPaused = state.state === "paused";
        protectedTracks.delete(trackSid);
        if (notify && selected && selected === activeRoom && selected === session.room) {
            notifyTrackState(selected, trackSid, state.identity, false);
        } else if (notify && wasPaused) {
            try { onProtectionChanged?.({ room: selected, trackSid, identity: state.identity, paused: false }); } catch {}
        }
        return true;
    }

    function releaseAllTracks(selected, { notify = true } = {}) {
        if (!protectedTracks.size) return;
        const entries = [...protectedTracks.entries()];
        protectedTracks.clear();
        degradedStreak = 0;
        congestedNow = false;
        if (!notify) return;
        const touchedIdentities = new Set();
        for (const [trackSid, state] of entries) {
            if (selected && selected === activeRoom && selected === session.room) {
                if (!touchedIdentities.has(state.identity)) {
                    touchedIdentities.add(state.identity);
                    try { streams.updateScreenVideoEnabled?.(state.identity); } catch {}
                }
                try { onProtectionChanged?.({ room: selected, trackSid, identity: state.identity, paused: false }); } catch {}
                session.diagnostics?.lifecycle?.("resumed", "screen", "in", state.identity, selected);
            }
        }
        if (selected && selected === activeRoom && selected === session.room)
            session.changed?.();
    }

    function pruneStaleProtectedTracks(selected) {
        for (const [trackSid, state] of [...protectedTracks.entries()]) {
            const entry = streams.tracks.get(trackSid);
            const stillOwned = entry && entry.room === selected && !entry.local &&
                entry.publication === state.publication && entry.track === state.track &&
                entry.publication?.source === "screen_share" &&
                entry.publication?.isDesired !== false;
            if (!stillOwned) {
                protectedTracks.delete(trackSid);
                try { onProtectionChanged?.({ room: selected, trackSid, identity: state.identity, paused: false }); } catch {}
            }
        }
    }

    function ensurePoller(selected, { immediate = false } = {}) {
        if (!selected || selected !== activeRoom || selected !== session.room || selected.state !== "connected") {
            stopTimer();
            return;
        }
        pruneStaleProtectedTracks(selected);
        const mics = activeRemoteMicrophones(selected);
        if (mics.length === 0) {
            if (protectedTracks.size > 0) releaseAllTracks(selected, { notify: true });
            degradedStreak = 0;
            congestedNow = false;
            stopTimer();
            return;
        }
        if (!hasLiveProtectionTarget(selected)) {
            degradedStreak = 0;
            congestedNow = false;
            stopTimer();
            return;
        }
        if (pollTimer === null) {
            pollTimer = timers.setInterval(() => { void poll(); }, settings.intervalMs);
            pollTimer?.unref?.();
            if (immediate) void poll();
        }
    }

    function updateBaselineRtt(subscriber, pair, { isSuspectedCongested, allowProtectedRelearn = false }) {
        if (subscriber !== baselineSubscriber) {
            baselineSubscriber = subscriber;
            baselinePairId = pair?.id ?? null;
            baselineRttMs = pair?.rttMs;
            return;
        }
        if (!pair || !Number.isFinite(pair.rttMs)) return;
        if (pair.id && baselinePairId && pair.id !== baselinePairId) {
            baselinePairId = pair.id;
            baselineRttMs = pair.rttMs;
            return;
        }
        if (pair.id && !baselinePairId) baselinePairId = pair.id;
        if (baselineRttMs === undefined) {
            baselineRttMs = pair.rttMs;
            return;
        }
        // Always adapt downward quickly; adapt upward slowly when healthy and unprotected,
        // or boundedly after sustained healthy active voice with stable RTT while paused.
        const anyProtected = protectedTracks.size > 0;
        if (pair.rttMs < baselineRttMs) {
            baselineRttMs = baselineRttMs + settings.rttDownAlpha * (pair.rttMs - baselineRttMs);
        } else if (!isSuspectedCongested && !anyProtected && degradedStreak === 0) {
            baselineRttMs = baselineRttMs + settings.rttUpAlpha * (pair.rttMs - baselineRttMs);
        } else if (allowProtectedRelearn && anyProtected) {
            baselineRttMs = baselineRttMs + settings.rttRelearnAlpha * (pair.rttMs - baselineRttMs);
        }
    }

    function pauseScreenTrack(selected, candidate, existingState, timestamp) {
        const { trackSid, entry, evalResult, videoMetrics } = candidate;
        const previousCooldown = existingState?.cooldownMs ?? 0;
        const nextCooldown = previousCooldown > 0
            ? Math.min(settings.maxCooldownMs, Math.round(previousCooldown * settings.backoffMultiplier))
            : settings.initialCooldownMs;
        protectedTracks.set(trackSid, {
            trackSid,
            identity: entry.participant.identity,
            publication: entry.publication,
            track: entry.track,
            state: "paused",
            pausedAt: timestamp,
            probeStartedAt: 0,
            cooldownMs: nextCooldown,
            healthyTicks: 0,
            healthyAccumMs: 0,
            degradedTicks: 0,
            lastHealthyAt: 0,
        });
        // Reset healthy recovery progress on all paused tracks so another stream cannot probe immediately after a failure.
        resetPausedRecoveryProgress();
        lastEscalationAt = timestamp;
        degradedStreak = 0;
        stableHealthyAudioTicks = 0;
        lastStableRttMs = undefined;
        logger?.warn?.("[driscord-media] Pausing screen share video to protect voice latency", {
            identity: entry.participant.identity,
            trackSid,
            videoKbps: videoMetrics?.kbps !== undefined ? Math.round(videoMetrics.kbps) : undefined,
            videoNackPerSec: videoMetrics?.nackPerSec !== undefined ? Math.round(videoMetrics.nackPerSec) : undefined,
            rttDeltaMs: evalResult.rttDeltaMs !== undefined ? Math.round(evalResult.rttDeltaMs) : undefined,
            cooldownMs: nextCooldown,
        });
        notifyTrackState(selected, trackSid, entry.participant.identity, true);
    }

    function startProbe(selected, state, timestamp) {
        state.state = "probing";
        state.probeStartedAt = timestamp;
        state.healthyTicks = 0;
        state.healthyAccumMs = 0;
        state.degradedTicks = 0;
        state.lastHealthyAt = 0;
        stableHealthyAudioTicks = 0;
        lastStableRttMs = undefined;
        // Keep videoBaselines so the first post-probe interval measures delta bytes/NACKs immediately.
        logger?.info?.("[driscord-media] Probing screen share video recovery", {
            identity: state.identity,
            trackSid: state.trackSid,
            cooldownMs: state.cooldownMs,
        });
        notifyTrackState(selected, state.trackSid, state.identity, false);
    }

    async function poll() {
        const selected = activeRoom;
        const gen = roomGeneration;
        if (!selected || selected !== session.room || selected.state !== "connected") {
            stopTimer();
            return;
        }
        pruneStaleProtectedTracks(selected);
        const mics = activeRemoteMicrophones(selected);
        if (mics.length === 0) {
            if (protectedTracks.size > 0) releaseAllTracks(selected, { notify: true });
            degradedStreak = 0;
            congestedNow = false;
            stopTimer();
            return;
        }
        const screens = activeRemoteScreens(selected);
        if (screens.length === 0 && protectedTracks.size === 0) {
            degradedStreak = 0;
            congestedNow = false;
            stopTimer();
            return;
        }
        if (activePollGen === gen) return;

        activePollGen = gen;
        const startEpoch = sampleEpoch;
        try {
            const subscriber = selected.engine?.pcManager?.subscriber;
            const [subReport, micReports, screenReports] = await Promise.all([
                subscriber ? getStatsWithTimeout(() => subscriber.getStats(), settings.statsTimeoutMs) : Promise.resolve(undefined),
                Promise.all(mics.map(entry => getStatsWithTimeout(() => entry.track.getRTCStatsReport(), settings.statsTimeoutMs))),
                Promise.all(screens.map(entry => getStatsWithTimeout(() => entry.track.getRTCStatsReport(), settings.statsTimeoutMs))),
            ]);

            if (gen !== roomGeneration || activeRoom !== selected || selected !== session.room ||
                selected.state !== "connected")
                return;

            // Ownership/watch/mute/audibility changed while stats were in flight: discard stale classification.
            if (sampleEpoch !== startEpoch) return;

            pruneStaleProtectedTracks(selected);
            if (activeRemoteMicrophones(selected).length === 0) {
                if (protectedTracks.size > 0) releaseAllTracks(selected, { notify: true });
                degradedStreak = 0;
                congestedNow = false;
                stopTimer();
                return;
            }

            const timestamp = now();
            const currentSubscriber = selected.engine?.pcManager?.subscriber;
            if (currentSubscriber !== subscriber) {
                // Subscriber transport swapped or removed mid-poll: invalidate transport baseline and skip spanning interval.
                resetRttBaseline();
                degradedStreak = 0;
                resetPausedRecoveryProgress();
                lastPollAt = timestamp;
                return;
            }

            const pollGapMs = lastPollAt > 0 ? (timestamp - lastPollAt) : 0;
            const excessiveGap = pollGapMs > settings.maxElapsedMs;
            lastPollAt = timestamp;
            if (excessiveGap) {
                // Do not credit unobserved wall-clock gaps (e.g. background tab throttling) toward recovery or streaks.
                degradedStreak = 0;
                stableHealthyAudioTicks = 0;
                lastStableRttMs = undefined;
                resetPausedRecoveryProgress();
            }

            const pair = extractSubscriberCandidatePair(subReport);
            const rttMs = pair?.rttMs;
            const freshness = evaluateCandidatePairFreshness(
                pair,
                lastCandidatePair,
                timestamp,
                lastFreshRttAt,
                settings.rttFreshWindowMs,
            );
            const rttFresh = freshness.rttFresh;
            const rttUpdated = freshness.rttUpdated;
            lastFreshRttAt = freshness.lastFreshRttAt;
            const transportOrPairChanged = Boolean(
                (baselineSubscriber !== null && subscriber !== baselineSubscriber) ||
                (pair?.id && baselinePairId && pair.id !== baselinePairId),
            );
            if (pair) lastCandidatePair = pair;

            // Aggregate worst audible remote microphone metrics across still-eligible active mics.
            let worstAudio = null;
            let validAudioIntervalCount = 0;
            for (let i = 0; i < mics.length; i++) {
                const entry = mics[i];
                const report = micReports[i];
                if (!report || streams.tracks.get(entry.publication.trackSid) !== entry) continue;
                if (entry.publication.isMuted === true || entry.publication.isDesired === false) continue;
                if (typeof streams.isVoiceTrackAudible === "function" && !streams.isVoiceTrackAudible(entry)) continue;
                const rtp = inboundRtpStats(report, "audio");
                if (!rtp) continue;
                const prev = audioBaselines.get(entry.track);
                audioBaselines.set(entry.track, rtp);
                const metrics = computeAudioIntervalMetrics(rtp, prev, settings.maxElapsedMs, settings.minAudioPacketsForLoss);
                if (!metrics) continue;
                validAudioIntervalCount++;
                if (!worstAudio) {
                    worstAudio = { ...metrics };
                } else {
                    if (metrics.actualDelayMs !== undefined)
                        worstAudio.actualDelayMs = worstAudio.actualDelayMs === undefined
                            ? metrics.actualDelayMs : Math.max(worstAudio.actualDelayMs, metrics.actualDelayMs);
                    if (metrics.targetDelayMs !== undefined)
                        worstAudio.targetDelayMs = worstAudio.targetDelayMs === undefined
                            ? metrics.targetDelayMs : Math.max(worstAudio.targetDelayMs, metrics.targetDelayMs);
                    if (metrics.minDelayMs !== undefined)
                        worstAudio.minDelayMs = worstAudio.minDelayMs === undefined
                            ? metrics.minDelayMs : Math.max(worstAudio.minDelayMs, metrics.minDelayMs);
                    if (metrics.lossRatio !== undefined)
                        worstAudio.lossRatio = worstAudio.lossRatio === undefined
                            ? metrics.lossRatio : Math.max(worstAudio.lossRatio, metrics.lossRatio);
                    worstAudio.hasAudioActivity = worstAudio.hasAudioActivity || metrics.hasAudioActivity;
                }
            }

            // Compute video interval metrics for each still-eligible remote screen share.
            const videoSamples = [];
            for (let i = 0; i < screens.length; i++) {
                const entry = screens[i];
                const trackSid = entry.publication.trackSid;
                if (streams.tracks.get(trackSid) !== entry) continue;
                if (entry.publication.source !== "screen_share" || entry.publication.isMuted === true ||
                    entry.publication.isDesired === false) continue;
                const report = screenReports[i];
                if (!report) continue;
                const rtp = inboundRtpStats(report, "video");
                if (!rtp) continue;
                const prev = videoBaselines.get(entry.track);
                videoBaselines.set(entry.track, rtp);
                const metrics = computeVideoIntervalMetrics(rtp, prev, settings.maxElapsedMs, settings.minVideoPacketsForLoss);
                if (!metrics) continue;
                videoSamples.push({ trackSid, entry, metrics });
            }

            // Detect candidate-pair or subscriber change BEFORE classification so spanning samples never false-trigger.
            if (transportOrPairChanged) {
                baselineSubscriber = subscriber;
                baselinePairId = pair?.id ?? null;
                baselineRttMs = pair?.rttMs;
                degradedStreak = 0;
                stableHealthyAudioTicks = 0;
                lastStableRttMs = undefined;
                resetPausedRecoveryProgress();
                return;
            }
            if (baselineSubscriber === null && subscriber) {
                baselineSubscriber = subscriber;
                baselinePairId = pair?.id ?? null;
                baselineRttMs = pair?.rttMs;
            }

            const hasValidAudioReport = validAudioIntervalCount > 0;

            // Evaluate congestion per active (non-paused) video track.
            let anyCongested = false;
            let anyVoiceOrQueueSuspected = false;
            const congestedCandidates = [];
            let probingCandidate = null;
            let probingState = null;

            for (const sample of videoSamples) {
                const prot = protectedTracks.get(sample.trackSid);
                if (prot?.state === "paused") continue;
                const evalResult = evaluateCongestionSignals({
                    voice: worstAudio,
                    video: sample.metrics,
                    rttMs,
                    baselineRttMs,
                    hasValidAudioReport,
                    rttFresh,
                    config: settings,
                });
                if (evalResult.voiceImpaired || evalResult.severeQueue || evalResult.videoImpaired)
                    anyVoiceOrQueueSuspected = true;
                if (prot?.state === "probing") {
                    probingState = prot;
                    probingCandidate = { ...sample, videoMetrics: sample.metrics, evalResult };
                }
                if (evalResult.congested) {
                    anyCongested = true;
                    congestedCandidates.push({ ...sample, videoMetrics: sample.metrics, evalResult });
                }
            }

            // Also check voice/transport health when all screens are paused.
            const overallEval = evaluateCongestionSignals({
                voice: worstAudio,
                video: undefined,
                rttMs,
                baselineRttMs,
                hasValidAudioReport,
                rttFresh,
                config: settings,
            });
            if (overallEval.voiceImpaired || overallEval.severeQueue)
                anyVoiceOrQueueSuspected = true;

            const anyProbing = Boolean(probingState || [...protectedTracks.values()].some(s => s.state === "probing"));

            // Permit bounded baseline relearning while paused only after sustained active healthy voice + fresh stable RTT.
            let allowProtectedRelearn = false;
            if (protectedTracks.size > 0 && !anyProbing && !anyCongested && !overallEval.voiceImpaired && !excessiveGap &&
                hasValidAudioReport && worstAudio?.hasAudioActivity &&
                overallEval.audioDelayHealthy && overallEval.audioLossHealthy &&
                Number.isFinite(rttMs) && rttFresh) {
                if (rttUpdated) {
                    const rttStable = lastStableRttMs === undefined ||
                        Math.abs(rttMs - lastStableRttMs) <= settings.rttStableBandMs;
                    if (rttStable) {
                        stableHealthyAudioTicks++;
                        if (stableHealthyAudioTicks >= settings.baselineRelearnTicks) allowProtectedRelearn = true;
                    } else {
                        stableHealthyAudioTicks = 1;
                    }
                    lastStableRttMs = rttMs;
                }
            } else {
                stableHealthyAudioTicks = 0;
                lastStableRttMs = undefined;
            }

            congestedNow = anyCongested || (protectedTracks.size > 0 && (overallEval.voiceImpaired || overallEval.severeQueue));
            updateBaselineRtt(subscriber, pair, {
                isSuspectedCongested: anyVoiceOrQueueSuspected || anyCongested,
                allowProtectedRelearn,
            });

            // 1. Handle an active recovery probe first (fast 1-tick abort before NetEq inflates!).
            if (anyProbing) {
                const activeProbe = probingState ?? [...protectedTracks.values()].find(s => s.state === "probing");
                const probeElapsed = timestamp - activeProbe.probeStartedAt;
                const probeAudioRising = worstAudio?.targetDelayMs !== undefined &&
                    worstAudio.targetDelayMs >= settings.audioTargetHealthyMs;
                const probeRelapsed = Boolean(
                    probingCandidate && (
                        probingCandidate.evalResult.congested ||
                        probingCandidate.evalResult.videoImpaired ||
                        probingCandidate.evalResult.severeQueue ||
                        (probingCandidate.evalResult.hasVideoTraffic && probeAudioRising)
                    ),
                );
                if (probeRelapsed) {
                    // Immediate 1-interval abort prevents re-saturating the queue and NetEq.
                    pauseScreenTrack(selected, probingCandidate, activeProbe, timestamp);
                    return;
                }
                if (probeElapsed >= settings.probeGraceMs &&
                    (overallEval.severeQueue || overallEval.voiceImpaired || congestedCandidates.length > 0)) {
                    // Voice/queue deteriorated or another active screen is congested during probe:
                    // abort the probe so we never block congestion escalation indefinitely.
                    const entry = streams.tracks.get(activeProbe.trackSid);
                    if (entry) {
                        pauseScreenTrack(selected, {
                            trackSid: activeProbe.trackSid,
                            entry,
                            videoMetrics: probingCandidate?.videoMetrics,
                            evalResult: probingCandidate?.evalResult ?? overallEval,
                        }, activeProbe, timestamp);
                        return;
                    }
                }
                const probeHealthyTick = Boolean(
                    !excessiveGap &&
                    overallEval.healthyForRecovery &&
                    !probeAudioRising &&
                    (!probingCandidate || (
                        !probingCandidate.evalResult.videoImpaired &&
                        !probingCandidate.evalResult.voiceImpaired &&
                        !probingCandidate.evalResult.severeQueue
                    )),
                );
                if (probeHealthyTick) {
                    if (activeProbe.healthyTicks > 0 && pollGapMs > 0) {
                        activeProbe.healthyAccumMs += pollGapMs;
                    }
                    activeProbe.healthyTicks++;
                    const activeVideoHealthy = Boolean(
                        probingCandidate?.evalResult?.hasVideoTraffic &&
                        activeProbe.healthyAccumMs >= settings.stableResetMs,
                    );
                    const staticProbeHealthy = Boolean(
                        probeElapsed >= settings.maxProbeDurationMs &&
                        activeProbe.healthyTicks >= settings.recoveryIntervals &&
                        activeProbe.healthyAccumMs >= Math.min(settings.maxProbeDurationMs / 2, settings.stableResetMs),
                    );
                    if (activeVideoHealthy || staticProbeHealthy) {
                        // Sustained observed healthy playback: clear protection and reset backoff.
                        protectedTracks.delete(activeProbe.trackSid);
                        logger?.info?.("[driscord-media] Screen share recovery confirmed; voice protection cleared", {
                            identity: activeProbe.identity,
                            trackSid: activeProbe.trackSid,
                        });
                        return;
                    }
                } else {
                    activeProbe.healthyTicks = 0;
                    activeProbe.healthyAccumMs = 0;
                }
                if (probeElapsed >= settings.maxProbeDurationMs) {
                    // Terminal fallback for inconclusive probes (e.g. missing stats or sampling gap):
                    // return to paused while preserving existing exponential backoff instead of clearing it.
                    activeProbe.state = "paused";
                    activeProbe.pausedAt = timestamp;
                    activeProbe.probeStartedAt = 0;
                    activeProbe.healthyTicks = 0;
                    activeProbe.healthyAccumMs = 0;
                    activeProbe.lastHealthyAt = 0;
                    resetPausedRecoveryProgress();
                    notifyTrackState(selected, activeProbe.trackSid, activeProbe.identity, true);
                }
                return;
            }

            // 2. Escalate protection if active screen share is congesting voice.
            if (congestedCandidates.length > 0) {
                resetPausedRecoveryProgress();
                const withinEscalationCooldown = protectedTracks.size > 0 &&
                    (timestamp - lastEscalationAt) < settings.escalationCooldownMs;
                if (!withinEscalationCooldown) {
                    degradedStreak++;
                    if (degradedStreak >= settings.triggerIntervals) {
                        // Pick highest-bitrate congesting screen share (tie-break by NACK rate).
                        congestedCandidates.sort((a, b) =>
                            ((b.videoMetrics.kbps ?? 0) - (a.videoMetrics.kbps ?? 0)) ||
                            ((b.videoMetrics.nackPerSec ?? 0) - (a.videoMetrics.nackPerSec ?? 0)),
                        );
                        pauseScreenTrack(selected, congestedCandidates[0], null, timestamp);
                        return;
                    }
                }
            } else {
                degradedStreak = 0;
            }

            // 3. Evaluate recovery for paused tracks (one at a time, only after observed healthy intervals).
            if (protectedTracks.size > 0) {
                let candidateToProbe = null;
                for (const state of protectedTracks.values()) {
                    if (state.state !== "paused") continue;
                    if (!excessiveGap && overallEval.healthyForRecovery) {
                        if (state.healthyTicks > 0 && pollGapMs > 0) {
                            state.healthyAccumMs += pollGapMs;
                        }
                        state.healthyTicks++;
                    } else {
                        state.healthyTicks = 0;
                        state.healthyAccumMs = 0;
                    }

                    // Measure backoff over observed healthy intervals so NetEq drain and tab sleep never eat backoff.
                    const pauseElapsed = timestamp - state.pausedAt;
                    if (pauseElapsed >= state.cooldownMs && state.healthyAccumMs >= state.cooldownMs &&
                        state.healthyTicks >= settings.recoveryIntervals) {
                        if (!candidateToProbe || state.pausedAt < candidateToProbe.pausedAt)
                            candidateToProbe = state;
                    }
                }
                if (candidateToProbe) {
                    startProbe(selected, candidateToProbe, timestamp);
                }
            }
        } finally {
            if (activePollGen === gen) activePollGen = 0;
        }
    }

    function isTrackPaused(trackSid) {
        if (!trackSid) return false;
        return protectedTracks.get(trackSid)?.state === "paused";
    }

    function isCongested() {
        return congestedNow || protectedTracks.size > 0;
    }

    function prepareRoom(selected) {
        roomGeneration++;
        sampleEpoch++;
        activePollGen = 0;
        stopTimer();
        protectedTracks.clear();
        degradedStreak = 0;
        lastEscalationAt = 0;
        lastPollAt = 0;
        congestedNow = false;
        resetRttBaseline();
        activeRoom = selected;
    }

    function onTrackSubscribed(selected, track, publication) {
        if (!selected || selected !== activeRoom || selected !== session.room) return;
        if (publication?.source === "microphone" || publication?.source === "screen_share") {
            ensurePoller(selected, { immediate: true });
        }
    }

    function onTrackUnsubscribed(selected, trackSid) {
        if (!selected || selected !== activeRoom) return;
        sampleEpoch++;
        if (trackSid && protectedTracks.has(trackSid)) {
            protectedTracks.delete(trackSid);
            try { onProtectionChanged?.({ room: selected, trackSid, paused: false }); } catch {}
        }
        ensurePoller(selected);
    }

    function onTrackMuteChanged(selected, publication) {
        if (!selected || selected !== activeRoom || selected !== session.room) return;
        sampleEpoch++;
        if (publication?.source === "screen_share" && publication.isMuted && publication.trackSid) {
            releaseTrack(selected, publication.trackSid, { notify: true });
        }
        ensurePoller(selected);
    }

    function onParticipantDisconnected(selected, identity) {
        if (!selected || selected !== activeRoom) return;
        sampleEpoch++;
        for (const [trackSid, state] of [...protectedTracks.entries()]) {
            if (state.identity === identity) {
                protectedTracks.delete(trackSid);
                try { onProtectionChanged?.({ room: selected, trackSid, identity, paused: false }); } catch {}
            }
        }
        ensurePoller(selected);
    }

    function onWatchChanged(selected, identity, enabled) {
        if (!selected || selected !== activeRoom || selected !== session.room) return;
        sampleEpoch++;
        if (!enabled) {
            // Release protection when the user unwatches unless another consumer still keeps it subscribed.
            for (const [trackSid, state] of [...protectedTracks.entries()]) {
                if (state.identity === identity) {
                    releaseTrack(selected, trackSid, { notify: true });
                }
            }
        }
        ensurePoller(selected, { immediate: Boolean(enabled) });
    }

    function onAudibilityChanged(selected = session.room) {
        if (!selected || selected !== activeRoom || selected !== session.room) return;
        sampleEpoch++;
        ensurePoller(selected);
    }

    function onReconnected(selected) {
        if (!selected || selected !== activeRoom || selected !== session.room) return;
        roomGeneration++;
        sampleEpoch++;
        activePollGen = 0;
        degradedStreak = 0;
        lastPollAt = 0;
        congestedNow = false;
        resetRttBaseline();
        // Release paused state on reconnect so stale disabled flags never survive a path change.
        releaseAllTracks(selected, { notify: true });
        ensurePoller(selected, { immediate: true });
    }

    function stop(selected) {
        if (selected && selected !== activeRoom) return;
        roomGeneration++;
        sampleEpoch++;
        activePollGen = 0;
        stopTimer();
        protectedTracks.clear();
        degradedStreak = 0;
        lastEscalationAt = 0;
        lastPollAt = 0;
        congestedNow = false;
        resetRttBaseline();
        activeRoom = null;
    }

    return {
        prepareRoom,
        onTrackSubscribed,
        onTrackUnsubscribed,
        onTrackMuteChanged,
        onParticipantDisconnected,
        onWatchChanged,
        onAudibilityChanged,
        onReconnected,
        stop,
        poll,
        isTrackPaused,
        isCongested,
        get baselineRttMs() { return baselineRttMs; },
        get protectedTrackCount() { return protectedTracks.size; },
    };
}
