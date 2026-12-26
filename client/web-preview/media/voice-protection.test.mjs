import assert from "node:assert/strict";
import test from "node:test";
import {
    computeAudioIntervalMetrics,
    computeVideoIntervalMetrics,
    createVoiceProtection,
    defaultVoiceProtectionConfig,
    evaluateCongestionSignals,
    extractSubscriberCandidatePair,
} from "./voice-protection.js";

function makeStatsReport(entries) {
    const map = new Map();
    for (const entry of entries) map.set(entry.id, entry);
    return map;
}

function makeSubReport(rttMs, pairId = "pair-1", { timestamp = 1000, responsesReceived } = {}) {
    const entries = [{ id: "t-1", type: "transport", selectedCandidatePairId: pairId }];
    if (rttMs !== undefined) {
        const pair = {
            id: pairId,
            type: "candidate-pair",
            state: "succeeded",
            nominated: true,
            currentRoundTripTime: rttMs / 1000,
            timestamp,
        };
        if (responsesReceived !== undefined) pair.responsesReceived = responsesReceived;
        entries.push(pair);
    }
    return makeStatsReport(entries);
}

function makeAudioReport({
    id = "in-a1",
    timestamp,
    jbDelay = 0,
    jbTarget = 0,
    jbMin = 0,
    jbEmitted = 0,
    packetsReceived = 0,
    packetsLost = 0,
}) {
    return makeStatsReport([{
        id,
        type: "inbound-rtp",
        kind: "audio",
        timestamp,
        jitterBufferDelay: jbDelay,
        jitterBufferTargetDelay: jbTarget,
        jitterBufferMinimumDelay: jbMin,
        jitterBufferEmittedCount: jbEmitted,
        packetsReceived,
        packetsLost,
    }]);
}

function makeVideoReport({
    id = "in-v1",
    timestamp,
    bytesReceived = 0,
    jbDelay = 0,
    jbEmitted = 0,
    nackCount = 0,
    framesDecoded = 0,
    packetsReceived = 0,
    packetsLost = 0,
}) {
    return makeStatsReport([{
        id,
        type: "inbound-rtp",
        kind: "video",
        timestamp,
        bytesReceived,
        jitterBufferDelay: jbDelay,
        jitterBufferEmittedCount: jbEmitted,
        nackCount,
        framesDecoded,
        packetsReceived,
        packetsLost,
    }]);
}

