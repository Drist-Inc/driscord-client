import assert from "node:assert/strict";
import { test } from "node:test";
import { applyScreenEncoding, screenCodecs, screenEncoderOptions, shareScreenBudget } from "./screen-codecs.js";

const savedGlobalsByTest = new WeakMap();
function setGlobal(t, key, value) {
    let saved = savedGlobalsByTest.get(t);
    if (!saved) {
        saved = new Map();
        savedGlobalsByTest.set(t, saved);
        t.after(() => {
            for (const [prop, descriptor] of saved) {
                if (descriptor) Object.defineProperty(globalThis, prop, descriptor);
                else delete globalThis[prop];
            }
        });
    }
    if (!saved.has(key)) saved.set(key, Object.getOwnPropertyDescriptor(globalThis, key));
    Object.defineProperty(globalThis, key, { configurable: true, writable: true, value });
}

function makeCapabilities({ av1 = true, h264Baseline = true, h264High = true } = {}) {
    const codecs = [];
    if (h264High) {
        codecs.push({ mimeType: "video/H264", sdpFmtpLine: "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64001f" });
    }
    if (h264Baseline) {
        codecs.push({ mimeType: "video/H264", sdpFmtpLine: "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f" });
    }
    if (av1) {
        codecs.push({ mimeType: "video/AV1", sdpFmtpLine: "profile=0" });
    }
    codecs.push({ mimeType: "video/VP8" });
    return codecs;
}

const defaultSdk = {
    supportsAV1: () => true,
    BackupCodecPolicy: { SIMULCAST: "simulcast" },
};

const defaultEncoding = { maxBitrate: 6_000_000, maxFramerate: 60 };

test("screenCodecs orders HW AV1 > HW H.264 > SW AV1 (both SW), and keeps H.264 when probes are unavailable or timed out", async t => {
    const codecs = makeCapabilities();
    setGlobal(t, "RTCRtpSender", { getCapabilities: () => ({ codecs }) });

    // 1. HW AV1 + HW H.264 -> automatic AV1 with H.264 simulcast backup.
    setGlobal(t, "navigator", {
        mediaCapabilities: {
            async encodingInfo({ video }) {
                return { supported: true, powerEfficient: true, contentType: video.contentType };
            },
        },
    });
    const hwAv1 = await screenCodecs(defaultSdk, { width: 1920, height: 1080, frameRate: 60 }, defaultEncoding);
    assert.equal(hwAv1.publish.videoCodec, "av1");
    assert.deepEqual(hwAv1.publish.backupCodec, { codec: "h264", encoding: defaultEncoding });
    assert.equal(hwAv1.publish.backupCodecPolicy, "simulcast");

    // 2. SW AV1 + HW H.264 -> automatic H.264 with baseline profile and backupCodec false.
    setGlobal(t, "navigator", {
        mediaCapabilities: {
            async encodingInfo({ video }) {
                const isAv1 = video.contentType.toLowerCase().startsWith("video/av1");
                return { supported: true, powerEfficient: !isAv1 };
            },
        },
    });
    const hwH264 = await screenCodecs(defaultSdk, { width: 1920, height: 1080, frameRate: 30 }, defaultEncoding);
    assert.equal(hwH264.publish.videoCodec, "h264");
    assert.equal(hwH264.publish.backupCodec, false);
    assert.equal(hwH264.baseline.sdpFmtpLine.includes("profile-level-id=42001f"), true);

    // 3. Both SW AV1 and SW H.264 -> prefers SW AV1 with H.264 backup.
    setGlobal(t, "navigator", {
        mediaCapabilities: {
            async encodingInfo() {
                return { supported: true, powerEfficient: false };
            },
        },
    });
    const bothSw = await screenCodecs(defaultSdk, { width: 1280, height: 720, frameRate: 30 }, defaultEncoding);
    assert.equal(bothSw.publish.videoCodec, "av1");
    assert.deepEqual(bothSw.publish.backupCodec, { codec: "h264", encoding: defaultEncoding });

    // 4. Missing MediaCapabilities -> falls back to established H.264 path.
    setGlobal(t, "navigator", {});
    const noProbe = await screenCodecs(defaultSdk, {}, defaultEncoding);
    assert.equal(noProbe.publish.videoCodec, "h264");
    assert.equal(noProbe.publish.backupCodec, false);

    // 5. Stalled probe uses exact 400 ms timeout, clears timer IDs on settlement, and defaults to H.264.
    const timers = [];
    const cleared = [];
    t.mock.method(globalThis, "setTimeout", (fn, delay) => {
        const id = timers.length + 1;
        timers.push({ id, fn, delay });
        return id;
    });
    t.mock.method(globalThis, "clearTimeout", id => { cleared.push(id); });
    setGlobal(t, "navigator", {
        mediaCapabilities: {
            encodingInfo: () => new Promise(() => {}),
        },
    });
    const pending = screenCodecs(defaultSdk, {}, defaultEncoding);
    assert.equal(timers.length, 2);
    assert.deepEqual(timers.map(entry => entry.delay), [400, 400]);
    for (const entry of timers) entry.fn();
    const timedOut = await pending;
    assert.equal(timedOut.publish.videoCodec, "h264");
    assert.deepEqual(cleared.sort(), [1, 2]);
});

