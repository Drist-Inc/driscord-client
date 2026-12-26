import assert from "node:assert/strict";
import { test } from "node:test";
import { createNotifications } from "./notifications.js";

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

function createAudioContextMock({ state = "running", resumeImpl, decodeImpl, closeImpl, throwOnConstruct = false } = {}) {
    const instances = [];
    class FakeAudioContext {
        constructor() {
            if (throwOnConstruct) throw new Error("AudioContext blocked");
            this.state = state;
            this.destination = { tag: "destination" };
            this.sources = [];
            this.gains = [];
            this.resumeCalls = 0;
            this.closeCalls = 0;
            this.decodeCalls = 0;
            instances.push(this);
        }

        createGain() {
            const gain = {
                gain: { value: 1 },
                connected: false,
                disconnected: false,
                connect(dest) { this.connected = dest; },
                disconnect() { this.disconnected = true; },
            };
            this.gains.push(gain);
            return gain;
        }

        createBufferSource() {
            const source = {
                buffer: null,
                onended: null,
                started: 0,
                stopped: 0,
                disconnected: 0,
                connect(dest) { this.connected = dest; },
                disconnect() { this.disconnected++; },
                start() { this.started++; },
                stop() { this.stopped++; },
            };
            this.sources.push(source);
            return source;
        }

        async decodeAudioData(encoded) {
            this.decodeCalls++;
            if (decodeImpl) return decodeImpl(encoded);
            return { decoded: true, byteLength: encoded.byteLength };
        }

        async resume() {
            this.resumeCalls++;
            if (resumeImpl) return resumeImpl(this);
            this.state = "running";
        }

        async close() {
            this.closeCalls++;
            this.state = "closed";
            if (closeImpl) return closeImpl(this);
        }
    }
    return { FakeAudioContext, instances };
}

test("notifications handle missing or throwing AudioContext and suspended context safely", async t => {
    setGlobal(t, "window", {});
    const audioIO = {
        audioOutputDevice: "default",
        queueAudioOutput() { throw new Error("must not route default device"); },
        async waitForAudioOutput() {},
    };
    const notices = createNotifications({ voiceMode: "active" }, audioIO);
    await notices.playNotificationClip("channelJoin");
    assert.equal(notices.notificationAudio, null);
    notices.unlockNotificationAudio();
    assert.equal(notices.notificationAudio, null);

    // Throwing AudioContext constructor is contained cleanly.
    const throwing = createAudioContextMock({ throwOnConstruct: true });
    setGlobal(t, "window", { AudioContext: throwing.FakeAudioContext });
    await notices.playNotificationClip("channelJoin");
    assert.equal(notices.notificationAudio, null);

    // Suspended context does not fetch or play until unlocked; unlock swallows resume errors.
    let fetches = 0;
    setGlobal(t, "fetch", async () => { fetches++; return { ok: true, arrayBuffer: async () => new ArrayBuffer(4) }; });
    const suspended = createAudioContextMock({
        state: "suspended",
        resumeImpl: async () => { throw new Error("autoplay blocked"); },
    });
    setGlobal(t, "window", { AudioContext: suspended.FakeAudioContext });
    await notices.playNotificationClip("channelJoin");
    assert.equal(fetches, 0);
    notices.unlockNotificationAudio();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(suspended.instances[0].resumeCalls, 1);
    notices.closeNotificationAudio();
});

