import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import test from "node:test";
import { createPreviews } from "./previews.js";

const request = "driscord.preview.request.v2";
const image = "driscord.preview.image.v2";
const jpeg = Uint8Array.of(0xff, 0xd8, 0xff, 0xd9);
const access = { identity: "2", peer: "PA_screen", token: "test" };
const flush = () => new Promise(resolve => setImmediate(resolve));

function setup(t, overrides = {}) {
    const rooms = [], packets = [], tracks = [];
    const screen = { source: "screen_share" };
    const owner = { identity: access.identity, sid: access.peer, getTrackPublication: () => screen, trackPublications: new Map() };
    class Room extends EventEmitter {
        constructor() {
            super();
            rooms.push(this);
            this.remoteParticipants = new Map([[owner.identity, owner]]);
            this.localParticipant = {
                async publishData(bytes, options) { packets.push({ bytes, ...options }); },
                async publishTrack(track, options) { tracks.push(options); },
            };
        }
        async connect(url) {
            this.path = new URL(url).pathname;
            if (this.path.includes("preview-source")) await new Promise(resolve => { this.join = resolve; });
            this.state = "connected";
        }
        async dispose() { this.state = "disconnected"; }
    }
    const sdk = {
        Room, RoomEvent: new Proxy({}, { get: (_, event) => event }),
        Track: { Source: { ScreenShare: screen.source, Camera: "camera" }, Kind: { Video: "video" } },
        VideoPresets: { h540: { encoding: {} } },
    };
    const globals = {
        window: { LivekitClient: sdk }, location: new URL("https://example.test/"), MediaStream: class {},
        document: { createElement: () => Object.assign(new EventTarget(), { style: {}, remove() {} }) },
        ...overrides,
    };
    for (const [key, value] of Object.entries(globals)) {
        const saved = Object.getOwnPropertyDescriptor(globalThis, key);
        Object.defineProperty(globalThis, key, { configurable: true, value });
        t.after(() => saved ? Object.defineProperty(globalThis, key, saved) : delete globalThis[key]);
    }
    const session = {};
    const previews = createPreviews(session, { videoHost: { isConnected: true, append() {} } });
    t.after(() => {
        previews.stopDetachedScreenPreview("hover");
        previews.stopScreenPreviewPublisher(session.room);
    });
    return { previews, session, sdk, owner, rooms, packets, tracks };
}

test("a new detached viewer gets one directed JPEG before the VP8 publisher joins", async t => {
    const bytes = new Uint8Array(12 * 1024 + 2);
    bytes.set([0xff, 0xd8]);
    bytes.set([0xff, 0xd9], bytes.length - 2);
    const encodes = [];
    async function finishEncode(encode) {
        // A native Blob read can outlive setImmediate. Wait for the same read as the publisher.
        const blob = new Blob([bytes], { type: "image/jpeg" });
        const buffer = blob.arrayBuffer();
        encode.done({ type: blob.type, arrayBuffer: () => buffer });
        await buffer;
        await flush();
    }
    const { previews, session, sdk, rooms, packets, tracks } = setup(t, {
        document: { createElement: () => ({
            style: {}, readyState: 2, videoWidth: 1920, videoHeight: 1080, async play() {}, remove() {},
            getContext: () => ({ drawImage() {} }),
            captureStream: () => ({ getVideoTracks: () => [{ stop() {} }] }),
            toBlob(done, type, quality) {
                encodes.push({ size: [this.width, this.height, type, quality], done });
            },
        }) },
    });
    const room = session.room = new sdk.Room();
    room.state = "connected";
    room.localParticipant.sid = access.peer;
    const mediaStreamTrack = { readyState: "live", getSettings: () => ({ width: 1920, height: 1080 }) };
    room.localParticipant.getTrackPublication = () => ({ videoTrack: { mediaStreamTrack } });
    previews.bindScreenPreviewPublisher(room, sdk, () => "token", { width: 960, height: 540, fps: 15, leaseMs: 3000 });
    const send = (identity, enabled = 1) =>
        room.emit("DataReceived", Uint8Array.of(enabled), room.remoteParticipants.get(identity), 0, request, undefined, identity);
    const viewer = "preview:PA_screen:" + "a".repeat(32);
    const other = "preview:PA_screen:" + "b".repeat(32);
    send("preview:PA_wrong:" + "a".repeat(32));
    send("unknown");
    assert.equal(rooms.length, 1);
    send("2");
    send(viewer);
    send(viewer);
    await flush();
    assert.equal(encodes.length, 1);
    assert.deepEqual(encodes[0].size, [384, 216, "image/jpeg", 0.75]);
    await finishEncode(encodes[0]);
    assert.equal(packets.length, 2);
    for (const packet of packets) {
        assert.deepEqual(packet.destinationIdentities, [viewer]);
        assert.equal(packet.topic, image);
        assert.equal(packet.reliable, true);
    }
    // Qt preview_chunks.cpp uses a 16-byte big-endian frame id, total and offset.
    assert.deepEqual([...packets[0].bytes.slice(0, 18)], [0,0,0,0,0,0,0,1, 0,0,48,2, 0,0,0,0, 255,216]);
    assert.deepEqual([...packets[1].bytes], [0,0,0,0,0,0,0,1, 0,0,48,2, 0,0,48,0, 255,217]);
    assert.equal(tracks.length, 0);
    rooms[1].join();
    send(viewer);
    send(other);
    await flush();
    assert.equal(tracks[0].videoCodec, "vp8");
    assert.equal(encodes.length, 2);
    send(other, 0);
    await finishEncode(encodes[1]);
    assert.equal(packets.length, 2);
});