test("screenCodecs probes bare mimeType fallback, respects explicit preference and SDK AV1 gate, and exposes screenEncoderOptions", async t => {
    const codecs = makeCapabilities();
    setGlobal(t, "RTCRtpSender", { getCapabilities: () => ({ codecs }) });
    setGlobal(t, "window", { LivekitClient: defaultSdk });

    // Exact fmtp query throws -> falls back to bare mimeType.
    const queriedTypes = [];
    setGlobal(t, "navigator", {
        mediaCapabilities: {
            async encodingInfo({ video }) {
                queriedTypes.push(video.contentType);
                if (video.contentType.includes(";")) throw new TypeError("fmtp unsupported");
                return { supported: true, powerEfficient: video.contentType === "video/AV1" };
            },
        },
    });
    const options = await screenEncoderOptions({ width: 2560, height: 1440, bitrate: 8_000_000, fps: 60 });
    assert.deepEqual(queriedTypes, [
        "video/AV1;profile=0",
        "video/H264;level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f",
        "video/AV1",
        "video/H264",
    ]);
    assert.equal(options.av1, true);
    assert.equal(options.h264, true);
    assert.equal(options.automatic, "av1");
    assert.deepEqual(options.acceleration, { av1: true, h264: false });

    // Explicit "h264" preference overrides automatic AV1.
    const forcedH264 = await screenCodecs(defaultSdk, { width: 1920, height: 1080 }, defaultEncoding, "h264");
    assert.equal(forcedH264.publish.videoCodec, "h264");

    // SDK reports supportsAV1() === false -> explicit "av1" preference falls back to H.264.
    const noAv1Sdk = { supportsAV1: () => false, BackupCodecPolicy: { SIMULCAST: "simulcast" } };
    const sdkBlocked = await screenCodecs(noAv1Sdk, { width: 1920, height: 1080 }, defaultEncoding, "av1");
    assert.equal(sdkBlocked.publish.videoCodec, "h264");

    // AV1-only capabilities (no H.264) -> selects AV1 with backupCodec: false even if "h264" preferred.
    setGlobal(t, "RTCRtpSender", { getCapabilities: () => ({ codecs: makeCapabilities({ av1: true, h264Baseline: false, h264High: false }) }) });
    const av1Only = await screenCodecs(defaultSdk, { width: 1920, height: 1080 }, defaultEncoding, "h264");
    assert.equal(av1Only.publish.videoCodec, "av1");
    assert.equal(av1Only.publish.backupCodec, false);

    // VP8-only capabilities (neither AV1 nor H.264) -> screenEncoderOptions reports both false;
    // screenCodecs preserves the established H.264-without-backup fallback for limited browsers.
    setGlobal(t, "RTCRtpSender", { getCapabilities: () => ({ codecs: makeCapabilities({ av1: false, h264Baseline: false, h264High: false }) }) });
    const vp8OnlyOptions = await screenEncoderOptions({ width: 1920, height: 1080, bitrate: 6_000_000, fps: 30 });
    assert.equal(vp8OnlyOptions.av1, false);
    assert.equal(vp8OnlyOptions.h264, false);
    const vp8OnlyCodecs = await screenCodecs(defaultSdk, { width: 1920, height: 1080 }, defaultEncoding);
    assert.equal(vp8OnlyCodecs.publish.videoCodec, "h264");
    assert.equal(vp8OnlyCodecs.publish.backupCodec, false);
});

