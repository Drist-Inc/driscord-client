import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import test from "node:test";
import {
    applySubscriberCodecPreferences,
    av1DecodeProbeProfile,
    clearSubscriberCodecPreferences,
    createAv1DegradationDetector,
    createAv1Fallback,
    filterNonAv1VideoCodecs,
    probeHardwareAv1Decode,
    publicationHasAv1VideoCodec,
    publicationHasNonAv1VideoCodec,
    remoteMediaHasNonAv1Video,
    remoteMediaTrackSid,
} from "./av1-fallback.js";

const standardVideoCodecs = [
    { mimeType: "video/AV1", clockRate: 90000, sdpFmtpLine: "profile=0" },
    { mimeType: "video/rtx", clockRate: 90000 },
    { mimeType: "video/H264", clockRate: 90000, sdpFmtpLine: "profile-level-id=42001f;packetization-mode=1" },
    { mimeType: "video/VP9", clockRate: 90000, sdpFmtpLine: "profile-id=0" },
    { mimeType: "video/VP8", clockRate: 90000 },
    { mimeType: "video/red", clockRate: 90000 },
    { mimeType: "video/ulpfec", clockRate: 90000 },
];

function statsReport(rtp, codecMime = "video/AV1") {
    const map = new Map();
    if (codecMime) map.set("codec-1", { id: "codec-1", type: "codec", mimeType: codecMime });
    map.set(rtp.id || "rtp-1", {
        id: "rtp-1",
        type: "inbound-rtp",
        kind: "video",
        codecId: codecMime ? "codec-1" : undefined,
        active: true,
        ...rtp,
    });
    return map;
}

function withBrowserGlobals(fn, { decodingInfo } = {}) {
    const previousReceiver = globalThis.RTCRtpReceiver;
    const previousNavigator = globalThis.navigator;
    globalThis.RTCRtpReceiver = { getCapabilities: () => ({ codecs: standardVideoCodecs }) };
    Object.defineProperty(globalThis, "navigator", {
        configurable: true,
        value: {
            mediaCapabilities: {
                decodingInfo: decodingInfo ?? (async () => ({ supported: true, smooth: true, powerEfficient: true })),
            },
        },
    });
    return Promise.resolve().then(fn).finally(() => {
        globalThis.RTCRtpReceiver = previousReceiver;
        Object.defineProperty(globalThis, "navigator", { configurable: true, value: previousNavigator });
    });
}

test("Level 1 probe uses 8 Mbps 1080p60 profile and avoids AV1 when unsupported, software, or unsmooth", async () => {
    assert.equal(av1DecodeProbeProfile.video.bitrate, 8_000_000);
    assert.equal(av1DecodeProbeProfile.video.width, 1920);
    assert.equal(av1DecodeProbeProfile.video.height, 1080);
    assert.equal(av1DecodeProbeProfile.video.framerate, 60);

    const queries = [];
    const software = await probeHardwareAv1Decode({
        mediaCapabilities: {
            async decodingInfo(config) {
                queries.push(config);
                return { supported: true, smooth: true, powerEfficient: false };
            },
        },
    });
    assert.equal(software.avoidAv1, true);
    assert.equal(software.reason, "software");
    assert.deepEqual(queries, [av1DecodeProbeProfile]);

    const unsupported = await probeHardwareAv1Decode({
        mediaCapabilities: {
            async decodingInfo() {
                return { supported: false, smooth: false, powerEfficient: false };
            },
        },
    });
    assert.equal(unsupported.avoidAv1, true);
    assert.equal(unsupported.reason, "unsupported");

    const unsmooth = await probeHardwareAv1Decode({
        mediaCapabilities: {
            async decodingInfo() {
                return { supported: true, smooth: false, powerEfficient: true };
            },
        },
    });
    assert.equal(unsmooth.avoidAv1, true);
    assert.equal(unsmooth.reason, "unsmooth");
    assert.equal(unsmooth.smooth, false);
});

test("Level 1 probe keeps AV1 when hardware decode is supported or MediaCapabilities is unavailable", async () => {
    const hardware = await probeHardwareAv1Decode({
        mediaCapabilities: {
            async decodingInfo() {
                return { supported: true, smooth: true, powerEfficient: true };
            },
        },
    });
    assert.equal(hardware.avoidAv1, false);
    assert.equal(hardware.reason, "hardware");

    const missing = await probeHardwareAv1Decode({ mediaCapabilities: undefined });
    assert.equal(missing.avoidAv1, false);
    assert.equal(missing.reason, "unavailable");

    const failed = await probeHardwareAv1Decode({
        mediaCapabilities: {
            async decodingInfo() {
                throw new TypeError("webrtc decodingInfo not supported");
            },
        },
    });
    assert.equal(failed.avoidAv1, false);
    assert.equal(failed.reason, "error");
});

test("publicationHasNonAv1VideoCodec and remoteMediaTrackSid inspect LiveKit track metadata accurately", () => {
    assert.equal(publicationHasNonAv1VideoCodec({
        trackInfo: {
            codecs: [
                { mimeType: "video/AV1", mid: "1", cid: "cid-1" },
                { mimeType: "video/h264", mid: "", cid: "" },
            ],
        },
    }), true);

    assert.equal(publicationHasNonAv1VideoCodec({
        trackInfo: {
            codecs: [{ mimeType: "video/AV1", mid: "1", cid: "cid-1" }],
        },
    }), false);

    assert.equal(publicationHasNonAv1VideoCodec({
        trackInfo: { mimeType: "video/AV1" },
    }), false);

    assert.equal(publicationHasNonAv1VideoCodec({
        trackInfo: { mimeType: "video/H264" },
    }), true);

    assert.equal(publicationHasNonAv1VideoCodec({ trackSid: "TR_unknown" }), null);

    const sdp = [
        "v=0",
        "m=video 9 UDP/TLS/RTP/SAVPF 96 98",
        "a=mid:1",
        "a=msid:PA_abc|TR_screen_backup TR_screen_backup",
        "a=rtpmap:96 AV1/90000",
        "a=rtpmap:98 H264/90000",
        "m=video 9 UDP/TLS/RTP/SAVPF 96 98",
        "a=mid:2",
        "a=ssrc:12345 msid:PA_def|TR_screen_av1only TR_screen_av1only",
        "a=rtpmap:96 AV1/90000",
        "a=rtpmap:98 H264/90000",
    ].join("\r\n");

    assert.equal(remoteMediaTrackSid(sdp, "1"), "TR_screen_backup");
    assert.equal(remoteMediaTrackSid(sdp, "2"), "TR_screen_av1only");
    assert.equal(remoteMediaTrackSid(sdp, "99"), undefined);
});

test("filterNonAv1VideoCodecs removes video/AV1 while preserving H.264/VP9/VP8 and RTX pairs", () => {
    const filtered = filterNonAv1VideoCodecs(standardVideoCodecs);
    assert.deepEqual(
        filtered.map(codec => codec.mimeType),
        ["video/H264", "video/VP9", "video/VP8", "video/rtx", "video/red", "video/ulpfec"],
    );

    const av1Only = filterNonAv1VideoCodecs([
        { mimeType: "video/AV1", clockRate: 90000 },
        { mimeType: "video/rtx", clockRate: 90000 },
    ]);
    assert.equal(av1Only, null);
});