test("notifications isolate slow audio output routing beyond 500 ms timeout and drop stale clips", async t => {
    let nowMs = 1000;
    setGlobal(t, "performance", { now: () => nowMs });
    const ctxMock = createAudioContextMock({ state: "running" });
    setGlobal(t, "window", { AudioContext: ctxMock.FakeAudioContext });

    let fetchCalls = 0;
    setGlobal(t, "fetch", async path => {
        fetchCalls++;
        return { ok: true, async arrayBuffer() { return new Uint8Array([1, 2, 3, 4]).buffer; }, path };
    });

    let queuedOutputs = 0;
    let releaseWait;
    const audioIO = {
        audioOutputDevice: "headset-1",
        queueAudioOutput() { queuedOutputs++; },
        waitForAudioOutput(_audio, current) {
            return new Promise(resolve => {
                releaseWait = () => resolve(current());
            });
        },
    };
    const notices = createNotifications({ voiceMode: "active" }, audioIO);

    // Slow output routing (> 500 ms) cancels playback without fetching or starting a stale chime.
    const slowPlay = notices.playNotificationClip("channelJoin");
    assert.equal(queuedOutputs, 1);
    nowMs += 501;
    releaseWait();
    await slowPlay;
    assert.equal(fetchCalls, 0);
    assert.equal(ctxMock.instances[0].sources.length, 0);

    // Fast output routing (<= 500 ms) fetches, decodes, plays, and clears clip on onended.
    const fastPlay = notices.playNotificationClip("channelJoin");
    nowMs += 100;
    releaseWait();
    await fastPlay;
    assert.equal(fetchCalls, 1);
    const context = ctxMock.instances[0];
    assert.equal(context.sources.length, 1);
    assert.equal(context.sources[0].started, 1);
    assert.equal(notices.notificationAudio.clip, context.sources[0]);
    context.sources[0].onended();
    assert.equal(context.sources[0].disconnected, 1);
    assert.equal(notices.notificationAudio.clip, null);

    // Slow fetch/decode crossing 500 ms after waitForAudioOutput also drops the stale clip.
    let resolveFetch;
    setGlobal(t, "fetch", () => new Promise(resolve => { resolveFetch = resolve; }));
    const slowFetchPlay = notices.playNotificationClip("channelLeave");
    releaseWait();
    await new Promise(resolve => setImmediate(resolve));
    nowMs += 600;
    resolveFetch({ ok: true, async arrayBuffer() { return new ArrayBuffer(4); } });
    await slowFetchPlay;
    assert.equal(context.sources.length, 1);

    // Overlapping pending requests: second clip supersedes the first while first is still awaiting fetch.
    const pendingFetches = new Map();
    setGlobal(t, "fetch", path => new Promise(resolve => { pendingFetches.set(path, resolve); }));
    const waitQueue = [];
    audioIO.waitForAudioOutput = (_audio, current) => new Promise(resolve => {
        waitQueue.push(() => resolve(current()));
    });
    const firstClip = notices.playNotificationClip("streamStart");
    waitQueue.shift()();
    await new Promise(resolve => setImmediate(resolve));
    const secondClip = notices.playNotificationClip("streamEnd");
    waitQueue.shift()();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(pendingFetches.has("/stream_started.wav"), true);
    assert.equal(pendingFetches.has("/stream_ended.wav"), true);
    pendingFetches.get("/stream_started.wav")({ ok: true, async arrayBuffer() { return new Uint8Array([1]).buffer; } });
    pendingFetches.get("/stream_ended.wav")({ ok: true, async arrayBuffer() { return new Uint8Array([2, 3]).buffer; } });
    await Promise.all([firstClip, secondClip]);
    assert.equal(context.sources.length, 2);
    assert.equal(context.sources[1].buffer.byteLength, 2);

    notices.closeNotificationAudio();
});

