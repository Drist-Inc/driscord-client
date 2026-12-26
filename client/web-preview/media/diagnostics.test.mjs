import assert from "node:assert/strict";
import test from "node:test";
import { createMediaDiagnostics } from "./diagnostics.js";
import { createStatistics } from "./stats.js";

const callbacks = new Map();
const listeners = new Map();
globalThis.addEventListener = (name, callback) => listeners.set(name, callback);
globalThis.dispatchEvent = event => listeners.get(event.type)?.(event);
const timers = {
    setInterval(callback) { const id = callbacks.size + 1; callbacks.set(id, callback); return id; },
    clearInterval(id) { callbacks.delete(id); },
};

function changed() {
    globalThis.dispatchEvent?.(new Event("driscord-media-telemetry-changed"));
}

test("does not start while telemetry is disabled, then starts immediately when enabled", async () => {
    delete globalThis.driscordMediaTelemetry;
    const samples = [];
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map() };
    const session = { room };
    const diagnostics = createMediaDiagnostics(session, { voiceConnectionStats: async () => ({ valid: true }) }, { timers });
    diagnostics.start(room);
    assert.equal(callbacks.size, 0);
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    changed();
    assert.equal(callbacks.size, 1);
    assert.equal(samples[0].event, "join");
    diagnostics.lifecycle("watch", "screen", "in", "private-id");
    await diagnostics.sample(room);
    assert.equal(samples[1].event, "watch");
    assert.equal(JSON.stringify(samples).includes("private-id"), false);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});

test("bounds values, keeps anonymous stream IDs, and drops late callback results", async () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    const remote = { identity: "private-user", getTrackPublication: () => ({ track: {} }) };
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map([[remote.identity, remote]]) };
    const session = { room, watching: new Set([remote.identity]) };
    const stats = {
        async voiceConnectionStats() { return { valid: true, rttMs: 999999, voiceTracks: [] }; },
        async screenStreamStats(key) { return { valid: true, key, outgoing: false, video: { framesDecodedPerSecond: 24.7 } }; },
    };
    const diagnostics = createMediaDiagnostics(session, stats, { timers });
    diagnostics.start(room);
    diagnostics.lifecycle("watch", "screen", "in", "private-user");
    await diagnostics.sample(room);
    const voice = samples.find(sample => sample.source === "voice" && sample.event === "sample");
    assert.equal(voice.rtt_ms, 60000);
    const video = samples.find(sample => sample.source === "screen" && sample.event === "sample");
    assert.equal(video.decoded_fps, 25);
    assert.equal(JSON.stringify(samples).includes("private-user"), false);

    let resolve;
    stats.voiceConnectionStats = () => new Promise(done => { resolve = done; });
    const pending = diagnostics.sample(room);
    delete globalThis.driscordMediaTelemetry;
    changed();
    resolve({ valid: true, rttMs: 10, voiceTracks: [] });
    await pending;
    assert.equal(samples.filter(sample => sample.rtt_ms === 10).length, 0);
    diagnostics.stop();
});

test("allows the real 15 second collector stats delta without sharing UI history", async () => {
    const track = { kind: "video", getRTCStatsReport: async () => report };
    const publication = { track, trackSid: "sid", source: "screen_share", isMuted: false };
    const participant = { identity: "remote", getTrackPublication: source => source === "screen_share" ? publication : undefined };
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map([["remote", participant]]) };
    const session = { room, generation: 1 };
    let timestamp = 1000;
    let frames = 100;
    const report = new Map();
    const refresh = () => report.set("video", { id: "video", type: "inbound-rtp", kind: "video", timestamp,
        framesReceived: frames, framesDecoded: frames, framesDropped: 0, bytesReceived: frames * 1000 });
    refresh();
    const collectorStats = createStatistics(session, { maxSampleGapMs: 30000 });
    const uiStats = createStatistics(session);
    await collectorStats.screenStreamStats(1, "remote");
    await uiStats.screenStreamStats(1, "remote");
    timestamp = 16000;
    frames += 300;
    refresh();
    const collector = await collectorStats.screenStreamStats(1, "remote");
    const ui = await uiStats.screenStreamStats(1, "remote");
    assert.equal(collector.video.framesDecodedPerSecond, 20);
    assert.equal(ui.video.framesDecodedPerSecond, undefined);
});

test("queues one pending interval tick and ignores stale room completions", async () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map() };
    const session = { room };
    let resolve;
    let calls = 0;
    const diagnostics = createMediaDiagnostics(session, {
        voiceConnectionStats: () => { calls++; return new Promise(done => { resolve = done; }); },
        screenStreamStats: async () => ({ valid: false }),
    }, { timers });
    diagnostics.start(room);
    const first = diagnostics.sample(room);
    const second = diagnostics.sample(room);
    assert.equal(calls, 1);
    session.room = null;
    resolve({ valid: true, rttMs: 12, voiceTracks: [] });
    await Promise.all([first, second]);
    assert.equal(samples.some(sample => sample.rtt_ms === 12), false);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});