test("applySubscriberCodecPreferences filters AV1 when backup exists and keeps AV1 for AV1-only offers or TrackInfo", () => {
    const offerWithBackup = [
        "v=0",
        "m=audio 9 UDP/TLS/RTP/SAVPF 111",
        "a=mid:0",
        "a=rtpmap:111 opus/48000/2",
        "m=video 9 UDP/TLS/RTP/SAVPF 96 97 98 99",
        "a=mid:1",
        "a=msid:PA_1|TR_has_backup TR_has_backup",
        "a=rtpmap:96 AV1/90000",
        "a=rtpmap:97 rtx/90000",
        "a=rtpmap:98 H264/90000",
        "a=rtpmap:99 rtx/90000",
        "m=video 9 UDP/TLS/RTP/SAVPF 100 101",
        "a=mid:2",
        "a=rtpmap:100 AV1/90000",
        "a=rtpmap:101 rtx/90000",
        "m=video 9 UDP/TLS/RTP/SAVPF 96 97 98 99",
        "a=mid:3",
        "a=msid:PA_2|TR_av1_only TR_av1_only",
        "a=rtpmap:96 AV1/90000",
        "a=rtpmap:97 rtx/90000",
        "a=rtpmap:98 H264/90000",
        "a=rtpmap:99 rtx/90000",
    ].join("\r\n");

    assert.equal(remoteMediaHasNonAv1Video(offerWithBackup, "1"), true);
    assert.equal(remoteMediaHasNonAv1Video(offerWithBackup, "2"), false);
    assert.equal(remoteMediaHasNonAv1Video(offerWithBackup, "3"), true);

    const publications = new Map([
        ["TR_has_backup", { trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] } }],
        ["TR_av1_only", { trackInfo: { codecs: [{ mimeType: "video/AV1" }] } }],
    ]);

    const calls = { audio: [], backupVideo: [], av1OnlySdp: [], av1OnlyTrackInfo: [] };
    const subscriber = {
        getRemoteDescription: () => ({ type: "offer", sdp: offerWithBackup }),
        getTransceivers: () => [
            {
                mid: "0",
                direction: "recvonly",
                receiver: { track: { kind: "audio" } },
                setCodecPreferences(codecs) { calls.audio.push(codecs); },
            },
            {
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video" } },
                setCodecPreferences(codecs) { calls.backupVideo.push(codecs); },
            },
            {
                mid: "2",
                direction: "recvonly",
                receiver: { track: { kind: "video" } },
                setCodecPreferences(codecs) { calls.av1OnlySdp.push(codecs); },
            },
            {
                mid: "3",
                direction: "recvonly",
                receiver: { track: { kind: "video" } },
                setCodecPreferences(codecs) { calls.av1OnlyTrackInfo.push(codecs); },
            },
        ],
    };

    const modified = applySubscriberCodecPreferences(subscriber, {
        avoidAv1: true,
        capabilities: standardVideoCodecs,
        getPublicationByTrackSid: sid => publications.get(sid),
    });
    assert.equal(modified.length, 1);
    assert.equal(modified[0].mid, "1");
    assert.equal(calls.audio.length, 0);
    assert.deepEqual(
        calls.backupVideo[0].map(codec => codec.mimeType),
        ["video/H264", "video/VP9", "video/VP8", "video/rtx", "video/red", "video/ulpfec"],
    );
    assert.deepEqual(calls.av1OnlySdp, [[]]);
    assert.deepEqual(calls.av1OnlyTrackInfo, [[]]);

    clearSubscriberCodecPreferences(subscriber);
    assert.deepEqual(calls.backupVideo.at(-1), []);
});

test("Level 2 detector triggers only after sustained AV1 degradation and ignores static or H.264 streams", () => {
    const detector = createAv1DegradationDetector({ requiredIntervals: 3 });

    // Non-AV1 stream with slow decode never triggers.
    assert.equal(detector.sample("h264", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 2.0,
    }, "video/H264")).shouldFallback, false);
    assert.equal(detector.sample("h264", statsReport({
        timestamp: 3000, bytesReceived: 50000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 5.0,
    }, "video/H264")).shouldFallback, false);

    // Static low-FPS AV1 screen share (2 fps, fast decode, 0 drops) never triggers.
    assert.equal(detector.sample("static", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 10, framesDecoded: 10, framesDropped: 0, totalDecodeTime: 0.05,
    })).shouldFallback, false);
    for (let step = 1; step <= 4; step++) {
        const verdict = detector.sample("static", statsReport({
            timestamp: 1000 + step * 2000,
            bytesReceived: 1000 + step * 10000,
            framesReceived: 10 + step * 4,
            framesDecoded: 10 + step * 4,
            framesDropped: 0,
            totalDecodeTime: 0.05 + step * 0.02,
        }), { totalVideoFrames: 10 + step * 4, droppedVideoFrames: step });
        assert.equal(verdict.degraded, false);
        assert.equal(verdict.shouldFallback, false);
    }

    // AV1 stream with 1 spike then recovery resets streak, then 3 consecutive slow-decode intervals trigger.
    detector.sample("av1", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, framesDropped: 0, totalDecodeTime: 0.5,
    }));
    // Interval 1: slow decode (~30 ms/frame at 30 fps) -> streak 1
    let verdict = detector.sample("av1", statsReport({
        timestamp: 3000, bytesReceived: 100000, framesReceived: 120, framesDecoded: 120, framesDropped: 0, totalDecodeTime: 2.3,
    }));
    assert.equal(verdict.degraded, true);
    assert.equal(verdict.streak, 1);
    assert.equal(verdict.shouldFallback, false);
    // Interval 2: healthy (~6 ms/frame) -> streak resets to 0
    verdict = detector.sample("av1", statsReport({
        timestamp: 5000, bytesReceived: 200000, framesReceived: 180, framesDecoded: 180, framesDropped: 0, totalDecodeTime: 2.66,
    }));
    assert.equal(verdict.degraded, false);
    assert.equal(verdict.streak, 0);
    // Intervals 3, 4, 5: sustained slow decode (~30 ms/frame) -> triggers on interval 5 (streak 3)
    for (let i = 1; i <= 3; i++) {
        verdict = detector.sample("av1", statsReport({
            timestamp: 5000 + i * 2000,
            bytesReceived: 200000 + i * 100000,
            framesReceived: 180 + i * 60,
            framesDecoded: 180 + i * 60,
            framesDropped: 0,
            totalDecodeTime: 2.66 + i * 1.8,
        }));
        assert.equal(verdict.degraded, true);
        assert.equal(verdict.streak, i);
        assert.equal(verdict.shouldFallback, i === 3);
    }
    assert.ok(verdict.reasons.includes("high-decode-time"));
});

test("Level 2 detector catches inbound-rtp drops, playback quality drops (>=25%), and software dav1d freezes", () => {
    const detector = createAv1DegradationDetector({ requiredIntervals: 2 });

    // High inbound-rtp frame drops (25% dropped)
    detector.sample("drops", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 100, framesDecoded: 100, framesDropped: 0, totalDecodeTime: 0.4,
    }));
    let verdict = detector.sample("drops", statsReport({
        timestamp: 3000, bytesReceived: 100000, framesReceived: 160, framesDecoded: 145, framesDropped: 15, totalDecodeTime: 0.6,
    }));
    assert.equal(verdict.degraded, true);
    assert.ok(verdict.reasons.includes("high-frame-drops"));
    assert.equal(verdict.shouldFallback, false);
    verdict = detector.sample("drops", statsReport({
        timestamp: 5000, bytesReceived: 200000, framesReceived: 220, framesDecoded: 190, framesDropped: 30, totalDecodeTime: 0.8,
    }));
    assert.equal(verdict.shouldFallback, true);

    // High <video>.getVideoPlaybackQuality() drops (>= 25% over consecutive intervals) with clean inbound-rtp
    detector.sample("pbq", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 100, framesDecoded: 100, framesDropped: 0, totalDecodeTime: 0.5,
    }), { totalVideoFrames: 100, droppedVideoFrames: 0 });
    verdict = detector.sample("pbq", statsReport({
        timestamp: 3000, bytesReceived: 100000, framesReceived: 200, framesDecoded: 200, framesDropped: 0, totalDecodeTime: 1.0,
    }), { totalVideoFrames: 200, droppedVideoFrames: 30 });
    assert.equal(verdict.degraded, true);
    assert.ok(verdict.reasons.includes("high-playback-drops"));
    assert.equal(verdict.playbackDropRatio, 0.3);
    assert.equal(verdict.shouldFallback, false);
    verdict = detector.sample("pbq", statsReport({
        timestamp: 5000, bytesReceived: 200000, framesReceived: 300, framesDecoded: 300, framesDropped: 0, totalDecodeTime: 1.5,
    }), { totalVideoFrames: 300, droppedVideoFrames: 60 });
    assert.equal(verdict.shouldFallback, true);
    assert.ok(verdict.reasons.includes("high-playback-drops"));

    // Software decoder + growing freezeCount
    detector.sample("freeze", statsReport({
        timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, freezeCount: 0,
        decoderImplementation: "dav1d", powerEfficientDecoder: false, totalDecodeTime: 0.5,
    }));
    verdict = detector.sample("freeze", statsReport({
        timestamp: 3000, bytesReceived: 90000, framesReceived: 110, framesDecoded: 105, freezeCount: 1,
        decoderImplementation: "dav1d", powerEfficientDecoder: false, totalDecodeTime: 0.9,
    }));
    assert.equal(verdict.degraded, true);
    assert.ok(verdict.reasons.includes("software-freeze"));
    verdict = detector.sample("freeze", statsReport({
        timestamp: 5000, bytesReceived: 180000, framesReceived: 160, framesDecoded: 150, freezeCount: 2,
        decoderImplementation: "dav1d", powerEfficientDecoder: false, totalDecodeTime: 1.3,
    }));
    assert.equal(verdict.shouldFallback, true);
});