function createHarness(configOverrides = {}) {
    let clockMs = 10_000;
    const intervals = new Map();
    let nextTimerId = 1;
    const timers = {
        setInterval(fn, ms) {
            const id = nextTimerId++;
            intervals.set(id, { fn, ms });
            return id;
        },
        clearInterval(id) {
            intervals.delete(id);
        },
    };

    const tracks = new Map();
    const enabledHistory = [];
    const lifecycleEvents = [];
    const changedCalls = [];
    const protectionCallbacks = [];

    let subReport = makeSubReport(10, "pair-1", { timestamp: clockMs, responsesReceived: 1 });
    let subResponses = 1;
    let manualSubReport = false;
    const subscriber = {
        async getStats() {
            if (manualSubReport) return subReport;
            // Advance timestamp/responses by default unless a test explicitly supplies a frozen report.
            return subReport;
        },
    };

    const room = {
        state: "connected",
        engine: { pcManager: { subscriber } },
        remoteParticipants: new Map(),
    };

    const session = {
        room,
        watching: new Set(),
        voiceMode: "active",
        changed() { changedCalls.push(clockMs); },
        diagnostics: {
            lifecycle(event, source, direction, identity) {
                lifecycleEvents.push({ event, source, direction, identity, at: clockMs });
            },
        },
    };

    const audibleBySid = new Map();
    const streams = {
        tracks,
        isVoiceTrackAudible(entry) {
            if (session.voiceMode === "deafened") return false;
            if (entry.publication.isMuted) return false;
            return audibleBySid.get(entry.publication.trackSid) !== false;
        },
        updateScreenVideoEnabled(identity) {
            const participant = room.remoteParticipants.get(identity);
            const pub = participant?.getTrackPublication("screen_share");
            if (!pub || pub.isDesired === false) return;
            const enabled = !vp.isTrackPaused(pub.trackSid);
            pub.setEnabled(enabled);
        },
    };

    const silentLogger = { info() {}, warn() {}, error() {} };
    const vp = createVoiceProtection(session, {
        streams,
        onProtectionChanged(ev) { protectionCallbacks.push(ev); },
        config: {
            intervalMs: 1200,
            initialCooldownMs: 6000,
            maxCooldownMs: 60000,
            stableResetMs: 15000,
            escalationCooldownMs: 3600,
            ...configOverrides,
        },
        logger: silentLogger,
        now: () => clockMs,
        timers,
    });
    vp.prepareRoom(room);

    function ensureParticipant(identity) {
        let p = room.remoteParticipants.get(identity);
        if (!p) {
            const pubs = new Map();
            p = {
                identity,
                trackPublications: pubs,
                getTrackPublication(source) {
                    for (const pub of pubs.values()) {
                        if (pub.source === source) return pub;
                    }
                    return undefined;
                },
            };
            room.remoteParticipants.set(identity, p);
        }
        return p;
    }

    function addRemoteMic(identity, sid, getReport) {
        const participant = ensureParticipant(identity);
        const track = {
            kind: "audio",
            async getRTCStatsReport() { return getReport(); },
        };
        const publication = {
            trackSid: sid,
            source: "microphone",
            isMuted: false,
            isDesired: true,
            track,
        };
        participant.trackPublications.set(sid, publication);
        const entry = { room, local: false, participant, publication, track };
        tracks.set(sid, entry);
        vp.onTrackSubscribed(room, track, publication, participant);
        return { participant, publication, track, entry };
    }

    function addRemoteScreen(identity, sid, getReport) {
        const participant = ensureParticipant(identity);
        const track = {
            kind: "video",
            async getRTCStatsReport() { return getReport(); },
        };
        const publication = {
            trackSid: sid,
            source: "screen_share",
            isMuted: false,
            isDesired: true,
            isEnabled: true,
            track,
            // Mirror real LiveKit JS SDK 2.26.0: setEnabled is ignored when isDesired === false,
            // and setSubscribed(true) does not reset a prior isEnabled === false!
            setEnabled(val) {
                if (!this.isDesired) return;
                this.isEnabled = Boolean(val);
                enabledHistory.push({ identity, sid, enabled: this.isEnabled, at: clockMs });
            },
            setSubscribed(val) {
                this.isDesired = Boolean(val);
            },
        };
        participant.trackPublications.set(sid, publication);
        session.watching.add(identity);
        const entry = { room, local: false, participant, publication, track };
        tracks.set(sid, entry);
        vp.onTrackSubscribed(room, track, publication, participant);
        return { participant, publication, track, entry };
    }

    return {
        vp, room, session, streams, tracks, intervals, enabledHistory,
        lifecycleEvents, changedCalls, protectionCallbacks, audibleBySid,
        setSubReport(r) { subReport = r; },
        setSubscriber(s) { room.engine.pcManager.subscriber = s; },
        addRemoteMic,
        addRemoteScreen,
        advance(ms) { clockMs += ms; },
        now() { return clockMs; },
    };
}

test("evaluateCongestionSignals: independent predicates reject RTT-only jump and static 1 FPS share", () => {
    // Sudden RTT increase (60ms -> 280ms) with completely healthy audio & video -> NO false pause.
    const rttOnly = evaluateCongestionSignals({
        voice: { actualDelayMs: 35, targetDelayMs: 40, lossRatio: 0, hasAudioActivity: true },
        video: { kbps: 5000, nackPerSec: 0, lossRatio: 0, delayMs: 12, decodedFps: 60 },
        rttMs: 280,
        baselineRttMs: 60,
    });
    assert.equal(rttOnly.severeQueue, true);
    assert.equal(rttOnly.voiceImpaired, false);
    assert.equal(rttOnly.videoImpaired, false);
    assert.equal(rttOnly.congested, false);

    // Clean 300ms intercontinental RTT -> NO false pause.
    const cleanHighRtt = evaluateCongestionSignals({
        voice: { actualDelayMs: 55, targetDelayMs: 60, lossRatio: 0, hasAudioActivity: true },
        video: { kbps: 6000, nackPerSec: 0, lossRatio: 0, delayMs: 18, decodedFps: 60 },
        rttMs: 310,
        baselineRttMs: 300,
    });
    assert.equal(cleanHighRtt.congested, false);

    // Static 1 FPS slide presentation with zero loss/NACK -> NO false pause.
    const staticSlide = evaluateCongestionSignals({
        voice: { actualDelayMs: 40, targetDelayMs: 40, lossRatio: 0, hasAudioActivity: true },
        video: { kbps: 300, nackPerSec: 0, lossRatio: 0, delayMs: 15, decodedFps: 1 },
        rttMs: 25,
        baselineRttMs: 20,
    });
    assert.equal(staticSlide.videoImpaired, false);
    assert.equal(staticSlide.congested, false);

    // Remote speaker has bad uplink Wi-Fi (high audio delay) while subscriber video & RTT are clean -> NO false pause.
    const remoteUplinkBad = evaluateCongestionSignals({
        voice: { actualDelayMs: 320, targetDelayMs: 400, lossRatio: 0.08, hasAudioActivity: true },
        video: { kbps: 6000, nackPerSec: 0, lossRatio: 0, delayMs: 10, decodedFps: 60 },
        rttMs: 25,
        baselineRttMs: 20,
    });
    assert.equal(remoteUplinkBad.voiceImpaired, true);
    assert.equal(remoteUplinkBad.videoImpaired, false);
    assert.equal(remoteUplinkBad.severeQueue, false);
    assert.equal(remoteUplinkBad.congested, false);

    // Real subscriber congestion (8 Mbps screen saturating 3 Mbps link): voice + video + queue all impaired -> pauses!
    const realCongestion = evaluateCongestionSignals({
        voice: { actualDelayMs: 450, targetDelayMs: 900, lossRatio: 0.03, hasAudioActivity: true },
        video: { kbps: 2500, nackPerSec: 120, lossRatio: 0.12, delayMs: 800, decodedFps: 0 },
        rttMs: 850,
        baselineRttMs: 2,
    });
    assert.equal(realCongestion.voiceImpaired, true);
    assert.equal(realCongestion.videoImpaired, true);
    assert.equal(realCongestion.severeQueue, true);
    assert.equal(realCongestion.congested, true);
});