test("keeps lifecycle and repeated sample stream IDs stable without exposing identity", async () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    const remote = { identity: "secret-peer", getTrackPublication: () => ({ track: {} }) };
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map([[remote.identity, remote]]) };
    const diagnostics = createMediaDiagnostics({ room, watching: new Set([remote.identity]) }, {
        voiceConnectionStats: async () => ({ valid: true, voiceTracks: [] }),
        screenStreamStats: async (key, identity, source) => ({ valid: source === "screen" && identity === "secret-peer", key, identity,
            source, outgoing: false, video: { framesDecodedPerSecond: 24 } }),
    }, { timers });
    diagnostics.start(room);
    diagnostics.lifecycle("subscribed", "screen", "in", remote.identity, room);
    await diagnostics.sample(room);
    const subscribed = samples.find(sample => sample.event === "subscribed");
    const frame = samples.find(sample => sample.event === "sample" && sample.source === "screen");
    assert.equal(frame.stream, subscribed.stream);
    assert.equal(JSON.stringify(samples).includes("secret-peer"), false);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});

test("rejects stale first-frame events from a previous room", () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    const room = { state: "connected", localParticipant: { identity: "local" }, remoteParticipants: new Map() };
    const diagnostics = createMediaDiagnostics({ room }, {}, { timers });
    diagnostics.start(room);
    diagnostics.firstFrame({}, "local", "screen", { state: "connected" }, "out");
    assert.equal(samples.some(sample => sample.event === "first_frame"), false);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});

test("a failed join and early subscriptions belong to their own call attempts", () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push([sample.call, sample.event]);
    const session = { room: {state: "connected"} };
    const diagnostics = createMediaDiagnostics(session, {}, { timers });
    diagnostics.start(session.room);
    diagnostics.stop();
    diagnostics.begin(session.room = {state: "connecting"});
    diagnostics.stop("join_failed");
    diagnostics.begin(session.room = {state: "connecting"});
    diagnostics.lifecycle("subscribed", "screen", "in", "peer");
    session.room.state = "connected";
    diagnostics.start(session.room);
    assert.deepEqual(samples, [[1, "join"], [1, "leave"], [2, "join_failed"], [3, "subscribed"], [3, "join"]]);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});

test("an outstanding stats request cannot restore a revoked sampling baseline", async () => {
    let resolve;
    const report = (timestamp, framesDecoded) => new Map([["video", {
        type: "inbound-rtp", kind: "video", id: "v", timestamp, framesDecoded,
    }]]);
    const track = {kind: "video", getRTCStatsReport: () => new Promise(done => { resolve = done; })};
    const publication = {track, trackSid: "sid", source: "screen_share"};
    const remote = {getTrackPublication: source => source === "screen_share" ? publication : undefined};
    const room = {state: "connected", localParticipant: {identity: "me"}, remoteParticipants: new Map([["peer", remote]])};
    const stats = createStatistics({room}, {maxSampleGapMs: 30000});
    const pending = stats.screenStreamStats(1, "peer");
    stats.reset();
    resolve(report(1, 0));
    assert.equal((await pending).valid, false);
    track.getRTCStatsReport = async () => report(15001, 300);
    const fresh = await stats.screenStreamStats(1, "peer");
    assert.equal(fresh.video.framesDecodedPerSecond, undefined);
    assert.equal(fresh.video.freezeMs, undefined);
});

test("watching a playing preview does not report waiting, but a missing track does", async () => {
    const samples = [];
    globalThis.driscordMediaTelemetry = sample => samples.push(sample);
    const track = {};
    const peer = {getTrackPublication: source => source === "screen_share" ? {track} : undefined};
    const room = {state: "connected", remoteParticipants: new Map([["peer", peer]])};
    const session = {room, watching: new Set(["peer", "missing"])};
    const diagnostics = createMediaDiagnostics(session, {
        voiceConnectionStats: async () => ({}), screenStreamStats: async () => ({valid: false}),
    }, {timers});
    diagnostics.start(room);
    diagnostics.firstFrame(track, "peer");
    diagnostics.lifecycle("watch", "screen", "in", "peer");
    await diagnostics.sample(room);
    assert.deepEqual(samples.filter(s => s.event === "waiting").map(s => s.video_present), [false]);
    diagnostics.stop();
    delete globalThis.driscordMediaTelemetry;
});