test("createAv1Fallback uses engine.reconnect() to bypass Pion codec latch and verifies H.264 decode via watchdog", async () => {
    await withBrowserGlobals(async () => {
        const appliedNewPc = [];
        let reconnectCalls = 0;
        let warnings = 0;
        const infos = [];

        const engine = new EventEmitter();
        const oldSubscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        const newSubscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences(codecs) { appliedNewPc.push(codecs.map(c => c.mimeType)); },
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber: oldSubscriber };
        engine.reconnect = () => {
            reconnectCalls++;
            engine.pcManager = { subscriber: newSubscriber };
            engine.emit("transportsCreated", null, newSubscriber);
        };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
            setSubscribed() { throw new Error("should use engine.reconnect() instead of setSubscribed()"); },
        };

        const pbqSamples = [
            { totalVideoFrames: 100, droppedVideoFrames: 0 },
            { totalVideoFrames: 200, droppedVideoFrames: 30 },
            { totalVideoFrames: 300, droppedVideoFrames: 60 },
        ];
        let pbqIndex = 0;
        const rtpSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 100, framesDecoded: 100, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 200, framesDecoded: 200, totalDecodeTime: 1.0 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 300, framesDecoded: 300, totalDecodeTime: 1.5 }),
        ];
        let rtpIndex = 0;
        let activeStats = () => rtpSamples[Math.min(rtpIndex++, rtpSamples.length - 1)];

        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            element: { getVideoPlaybackQuality: () => pbqSamples[Math.min(pbqIndex++, pbqSamples.length - 1)] },
            track: {
                kind: "video",
                async getRTCStatsReport() { return activeStats(); },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, watchdogPollMs: 10, watchdogWindowMs: 80, watchdogReconnectTimeoutMs: 500 },
            logger: { info(msg, detail) { infos.push({ msg, detail }); }, warn() { warnings++; } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();

        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);
        assert.equal(warnings, 1);

        // Fresh subscriber PC strips AV1 on its initial answer.
        await newSubscriber.createAndSetAnswer();
        assert.equal(appliedNewPc.length, 1);
        assert.ok(!appliedNewPc[0].includes("video/AV1"));
        assert.ok(appliedNewPc[0].includes("video/H264"));

        // Resubscribed track decodes H.264 frames -> watchdog verifies and does NOT roll back.
        let decoded = 0;
        activeStats = () => {
            decoded += 15;
            return statsReport({ timestamp: 7000 + decoded * 10, bytesReceived: 50000 + decoded * 1000, framesDecoded: decoded }, "video/H264");
        };
        fallback.onVideoTrackSubscribed(room);
        await fallback.pollWatchdog();
        await new Promise(resolve => setTimeout(resolve, 110));
        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);
        assert.ok(infos.some(item => item.msg.includes("AV1 fallback verified")));

        fallback.stop(room);
    });
});

test("createAv1Fallback never strips AV1 or reconnects when trackInfo.codecs is AV1-only", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        let subChanges = 0;
        const infos = [];
        const applied = [];

        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_av1_only TR_av1_only\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_av1_only" } },
                setCodecPreferences(codecs) { applied.push(codecs.map(c => c.mimeType)); },
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_av1_only",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1", mid: "1", cid: "cid-av1" }] },
            setSubscribed() { subChanges++; },
        };
        const samples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
            statsReport({ timestamp: 7000, bytesReceived: 270000, framesReceived: 240, framesDecoded: 240, totalDecodeTime: 5.9 }),
        ];
        let sampleIndex = 0;
        const entry = {
            local: false,
            participant: { identity: "peer-av1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return samples[Math.min(sampleIndex++, samples.length - 1)]; },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-av1", {
                identity: "peer-av1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-av1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2 },
            logger: { info(msg, detail) { infos.push({ msg, detail }); }, warn() {} },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();

        assert.equal(fallback.avoidAv1, false);
        assert.equal(reconnectCalls, 0);
        assert.equal(subChanges, 0);
        assert.equal(infos.filter(i => i.msg.includes("no non-AV1 backup codec")).length, 1);

        // Even under Level-1 preventive avoidAv1, an AV1-only track in the room clears preferences instead of stripping AV1.
        await withBrowserGlobals(async () => {
            const fallbackL1 = createAv1Fallback(session, {
                streams,
                logger: { info() {}, warn() {} },
            });
            fallbackL1.prepareRoom(room);
            await subscriber.createAndSetAnswer();
            assert.equal(fallbackL1.avoidAv1, true);
            assert.deepEqual(applied.at(-1), []);
            fallbackL1.stop(room);
        }, { decodingInfo: async () => ({ supported: true, smooth: false, powerEfficient: false }) });

        fallback.stop(room);
    });
});

test("Post-fallback watchdog rolls back immediately when bytesReceived > 0 and framesDecoded === 0", async () => {
    await withBrowserGlobals(async () => {
        const applied = [];
        let reconnectCalls = 0;
        const warnings = [];

        const engine = new EventEmitter();
        const makeSubscriber = () => ({
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences(codecs) { applied.push(codecs.map(c => c.mimeType)); },
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        });
        engine.pcManager = { subscriber: makeSubscriber() };
        engine.reconnect = () => {
            reconnectCalls++;
            const nextSub = makeSubscriber();
            engine.pcManager = { subscriber: nextSub };
            engine.emit("transportsCreated", null, nextSub);
        };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
            setSubscribed() {},
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        let statsFn = () => degradedSamples[Math.min(idx++, degradedSamples.length - 1)];

        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return statsFn(); },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, watchdogPollMs: 15, watchdogWindowMs: 40, watchdogReconnectTimeoutMs: 500 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        // Fresh subscriber PC applies non-AV1 codec preferences on its answer.
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Simulate black-screen bug: bytes arriving, 0 decoded frames, empty codec.
        statsFn = () => statsReport({ timestamp: 8000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
        fallback.onVideoTrackSubscribed(room);
        await new Promise(resolve => setTimeout(resolve, 90));

        assert.equal(fallback.avoidAv1, false);
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 2);
        assert.ok(warnings.some(w => w.detail?.reason === "bytes-without-decoded-frames"));
        assert.deepEqual(applied.at(-1), []);

        // New answer after rollback does NOT strip AV1.
        const beforeCount = applied.length;
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(applied.length, beforeCount);

        // Further degraded stats never re-trigger fallback (no flapping).
        idx = 0;
        statsFn = () => degradedSamples[Math.min(idx++, degradedSamples.length - 1)];
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, false);
        assert.equal(reconnectCalls, 2);

        fallback.stop(room);
    });
});

test("SE_CODEC_UNSUPPORTED subscriptionError triggers immediate rollback and reconnect", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map();
        const streams = { tracks: new Map() };
        const session = { room, manualSubscriptions: true, watching: new Set(), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        assert.equal(fallback.avoidAv1, true);
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        const latePub = {
            trackSid: "TR_av1_late",
            source: "screen_share",
            kind: "video",
            isMuted: false,
            isEnabled: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }] },
        };
        room.remoteParticipants.set("bob", { identity: "bob", trackPublications: new Map([["TR_av1_late", latePub]]) });
        engine.emit("subscriptionError", { trackSid: "TR_av1_late", err: 1 });
        assert.equal(fallback.avoidAv1, false);
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);
        assert.ok(warnings.some(w => w.detail?.reason === "codec-unsupported"));

        // Duplicate error does not reconnect a second time.
        room.emit("trackSubscriptionFailed", "TR_av1_late", { identity: "peer-2" }, "SE_CODEC_UNSUPPORTED");
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("createAv1Fallback triggers dynamic fallback once without flapping and rolls back rejected codec preferences", async () => {
    await withBrowserGlobals(async () => {
        const applied = [];
        const subscriptionChanges = [];
        let reconciled = 0;
        let warnings = 0;
        let answerCalls = 0;
        let failFirstFilteredAnswer = true;

        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video" } },
                setCodecPreferences(codecs) { applied.push(codecs.map(c => c.mimeType)); },
            }],
            async createAndSetAnswer() {
                answerCalls++;
                if (failFirstFilteredAnswer && applied.length && applied.at(-1).length > 0) {
                    failFirstFilteredAnswer = false;
                    throw new Error("rejected filtered answer");
                }
                return { type: "answer", sdp: "v=0" };
            },
        };
        engine.pcManager = { subscriber };

        const room = { state: "connected", engine };
        const samples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let sampleIndex = 0;
        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            setSubscribed(value) { subscriptionChanges.push(value); },
        };
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return samples[Math.min(sampleIndex++, samples.length - 1)]; },
            },
        };
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = {
            room,
            manualSubscriptions: true,
            reconcileSubscriptions() { reconciled++; },
        };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, resubscribeDelayMs: 10 },
            logger: { info() {}, warn() { warnings++; } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, false);
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, false);
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(warnings, 1);
        assert.deepEqual(subscriptionChanges, [false]);
        assert.equal(applied.length, 1);
        assert.ok(!applied[0].includes("video/AV1"));
        assert.ok(applied[0].includes("video/H264"));
        assert.ok(applied[0].includes("video/rtx"));

        // Polling again after switching does nothing (no flapping, no duplicate logs).
        await fallback.pollVideoStats();
        assert.equal(warnings, 1);
        assert.deepEqual(subscriptionChanges, [false]);

        // Wait for resubscribe reconcile timer.
        await new Promise(resolve => setTimeout(resolve, 25));
        assert.equal(reconciled, 1);

        // If createAndSetAnswer rejects filtered codecs, it gracefully clears preferences and retries once.
        const answer = await subscriber.createAndSetAnswer();
        assert.equal(answer.type, "answer");
        assert.equal(answerCalls, 2);
        assert.deepEqual(applied.at(-1), []);

        fallback.stop(room);
    });
});