test("computeAudioIntervalMetrics and computeVideoIntervalMetrics clamp negative loss deltas and reject invalid gaps", () => {
    const prev = { id: "a", timestamp: 1000, jitterBufferDelay: 10, jitterBufferTargetDelay: 10, jitterBufferMinimumDelay: 10, jitterBufferEmittedCount: 1000, packetsReceived: 100, packetsLost: 10 };
    // Reordered/retransmitted packets can make cumulative packetsLost dip below previous.
    // 50ms actual delay over 1000 emitted samples => delta jitterBufferDelay = 50 seconds.
    const curr = { id: "a", timestamp: 2000, jitterBufferDelay: 60, jitterBufferTargetDelay: 50, jitterBufferMinimumDelay: 50, jitterBufferEmittedCount: 2000, packetsReceived: 150, packetsLost: 6 };
    const m = computeAudioIntervalMetrics(curr, prev);
    assert.equal(m.lossRatio, 0);
    assert.ok(Math.abs(m.actualDelayMs - 50) < 0.01);
    assert.ok(Math.abs(m.targetDelayMs - 40) < 0.01);

    // Stale interval > maxElapsedMs is rejected.
    assert.equal(computeAudioIntervalMetrics({ ...curr, timestamp: 50000 }, prev), undefined);
    // Reset counter (different rtp id) is rejected.
    assert.equal(computeVideoIntervalMetrics({ id: "v2", timestamp: 2000 }, { id: "v1", timestamp: 1000 }), undefined);
    // Candidate pair extraction reads transport selectedCandidatePairId.
    const pair = extractSubscriberCandidatePair(makeSubReport(42, "cp-9"));
    assert.equal(pair.id, "cp-9");
    assert.equal(pair.rttMs, 42);
});