test("hover accepts the selected screen's reliable JPEG chunks once and keeps the video subscription", async t => {
    const shown = [], closed = [];
    const { previews, rooms, owner, packets } = setup(t, {
        async createImageBitmap(blob) {
            return { width: 384, height: 216, blob, close() { closed.push(this); } };
        },
    });
    await previews.startDetachedScreenPreview("hover", access, frame => shown.push(frame));
    const [control, video] = rooms;
    const first = Uint8Array.of(0,0,0,0,0,0,0,7, 0,0,0,4, 0,0,0,0, 255,216);
    const last = Uint8Array.of(0,0,0,0,0,0,0,7, 0,0,0,4, 0,0,0,2, 255,217);
    const send = (bytes, sender = owner, kind = 0, identity = owner.identity) =>
        control.emit("DataReceived", bytes, sender, kind, image, undefined, identity);
    send(first);
    send(last, { ...owner, sid: "PA_stale" });
    send(last, owner, 1);
    send(last, owner, 0, "3");
    await flush();
    assert.equal(shown.length, 0);
    send(last);
    await flush();
    assert.equal(shown.length, 1);
    assert.deepEqual(new Uint8Array(await shown[0].blob.arrayBuffer()), jpeg);
    assert.equal(closed[0], shown[0]);
    assert.deepEqual(packets.at(-1), { topic: "driscord.preview.ack.v2", bytes: last.slice(0, 8),
        reliable: true, destinationIdentities: ["2"] });
    let subscribed = false;
    video.emit("TrackPublished", { source: "camera", kind: "video", setSubscribed(value) { subscribed = value; } }, owner);
    assert.equal(subscribed, true);
    control.emit("TrackUnpublished", owner.getTrackPublication("screen_share"), owner);
    assert.equal(shown.at(-1), null);
    assert.equal(previews.detachedScreenPreviews.size, 0);
});

test("a delayed JPEG is discarded on live video, source replacement or hover exit", async t => {
    let finish, closed = 0, shown = 0;
    const { previews, rooms, owner } = setup(t, {
        createImageBitmap: () => new Promise(resolve => { finish = resolve; }),
    });
    const bytes = Uint8Array.of(0,0,0,0,0,0,0,1, 0,0,0,4, 0,0,0,0, ...jpeg);
    for (const change of ["video", "source", "exit"]) {
        await previews.startDetachedScreenPreview("hover", access, () => shown++);
        const [control, video] = rooms.slice(-2);
        control.emit("DataReceived", bytes, owner, 0, image, undefined, owner.identity);
        assert.ok(finish);
        if (change === "video") {
            const track = { attach(element) { element.dispatchEvent(new Event("loadeddata")); }, detach() {} };
            video.emit("TrackSubscribed", track, { source: "camera", kind: "video" }, owner);
        } else if (change === "source") {
            control.remoteParticipants.set(owner.identity, { ...owner, sid: "PA_new" });
        } else {
            previews.stopDetachedScreenPreview("hover");
        }
        finish({ width: 384, height: 216, close() { closed++; } });
        finish = undefined;
        await flush();
    }
    assert.equal(closed, 3);
    assert.equal(shown, 0);
});