test("MEDIUM-3: stale in-flight watchdog poll does not delete a replacement watch for the same trackSid", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };

        let resolveOldStats;
        const oldEntry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                getRTCStatsReport() {
                    return new Promise(resolve => { resolveOldStats = resolve; });
                },
            },
        };
        const replacementEntry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 9000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };

        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, oldEntry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 40, statsTimeoutMs: 500 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        fallback.onVideoTrackSubscribed(room);

        // Start a watchdog poll on oldEntry; while it is in flight, unsubscribe and resubscribe with replacementEntry.
        const stalePoll = fallback.pollWatchdog();
        assert.equal(typeof resolveOldStats, "function");

        streams.tracks.delete(publication.trackSid);
        fallback.onVideoTrackUnsubscribed(room, publication.trackSid);
        streams.tracks.set(publication.trackSid, replacementEntry);
        fallback.onVideoTrackSubscribed(room);

        // Resolve the stale poll from oldEntry; it must NOT delete replacementEntry's watch.
        resolveOldStats(statsReport({ timestamp: 8000, bytesReceived: 10000, framesDecoded: 20 }, "video/H264"));
        await stalePoll;

        // Wait past watchdogWindowMs: replacementEntry's watch must still run and trigger rollback.
        await new Promise(resolve => setTimeout(resolve, 90));
        assert.equal(fallback.rolledBack, true);
        assert.equal(fallback.avoidAv1, false);
        assert.equal(reconnectCalls, 1);
        assert.ok(warnings.some(w => w.detail?.reason === "bytes-without-decoded-frames"));

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("MEDIUM-4: onReconnected resets baselines and restarts degradation monitor and watchdog after signal-only resume", async () => {
    // Part A: degradation monitor restarts after signal-only reconnect and resets stale pre-reconnect streak.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const samples = [
            // Pre-reconnect: baseline + 1 degraded interval (streak 1 of 2).
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            // Post-reconnect: fresh baseline + 2 degraded intervals required because detector was reset.
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 2.8 }),
            statsReport({ timestamp: 7000, bytesReceived: 270000, framesReceived: 240, framesDecoded: 240, totalDecodeTime: 4.6 }),
            statsReport({ timestamp: 9000, bytesReceived: 360000, framesReceived: 300, framesDecoded: 300, totalDecodeTime: 6.4 }),
        ];
        let sampleIdx = 0;
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return samples[Math.min(sampleIdx++, samples.length - 1)];
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 20, requiredIntervals: 2 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        // Consume pre-reconnect baseline + 1 degraded interval.
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, false);

        // Signal drop stops the monitor timer when pollVideoStats observes state !== "connected".
        room.state = "reconnecting";
        await fallback.pollVideoStats();

        // Signal-only resume restores connected state without re-emitting TrackSubscribed.
        room.state = "connected";
        fallback.onReconnected(room);

        // First two post-reconnect polls establish baseline + streak 1 (proving detector.reset() cleared prior streak).
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, false);

        // Without manual polling, the restarted interval timer finishes streak 2 and triggers fallback.
        await new Promise(resolve => setTimeout(resolve, 60));
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    });

    // Part B: watchdog poller restarts after signal-only reconnect and refreshes stall deadline.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 9000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 45 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        fallback.onVideoTrackSubscribed(room);

        // Signal drop stops watchdogPollTimer while keeping the watched entry.
        room.state = "reconnecting";
        await fallback.pollWatchdog();
        await new Promise(resolve => setTimeout(resolve, 65));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Signal-only resume restarts watchdog polling without re-emitting TrackSubscribed.
        room.state = "connected";
        fallback.onReconnected(room);
        await new Promise(resolve => setTimeout(resolve, 90));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("MEDIUM-5: resubscribe-timeout starts only after onReconnected and requires connected state", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        const makeSubscriber = () => ({
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        });
        engine.pcManager = { subscriber: makeSubscriber() };
        engine.reconnect = () => {
            reconnectCalls++;
            room.state = "reconnecting";
            streams.tracks.delete(publication.trackSid);
        };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return degradedSamples[Math.min(idx++, degradedSamples.length - 1)]; },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, watchdogReconnectTimeoutMs: 50 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);
        assert.equal(room.state, "reconnecting");

        // Wait longer than watchdogReconnectTimeoutMs while still reconnecting: must NOT roll back prematurely.
        await new Promise(resolve => setTimeout(resolve, 100));
        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        // Complete reconnect, negotiate filtered answer, then drop connection before the 50ms deadline elapses.
        const nextSub = makeSubscriber();
        engine.pcManager = { subscriber: nextSub };
        engine.emit("transportsCreated", null, nextSub);
        room.state = "connected";
        fallback.onReconnected(room);
        await nextSub.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        room.state = "reconnecting";
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        // Reconnect again and stay connected without resubscribing TR_screen_1: now timeout fires cleanly.
        room.state = "connected";
        fallback.onReconnected(room);
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, true);
        assert.equal(fallback.avoidAv1, false);
        assert.equal(reconnectCalls, 2);
        assert.ok(warnings.some(w => w.detail?.reason === "resubscribe-timeout"));

        fallback.stop(room);
    });

    // Mock engine without reconnect() starts resubscribe-timeout right after scheduling resubscribe.
    await withBrowserGlobals(async () => {
        const warnings = [];
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
            setSubscribed(value) {
                if (!value) streams.tracks.delete(publication.trackSid);
            },
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return degradedSamples[Math.min(idx++, degradedSamples.length - 1)]; },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, resubscribeDelayMs: 10, watchdogReconnectTimeoutMs: 45 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        await new Promise(resolve => setTimeout(resolve, 75));
        assert.equal(fallback.rolledBack, true);
        assert.ok(warnings.some(w => w.detail?.reason === "resubscribe-timeout"));

        fallback.stop(room);
    });
});