test("congested screen share pauses after 2 degraded ticks, probes after cooldown, aborts in 1 tick on relapse, and backs off", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0, aLost = 0;
    let vBytes = 0, vNack = 0, vDec = 0, vRx = 0, vLost = 0, vEmit = 0, vDel = 0;

    const getAudio = () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx, packetsLost: aLost });
    const getVideo = () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, framesDecoded: vDec, packetsReceived: vRx, packetsLost: vLost, jbEmitted: vEmit, jbDelay: vDel });

    h.addRemoteMic("alice", "TR_mic_1", getAudio);
    const screen = h.addRemoteScreen("bob", "TR_scr_1", getVideo);
    // Initial immediate poll establishes baseline (rtt=10ms).
    await new Promise(r => setImmediate(r));

    // Tick 1: congestion begins (rtt=850ms, audio jb=450ms, video 2.5 Mbps with 120 NACK/s).
    h.setSubReport(makeSubReport(850));
    h.advance(1200); t += 1200;
    aEmit += 1000; aDel += 450; aTgt += 900; aRx += 50; aLost += 5;
    vBytes += 375_000; vNack += 144; vDec += 0; vRx += 300; vLost += 50; vEmit += 1; vDel += 0.8;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "1 degraded tick must not trigger pause yet");
    assert.equal(screen.publication.isEnabled, true);

    // Tick 2: second consecutive degraded tick -> pauses screen video!
    h.advance(1200); t += 1200;
    aEmit += 1000; aDel += 500; aTgt += 920; aRx += 50; aLost += 5;
    vBytes += 375_000; vNack += 144; vDec += 0; vRx += 300; vLost += 50; vEmit += 1; vDel += 0.8;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "2 consecutive degraded ticks must pause screen");
    assert.equal(screen.publication.isEnabled, false);
    assert.equal(h.vp.baselineRttMs, 10, "RTT baseline must remain frozen at pre-congestion healthy value");

    // Queue clears on network (rtt=15ms) while NetEq target delay is still draining for 15s (must NOT consume cooldown!).
    h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
    for (let i = 0; i < 5; i++) {
        h.advance(3000); t += 3000;
        h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 700; aTgt += 850; aRx += 60;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "must stay paused while NetEq is still draining");

    // NetEq finishes draining: voice recovers (rtt=15ms, jb=50ms, target=60ms).
    // Cooldown (6000ms) must be measured over observed healthy intervals, not NetEq drain time.
    for (let i = 0; i < 3; i++) {
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 50; aTgt += 60; aRx += 60;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "must wait full 6000ms of healthy voice after NetEq drain");

    // Advance past 6000ms of healthy voice -> enters probe state and re-enables video.
    h.advance(4000); t += 4000;
    h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "probe should re-enable screen video");
    assert.equal(screen.publication.isEnabled, true);

    // First poll after probe immediately measures delta bytes/NACKs (videoBaselines preserved) -> aborts in 1 interval!
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(820, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 420; aTgt += 850; aRx += 50; aLost += 5;
    vBytes += 375_000; vNack += 130; vRx += 300; vLost += 40; vEmit += 1; vDel += 0.7;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "relapsing probe must abort in 1 interval");
    assert.equal(screen.publication.isEnabled, false);

    // Backoff doubled from 6000ms to 12000ms of healthy voice -> still paused after 9000ms of healthy voice!
    for (let i = 0; i < 4; i++) {
        h.advance(3000); t += 3000;
        h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "doubled 12s healthy backoff must prevent rapid re-probing");

    // Advance past 12s healthy backoff -> 2nd probe starts, and aborts in 1 tick on videoImpaired alone
    // even before audio jitter target or STUN RTT updates!
    h.advance(4000); t += 4000;
    h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "2nd probe should re-enable screen video");

    h.advance(750); t += 750;
    h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
    aEmit += 600; aDel += 30; aTgt += 48; aRx += 38; // voice still clean, rtt still 15ms
    vBytes += 200_000; vNack += 35; vRx += 200; vLost += 25; vEmit += 1; vDel += 0.2;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "probe must abort in 1 tick on videoImpaired before NetEq inflates");
    assert.equal(screen.publication.isEnabled, false);
});

test("last remote microphone muted or local user deafened immediately releases paused screen video", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    const mic = h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));

    // Trigger protection pause.
    h.setSubReport(makeSubReport(800));
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);
    assert.equal(screen.publication.isEnabled, false);

    // Last remote mic becomes muted -> video must be restored immediately, never stranded paused!
    mic.publication.isMuted = true;
    h.vp.onTrackMuteChanged(h.room, mic.publication);
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false);
    assert.equal(screen.publication.isEnabled, true);
    assert.equal(h.intervals.size, 0, "poller should stop when no eligible remote mics remain");

    // Unmute mic, re-trigger pause, then deafen local user -> video must restore immediately.
    mic.publication.isMuted = false;
    h.vp.onTrackMuteChanged(h.room, mic.publication);
    for (let i = 0; i < 3; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);
    h.session.voiceMode = "deafened";
    h.vp.onAudibilityChanged(h.room);
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false);
    assert.equal(screen.publication.isEnabled, true);
});

test("DTX silence does not permanently strand a paused screen video", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));

    h.setSubReport(makeSubReport(800));
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

    // Remote mic goes completely silent (DTX: 0 emitted samples, 0 packets), while subscriber RTT recovers to 12ms
    // with advancing STUN consent responses.
    let resp = 2;
    for (let i = 0; i < 7; i++) {
        h.advance(1200); t += 1200;
        if (i % 2 === 0) resp++;
        h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: resp }));
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "healthy transport RTT with fresh STUN responses must allow DTX recovery");
    assert.equal(screen.publication.isEnabled, true);
});