test("notifications contain fetch/HTTP/decode failures, clear failed buffer cache for retry, and honor mute/deafen/supersede", async t => {
    let nowMs = 5000;
    setGlobal(t, "performance", { now: () => nowMs });
    let failDecode = false;
    const ctxMock = createAudioContextMock({
        state: "running",
        decodeImpl: async encoded => {
            if (failDecode) throw new Error("corrupt wav");
            return { byteLength: encoded.byteLength };
        },
    });
    setGlobal(t, "window", { AudioContext: ctxMock.FakeAudioContext });

    let fetchCount = 0;
    let fetchMode = "http500";
    setGlobal(t, "fetch", async path => {
        fetchCount++;
        if (fetchMode === "throw") throw new Error("offline");
        if (fetchMode === "http500") return { ok: false, status: 500 };
        return { ok: true, async arrayBuffer() { return new Uint8Array([5, 6]).buffer; }, path };
    });

    const audioIO = {
        audioOutputDevice: "default",
        queueAudioOutput() {},
        async waitForAudioOutput() {},
    };
    const session = { voiceMode: "active" };
    const notices = createNotifications(session, audioIO);

    // 1. Unknown notification kind does not fetch.
    await notices.playNotificationClip("unknownSound");
    assert.equal(fetchCount, 0);

    // 2. HTTP 500, network throw, and decodeAudioData error are all contained and never cache broken promises.
    await notices.playNotificationClip("microphoneMute");
    fetchMode = "throw";
    await notices.playNotificationClip("microphoneMute");
    fetchMode = "ok";
    failDecode = true;
    await notices.playNotificationClip("microphoneMute");
    assert.equal(fetchCount, 3);
    assert.equal(ctxMock.instances[0].sources.length, 0);

    // 3. Subsequent retry succeeds and caches the decoded buffer.
    failDecode = false;
    await notices.playNotificationClip("microphoneMute");
    await notices.playNotificationClip("microphoneMute");
    assert.equal(fetchCount, 4);
    assert.equal(ctxMock.instances[0].decodeCalls, 2);
    assert.equal(ctxMock.instances[0].sources.length, 2);
    // Starting the second clip stopped and disconnected the first clip.
    assert.equal(ctxMock.instances[0].sources[0].stopped, 1);
    assert.equal(ctxMock.instances[0].sources[0].disconnected, 1);

    // 4. Setting volume clamps to [0, 1], maps NaN to 0, and stops active clip at 0.
    notices.setNotificationVolume(2.5);
    assert.equal(ctxMock.instances[0].gains[0].gain.value, 1);
    notices.setNotificationVolume(Number.NaN);
    assert.equal(ctxMock.instances[0].gains[0].gain.value, 0);
    assert.equal(ctxMock.instances[0].sources[1].stopped, 1);
    assert.equal(notices.notificationAudio.clip, null);
    await notices.playNotificationClip("microphoneMute");
    assert.equal(ctxMock.instances[0].sources.length, 2);

    // 5. Deafen suppresses playChannelNotification while allowing direct playNotificationClip.
    notices.setNotificationVolume(0.5);
    session.voiceMode = "deafened";
    notices.playChannelNotification("channelJoin");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(ctxMock.instances[0].sources.length, 2);
    await notices.playNotificationClip("deafen");
    assert.equal(ctxMock.instances[0].sources.length, 3);

    // 6. Close disconnects gain, closes AudioContext, and stops active playback.
    const ctx = ctxMock.instances[0];
    notices.closeNotificationAudio();
    assert.equal(notices.notificationAudio, null);
    assert.equal(ctx.gains[0].disconnected, true);
    assert.equal(ctx.closeCalls, 1);
    assert.equal(ctx.sources[2].stopped, 1);
});

test("screen stream state and viewer notifications handle malformed attributes and transitions safely", async t => {
    const ctxMock = createAudioContextMock({ state: "running" });
    setGlobal(t, "window", { AudioContext: ctxMock.FakeAudioContext });
    const fetchedPaths = [];
    setGlobal(t, "fetch", async path => {
        fetchedPaths.push(path);
        return { ok: true, async arrayBuffer() { return new ArrayBuffer(2); } };
    });

    const notices = createNotifications(
        { voiceMode: "active" },
        { audioOutputDevice: "default", queueAudioOutput() {}, async waitForAudioOutput() {} },
    );

    assert.equal(notices.participantWatches({ attributes: { watching: "not-json" } }, "owner"), false);
    assert.equal(notices.participantWatches({ attributes: { watching: JSON.stringify(["owner"]) } }, "owner"), true);
    assert.equal(notices.screenSharePublished({ trackPublications: new Map([["1", { source: "screen_share" }]]) }), true);
    assert.equal(notices.screenSharePublished({ trackPublications: new Map([["1", { source: "camera" }]]) }), false);

    const room = { localParticipant: { identity: "owner" } };
    notices.screenStreamViewers.set(room, new Set());

    // Initial silent seed does not announce; transition to active announces streamStart.
    notices.setScreenStreamState(room, "owner", false, false);
    notices.setScreenStreamState(room, "owner", true, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(fetchedPaths, ["/stream_started.wav"]);

    // Viewer joins then leaves -> announces streamJoin and streamLeave; self is ignored.
    notices.updateScreenViewer(room, { identity: "owner", attributes: { watching: '["owner"]' } });
    notices.updateScreenViewer(room, { identity: "peer-1", attributes: { watching: '["owner"]' } });
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(fetchedPaths, ["/stream_started.wav", "/stream_user_joined.wav"]);

    notices.updateScreenViewer(room, { identity: "peer-1", attributes: { watching: "[]" } });
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(fetchedPaths, ["/stream_started.wav", "/stream_user_joined.wav", "/stream_user_left.wav"]);

    // Stopping stream announces streamEnd.
    notices.setScreenStreamState(room, "owner", false, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(fetchedPaths, ["/stream_started.wav", "/stream_user_joined.wav", "/stream_user_left.wav", "/stream_ended.wav"]);

    notices.closeNotificationAudio();
});