test("MEDIUM-6: watchdog and SE_CODEC_UNSUPPORTED ignore unfiltered subscribers, non-AV1 tracks, and paused video", async () => {
    // Part A: when AV1-only room clears preferences (subscriberCodecFilterApplied === false), neither watchdog nor SE_CODEC_UNSUPPORTED rolls back.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_av1_only TR_av1_only\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_av1_only" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const av1OnlyPub = {
            trackSid: "TR_av1_only",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }] },
        };
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication: av1OnlyPub,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 8000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[av1OnlyPub.trackSid, av1OnlyPub]]),
                getTrackPublicationBySid: sid => sid === av1OnlyPub.trackSid ? av1OnlyPub : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[av1OnlyPub.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 35 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        fallback.onVideoTrackSubscribed(room);
        await new Promise(resolve => setTimeout(resolve, 75));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        engine.emit("subscriptionError", { trackSid: "TR_av1_only", err: 1 });
        room.emit("trackSubscriptionFailed", "TR_av1_only", { identity: "peer-1" }, "SE_CODEC_UNSUPPORTED");
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

    // Part B: filtered subscriber ignores SE_CODEC_UNSUPPORTED for non-AV1 tracks, but rolls back for AV1 tracks.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_filtered TR_filtered\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_filtered" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const nonAv1Pub = {
            trackSid: "TR_h265_only",
            source: "camera",
            kind: "video",
            trackInfo: { codecs: [{ mimeType: "video/H265" }] },
        };
        const av1LatePub = {
            trackSid: "TR_av1_late",
            source: "screen_share",
            kind: "video",
            trackInfo: { codecs: [{ mimeType: "video/AV1" }] },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-2", {
                identity: "peer-2",
                trackPublications: new Map([
                    [nonAv1Pub.trackSid, nonAv1Pub],
                    [av1LatePub.trackSid, av1LatePub],
                ]),
                getTrackPublicationBySid: sid => (sid === nonAv1Pub.trackSid ? nonAv1Pub : sid === av1LatePub.trackSid ? av1LatePub : undefined),
            }],
        ]);
        const streams = { tracks: new Map() };
        const session = { room, manualSubscriptions: true, watching: new Set(), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, { streams, logger: { info() {}, warn() {} } });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        engine.emit("subscriptionError", { trackSid: "TR_h265_only", err: 1 });
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        engine.emit("subscriptionError", { trackSid: "TR_av1_late", err: 1 });
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

    // Part C: muted, viewport-disabled, or undesired video with prior bytesReceived never triggers rollback.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            isMuted: false,
            isEnabled: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        let bytesReceived = 500_000;
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 8000, bytesReceived, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 45 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        fallback.onVideoTrackSubscribed(room);

        // First poll observes bytesReceived > 0 while active.
        await fallback.pollWatchdog();

        // Viewport-disabled: watch.sawBytes must NOT bypass !activeUnmuted.
        publication.isEnabled = false;
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Muted publisher: still must NOT roll back.
        publication.isEnabled = true;
        publication.isMuted = true;
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Not desired: still must NOT roll back.
        publication.isMuted = false;
        publication.isDesired = false;
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Re-enable track: stall timer starts fresh (not instant expiry), and fresh bytes with 0 decoded frames trigger rollback after window.
        publication.isDesired = true;
        await fallback.pollWatchdog();
        assert.equal(fallback.rolledBack, false);

        bytesReceived = 650_000;
        await new Promise(resolve => setTimeout(resolve, 80));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("MEDIUM-7: hung getRTCStatsReport does not block subsequent rooms or stall same-room polling", async () => {
    // Part A: hung pollVideoStats and pollWatchdog in room1 do not block room2 after stop + prepareRoom.
    await withBrowserGlobals(async () => {
        let resolveHungVideo;
        let resolveHungWatchdog;
        const engine1 = new EventEmitter();
        engine1.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_1 TR_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_1" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        const room1 = new EventEmitter();
        room1.state = "connected";
        room1.engine = engine1;
        const pub1 = {
            trackSid: "TR_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const hungEntry1 = {
            local: false,
            participant: { identity: "peer-1" },
            publication: pub1,
            track: {
                kind: "video",
                getRTCStatsReport() {
                    return new Promise(resolve => { resolveHungVideo = resolve; });
                },
            },
        };

        let room2Reconnects = 0;
        const engine2 = new EventEmitter();
        engine2.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_2|TR_2 TR_2\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_2" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine2.reconnect = () => { room2Reconnects++; };
        const room2 = new EventEmitter();
        room2.state = "connected";
        room2.engine = engine2;
        const pub2 = {
            trackSid: "TR_2",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const room2Samples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let room2Idx = 0;
        const entry2 = {
            local: false,
            participant: { identity: "peer-2" },
            publication: pub2,
            track: {
                kind: "video",
                async getRTCStatsReport() { return room2Samples[Math.min(room2Idx++, room2Samples.length - 1)]; },
            },
        };

        const streams = { tracks: new Map([[pub1.trackSid, hungEntry1]]) };
        const session = { room: room1, manualSubscriptions: true, watching: new Set(["peer-1", "peer-2"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, statsTimeoutMs: 5000 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room1);
        const hungPoll = fallback.pollVideoStats();
        assert.equal(typeof resolveHungVideo, "function");

        // Tear down room1 while its stats call is still hung, then join room2 immediately.
        fallback.stop(room1);
        session.room = room2;
        streams.tracks.clear();
        streams.tracks.set(pub2.trackSid, entry2);
        fallback.prepareRoom(room2);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(room2Reconnects, 1);

        // Now test watchdog cross-room isolation: hang watchdog in room2, then switch to room3.
        await engine2.pcManager.subscriber.createAndSetAnswer();
        const hungWatchEntry = {
            ...entry2,
            track: {
                kind: "video",
                getRTCStatsReport() {
                    return new Promise(resolve => { resolveHungWatchdog = resolve; });
                },
            },
        };
        streams.tracks.set(pub2.trackSid, hungWatchEntry);
        fallback.onVideoTrackSubscribed(room2);
        const hungWatchdogPoll = fallback.pollWatchdog();
        assert.equal(typeof resolveHungWatchdog, "function");

        // Stop room2 while watchdog poll is hung, then join room3 and verify room3's watchdog still polls immediately.
        fallback.stop(room2);
        let room3StatsCalls = 0;
        const engine3 = new EventEmitter();
        engine3.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_3|TR_3 TR_3\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_3" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        const room3 = new EventEmitter();
        room3.state = "connected";
        room3.engine = engine3;
        const pub3 = {
            trackSid: "TR_3",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const entry3 = {
            local: false,
            participant: { identity: "peer-3" },
            publication: pub3,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    room3StatsCalls++;
                    return statsReport({ timestamp: 9000, bytesReceived: 50000, framesDecoded: 30 }, "video/H264");
                },
            },
        };
        session.room = room3;
        streams.tracks.clear();
        streams.tracks.set(pub3.trackSid, entry3);
        await withBrowserGlobals(async () => {
            fallback.prepareRoom(room3);
            await new Promise(resolve => setTimeout(resolve, 10));
            await engine3.pcManager.subscriber.createAndSetAnswer();
            fallback.onVideoTrackSubscribed(room3);
            await fallback.pollWatchdog();
            assert.equal(room3StatsCalls, 1);
            fallback.stop(room3);
        }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

        // Late resolution of room1/room2 hung promises must settle cleanly without throwing.
        resolveHungVideo(undefined);
        resolveHungWatchdog(undefined);
        await Promise.all([hungPoll, hungWatchdogPoll]);
    });

    // Part B: within the same room, one hung track times out via statsTimeoutMs while other tracks continue polling.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_good TR_good\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_good" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        const hungPub = {
            trackSid: "TR_hung",
            source: "camera",
            kind: "video",
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const goodPub = {
            trackSid: "TR_good",
            source: "screen_share",
            kind: "video",
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const samples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        const hungEntry = {
            local: false,
            participant: { identity: "peer-hung" },
            publication: hungPub,
            track: {
                kind: "video",
                getRTCStatsReport() { return new Promise(() => {}); },
            },
        };
        const goodEntry = {
            local: false,
            participant: { identity: "peer-good" },
            publication: goodPub,
            track: {
                kind: "video",
                async getRTCStatsReport() { return samples[Math.min(idx++, samples.length - 1)]; },
            },
        };

        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        const streams = { tracks: new Map([[hungPub.trackSid, hungEntry], [goodPub.trackSid, goodEntry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-good"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, statsTimeoutMs: 25 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    });
});

test("Phase-2 MEDIUM-2: TrackSubscribed before createAndSetAnswer completion is reconciled into watchdog", async () => {
    // Part A: TrackSubscribed arrives before the initial filtered answer completes.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_early TR_early\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_early" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_early",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 8000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 40 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        assert.equal(fallback.avoidAv1, true);
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        // LiveKit emits TrackSubscribed while applying remote offer BEFORE createAndSetAnswer completes.
        fallback.onVideoTrackSubscribed(room);
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        // Completing createAndSetAnswer must reconcile streams.tracks without needing another TrackSubscribed.
        await subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        await new Promise(resolve => setTimeout(resolve, 90));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);
        assert.ok(warnings.some(w => w.detail?.reason === "bytes-without-decoded-frames"));

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

    // Part B: Second track subscribed before renegotiated answer completes is also reconciled.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        let offerHasSecondTrack = false;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: offerHasSecondTrack
                    ? [
                        "v=0",
                        "m=video 9 UDP/TLS/RTP/SAVPF 96 98",
                        "a=mid:1",
                        "a=msid:PA_1|TR_first TR_first",
                        "a=rtpmap:96 AV1/90000",
                        "a=rtpmap:98 H264/90000",
                        "m=video 9 UDP/TLS/RTP/SAVPF 96 98",
                        "a=mid:2",
                        "a=msid:PA_2|TR_second TR_second",
                        "a=rtpmap:96 AV1/90000",
                        "a=rtpmap:98 H264/90000",
                    ].join("\r\n")
                    : "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_first TR_first\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => offerHasSecondTrack
                ? [
                    { mid: "1", direction: "recvonly", receiver: { track: { kind: "video", id: "TR_first" } }, setCodecPreferences() {} },
                    { mid: "2", direction: "recvonly", receiver: { track: { kind: "video", id: "TR_second" } }, setCodecPreferences() {} },
                ]
                : [
                    { mid: "1", direction: "recvonly", receiver: { track: { kind: "video", id: "TR_first" } }, setCodecPreferences() {} },
                ],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const pub1 = {
            trackSid: "TR_first",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const pub2 = {
            trackSid: "TR_second",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const entry1 = {
            local: false,
            participant: { identity: "peer-1" },
            publication: pub1,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 8000, bytesReceived: 50_000, framesDecoded: 30 }, "video/H264");
                },
            },
        };
        const entry2 = {
            local: false,
            participant: { identity: "peer-2" },
            publication: pub2,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 9000, bytesReceived: 400_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[pub1.trackSid, pub1]]),
                getTrackPublicationBySid: sid => sid === pub1.trackSid ? pub1 : undefined,
            }],
            ["peer-2", {
                identity: "peer-2",
                trackPublications: new Map([[pub2.trackSid, pub2]]),
                getTrackPublicationBySid: sid => sid === pub2.trackSid ? pub2 : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[pub1.trackSid, entry1]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1", "peer-2"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 40 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        await fallback.pollWatchdog();
        assert.equal(fallback.rolledBack, false);

        // Second track subscribes before its renegotiated answer completes.
        streams.tracks.set(pub2.trackSid, entry2);
        fallback.onVideoTrackSubscribed(room);
        offerHasSecondTrack = true;
        await subscriber.createAndSetAnswer();

        await new Promise(resolve => setTimeout(resolve, 90));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);
        assert.ok(warnings.some(w => w.detail?.trackSid === "TR_second"));

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("Phase-2 MEDIUM-3: retired subscriber delayed answer cannot reclaim ownership or clear newer subscriber filter state", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        let resolveOldAnswer;
        let rejectOldAnswer;
        const engine = new EventEmitter();
        const sub1 = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_1 TR_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_1" } },
                setCodecPreferences() {},
            }],
            createAndSetAnswer() {
                return new Promise((resolve, reject) => {
                    resolveOldAnswer = resolve;
                    rejectOldAnswer = reject;
                });
            },
        };
        const sub2 = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_2|TR_2 TR_2\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_2" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber: sub1 };
        engine.reconnect = () => { reconnectCalls++; };

        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map();
        const streams = { tracks: new Map() };
        const session = { room, manualSubscriptions: true, watching: new Set(), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        assert.equal(fallback.avoidAv1, true);

        // Start sub1 answer, then retire sub1 by creating sub2 before sub1 resolves.
        const delayedSub1Answer = sub1.createAndSetAnswer();
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(typeof resolveOldAnswer, "function");

        engine.pcManager = { subscriber: sub2 };
        engine.emit("transportsCreated", null, sub2);
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        // Delayed resolution from retired sub1 must NOT set subscriberCodecFilterApplied on sub2.
        resolveOldAnswer({ type: "answer", sdp: "v=0" });
        await delayedSub1Answer;
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        // Calling retired sub1 again must also be ignored.
        const secondSub1Call = sub1.createAndSetAnswer();
        resolveOldAnswer({ type: "answer", sdp: "v=0" });
        await secondSub1Call;
        assert.equal(fallback.subscriberCodecFilterApplied, false);

        // Now sub2 answers and commits filter state; a late failure from a retired sub2 must NOT clear sub3's state.
        let failSub2Answer = false;
        let rejectSub2;
        const sub3 = {
            getRemoteDescription: sub2.getRemoteDescription,
            getTransceivers: sub2.getTransceivers,
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        const sub2b = {
            getRemoteDescription: sub2.getRemoteDescription,
            getTransceivers: sub2.getTransceivers,
            createAndSetAnswer() {
                if (!failSub2Answer) return Promise.resolve({ type: "answer", sdp: "v=0" });
                return new Promise((_resolve, reject) => { rejectSub2 = reject; });
            },
        };
        engine.pcManager = { subscriber: sub2b };
        engine.emit("transportsCreated", null, sub2b);
        failSub2Answer = true;
        const failingSub2b = sub2b.createAndSetAnswer();
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(typeof rejectSub2, "function");

        engine.pcManager = { subscriber: sub3 };
        engine.emit("transportsCreated", null, sub3);
        await sub3.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Retired sub2b rejects and retries its own original method; sub3's committed filter must stay intact.
        failSub2Answer = false;
        rejectSub2(new Error("stale rejected answer"));
        await failingSub2b;
        assert.equal(fallback.subscriberCodecFilterApplied, true);
        assert.equal(reconnectCalls, 0);

        // Avoid unused lint warning on rejectOldAnswer.
        assert.equal(typeof rejectOldAnswer, "function");
        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("Phase-2 MEDIUM-4: second transient reconnect resets resubscription deadline fresh from now", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        const makeSubscriber = () => ({
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        });
        engine.pcManager = { subscriber: makeSubscriber() };
        engine.reconnect = () => {
            reconnectCalls++;
            room.state = "reconnecting";
            streams.tracks.delete(publication.trackSid);
        };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() { return degradedSamples[Math.min(idx++, degradedSamples.length - 1)]; },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, watchdogReconnectTimeoutMs: 90 },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        // First reconnect completes and arms the 90ms resubscription deadline.
        const nextSub = makeSubscriber();
        engine.pcManager = { subscriber: nextSub };
        engine.emit("transportsCreated", null, nextSub);
        room.state = "connected";
        fallback.onReconnected(room);
        await nextSub.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Wait 60ms (only ~30ms left on the first deadline), then complete a second transient reconnect.
        await new Promise(resolve => setTimeout(resolve, 60));
        room.state = "reconnecting";
        room.state = "connected";
        fallback.onReconnected(room);

        // Wait 55ms (115ms since first reconnect, past the original 90ms timer, but before the refreshed 90ms deadline).
        await new Promise(resolve => setTimeout(resolve, 55));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        // Wait past the refreshed 90ms deadline: now timeout triggers cleanly.
        await new Promise(resolve => setTimeout(resolve, 60));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 2);
        assert.ok(warnings.some(w => w.detail?.reason === "resubscribe-timeout"));

        fallback.stop(room);
    });
});