test("HIGH-3: missing mic reports, frozen RTT reports, and long sampling gaps never authorize recovery", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;
    let micMissing = false;

    h.addRemoteMic("alice", "TR_mic_1", () => (micMissing ? undefined : makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx })));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));

    h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t, responsesReceived: 2 }));
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t, responsesReceived: 3 + i }));
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

    // Case 1: Missing mic reports + frozen identical RTT report must NEVER authorize recovery.
    micMissing = true;
    const frozenSub = makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: 4 });
    h.setSubReport(frozenSub);
    for (let i = 0; i < 8; i++) {
        h.advance(1200); t += 1200;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "missing mic + frozen RTT must not trigger recovery");

    // Case 2: Valid DTX silent mic report + frozen STUN responses past rttFreshWindowMs must NOT recover.
    micMissing = false;
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: 5 }));
    await h.vp.poll(); // re-seed audio baseline
    for (let i = 0; i < 8; i++) {
        h.advance(1200); t += 1200;
        // Timestamp advances, but STUN responsesReceived stays frozen at 5 beyond rttFreshWindowMs.
        h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: 5 }));
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "stale STUN responses must not authorize DTX-only recovery");

    // Case 3: One healthy tick followed by a 21s polling gap (background tab throttling) must reset recovery, not probe!
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: 6 }));
    aEmit += 1000; aDel += 40; aTgt += 50; aRx += 60;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

    h.advance(21_000); t += 21_000;
    h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t, responsesReceived: 7 }));
    aEmit += 20000; aDel += 16000; aTgt += 18000; aRx += 1000; // severely delayed audio during gap
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "21s unobserved gap must not credit healthy wall-clock time");
    assert.equal(screen.publication.isEnabled, false);
});

test("two simultaneous screen shares pause one at a time (highest bitrate first) and recover one at a time", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let v1Bytes = 0, v1Nack = 0, v1Rx = 0, v1Lost = 0;
    let v2Bytes = 0, v2Nack = 0, v2Rx = 0, v2Lost = 0;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const s1 = h.addRemoteScreen("bob", "TR_scr_high", () => makeVideoReport({ id: "v1", timestamp: t, bytesReceived: v1Bytes, nackCount: v1Nack, packetsReceived: v1Rx, packetsLost: v1Lost }));
    const s2 = h.addRemoteScreen("carol", "TR_scr_low", () => makeVideoReport({ id: "v2", timestamp: t, bytesReceived: v2Bytes, nackCount: v2Nack, packetsReceived: v2Rx, packetsLost: v2Lost }));
    await new Promise(r => setImmediate(r));

    h.setSubReport(makeSubReport(800));
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        v1Bytes += 900_000; v1Nack += 120; v1Rx += 600; v1Lost += 60; // 6 Mbps
        v2Bytes += 450_000; v2Nack += 60; v2Rx += 300; v2Lost += 30;  // 3 Mbps
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_high"), true, "highest-bitrate share paused first");
    assert.equal(h.vp.isTrackPaused("TR_scr_low"), false, "second share not paused in same step");
    assert.equal(s1.publication.isEnabled, false);
    assert.equal(s2.publication.isEnabled, true);

    // During escalationCooldownMs (3600ms), stale draining audio delay must NOT cascade-pause second share.
    h.advance(1200); t += 1200;
    aEmit += 1000; aDel += 300; aTgt += 500; aRx += 50;
    v2Bytes += 450_000; v2Nack += 60; v2Rx += 300; v2Lost += 30;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_low"), false, "escalation cooldown prevents immediate cascade pause");

    // After escalationCooldownMs passes with continued fresh congestion on s2, second share pauses too.
    for (let i = 0; i < 3; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        v2Bytes += 450_000; v2Nack += 60; v2Rx += 300; v2Lost += 30;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_low"), true, "sustained congestion escalates to second share");

    // Recovery probes only ONE share at a time (oldest paused = TR_scr_high first).
    for (let i = 0; i < 7; i++) {
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 40; aTgt += 45; aRx += 60;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_high"), false, "oldest paused share starts probing first");
    assert.equal(h.vp.isTrackPaused("TR_scr_low"), true, "second share stays paused while first probes");

    // HIGH-2: First share's probe fails immediately -> MUST reset healthy recovery progress on second share too!
    h.advance(750); t += 750;
    h.setSubReport(makeSubReport(820, "pair-1", { timestamp: t }));
    aEmit += 600; aDel += 260; aTgt += 500; aRx += 35;
    v1Bytes += 300_000; v1Nack += 50; v1Rx += 200; v1Lost += 30;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_high"), true, "failing probe re-pauses first share");
    assert.equal(h.vp.isTrackPaused("TR_scr_low"), true);

    // Next healthy ticks (750ms, 1500ms, 2250ms later) must NOT immediately probe TR_scr_low!
    for (let i = 0; i < 3; i++) {
        h.advance(750); t += 750;
        h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t }));
        aEmit += 600; aDel += 30; aTgt += 45; aRx += 38;
        await h.vp.poll();
        assert.equal(h.vp.isTrackPaused("TR_scr_low"), true, "second share must wait full healthy cooldown after first probe failed");
    }
});