test("applyScreenEncoding and shareScreenBudget split bitrate across active senders, skip redundant updates, and contain errors", async t => {
    let locked = 0;
    let unlocked = 0;
    function makeSender(initialBitrate, { active = true, state = "connected", encodings = null } = {}) {
        const params = {
            encodings: encodings ?? [{ active, maxBitrate: initialBitrate, maxFramerate: 30 }],
        };
        const updates = [];
        return {
            track: { kind: "video" },
            transport: { state },
            updates,
            getParameters: () => ({ encodings: params.encodings.map(e => ({ ...e })) }),
            async setParameters(next) {
                params.encodings = next.encodings.map(e => ({ ...e }));
                updates.push(params.encodings[0]);
            },
        };
    }

    const primary = makeSender(6_000_000);
    const backup = makeSender(6_000_000);
    const track = {
        mediaStreamTrack: { readyState: "live" },
        senderLock: {
            async lock() {
                locked++;
                return () => { unlocked++; };
            },
        },
        sender: primary,
        simulcastCodecs: new Map([["h264", { sender: backup }]]),
        async setPublishingCodecs(codecs) { return ["published", codecs]; },
        async setSimulcastTrackSender(codec) { return ["simulcast", codec]; },
    };

    // Two active senders split 6 Mbps into 3 Mbps each.
    await applyScreenEncoding(track, { maxBitrate: 6_000_000, maxFramerate: 60 });
    assert.equal(locked, 1);
    assert.equal(unlocked, 1);
    assert.deepEqual(primary.updates, [{ active: true, maxBitrate: 3_000_000, maxFramerate: 60 }]);
    assert.deepEqual(backup.updates, [{ active: true, maxBitrate: 3_000_000, maxFramerate: 60 }]);

    // Repeated identical encoding does not call setParameters again.
    await applyScreenEncoding(track, { maxBitrate: 6_000_000, maxFramerate: 60 });
    assert.equal(primary.updates.length, 1);
    assert.equal(backup.updates.length, 1);

    // Closed or inactive backup sender gives full 6 Mbps back to primary.
    track.simulcastCodecs.set("h264", { sender: makeSender(3_000_000, { active: false }) });
    await applyScreenEncoding(track, { maxBitrate: 6_000_000, maxFramerate: 60 });
    assert.equal(primary.updates.at(-1).maxBitrate, 6_000_000);

    // Invalid encoding count throws and still releases senderLock.
    const brokenSender = makeSender(0, { encodings: [] });
    await assert.rejects(
        () => applyScreenEncoding({ senderLock: track.senderLock, sender: brokenSender }, { maxBitrate: 5_000_000, maxFramerate: 30 }),
        /shared screen encoder is unavailable/,
    );
    assert.equal(locked, unlocked);

    // Regression: if backup sender rejects setParameters after primary succeeded, primary rolls back
    // to its previous bitrate/framerate so total budget never stays inconsistent.
    const rollbackPrimary = makeSender(3_000_000);
    const rejectingBackup = makeSender(3_000_000);
    rejectingBackup.setParameters = async () => { throw new Error("backup rejected"); };
    const rollbackTrack = {
        senderLock: track.senderLock,
        sender: rollbackPrimary,
        simulcastCodecs: new Map([["h264", { sender: rejectingBackup }]]),
    };
    await assert.rejects(
        () => applyScreenEncoding(rollbackTrack, { maxBitrate: 10_000_000, maxFramerate: 60 }),
        /backup rejected/,
    );
    assert.equal(locked, unlocked);
    assert.deepEqual(rollbackPrimary.getParameters().encodings[0], { active: true, maxBitrate: 3_000_000, maxFramerate: 30 });
    assert.deepEqual(rejectingBackup.getParameters().encodings[0], { active: true, maxBitrate: 3_000_000, maxFramerate: 30 });

    // shareScreenBudget preserves LiveKit return values and swallows applyScreenEncoding errors with warning.
    const warnings = [];
    t.mock.method(console, "warn", msg => warnings.push(msg));
    track.simulcastCodecs.set("h264", { sender: brokenSender });
    shareScreenBudget(track, { maxBitrate: 4_000_000, maxFramerate: 30 });
    assert.deepEqual(await track.setPublishingCodecs(["av1", "h264"]), ["published", ["av1", "h264"]]);
    assert.deepEqual(await track.setSimulcastTrackSender("h264"), ["simulcast", "h264"]);
    assert.equal(warnings.length, 2);

    // Stopped mediaStreamTrack skips budget sharing without warning.
    track.mediaStreamTrack.readyState = "ended";
    assert.deepEqual(await track.setPublishingCodecs(["av1"]), ["published", ["av1"]]);
    assert.equal(warnings.length, 2);
});