test("Phase-2 MEDIUM-5: H.264-only tracks and inactive or undesired publications never trigger rollback", async () => {
    // Unit assertions for publicationHasAv1VideoCodec.
    assert.equal(publicationHasAv1VideoCodec({ trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] } }), true);
    assert.equal(publicationHasAv1VideoCodec({ trackInfo: { codecs: [{ mimeType: "video/AV1" }] } }), true);
    assert.equal(publicationHasAv1VideoCodec({ trackInfo: { codecs: [{ mimeType: "video/H264" }] } }), false);
    assert.equal(publicationHasAv1VideoCodec({ trackInfo: { mimeType: "video/H264" } }), false);
    assert.equal(publicationHasAv1VideoCodec({ trackSid: "TR_unknown" }), null);

    // Part A: H.264-only video track on a filtered transceiver never triggers watchdog rollback.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_h264_only TR_h264_only\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_h264_only" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const h264Pub = {
            trackSid: "TR_h264_only",
            source: "camera",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            isMuted: false,
            isEnabled: true,
            trackInfo: { codecs: [{ mimeType: "video/H264" }] },
        };
        const h264Entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication: h264Pub,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 8000, bytesReceived: 500_000, framesReceived: 0, framesDecoded: 0 }, "");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[h264Pub.trackSid, h264Pub]]),
                getTrackPublicationBySid: sid => sid === h264Pub.trackSid ? h264Pub : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[h264Pub.trackSid, h264Entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 15, watchdogWindowMs: 40 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        fallback.onVideoTrackSubscribed(room);
        await new Promise(resolve => setTimeout(resolve, 85));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

    // Part B: SE_CODEC_UNSUPPORTED ignores muted, viewport-disabled, or undesired publications, and rolls back when active.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_av1 TR_av1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_av1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        engine.pcManager = { subscriber };
        engine.reconnect = () => { reconnectCalls++; };

        const av1Pub = {
            trackSid: "TR_av1",
            source: "screen_share",
            kind: "video",
            isMuted: true,
            isEnabled: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[av1Pub.trackSid, av1Pub]]),
                getTrackPublicationBySid: sid => sid === av1Pub.trackSid ? av1Pub : undefined,
            }],
        ]);
        const streams = { tracks: new Map() };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, { streams, logger: { info() {}, warn() {} } });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Muted -> ignored.
        engine.emit("subscriptionError", { trackSid: "TR_av1", err: 1 });
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Viewport-disabled -> ignored.
        av1Pub.isMuted = false;
        av1Pub.isEnabled = false;
        engine.emit("subscriptionError", { trackSid: "TR_av1", err: 1 });
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Undesired -> ignored.
        av1Pub.isEnabled = true;
        av1Pub.isDesired = false;
        room.emit("trackSubscriptionFailed", "TR_av1", { identity: "peer-1" }, "SE_CODEC_UNSUPPORTED");
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        // Active and desired -> rolls back cleanly.
        av1Pub.isDesired = true;
        engine.emit("subscriptionError", { trackSid: "TR_av1", err: 1 });
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });

    // Part C: missing H.264-only screen share never triggers resubscribe-timeout rollback.
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        const makeSubscriber = () => ({
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_av1_screen TR_av1_screen\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_av1_screen" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        });
        engine.pcManager = { subscriber: makeSubscriber() };
        engine.reconnect = () => {
            reconnectCalls++;
            streams.tracks.delete(h264ScreenPub.trackSid);
            const nextSub = makeSubscriber();
            engine.pcManager = { subscriber: nextSub };
            engine.emit("transportsCreated", null, nextSub);
        };

        const av1ScreenPub = {
            trackSid: "TR_av1_screen",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const h264ScreenPub = {
            trackSid: "TR_h264_screen",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/H264" }] },
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        let av1Stats = () => degradedSamples[Math.min(idx++, degradedSamples.length - 1)];
        const av1Entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication: av1ScreenPub,
            track: { kind: "video", async getRTCStatsReport() { return av1Stats(); } },
        };
        const h264Entry = {
            local: false,
            participant: { identity: "peer-2" },
            publication: h264ScreenPub,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    return statsReport({ timestamp: 1000, bytesReceived: 1000, framesDecoded: 30 }, "video/H264");
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[av1ScreenPub.trackSid, av1ScreenPub]]),
                getTrackPublicationBySid: sid => sid === av1ScreenPub.trackSid ? av1ScreenPub : undefined,
            }],
            ["peer-2", {
                identity: "peer-2",
                trackPublications: new Map([[h264ScreenPub.trackSid, h264ScreenPub]]),
                getTrackPublicationBySid: sid => sid === h264ScreenPub.trackSid ? h264ScreenPub : undefined,
            }],
        ]);
        const streams = {
            tracks: new Map([
                [av1ScreenPub.trackSid, av1Entry],
                [h264ScreenPub.trackSid, h264Entry],
            ]),
        };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1", "peer-2"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { intervalMs: 10000, requiredIntervals: 2, watchdogPollMs: 15, watchdogWindowMs: 40, watchdogReconnectTimeoutMs: 45 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        // AV1 screen resubscribes and decodes H.264 while H.264-only screen stays absent past deadline.
        av1Stats = () => statsReport({ timestamp: 9000, bytesReceived: 50_000, framesDecoded: 30 }, "video/H264");
        fallback.onReconnected(room);
        await engine.pcManager.subscriber.createAndSetAnswer();
        await new Promise(resolve => setTimeout(resolve, 90));

        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        fallback.stop(room);
    });
});