test("MEDIUM-1: permanently elevated stable RTT with healthy active voice relearns baseline and recovers", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));
    assert.equal(h.vp.baselineRttMs, 10);

    // Trigger protection pause under congestion.
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

    // Route permanently shifts to stable 130ms RTT on same candidate pair with crisp active audio (jb=40ms, tgt=45ms).
    // Bounded baseline relearning must un-strand the paused video rather than stranding it forever!
    for (let i = 0; i < 20; i++) {
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(130, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 40; aTgt += 45; aRx += 60;
        await h.vp.poll();
        if (!h.vp.isTrackPaused("TR_scr_1")) break;
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "stable 130ms route with healthy active voice must recover");
    assert.equal(screen.publication.isEnabled, true);
    assert.ok(h.vp.baselineRttMs > 30, "baseline RTT should have relearned upward toward stable 130ms route");
});

test("MEDIUM-2: candidate-pair switch and mid-poll subscriber swap invalidate baseline before classification", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));

    // Tick 1: degraded on pair-1 (baseline=10ms).
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
    vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false);

    // Tick 2: switches to new candidate pair-2 (310ms RTT, healthy audio, elevated NACKs).
    // Must reset baseline to 310ms and degradedStreak BEFORE classification (no false pause!).
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(310, "pair-2", { timestamp: t }));
    aEmit += 1000; aDel += 40; aTgt += 45; aRx += 60;
    vBytes += 375_000; vNack += 80; vRx += 300; vLost += 20;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "candidate-pair switch must not false-pause against old baseline");
    assert.equal(screen.publication.isEnabled, true);
    assert.equal(h.vp.baselineRttMs, 310);

    // Mid-poll subscriber removal (becomes undefined) or replacement must also discard late degraded poll!
    for (const nextSub of [undefined, { async getStats() { return makeSubReport(15, "pair-3", { timestamp: t + 5000 }); } }]) {
        let resolveSub;
        const slowSub = {
            getStats() {
                return new Promise(resolve => { resolveSub = () => resolve(makeSubReport(850, "pair-2", { timestamp: t })); });
            },
        };
        h.setSubscriber(slowSub);
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 900; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        const inflight = h.vp.poll();
        await new Promise(r => setImmediate(r));
        h.setSubscriber(nextSub);
        resolveSub();
        await inflight;
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "mid-poll subscriber swap/removal must discard stale poll");
        assert.equal(h.vp.baselineRttMs, undefined);
    }
});