test("Phase-2 MEDIUM-6: stats timeouts and missing inbound-rtp reports never trigger false no-decoded-frames rollback", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const warnings = [];
        const engine = new EventEmitter();
        const makeSubscriber = () => ({
            getRemoteDescription: () => ({
                type: "offer",
                sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:PA_1|TR_screen_1 TR_screen_1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
            }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video", id: "TR_screen_1" } },
                setCodecPreferences() {},
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        });
        engine.pcManager = { subscriber: makeSubscriber() };
        engine.reconnect = () => {
            reconnectCalls++;
            const nextSub = makeSubscriber();
            engine.pcManager = { subscriber: nextSub };
            engine.emit("transportsCreated", null, nextSub);
        };

        const publication = {
            trackSid: "TR_screen_1",
            source: "screen_share",
            kind: "video",
            isSubscribed: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const degradedSamples = [
            statsReport({ timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, totalDecodeTime: 0.5 }),
            statsReport({ timestamp: 3000, bytesReceived: 90000, framesReceived: 120, framesDecoded: 120, totalDecodeTime: 2.3 }),
            statsReport({ timestamp: 5000, bytesReceived: 180000, framesReceived: 180, framesDecoded: 180, totalDecodeTime: 4.1 }),
        ];
        let idx = 0;
        let statsMode = "degraded";
        const entry = {
            local: false,
            participant: { identity: "peer-1" },
            publication,
            track: {
                kind: "video",
                getRTCStatsReport() {
                    if (statsMode === "degraded") {
                        return Promise.resolve(degradedSamples[Math.min(idx++, degradedSamples.length - 1)]);
                    }
                    if (statsMode === "hang") {
                        return new Promise(() => {});
                    }
                    if (statsMode === "empty") {
                        return Promise.resolve(new Map([
                            ["audio-1", { id: "audio-1", type: "inbound-rtp", kind: "audio", bytesReceived: 1000 }],
                        ]));
                    }
                    return Promise.resolve(
                        statsReport({ timestamp: 9000, bytesReceived: 0, framesReceived: 0, framesDecoded: 0 }, ""),
                    );
                },
            },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["peer-1", {
                identity: "peer-1",
                trackPublications: new Map([[publication.trackSid, publication]]),
                getTrackPublicationBySid: sid => sid === publication.trackSid ? publication : undefined,
            }],
        ]);
        const streams = { tracks: new Map([[publication.trackSid, entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["peer-1"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: {
                intervalMs: 10000,
                requiredIntervals: 2,
                statsTimeoutMs: 15,
                watchdogPollMs: 15,
                watchdogWindowMs: 45,
                watchdogReconnectTimeoutMs: 500,
            },
            logger: { info() {}, warn(msg, detail) { warnings.push({ msg, detail }); } },
        });
        fallback.prepareRoom(room);
        fallback.onVideoTrackSubscribed(room);

        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        await fallback.pollVideoStats();
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 1);

        // Switch to hung stats (times out to undefined) before negotiating the filtered answer (strict watch).
        statsMode = "hang";
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Wait > 2x watchdogWindowMs while stats time out: must NOT roll back.
        await new Promise(resolve => setTimeout(resolve, 110));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        // Switch to report without inbound-rtp video stat: must still NOT roll back.
        statsMode = "empty";
        await new Promise(resolve => setTimeout(resolve, 110));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 1);

        // Switch to valid inbound-rtp video report with framesDecoded === 0:
        // first valid observation starts stallStartedAt fresh (no instant rollback), then rolls back after watchdogWindowMs.
        statsMode = "zero";
        await fallback.pollWatchdog();
        assert.equal(fallback.rolledBack, false);

        await new Promise(resolve => setTimeout(resolve, 85));
        assert.equal(fallback.rolledBack, true);
        assert.equal(reconnectCalls, 2);
        assert.ok(warnings.some(w => w.detail?.reason === "no-decoded-frames"));

        fallback.stop(room);
    });
});

test("Phase-3 MEDIUM-1: delayed SE_CODEC_UNSUPPORTED for removed or unpublished track does not roll back", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map();
        const streams = { tracks: new Map() };
        const session = { room, manualSubscriptions: true, watching: new Set(), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Participant departed / publication was removed before delayed SE_CODEC_UNSUPPORTED arrives.
        engine.emit("subscriptionError", { trackSid: "TR_removed_track", err: 1 });
        assert.equal(fallback.rolledBack, false);
        assert.equal(fallback.avoidAv1, true);
        assert.equal(reconnectCalls, 0);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("Phase-3 MEDIUM-2: missing framesDecoded and unavailable stats gap reset stall window instead of false rollback", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        let statsMode = "missingFramesDecoded";
        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:stream TR_scr\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_scr" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_scr",
            source: "screen_share",
            kind: "video",
            isMuted: false,
            isEnabled: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["alice", { identity: "alice", trackPublications: new Map([["TR_scr", publication]]) }],
        ]);
        const entry = {
            local: false,
            participant: { identity: "alice" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    if (statsMode === "missingFramesDecoded") {
                        return new Map([
                            ["c1", { id: "c1", type: "codec", mimeType: "video/H264" }],
                            ["v1", { id: "v1", type: "inbound-rtp", kind: "video", codecId: "c1", bytesReceived: 1000 }],
                        ]);
                    }
                    if (statsMode === "hang") {
                        return new Promise(() => {});
                    }
                    return new Map([
                        ["c1", { id: "c1", type: "codec", mimeType: "video/H264" }],
                        ["v1", { id: "v1", type: "inbound-rtp", kind: "video", codecId: "c1", bytesReceived: 2000, framesDecoded: 0 }],
                    ]);
                },
            },
        };
        const streams = { tracks: new Map([["TR_scr", entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["alice"]), reconcileSubscriptions() {} };

        const fallback = createAv1Fallback(session, {
            streams,
            config: { watchdogPollMs: 25, watchdogWindowMs: 70, statsTimeoutMs: 20 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // 1. Report with absent framesDecoded must NOT advance stallStartedAt or roll back.
        await new Promise(resolve => setTimeout(resolve, 100));
        assert.equal(fallback.rolledBack, false);

        // 2. First valid zero-frame sample starts stallStartedAt, then unavailable stats gap > watchdogWindowMs must reset stallStartedAt!
        statsMode = "zero";
        await fallback.pollWatchdog();
        assert.equal(fallback.rolledBack, false);

        statsMode = "hang";
        await new Promise(resolve => setTimeout(resolve, 100));
        assert.equal(fallback.rolledBack, false);

        // Returning to a single valid zero-frame sample right after an unavailable gap must NOT immediately roll back!
        statsMode = "zero";
        await fallback.pollWatchdog();
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("Level 2 AV1 detector suppresses network-congestion stalls/freezes while preserving genuine decode-time overload", () => {
    const detector = createAv1DegradationDetector({ requiredIntervals: 2 });

    // Seed clean AV1 baseline.
    detector.sample("net-congested", statsReport({
        timestamp: 1000, bytesReceived: 10000, framesReceived: 60, framesDecoded: 60, framesDropped: 0,
        freezeCount: 0, nackCount: 0, packetsReceived: 500, packetsLost: 0,
        decoderImplementation: "dav1d", powerEfficientDecoder: false, totalDecodeTime: 0.3,
    }));

    // Sustained network congestion: high NACK/loss + freezes + frame drops, but fast decode time (~5ms/frame).
    // Must NOT trigger AV1 fallback or reconnect.
    for (let step = 1; step <= 4; step++) {
        const verdict = detector.sample("net-congested", statsReport({
            timestamp: 1000 + step * 2000,
            bytesReceived: 10000 + step * 600000,
            framesReceived: 60 + step * 30,
            framesDecoded: 60 + step * 20,
            framesDropped: step * 10,
            freezeCount: step,
            nackCount: step * 100, // 50 NACKs/sec
            packetsReceived: 500 + step * 500,
            packetsLost: step * 60, // ~10.7% loss
            decoderImplementation: "dav1d",
            powerEfficientDecoder: false,
            totalDecodeTime: 0.3 + step * 0.1,
        }), { totalVideoFrames: 60 + step * 30, droppedVideoFrames: step * 10 }, { networkCongested: true });
        assert.equal(verdict.degraded, false, "network congestion must not be misclassified as AV1 decoder failure");
        assert.equal(verdict.shouldFallback, false);
        assert.equal(verdict.streak, 0);
    }

    // Genuine clean-LAN AV1 decode overload (35 ms/frame decode time, 0 NACKs, 0 loss) STILL triggers fallback!
    detector.sample("cpu-overload", statsReport({
        timestamp: 1000, bytesReceived: 10000, framesReceived: 60, framesDecoded: 60, framesDropped: 0,
        nackCount: 0, packetsReceived: 500, packetsLost: 0, totalDecodeTime: 0.3,
    }));
    let verdict = detector.sample("cpu-overload", statsReport({
        timestamp: 3000, bytesReceived: 400000, framesReceived: 120, framesDecoded: 120, framesDropped: 0,
        nackCount: 0, packetsReceived: 1000, packetsLost: 0, totalDecodeTime: 2.4,
    }), null, { networkCongested: false });
    assert.equal(verdict.degraded, true);
    assert.ok(verdict.reasons.includes("high-decode-time"));
    verdict = detector.sample("cpu-overload", statsReport({
        timestamp: 5000, bytesReceived: 800000, framesReceived: 180, framesDecoded: 180, framesDropped: 0,
        nackCount: 0, packetsReceived: 1500, packetsLost: 0, totalDecodeTime: 4.5,
    }), null, { networkCongested: false });
    assert.equal(verdict.shouldFallback, true);
    assert.ok(verdict.reasons.includes("high-decode-time"));
});

test("createAv1Fallback skips voice-protected tracks in monitor and watchdog and resets detector on state change", async () => {
    await withBrowserGlobals(async () => {
        let reconnectCalls = 0;
        let isProtected = true;
        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:stream TR_vp\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_vp" } },
                    setCodecPreferences() {},
                }],
                async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        let statsCalls = 0;
        const publication = {
            trackSid: "TR_vp",
            source: "screen_share",
            kind: "video",
            isMuted: false,
            isEnabled: false,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["alice", { identity: "alice", trackPublications: new Map([["TR_vp", publication]]) }],
        ]);
        const entry = {
            local: false,
            participant: { identity: "alice" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    statsCalls++;
                    return new Map([
                        ["c1", { id: "c1", type: "codec", mimeType: "video/H264" }],
                        ["v1", { id: "v1", type: "inbound-rtp", kind: "video", codecId: "c1", bytesReceived: 2000, framesDecoded: 0 }],
                    ]);
                },
            },
        };
        const streams = { tracks: new Map([["TR_vp", entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["alice"]), reconcileSubscriptions() {} };
        const voiceProtection = {
            isTrackPaused: sid => isProtected && sid === "TR_vp",
            isCongested: () => isProtected,
        };

        const fallback = createAv1Fallback(session, {
            streams,
            voiceProtection,
            config: { watchdogPollMs: 25, watchdogWindowMs: 60, monitorIntervalMs: 30 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        await engine.pcManager.subscriber.createAndSetAnswer();
        assert.equal(fallback.subscriberCodecFilterApplied, true);

        // Wait longer than watchdogWindowMs while voice-protected: watchdog must NOT roll back!
        await new Promise(resolve => setTimeout(resolve, 120));
        assert.equal(fallback.rolledBack, false);
        assert.equal(reconnectCalls, 0);
        assert.ok(statsCalls > 0, "watchdog refreshes baseline counters while holding stallStartedAt cleared");

        // Notify track protection changed resets internal state cleanly without immediate rollback.
        isProtected = false;
        publication.isEnabled = true;
        fallback.onTrackProtectionChanged("TR_vp");
        assert.equal(fallback.rolledBack, false);
        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: false }) });
});

test("HIGH-1: dynamic AV1 degradation monitor stays alive across voice-protection pause and catches later decode overload", async () => {
    await withBrowserGlobals(async () => {
        let isProtected = false;
        let reconnectCalls = 0;
        let step = 0;

        const engine = new EventEmitter();
        engine.pcManager = {
            subscriber: {
                getRemoteDescription: () => ({
                    type: "offer",
                    sdp: "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=msid:stream TR_dyn\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000",
                }),
                getTransceivers: () => [{
                    mid: "1",
                    direction: "recvonly",
                    receiver: { track: { kind: "video", id: "TR_dyn" } },
                    setCodecPreferences() {},
                }],
            },
        };
        engine.reconnect = () => { reconnectCalls++; };

        const publication = {
            trackSid: "TR_dyn",
            source: "screen_share",
            kind: "video",
            isMuted: false,
            isEnabled: true,
            isDesired: true,
            trackInfo: { codecs: [{ mimeType: "video/AV1" }, { mimeType: "video/h264" }] },
        };
        const room = new EventEmitter();
        room.state = "connected";
        room.engine = engine;
        room.remoteParticipants = new Map([
            ["alice", { identity: "alice", trackPublications: new Map([["TR_dyn", publication]]) }],
        ]);

        let ts = 1000;
        let bytes = 10000;
        let frames = 60;
        let decodeSec = 0.3;
        const entry = {
            local: false,
            participant: { identity: "alice" },
            publication,
            track: {
                kind: "video",
                async getRTCStatsReport() {
                    step++;
                    ts += 2000;
                    bytes += 200000;
                    frames += 60;
                    // Simulate genuine heavy AV1 decode overload (~35ms/frame) after unpause.
                    decodeSec += 2.1;
                    return statsReport({
                        timestamp: ts,
                        bytesReceived: bytes,
                        framesReceived: frames,
                        framesDecoded: frames,
                        framesDropped: 0,
                        nackCount: 0,
                        packetsReceived: frames * 8,
                        packetsLost: 0,
                        totalDecodeTime: decodeSec,
                    });
                },
            },
        };
        const streams = { tracks: new Map([["TR_dyn", entry]]) };
        const session = { room, manualSubscriptions: true, watching: new Set(["alice"]), reconcileSubscriptions() {} };
        const voiceProtection = {
            isTrackPaused: sid => isProtected && sid === "TR_dyn",
            isCongested: () => isProtected,
        };

        // Hardware/smooth AV1 capability -> dynamic monitor (NOT preventive avoidAv1).
        const fallback = createAv1Fallback(session, {
            streams,
            voiceProtection,
            config: { intervalMs: 20, requiredIntervals: 2 },
            logger: { info() {}, warn() {} },
        });
        fallback.prepareRoom(room);
        await new Promise(resolve => setTimeout(resolve, 10));
        assert.equal(fallback.avoidAv1, false);

        // Start monitoring on TrackSubscribed, then pause the ONLY remote video track for voice protection.
        fallback.onVideoTrackSubscribed(room);
        isProtected = true;
        publication.isEnabled = false;
        fallback.onTrackProtectionChanged("TR_dyn");

        // Let several monitor intervals run while protected: monitor must NOT permanently stop!
        await new Promise(resolve => setTimeout(resolve, 75));
        assert.equal(fallback.avoidAv1, false);
        assert.equal(step, 0, "monitor skips stats collection while track is voice-protected");

        // Release protection: monitor must automatically resume sampling and detect genuine AV1 decode overload!
        isProtected = false;
        publication.isEnabled = true;
        fallback.onTrackProtectionChanged("TR_dyn");
        await new Promise(resolve => setTimeout(resolve, 120));
        assert.equal(fallback.avoidAv1, true, "dynamic AV1 fallback must trigger after protection release");
        assert.ok(reconnectCalls >= 1);

        fallback.stop(room);
    }, { decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: true }) });
});