test("Phase-2b HIGH-1/MEDIUM-1/MEDIUM-2: active probe aborts on second-screen congestion, preserves backoff on missing stats, and relearning rejects frozen RTT", async () => {
    // 1. Phase-2b HIGH-1: second screen congests with audio loss + elevated RTT while first screen is probing.
    {
        const h = createHarness();
        let t = 1000;
        let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0, aLost = 0;
        let v1Bytes = 0, v1Nack = 0, v1Rx = 0, v1Lost = 0;
        let v2Bytes = 0, v2Nack = 0, v2Rx = 0, v2Lost = 0;

        h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx, packetsLost: aLost }));
        const s1 = h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ id: "v1", timestamp: t, bytesReceived: v1Bytes, nackCount: v1Nack, packetsReceived: v1Rx, packetsLost: v1Lost }));
        const s2 = h.addRemoteScreen("carol", "TR_scr_2", () => makeVideoReport({ id: "v2", timestamp: t, bytesReceived: v2Bytes, nackCount: v2Nack, packetsReceived: v2Rx, packetsLost: v2Lost }));
        await new Promise(r => setImmediate(r));

        // Pause s1 first.
        for (let i = 0; i < 2; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
            v1Bytes += 900_000; v1Nack += 120; v1Rx += 600; v1Lost += 60;
            v2Bytes += 100_000; v2Rx += 100;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

        // Recover long enough for s1 to enter probing state.
        for (let i = 0; i < 7; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 40; aTgt += 50; aRx += 60;
            v2Bytes += 100_000; v2Rx += 100;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "s1 entered probing");

        // Now s1 is healthy, audio target stays 110ms (<200ms), RTT=145ms, audio loss=10%, and s2 has 120 NACK/s!
        // Probe must abort instead of stalling indefinitely, then ordinary escalation must pause s2!
        for (let i = 0; i < 8; i++) {
            h.advance(1000); t += 1000;
            h.setSubReport(makeSubReport(145, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 90; aTgt += 110; aRx += 45; aLost += 5;
            v1Bytes += 50_000; v1Rx += 50;
            v2Bytes += 400_000; v2Nack += 120; v2Rx += 300; v2Lost += 30;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "probing s1 must abort when voice impaired and s2 congested");
        assert.equal(h.vp.isTrackPaused("TR_scr_2"), true, "ordinary escalation must pause congested s2");
        assert.equal(s1.publication.isEnabled, false);
        assert.equal(s2.publication.isEnabled, false);
    }

    // 2. Phase-2b MEDIUM-1: missing reports during active probe must NOT erase doubled backoff!
    {
        const h = createHarness();
        let t = 1000;
        let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
        let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;
        let dropReports = false;

        h.addRemoteMic("alice", "TR_mic_1", () => (dropReports ? undefined : makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx })));
        h.addRemoteScreen("bob", "TR_scr_1", () => (dropReports ? undefined : makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost })));
        await new Promise(r => setImmediate(r));

        // Initial pause (cooldown=6000ms), recover, then fail Probe #1 so cooldown doubles to 12000ms.
        for (let i = 0; i < 2; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
            vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
            await h.vp.poll();
        }
        for (let i = 0; i < 7; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "Probe #1 started");
        h.advance(1200); t += 1200;
        h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "Probe #1 failed; cooldown now 12000ms");

        // Wait 12s healthy to start Probe #2, then drop all RTP reports + freeze STUN for > maxProbeDurationMs (15s).
        for (let i = 0; i < 12; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t }));
            aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "Probe #2 started");
        dropReports = true;
        const frozen = makeSubReport(15, "pair-1", { timestamp: t, responsesReceived: 10 });
        h.setSubReport(frozen);
        for (let i = 0; i < 14; i++) {
            h.advance(1200); t += 1200;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "inconclusive probe must return to paused preserving backoff");
        assert.equal(h.vp.protectedTrackCount, 1, "backoff entry must NOT be deleted on missing stats");

        // Restore healthy reports: must still wait the preserved 12000ms cooldown (not reset to 6000ms)!
        dropReports = false;
        for (let i = 0; i < 7; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(15, "pair-1", { timestamp: t, responsesReceived: 11 + i }));
            aEmit += 1000; aDel += 45; aTgt += 50; aRx += 60;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true, "preserved 12s cooldown must still hold after 7.2s healthy");
    }

    // 3. Phase-2b MEDIUM-2: frozen candidate-pair 850ms report must NOT corrupt baseline RTT via relearning!
    {
        const h = createHarness();
        let t = 1000;
        let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
        let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

        h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
        h.addRemoteScreen("bob", "TR_scr_1", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
        await new Promise(r => setImmediate(r));
        assert.equal(h.vp.baselineRttMs, 10);

        for (let i = 0; i < 2; i++) {
            h.advance(1200); t += 1200;
            h.setSubReport(makeSubReport(850, "pair-1", { timestamp: t, responsesReceived: 2 + i }));
            aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
            vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
            await h.vp.poll();
        }
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);

        // Frozen candidate-pair (unchanged timestamp & responsesReceived, stuck at 850ms) while audio recovers.
        const frozen850 = makeSubReport(850, "pair-1", { timestamp: t, responsesReceived: 3 });
        h.setSubReport(frozen850);
        for (let i = 0; i < 15; i++) {
            h.advance(1200); t += 1200;
            aEmit += 1000; aDel += 40; aTgt += 45; aRx += 60;
            await h.vp.poll();
        }
        assert.equal(h.vp.baselineRttMs, 10, "frozen 850ms candidate-pair must NEVER relearn baseline upward");
        assert.equal(h.vp.isTrackPaused("TR_scr_1"), true);
    }
});

test("MEDIUM-3: in-flight degraded poll cannot reapply protection after unwatch and rapid rewatch", async () => {
    const h = createHarness();
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;
    let deferVideoResolve = null;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const screen = h.addRemoteScreen("bob", "TR_scr_1", () => {
        const rep = makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost });
        if (deferVideoResolve === "arm") {
            return new Promise(resolve => { deferVideoResolve = () => resolve(rep); });
        }
        return rep;
    });
    await new Promise(r => setImmediate(r));

    // Tick 1: first degraded interval.
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
    vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false);

    // Tick 2: start 2nd degraded poll whose video stats resolve asynchronously AFTER unwatch!
    deferVideoResolve = "arm";
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(800, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
    vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
    const inflight = h.vp.poll();
    await new Promise(r => setImmediate(r));
    assert.equal(typeof deferVideoResolve, "function");

    // User unwatches while poll is in flight.
    screen.publication.setSubscribed(false);
    h.session.watching.delete("bob");
    h.vp.onWatchChanged(h.room, "bob", false);

    // Now the stale degraded report resolves.
    deferVideoResolve();
    await inflight;

    assert.equal(h.vp.isTrackPaused("TR_scr_1"), false, "late in-flight poll after unwatch must not create protection state");
    assert.equal(h.vp.protectedTrackCount, 0);

    // User rapidly rewatches -> video must remain enabled!
    h.session.watching.add("bob");
    screen.publication.setSubscribed(true);
    h.vp.onWatchChanged(h.room, "bob", true);
    h.streams.updateScreenVideoEnabled("bob");
    assert.equal(screen.publication.isEnabled, true, "rapid rewatch must not inherit stale disabled state");
});

test("same identity replacement SID and reconnect never inherit stale disabled state, and hung stats never deadlock", async () => {
    const h = createHarness({ statsTimeoutMs: 30 });
    let t = 1000;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    h.addRemoteMic("alice", "TR_mic_1", () => makeAudioReport({ timestamp: t, jbDelay: aDel, jbTarget: aTgt, jbEmitted: aEmit, packetsReceived: aRx }));
    const oldScreen = h.addRemoteScreen("bob", "TR_scr_old", () => makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost }));
    await new Promise(r => setImmediate(r));

    h.setSubReport(makeSubReport(800));
    for (let i = 0; i < 2; i++) {
        h.advance(1200); t += 1200;
        aEmit += 1000; aDel += 450; aTgt += 850; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        await h.vp.poll();
    }
    assert.equal(h.vp.isTrackPaused("TR_scr_old"), true);

    // Bob unpublishes TR_scr_old and publishes a replacement TR_scr_new under the same identity.
    h.tracks.delete("TR_scr_old");
    h.room.remoteParticipants.get("bob").trackPublications.delete("TR_scr_old");
    h.vp.onTrackUnsubscribed(h.room, "TR_scr_old");
    let hangStats = true;
    const newScreen = h.addRemoteScreen("bob", "TR_scr_new", () => {
        if (hangStats) return new Promise(() => {});
        return makeVideoReport({ timestamp: t, bytesReceived: vBytes, nackCount: vNack, packetsReceived: vRx, packetsLost: vLost });
    });
    assert.equal(h.vp.isTrackPaused("TR_scr_new"), false, "replacement SID must not inherit old protection");
    assert.equal(newScreen.publication.isEnabled, true);

    // Wait for the immediate poll triggered by addRemoteScreen to hit statsTimeoutMs, then run an explicit hung poll
    // and verify it actually waits out statsTimeoutMs (~30ms) without deadlocking subsequent healthy polls!
    await new Promise(r => setTimeout(r, 45));
    const t0 = Date.now();
    h.advance(1200); t += 1200;
    await h.vp.poll();
    const elapsed = Date.now() - t0;
    assert.ok(elapsed >= 20, `explicit hung poll must actually exercise statsTimeoutMs (elapsed=${elapsed}ms)`);
    assert.equal(h.vp.isTrackPaused("TR_scr_new"), false);

    // Subsequent healthy stats poll succeeds cleanly after timeout recovery.
    hangStats = false;
    h.advance(1200); t += 1200;
    h.setSubReport(makeSubReport(12, "pair-1", { timestamp: t }));
    aEmit += 1000; aDel += 40; aTgt += 45; aRx += 60;
    vBytes += 50_000; vRx += 50;
    await h.vp.poll();
    assert.equal(h.vp.isTrackPaused("TR_scr_new"), false);

    // Reconnect clears any paused state cleanly and invalidates RTT baseline.
    h.vp.onReconnected(h.room);
    assert.equal(h.vp.baselineRttMs, undefined);
    assert.equal(h.vp.protectedTrackCount, 0);
    h.vp.stop(h.room);
    assert.equal(h.intervals.size, 0);
});
