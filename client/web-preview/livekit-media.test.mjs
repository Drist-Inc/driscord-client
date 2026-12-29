import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import { fileURLToPath } from "node:url";
import test from "node:test";
import vm from "node:vm";
import { bundleIife, loadEsbuild } from "./bundle-media.mjs";

const source = await bundleIife(loadEsbuild(), fileURLToPath(new URL("./livekit-media.js", import.meta.url)),
    { outfile:"livekit-media.test.js" });
const DisconnectReason = { DUPLICATE_IDENTITY: 2, ROOM_DELETED: 5, PARTICIPANT_REMOVED: 4, USER_UNAVAILABLE: 11 };
const RoomEvent = new Proxy({}, { get: (_, event) => event });

async function join({ remoteParticipants = new Map(), watching = [], duringConnect, audioMocks = false, initialVoiceMode, beforeJoin, globals, lazySdk = false, roomStartAudio, decorateElement } = {}) {
    let logLevel;
    const reports = [];
    const states = [];
    const fetchedSounds = [];
    const playedSounds = [];
    const createdElements = [];
    const rooms = [];
    let room;
    class Room extends EventEmitter {
        constructor(roomOptions) {
            super();
            assert.equal(logLevel, 5, "Silence LiveKit before creating a room");
            room = this;
            rooms.push(this);
            this.roomOptions = roomOptions;
            this.state = "disconnected";
            this.remoteParticipants = remoteParticipants;
            this.localParticipant = {
                identity: "1", attributes: {}, getTrackPublication() {},
                async publishData() {},
                async setAttributes(attributes) { Object.assign(this.attributes, attributes); },
            };
            if (roomStartAudio) {
                this.startAudio = (...args) => roomStartAudio(this, ...args);
            }
        }

        async connect(url, token, options) {
            this.options = options;
            if (duringConnect) return duringConnect(this);
            this.changeState("connected");
        }

        async dispose() {}

        changeState(state) {
            this.state = state;
            this.emit(RoomEvent.ConnectionStateChanged, state);
        }
    }

    const window = new EventTarget();
    if (globals?.AudioWorkletNode) window.AudioWorkletNode = globals.AudioWorkletNode;
    if (globals?.AudioContext) window.AudioContext = globals.AudioContext;
    if (globals?.HTMLMediaElement) window.HTMLMediaElement = globals.HTMLMediaElement;
    window.addEventListener("driscord-media-state", event => states.push(event.detail));
    const sdk = { Room, RoomEvent, DisconnectReason, DataPacket_Kind: { RELIABLE: 0, LOSSY: 1 },
        LogLevel: { silent: 5 }, setLogLevel(level) { logLevel = level; },
        supportsAV1: () => globals?.RTCRtpSender?.getCapabilities("video").codecs.some(c => c.mimeType === "video/AV1"),
        BackupCodecPolicy: { SIMULCAST: 1 },
        Track: { Source: { ScreenShare: "screen_share", Camera: "camera", Microphone: "microphone" } } };
    if (!lazySdk) window.LivekitClient = sdk;
    class AudioContextMock {
        constructor() { this.state = "running"; this.destination = {}; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        async decodeAudioData(bytes) {
            return { url: new TextDecoder().decode(bytes), duration: 0.1 };
        }
        createBufferSource() {
            const source = {
                connect() {}, disconnect() {},
                start() { playedSounds.push(source.buffer.url); },
                stop() {},
            };
            return source;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }
    if (audioMocks) window.AudioContext = AudioContextMock;
    const body = {
        tag: "body",
        children: [],
        isConnected: true,
        append(...nodes) {
            for (const node of nodes) {
                if (!node) continue;
                if (node.parent && node.parent !== body) node.remove?.();
                if (!this.children.includes(node)) this.children.push(node);
                node.parent = body;
                node.isConnected = true;
            }
        },
    };
    vm.runInNewContext(source, {
        window, URL, navigator: {}, location: new URL("http://127.0.0.1/"),
        Blob, Uint8Array, setInterval, clearInterval, setTimeout, clearTimeout,
        TextDecoder, performance,
        ...(audioMocks ? {
            AudioContext: AudioContextMock,
            fetch: async path => {
                fetchedSounds.push(path);
                return { ok: true, arrayBuffer: async () => new TextEncoder().encode(path).buffer };
            },
        } : {}),
        ...globals,
        document: {
            body,
            createElement: tag => {
                const listeners = new Map();
                const element = {
                    tag, style: {}, dataset: {}, volume: 1, muted: false, paused: false, sinkId: "",
                    listeners,
                    setAttribute() {}, append() {}, remove() {},
                    addEventListener(type, fn) {
                        if (!listeners.has(type)) listeners.set(type, new Set());
                        listeners.get(type).add(fn);
                    },
                    removeEventListener(type, fn) {
                        listeners.get(type)?.delete(fn);
                    },
                    dispatchEvent(event) {
                        for (const fn of [...(listeners.get(event.type) ?? [])]) fn(event);
                    },
                };
                decorateElement?.(element, tag, body);
                createdElements.push(element);
                return element;
            },
            head: { append(script) {
                assert.match(script.src, /^\/livekit-client\.umd\.js\?/);
                window.LivekitClient = sdk;
                script.onload();
            } },
        },
        CustomEvent: class extends Event {
            constructor(type, { detail }) { super(type); this.detail = detail; }
        },
    }, { filename: "livekit-media.js" });
    const media = window.driscordMedia;
    beforeJoin?.(media, window);
    media.command(1, {
        name: "join", generation: 1, access: { token: "test", url: "ws://127.0.0.1" },
        options: { microphone: false, autoSubscribe: false, watching, handshakeTimeoutMs: 15000,
            ...(initialVoiceMode ? { voiceMode: initialVoiceMode } : {}) },
    }, (_, detail) => reports.push(detail));
    await new Promise(resolve => setImmediate(resolve));
    if (!duringConnect) {
        assert.equal(reports.at(-1)?.connection, "connected");
        reports.length = 0;
    }
    return { reports, states, room, rooms, media, window, fetchedSounds, playedSounds, createdElements };
}

test("the lazy LiveKit script is quiet before the first connection", async () => {
    const {room} = await join({lazySdk: true});
    assert.equal(room.state, "connected");
});

async function screenPublisher({ av1 = true, h264 = true, probe } = {}) {
    const codecs = [av1 && "AV1", h264 && "H264"].filter(Boolean).map(name => ({
        mimeType: "video/" + name, sdpFmtpLine: name === "AV1" ? "profile=0" : "profile-level-id=42001f;packetization-mode=1",
    }));
    const { media, room } = await join({ globals: {
        RTCRtpSender: { getCapabilities: () => ({ codecs }) },
        navigator: { mediaCapabilities: { encodingInfo: probe } },
    } });
    const video = { readyState: "live", getSettings: () => ({ width: 1920, height: 1080, frameRate: 60 }) };
    const published = [];
    let stopped = 0, captured = 0;
    const track = { kind: "video", source: "screen_share", mediaStreamTrack: video, stop() { stopped++; } };
    room.localParticipant.createScreenTracks = async () => {
        captured++;
        return [track];
    };
    room.localParticipant.publishTrack = async (_, options) => { published.push(options); };
    const start = codec => media.setScreenShareEnabled(true, { codec, width: 1920, height: 1080, fps: 60,
        bitrate: 8000000, screenAudioBitrateBps: 128000 });
    return { start, media, published, track, get captured() { return captured; }, get stopped() { return stopped; } };
}

test("screen preference is hardware AV1, hardware H264, then software AV1 with H264 on demand", async () => {
    for (const [av1HW, h264HW, expected] of [[true, true, "av1"], [true, false, "av1"],
        [false, true, "h264"], [false, false, "av1"]]) {
        const probes = [];
        const screen = await screenPublisher({ probe: async ({ type, video }) => {
            probes.push([type, video.width, video.height, video.framerate, video.bitrate]);
            return { supported: true, powerEfficient: video.contentType.startsWith("video/AV1") ? av1HW : h264HW };
        } });
        const started = screen.start();
        assert.equal(screen.captured, 1, "capture must begin during the click");
        await started;
        assert.deepEqual(probes, Array(2).fill(["webrtc", 1920, 1080, 60, 8000000]));
        const [options] = screen.published;
        assert.equal(options.videoCodec, expected);
        assert.equal(options.simulcast, false);
        assert.equal(options.scalabilityMode, "L1T1");
        if (expected === "av1") {
            assert.equal(options.backupCodec.codec, "h264");
            assert.equal(options.backupCodecPolicy, 1);
            assert.equal(options.backupCodec.encoding.maxBitrate, options.screenShareEncoding.maxBitrate);
        } else assert.equal(options.backupCodec, false);
    }
});

test("microphone reopens the same device if the browser reports success but ignores processing changes", async () => {
    const initial = { echoCancellation: true, noiseSuppression: true, autoGainControl: true };
    const devices = [];
    let release;
    const captured = settings => ({
        readyState: "live",
        getCapabilities: () => ({ echoCancellation: [true, false], noiseSuppression: [true, false], autoGainControl: [true, false] }),
        getSettings: () => ({ ...settings, deviceId: "chosen-input" }),
        getConstraints: () => ({}),
        async applyConstraints() {},
        stop() { this.readyState = "ended"; },
    });
    const navigator = { mediaDevices: {
        async getUserMedia({ audio }) {
            assert.equal(audio.deviceId.exact, "chosen-input");
            const track = captured(audio);
            devices.push(track);
            if (devices.length === 2) await new Promise(resolve => { release = resolve; });
            return { getAudioTracks: () => [track], getTracks: () => [track] };
        },
    } };
    const { room, media } = await join({ globals: { AbortController, MediaStream: class {}, navigator } });
    const node = () => ({ connect() {}, disconnect() {} });
    const audioContext = {
        createMediaStreamSource: node,
        createGain: () => ({ ...node(), gain: {} }),
        createMediaStreamDestination: () => ({ ...node(), stream: { getAudioTracks: () => [{ stop() {} }] } }),
    };
    let active = captured(initial), processor, publication;
    const source = {
        async setProcessor(value) { processor = value; await processor.init({ audioContext, track: active }); },
        async replaceTrack(track, options) {
            assert.equal(options.userProvidedTrack, false);
            await processor.restart({ audioContext, track });
            active.stop();
            active = track;
        },
    };
    const participant = room.localParticipant;
    participant.createTracks = async () => [source];
    participant.publishTrack = async () => { publication = { audioTrack: source }; };
    participant.getTrackPublication = name => name === "microphone" ? publication : undefined;
    participant.setMicrophoneEnabled = async enabled => { source.isMuted = !enabled; };
    try {
        await media.setMicrophoneEnabled(true);
        await media.setNoiseSuppression("off");
        assert.equal(devices.length, 1);
        assert.equal(active, devices[0]);
        assert.equal(active.getSettings().noiseSuppression, false);
        const pending = media.setNoiseSuppression("webrtc");
        await new Promise(resolve => setImmediate(resolve));
        assert.equal(devices.length, 2);
        await media.setMicrophoneEnabled(false);
        release();
        await pending;
        assert.equal(devices[1].readyState, "ended");
        assert.equal(active, devices[0]);
        assert.equal(source.isMuted, true);
    } finally {
        release?.();
        await processor?.destroy();
    }
});

test("joining without a noise override keeps the saved manual microphone threshold", async () => {
    const { media } = await join({ beforeJoin(media) {
        media.setNoiseSuppression("off");
        media.setInputSensitivity(-35);
    } });
    assert.equal(media.snapshot().inputSensitivityAutomatic, false);
    assert.equal(media.snapshot().inputSensitivityDbfs, -35);
    await media.leave();
});

test("screen auto detects hardware H264 from the negotiated packetization profile", async () => {
    const screen = await screenPublisher({ probe: async ({video}) => ({
        supported: true,
        powerEfficient: video.contentType === "video/H264;profile-level-id=42001f;packetization-mode=1",
    }) });
    const options = await screen.media.screenEncoderOptions({ width: 3840, height: 2160, bitrate: 8000000, fps: 60 });
    assert.equal(options.automatic, "h264");
    assert.equal(options.acceleration.h264, true);
    assert.equal(options.acceleration.av1, false);
    await screen.start();
    assert.equal(screen.published[0].videoCodec, "h264");
});

test("screen preferences override auto only for available codecs", async () => {
    for (const [preference, av1, h264, expected] of [
        ["h264", true, true, "h264"], ["av1", true, true, "av1"],
        ["av1", false, true, "h264"], ["h264", true, false, "av1"], ["unknown", true, true, "h264"],
    ]) {
        const screen = await screenPublisher({ av1, h264, probe: async ({video}) => ({
            supported: true, powerEfficient: video.contentType.startsWith(preference === "h264" ? "video/AV1" : "video/H264"),
        }) });
        await screen.start(preference);
        assert.equal(screen.published[0].videoCodec, expected);
    }
});

test("screen capability checks handle limited browsers and cancelled captures", async () => {
    for (const [args, expected] of [
        [{ av1: false }, "h264"], [{ h264: false }, "av1"],
        [{ probe: async () => { throw new TypeError("no WebRTC encodingInfo"); } }, "h264"],
        [{ probe: async ({video}) => ({ supported: video.contentType !== "video/AV1" }) }, "h264"],
    ]) {
        const screen = await screenPublisher(args);
        await screen.start();
        assert.equal(screen.published[0].videoCodec, expected);
        if (args.av1 === false || args.h264 === false) assert.equal(screen.published[0].backupCodec, false);
    }
    let finish;
    const pending = new Promise(resolve => { finish = resolve; });
    const screen = await screenPublisher({ probe: () => pending });
    const started = screen.start();
    await new Promise(resolve => setImmediate(resolve));
    await screen.media.setScreenShareEnabled(false);
    finish({ supported: true });
    await started;
    assert.equal(screen.published.length, 0);
    assert.equal(screen.stopped, 1);
});

test("on-demand H264 and AV1 share the cap until dynacast pauses either encoder", async () => {
    function sender() {
        const layer = { active: true, maxBitrate: 8000000, maxFramerate: 60 };
        return {
            track: {}, layer, getParameters: () => ({ encodings: [{ ...layer }] }),
            async setParameters(params) { Object.assign(layer, params.encodings[0]); },
        };
    }
    const primary = sender(), backup = sender();
    const screen = await screenPublisher({ probe: async () => ({ supported: true, powerEfficient: false }) });
    const track = screen.track;
    track.sender = primary;
    track.simulcastCodecs = new Map();
    track.setSimulcastTrackSender = async (codec, sender) => track.simulcastCodecs.set(codec, { sender });
    track.setPublishingCodecs = async enabled => {
        backup.layer.active = enabled;
        return ["h264"];
    };
    await screen.start();
    assert.equal(primary.layer.maxBitrate, 8000000);
    await track.setSimulcastTrackSender("h264", backup);
    assert.deepEqual([primary.layer.maxBitrate, backup.layer.maxBitrate], [4000000, 4000000]);
    assert.deepEqual(await track.setPublishingCodecs(false), ["h264"]);
    assert.equal(primary.layer.maxBitrate, 8000000);
    await track.setPublishingCodecs(true);
    assert.equal(primary.layer.maxBitrate + backup.layer.maxBitrate, 8000000);
});

function activityChunk(frameId, total, offset, payload) {
    const bytes = new Uint8Array(16 + payload.length);
    const view = new DataView(bytes.buffer);
    view.setBigUint64(0, BigInt(frameId), false);
    view.setUint32(8, total, false);
    view.setUint32(12, offset, false);
    bytes.set(payload, 16);
    return bytes;
}

test("speaking updates follow active speaker events and ignore muted participants", async () => {
    const active = { identity: "2", sid: "PA_active", name: "Active", attributes: { voice: "active" },
        isMicrophoneEnabled: true, trackPublications: new Map(), getTrackPublication() {} };
    const muted = { identity: "3", sid: "PA_muted", name: "Muted", attributes: { voice: "muted" },
        isMicrophoneEnabled: true, trackPublications: new Map(), getTrackPublication() {} };
    const disabled = { identity: "4", sid: "PA_disabled", name: "Disabled", attributes: { voice: "active" },
        isMicrophoneEnabled: false, trackPublications: new Map(), getTrackPublication() {} };
    const { room, states } = await join({ remoteParticipants: new Map([[active.identity, active], [muted.identity, muted],
        [disabled.identity, disabled]]) });

    room.emit(RoomEvent.ActiveSpeakersChanged, [active, muted, disabled]);

    const participants = states.at(-1).participants;
    assert.equal(participants.find(person => person.identity === "2").speaking, true);
    assert.equal(participants.find(person => person.identity === "3").speaking, false);
    assert.equal(participants.find(person => person.identity === "4").speaking, false);

    room.emit(RoomEvent.ActiveSpeakersChanged, []);
    assert.equal(states.at(-1).participants.find(person => person.identity === "2").speaking, false);
});

test("a stalled sensitivity worklet still publishes the base microphone track", async () => {
    let expire, published, processor;
    const {room, media} = await join({initialVoiceMode:"active", globals:{
        AbortController, MediaStream: class {}, AudioWorkletNode: class {},
        setTimeout(fn, delay) { if (delay === 1000) expire = fn; },
    }});
    const base = {stop() {}};
    const node = () => ({connect() {}, disconnect() {}});
    const audioContext = {
        state:"running",
        audioWorklet: {addModule: () => new Promise(() => {})},
        createMediaStreamSource:node, createGain: () => ({...node(), gain:{value:1}}),
        createMediaStreamDestination: () => ({...node(), stream:{getAudioTracks: () => [base]}}),
    };
    const track = {getSettings: () => ({}), stop() {},
        async setProcessor(value) { processor = value; await processor.init({audioContext, track}); }};
    room.localParticipant.createTracks = async () => [track];
    room.localParticipant.publishTrack = async () => { published = processor.processedTrack; };
    const enabling = media.setMicrophoneEnabled(true);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(published, undefined);
    expire();
    await enabling;
    assert.equal(published, base);
    assert.equal(media.snapshot().sensitivityGateAvailable, false);
    await processor.destroy();
});

test("local sensitivity worklet reports speaking, resumes after processor restart, and releases on mute", async () => {
    let processor;
    const worklets = [];
    class AudioWorkletNodeMock {
        constructor(_context, name, options) {
            assert.equal(name, "driscord-input-sensitivity");
            this.options = options;
            this.port = { onmessage: null, messages: [], postMessage(value) { this.messages.push(value); } };
            this.disconnected = false;
            worklets.push(this);
        }
        connect() {}
        disconnect() { this.disconnected = true; }
    }
    const { room, media, states } = await join({ initialVoiceMode: "active", globals: {
        AbortController, MediaStream: class {}, AudioWorkletNode: AudioWorkletNodeMock,
    } });
    const node = () => ({ connect() {}, disconnect() {} });
    const audioContext = {
        state: "running",
        audioWorklet: { async addModule(url) { assert.equal(url, "/audio-sensitivity-worklet.js"); } },
        createMediaStreamSource: node,
        createGain: () => ({ ...node(), gain: { value: 1 } }),
        createMediaStreamDestination: () => ({ ...node(), stream: { getAudioTracks: () => [{ stop() {} }], getTracks: () => [{ stop() {} }] } }),
    };
    const track = { getSettings: () => ({}), stop() {},
        async setProcessor(value) { processor = value; await processor.init({ audioContext, track }); } };
    room.localParticipant.createTracks = async () => [track];
    room.localParticipant.publishTrack = async () => { room.localParticipant.isMicrophoneEnabled = true; };
    await media.setMicrophoneEnabled(true);
    const speaking = () => media.snapshot().participants[0].speaking;
    const before = states.length;
    const report = (target, levelDbfs, gateOpen, rms) => target.port.onmessage({ data: { levelDbfs, gateOpen, outputRms: rms } });
    report(worklets[0], -100, false, 0);
    assert.equal(speaking(), false);
    report(worklets[0], -20, true, 0.1);
    assert.equal(speaking(), true);
    report(worklets[0], -40, true, 0.02);
    assert.equal(speaking(), true);
    assert.equal(states.length, before + 1);
    report(worklets[0], -100, false, 0);
    assert.equal(speaking(), false);
    report(worklets[0], -20, true, 0.1);
    assert.equal(speaking(), true);
    await media.setVoiceMode("muted");
    assert.equal(speaking(), false);
    await processor.restart({ audioContext, track });
    assert.equal(worklets.length, 2);
    assert.equal(worklets[0].disconnected, true);
    report(worklets[1], -20, true, 0.1);
    assert.equal(speaking(), false);
    await media.setVoiceMode("active");
    report(worklets[1], -20, true, 0.1);
    assert.equal(speaking(), true);
    await media.setVoiceMode("muted");
    const activeWorklet = worklets.at(-1);
    const staleMessage = activeWorklet.port.onmessage;
    await processor.destroy();
    assert.equal(activeWorklet.disconnected, true);
    staleMessage({ data: { levelDbfs: -20, gateOpen: true, outputRms: 0.1 } });
    assert.equal(speaking(), false);
});

test("microphone processing updates supported device constraints while keeping the selected input", async () => {
    const { room, media } = await join({ globals: { AbortController, MediaStream: class {} } });
    const updates = [];
    let processor;
    let captured = { echoCancellation: true, noiseSuppression: true, autoGainControl: true };
    let constraints = { deviceId: { exact: "selected-input" }, channelCount: 1 };
    const node = () => ({ connect() {}, disconnect() {} });
    const audioContext = {
        createMediaStreamSource: node,
        createGain: () => ({ ...node(), gain: {} }),
        createMediaStreamDestination: () => ({ ...node(), stream: { getAudioTracks: () => [{ stop() {} }] } }),
        createAnalyser: () => ({ ...node(), getFloatTimeDomainData: data => data.fill(0) }),
    };
    const track = {
        getCapabilities: () => ({ echoCancellation: [true, false], noiseSuppression: [true, false], autoGainControl: [true, false] }),
        getSettings: () => captured,
        getConstraints: () => constraints,
        async applyConstraints(value) {
            updates.push(structuredClone(value));
            constraints = value;
            captured = { ...captured, ...value };
        },
        stop() {},
        async setProcessor(value) { processor = value; await processor.init({ audioContext, track }); },
    };
    room.localParticipant.createTracks = async () => [track];
    room.localParticipant.publishTrack = async () => { room.localParticipant.isMicrophoneEnabled = true; };
    media.setNoiseSuppression("off");
    try {
        await media.setMicrophoneEnabled(true);
        assert.deepEqual(updates, [{ deviceId: { exact: "selected-input" }, channelCount: 1, noiseSuppression: false }]);

        media.setAudioProcessing(false, false);
        await media.setNoiseSuppression("off");
        assert.deepEqual(updates.at(-1), {
            deviceId: { exact: "selected-input" }, channelCount: 1,
            noiseSuppression: false, echoCancellation: false, autoGainControl: false,
        });
        assert.equal(updates.length, 2);
        delete track.getCapabilities;
        media.setAudioProcessing(true, false);
        await media.setNoiseSuppression("off");
        assert.equal(captured.echoCancellation, true);
        assert.equal(captured.deviceId.exact, "selected-input");
    } finally {
        await processor?.destroy();
    }
});

test("microphone prefers system echo cancellation when available and preserves the user's switch", async () => {
    for (const behavior of ["supported", "rejected", "ignored"]) {
        const { room, media } = await join({ globals: { AbortController, MediaStream: class {} } });
        const node = () => ({ connect() {}, disconnect() {} });
        const audioContext = {
            createMediaStreamSource: node,
            createGain: () => ({ ...node(), gain: {} }),
            createMediaStreamDestination: () => ({ ...node(), stream: { getAudioTracks: () => [{ stop() {} }] } }),
        };
        let processor, captured;
        const requests = [];
        const track = {
            getCapabilities: () => ({ echoCancellation: [true, false, "remote-only", "all"], noiseSuppression: [true, false] }),
            getSettings: () => captured,
            getConstraints: () => ({ deviceId: { exact: "laptop-mic" }, ...captured }),
            async applyConstraints(value) {
                requests.push(value);
                if (value.echoCancellation === "all" && behavior === "rejected") throw new TypeError();
                captured = { ...value };
                if (value.echoCancellation === "all" && behavior === "ignored") captured.echoCancellation = true;
            },
            async setProcessor(value) { processor = value; await processor.init({ audioContext, track }); },
            stop() {},
        };
        room.localParticipant.createTracks = async ({ audio }) => {
            assert.equal(audio.echoCancellation, true);
            captured = { ...audio };
            return [track];
        };
        room.localParticipant.publishTrack = async () => {};
        try {
            await media.setMicrophoneEnabled(true);
            assert.equal(requests[0]?.echoCancellation, "all");
            const enabled = behavior === "supported" ? "all" : true;
            assert.equal(captured.echoCancellation, enabled);
            await media.setNoiseSuppression("off");
            assert.equal(captured.echoCancellation, enabled);
            assert.equal(captured.noiseSuppression, false);
            media.setAudioProcessing(false, true);
            await media.setNoiseSuppression("webrtc");
            assert.equal(captured.echoCancellation, false);
            media.setAudioProcessing(true, true);
            await media.setNoiseSuppression("webrtc");
            assert.equal(captured.echoCancellation, enabled);
            assert.ok(requests.every(value => value.deviceId.exact === "laptop-mic"));
        } finally {
            await processor?.destroy();
        }
    }
});

test("activity preview accepts JPEG chunks only from the requested identity, room and session", async () => {
    const owner = { identity: "2", sid: "PA_activity", attributes: {}, getTrackPublication() {}, trackPublications: new Map() };
    const { room, media } = await join({ remoteParticipants: new Map([[owner.identity, owner]]) });
    const packets = [];
    room.localParticipant.publishData = async (payload, options) => {
        packets.push({ payload: [...payload], ...structuredClone(options) });
    };
    const frames = [];
    await media.startActivityPreview("activity-chip", { identity: "2", activity: "app-1" }, frame => frames.push(frame));
    assert.deepEqual(packets[0], {
        payload: [1], topic: "driscord.preview.request.v2:app-1", reliable: true, destinationIdentities: ["2"],
    });

    const first = activityChunk(7, 6, 0, [0xff, 0xd8, 0x11]);
    const last = activityChunk(7, 6, 3, [0x22, 0xff, 0xd9]);
    const topic = "driscord.preview.image.v2:app-1";
    room.emit(RoomEvent.DataReceived, first, owner, 1, topic, undefined, "2");
    room.emit(RoomEvent.DataReceived, first, owner, 0, "driscord.preview.image.v2:another-app", undefined, "2");
    room.emit(RoomEvent.DataReceived, first, { ...owner, sid: "PA_old" }, 0, topic, undefined, "2");
    room.emit(RoomEvent.DataReceived, first, owner, 0, topic, undefined, "3");
    assert.equal(frames.length, 0);

    room.emit(RoomEvent.DataReceived, first, owner, 0, topic, undefined, "2");
    room.emit(RoomEvent.DataReceived, last, owner, 0, topic, undefined, "2");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(frames.length, 1);
    assert.equal(frames[0].type, "image/jpeg");
    assert.deepEqual([...new Uint8Array(await frames[0].arrayBuffer())], [0xff, 0xd8, 0x11, 0x22, 0xff, 0xd9]);
    const ack = packets.find(packet => packet.topic === "driscord.preview.ack.v2:app-1");
    assert.deepEqual(ack, {
        payload: [0, 0, 0, 0, 0, 0, 0, 7], topic: "driscord.preview.ack.v2:app-1",
        reliable: true, destinationIdentities: ["2"],
    });

    media.stopActivityPreview("activity-chip");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(packets.at(-1).topic, "driscord.preview.request.v2:app-1");
    assert.deepEqual(packets.at(-1).payload, [0]);
    assert.equal(frames.length, 1);
});

test("activity preview with a token uses a separate unsubscribed room", async () => {
    const owner = { identity: "2", sid: "PA_activity", trackPublications: new Map() };
    const rooms = [];
    class PreviewRoom extends EventEmitter {
        constructor() {
            super();
            rooms.push(this);
            this.state = "disconnected";
            this.remoteParticipants = new Map([[owner.identity, owner]]);
            this.localParticipant = {
                identity: "viewer", publishData: async (bytes, options) => { this.lastData = [bytes[0], options]; },
            };
        }
        async connect(url, token, options) {
            this.url = url;
            this.token = token;
            this.options = options;
            this.state = "connected";
        }
        async dispose() { this.disposed = true; this.state = "disconnected"; }
    }
    const window = new EventTarget();
    window.LivekitClient = {
        Room: PreviewRoom, RoomEvent, DataPacket_Kind: { RELIABLE: 0 },
        DisconnectReason, Track: { Source: {} },
    };
    vm.runInNewContext(source, {
        window, URL, navigator: {}, location: new URL("http://127.0.0.1/"),
        Blob, Uint8Array, setInterval, clearInterval, setTimeout, clearTimeout,
        document: { createElement: () => ({ style: {}, setAttribute() {} }) },
    });
    const media = window.driscordMedia;
    const frames = [];
    await media.startActivityPreview("activity-token", { identity: "2", activity: "app-2", token: "preview-token" }, frame => frames.push(frame));
    assert.equal(rooms.length, 1);
    assert.equal(rooms[0].token, "preview-token");
    assert.equal(new URL(rooms[0].url).pathname, "/gateway/livekit");
    assert.deepEqual(structuredClone(rooms[0].options), { autoSubscribe: false, maxRetries: 0 });
    assert.deepEqual(structuredClone(rooms[0].lastData), [1, {
        topic: "driscord.preview.request.v2:app-2", reliable: true, destinationIdentities: ["2"],
    }]);
    const jpeg = activityChunk(1, 4, 0, [0xff, 0xd8, 0xff, 0xd9]);
    rooms[0].emit(RoomEvent.DataReceived, jpeg, owner, 0,
        "driscord.preview.image.v2:app-2", undefined, "2");
    assert.equal(frames.length, 1);
    media.stopActivityPreview("activity-token");
    await new Promise(resolve => setImmediate(resolve));
    assert(rooms[0].disposed);
    assert.equal(rooms[0].lastData[0], 0);
});

test("hover preview subscribes only to its publisher and releases both rooms on exit", async () => {
    const rooms = [], requests = [], intervals = new Set();
    const screen = {source: "screen_share"};
    const owner = {identity: "2", sid: "PA_test", getTrackPublication: () => screen, trackPublications: new Map()};
    class Room extends EventEmitter {
        constructor() {
            super();
            rooms.push(this);
            this.remoteParticipants = new Map([[owner.identity, owner]]);
            this.localParticipant = {publishData: async (bytes, options) => {
                requests.push([bytes[0], options.destinationIdentities[0]]);
            }};
        }
        async connect(url, token, options) {
            this.path = new URL(url).pathname;
            this.options = options;
        }
        async dispose() { this.closed = true; }
    }
    const window = new EventTarget();
    window.LivekitClient = {Room, RoomEvent, Track: {Source: {ScreenShare: "screen_share", Camera: "camera"}, Kind: {Video:"video"}}};
    vm.runInNewContext(source, {
        window, URL, navigator: {}, location: new URL("http://127.0.0.1/"),
        setInterval(fn) { intervals.add(fn); return fn; }, clearInterval: id => intervals.delete(id),
        setTimeout, clearTimeout,
        document: { createElement: () => ({isConnected:true, style:{}, setAttribute(){}, append(){}, remove(){}}) },
    });
    const media = window.driscordMedia;
    const access = {identity: "2", peer: "PA_test", token: "test"};
    await media.startDetachedScreenPreview("hover",access);
    assert.deepEqual(rooms.map(room => room.path), ["/gateway/livekit", "/gateway/livekit/preview-video"]);
    assert(rooms.every(room => !room.options.autoSubscribe));
    assert.deepEqual(requests, [[1,"2"]]);
    let subscriptions = 0;
    const publication = {source:"camera",kind:"video",setSubscribed: () => ++subscriptions};
    const track = { attach() {}, detach() { this.detached = true; } };
    rooms[1].emit(RoomEvent.TrackPublished,publication,{identity:"3"});
    rooms[1].emit(RoomEvent.TrackPublished,publication,owner);
    assert.equal(subscriptions,1);
    rooms[1].emit(RoomEvent.TrackSubscribed,track,publication,owner);
    assert(media.screenPreviewElement("2","hover")?.muted);
    assert.equal(media.screenPreviewElement("2"),null);
    media.stopDetachedScreenPreview("hover");
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(requests, [[1,"2"],[0,"2"]]);
    assert.equal(intervals.size,0);
    assert.equal(media.screenPreviewElement("2","hover"),null);
    assert(track.detached && rooms.every(room => room.closed));

    await media.startDetachedScreenPreview("stale",{...access,peer:"PA_old"});
    assert.equal(rooms.length,3);
    assert(rooms[2].closed);
    assert.equal(requests.length,2);
});

test("browser calls still work when Web Locks are unavailable", async () => {
    const { media } = await join();
    media.watchCall("account-1", () => {});
    assert.equal(await media.claimCall({ account: "account-1", server: "server-1", channel: "channel-1", transfer: false }), true);
    media.releaseCall();
});

test("a frozen tab cannot hold a queued join forever or grant it after timeout", async () => {
    let expire, pending, available = false;
    let channel, transfer, transfers = 0, now = 100;
    const {media} = await join({globals:{
        Date: class extends Date { static now() { return now; } },
        BroadcastChannel: class {
            constructor() { channel = this; }
            postMessage(data) { if (data.request === "transfer") transfer = data; }
            close() {}
        },
        AbortController, crypto: {randomUUID: () => "call-lease"},
        navigator: {locks: {request: async (_, options, grant) => {
            if (options.ifAvailable) return grant(available ? {} : null);
            pending = options.signal;
            return new Promise((_, reject) => pending.addEventListener("abort", reject, {once:true}));
        }}},
        setTimeout(fn, ms) { if (ms !== 5000) return setTimeout(fn, ms); expire = fn; },
    }});
    const request = {account:"7", server:"1", channel:"2", transfer:true};
    media.watchCall("7", () => { ++transfers; });
    channel.onmessage({data:{owner:"call-lease", state:{connection:"connected"}}});
    const first = media.claimCall(request);
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(pending && !pending.aborted);
    assert.equal(transfer.expiresAt, now + 5000);
    now += 5000;
    expire();
    assert.equal(await first, false);
    assert.equal(pending.aborted, true);
    available = true;
    assert.equal(await media.claimCall(request), true);
    channel.onmessage({data:transfer});
    assert.equal(transfers, 0);
    channel.onmessage({data:{...transfer, expiresAt:now + 5000}});
    assert.equal(transfers, 1);
    media.releaseCall();
});

test("a stalled SDK download expires and the next attempt can load it", async () => {
    let expire, script, removed = 0;
    const window = new EventTarget();
    vm.runInNewContext(source, {
        window, navigator:{}, location:new URL("https://example.test/"), URL,
        setInterval, clearInterval, clearTimeout, setTimeout(fn) { expire = fn; },
        document:{
            createElement: () => ({style:{}, setAttribute(){}, remove(){ ++removed; }}),
            head:{append(node){ script = node; }},
        },
    });
    const first = window.driscordMedia.ready();
    expire();
    await assert.rejects(first, /could not be loaded/);
    assert.equal(removed, 1);
    const retry = window.driscordMedia.ready();
    window.LivekitClient = {};
    script.onload();
    assert.equal(await retry, window.LivekitClient);
});

test("call notifications play original wav assets with desktop voice and stream transitions", async () => {
    const remote = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media, fetchedSounds, playedSounds } = await join({
        remoteParticipants: new Map([[remote.identity, remote]]), audioMocks: true, initialVoiceMode: "active",
    });
    await new Promise(resolve => setTimeout(resolve, 10));
    await media.setVoiceMode("muted");
    await new Promise(resolve => setTimeout(resolve, 10));
    await media.setVoiceMode("deafened");
    await new Promise(resolve => setTimeout(resolve, 10));
    await media.setVoiceMode("muted");
    await new Promise(resolve => setTimeout(resolve, 10));
    room.emit(RoomEvent.TrackPublished, { source: "screen_share" }, remote);
    await new Promise(resolve => setTimeout(resolve, 10));
    room.emit(RoomEvent.TrackUnpublished, { source: "screen_share" }, remote);
    await new Promise(resolve => setTimeout(resolve, 10));
    await media.leave(false);
    await media.setVoiceMode("active");
    await new Promise(resolve => setTimeout(resolve, 10));
    assert.deepEqual(fetchedSounds, ["/user_join.wav", "/mute.wav", "/deafen.wav", "/undeafen.wav",
        "/stream_started.wav", "/stream_ended.wav", "/unmute.wav"]);
    assert.deepEqual(playedSounds, fetchedSounds);
});

test("AFK plays the channel leave sound once even with a muted microphone", async () => {
    const { room, media, playedSounds } = await join({ audioMocks: true, initialVoiceMode: "muted" });
    room.changeState("disconnected");
    room.emit(RoomEvent.Disconnected, DisconnectReason.USER_UNAVAILABLE);
    await media.leave();
    await media.leave();
    await new Promise(resolve => setTimeout(resolve, 10));
    assert.equal(playedSounds.filter(sound => sound === "/user_leave.wav").length, 1);
});

for (const [reason, cause] of [
    [DisconnectReason.DUPLICATE_IDENTITY, "sessionReplaced"],
    [DisconnectReason.USER_UNAVAILABLE, "afk"],
    [DisconnectReason.PARTICIPANT_REMOVED, "removed"],
    [DisconnectReason.ROOM_DELETED, "roomDeleted"],
    [undefined, ""],
]) {
    test(`Qt receives a single disconnect with the LiveKit cause (${cause || "transient"})`, async () => {
        const { room, reports } = await join();
        // LiveKit 2.26 changes state before emitting the reason, in the same turn.
        room.changeState("disconnected");
        room.emit(RoomEvent.Disconnected, reason);
        assert.equal(reports.length, 1);
        assert.equal(reports[0].connection, "disconnected");
        assert.equal(reports[0].disconnectReason, reason ?? null);
        assert.equal(reports[0].disconnectCause, cause);
    });
}

test("a server removal during connect reaches Qt before the join failure", async () => {
    const { reports } = await join({
        duringConnect(room) {
            room.changeState("connecting");
            room.changeState("disconnected");
            room.emit(RoomEvent.Disconnected, DisconnectReason.PARTICIPANT_REMOVED);
            throw new Error("join cancelled");
        },
    });
    const first = reports.find(detail => detail.connection === "disconnected");
    assert.equal(first.disconnectCause, "removed");
    assert.ok(!first.failed);
});

function microphonePeer() {
    const requests = [];
    const mic = {
        source: "microphone", trackSid: "mic2", isDesired: false, isMuted: false,
        setSubscribed(value) { this.isDesired = value; requests.push(value); },
    };
    const peer = {
        identity: "2", attributes: {}, isMicrophoneEnabled: true,
        trackPublications: new Map([[mic.trackSid, mic]]),
        getTrackPublication(source) { if (source === mic.source) return mic; },
    };
    const remoteParticipants = new Map([[peer.identity, peer]]);
    function duringConnect(room) {
        room.changeState("connecting");
        room.emit(RoomEvent.SignalConnected);
        assert.deepEqual(requests, [true], "voice requested before transport is connected");
        room.changeState("connected");
    }
    return { remoteParticipants, duringConnect, requests, mic, peer };
}

test("request existing microphones during signaling and mark connected on attachment, without waiting for speech", async () => {
    const setup = microphonePeer();
    const { room, media, reports } = await join(setup);
    assert.deepEqual(setup.requests, [true]);
    assert.ok(reports.every(detail => !detail.connected));
    assert.equal(media.snapshot().connection, "connecting");
    const steps = [];
    const track = { kind: "audio", mediaStreamTrack: { getSettings: () => ({}) },
        attach() { steps.push("attached"); }, setVolume(volume) { steps.push(volume); }, detach() {} };
    room.emit(RoomEvent.TrackSubscribed, track, setup.mic, setup.peer);
    assert.equal(reports.at(-1).connection, "connected");
    assert.deepEqual(steps, ["attached", 1]);
    room.emit(RoomEvent.TrackUnsubscribed, track, setup.mic);
    assert.ok(media.snapshot().connected, "later changes do not restart the join");
    room.changeState("reconnecting");
    room.changeState("connected");
    room.emit(RoomEvent.Reconnected);
    assert.deepEqual(setup.requests, [true, true], "resume reissues the request");
    await media.leave();
});

test("audio arriving during connect waits for output routing and drops withdrawn tracks", async () => {
    for (const withdrawn of [false, true]) {
        const setup = microphonePeer();
        let attached = false;
        const track = { kind: "audio", mediaStreamTrack: { getSettings: () => ({}) },
            attach() { attached = true; }, setVolume() {}, detach() {} };
        const { media } = await join({ ...setup, duringConnect(room) {
            setup.duringConnect(room);
            setup.mic.track = track;
            room.emit(RoomEvent.TrackSubscribed, track, setup.mic, setup.peer);
            assert.equal(attached, false);
            if (withdrawn) {
                room.emit(RoomEvent.TrackUnsubscribed, track, setup.mic);
                room.remoteParticipants.clear();
            }
        } });
        assert.equal(attached, !withdrawn);
        assert.equal(media.snapshot().connected, true);
        await media.leave();
    }
});

test("voice startup does not wait for muted, disallowed, departed or deafened audio", async () => {
    for (const reason of ["muted", "disallowed", "left", "deafened"]) {
        const setup = microphonePeer();
        if (reason === "muted") setup.mic.isMuted = true;
        if (reason === "disallowed") setup.mic.permissionStatus = "not_allowed";
        const { room, media } = await join({ ...setup, initialVoiceMode: reason === "deafened" ? "deafened" : "muted" });
        if (reason === "left") {
            assert.equal(media.snapshot().connected, false);
            room.remoteParticipants.clear();
            room.emit(RoomEvent.ParticipantDisconnected, setup.peer);
        }
        assert.equal(media.snapshot().connected, true, reason);
        await media.leave();
    }
});

test("missing remote audio is bounded and a previous join cannot make the next room green", async () => {
    const setup = microphonePeer();
    const deadlines = [];
    const { media } = await join({ ...setup, globals: {
        setTimeout(callback, ms) {
            if (ms !== 3000) return setTimeout(callback, ms);
            deadlines.push(callback);
            return deadlines.length;
        },
    } });
    assert.equal(media.snapshot().connection, "connecting");
    await media.leave();
    setup.mic.isDesired = false;
    setup.requests.length = 0;
    await media.join({ token: "next", url: "ws://127.0.0.1" }, { autoSubscribe: false, microphone: false });
    assert.equal(deadlines.length, 2);
    deadlines[0]();
    assert.equal(media.snapshot().connection, "connecting");
    deadlines[1]();
    assert.equal(media.snapshot().connection, "connected");
    await media.leave();
});

test("a resumed call restores only the requested screen subscriptions", async () => {
    const subscriptions = [];
    const peers = new Map(["2", "3"].map(identity => {
        const publication = { source: "screen_share", setSubscribed(value) { subscriptions.push([identity, value]); } };
        return [identity, { identity, attributes: {}, getTrackPublication() {},
            trackPublications: new Map([["screen", publication]]) }];
    }));
    const { room, reports } = await join({ remoteParticipants: peers, watching: ["2"] });
    assert.equal(room.options.websocketTimeout, 15000);
    assert.equal(room.options.peerConnectionTimeout, 15000);
    subscriptions.length = 0;
    room.changeState("signalReconnecting");
    room.changeState("connected");
    room.emit(RoomEvent.Reconnected);
    assert.deepEqual(reports.map(detail => detail.connection), ["signalReconnecting", "connected"]);
    assert.deepEqual(subscriptions, [["2", true], ["3", false]]);
});

test("only the floating screen is pinned while its window opens and until it closes", async () => {
    const peers = new Map(["2", "3"].map(identity => {
        const screen = { trackSid: "screen-" + identity, source: "screen_share", setSubscribed() {}, setEnabled() {} };
        return [identity, { identity, attributes: {}, trackPublications: new Map([[screen.source, screen]]),
            getTrackPublication(source) { return this.trackPublications.get(source); } }];
    }));
    const { media, room } = await join({ remoteParticipants: peers, watching: ["2", "3"],
        beforeJoin(_, window) { window.documentPictureInPicture = { requestWindow: () => new Promise(() => {}) }; },
    });
    for (const peer of peers.values()) {
        const track = { kind: "video", mediaStreamTrack: { getSettings: () => ({}) },
            attach(element) { element.videoWidth = 640; }, detach() {} };
        room.emit(RoomEvent.TrackSubscribed, track, peer.getTrackPublication("screen_share"), peer);
    }
    assert.equal(media.pictureInPictureActive("2"), false);
    assert.ok(media.openPictureInPicture("u:2"));
    assert.equal(media.pictureInPictureActive("2"), true);
    assert.equal(media.pictureInPictureActive("3"), false);
    assert.ok(media.openPictureInPicture("u:3"));
    assert.equal(media.pictureInPictureActive("2"), false);
    assert.equal(media.pictureInPictureActive("3"), true);
    await media.watch("3", false);
    assert.equal(media.pictureInPictureActive("3"), false);
});

test("Space monitors receive only screen video and never end an explicit stream watch", async () => {
    const video = { source:"screen_share", trackSid:"live", setSubscribed(value) { this.subscribed = value; },
        setEnabled(value) { this.enabled = value; } };
    const audio = { source:"screen_share_audio", trackSid:"sound", setSubscribed(value) { this.subscribed = value; } };
    const peer = {identity:"2", attributes:{}, trackPublications:new Map([[video.source,video],[audio.source,audio]]),
        getTrackPublication(source) { return this.trackPublications.get(source); }};
    const {media,room} = await join({remoteParticipants:new Map([[peer.identity,peer]])});
    const cards = new Set();
    media.mount({append(card) {
        cards.add(card);
        card.remove = () => cards.delete(card);
    }});
    const visible = new Set(["2"]), hidden = new Set();
    media.setMonitorScreens(visible);
    assert.deepEqual([video.subscribed,video.enabled,audio.subscribed],[true,true,false]);
    assert.equal(room.localParticipant.attributes.watching,undefined);
    assert.equal(media.monitorStream("2"),null);
    const stream = {};
    const track = {kind:"video",mediaStreamTrack:{getSettings:()=>({})},
        attach(element) { element.srcObject=stream; },detach() {}};
    room.emit(RoomEvent.TrackSubscribed, track, video, peer);
    assert.equal(media.monitorStream("2"),stream);
    peer.trackPublications.set(video.source,{...video,trackSid:"next"});
    assert.equal(media.monitorStream("2"),null,"a replacement must not expose the old frame");
    peer.trackPublications.set(video.source,video);
    assert.equal(media.screenPreviewElement("2"),null);
    assert.equal(cards.size,0);
    await media.watch("2",true);
    assert.equal(cards.size,1);
    let volume;
    const sound = {kind:"audio", mediaStreamTrack:{getSettings:()=>({})}, attach() {}, detach() {},
        setVolume(value) { volume = value; }};
    room.emit(RoomEvent.TrackSubscribed, sound, audio, peer);
    assert.ok(volume > 0);
    media.setViewport("2","screen_share",640,360);
    media.setMonitorScreens(hidden);
    assert.deepEqual([video.subscribed,video.enabled,audio.subscribed],[true,true,true]);
    assert.equal(room.localParticipant.attributes.watching,'["2"]');
    media.setMonitorScreens(visible);
    media.setViewport("2","screen_share",0,0);
    const stopping = media.watch("2",false);
    assert.equal(volume,0);
    assert.equal(cards.size,0);
    await stopping;
    assert.equal(media.monitorStream("2"),stream);
    volume = undefined;
    room.emit(RoomEvent.TrackSubscribed, sound, audio, peer);
    assert.equal(volume,0);
    assert.deepEqual([video.subscribed,video.enabled,audio.subscribed],[true,true,false]);
    media.setMonitorScreens(hidden);
    assert.deepEqual([video.subscribed,video.enabled,audio.subscribed],[false,false,false]);
    room.emit(RoomEvent.TrackUnsubscribed, track, video, peer);
    assert.equal(media.monitorStream("2"),null);
});

test("camera subscriptions stay independent from screen video and audio watching", async () => {
    const subscriptions = [];
    const publications = new Map([
        ["camera", { source: "camera", setSubscribed(value) { subscriptions.push(["camera", value]); } }],
        ["screen", { source: "screen_share", setSubscribed(value) { subscriptions.push(["screen", value]); } }],
        ["screen-audio", { source: "screen_share_audio", setSubscribed(value) {
            subscriptions.push(["screen-audio", value]);
        } }],
    ]);
    const peer = {
        identity: "2", attributes: {}, trackPublications: publications,
        getTrackPublication(source) { return [...publications.values()].find(item => item.source === source); },
    };
    const { media, room } = await join({ remoteParticipants: new Map([[peer.identity, peer]]) });

    subscriptions.length = 0;
    media.setCameraDisabled(peer.identity, true);
    assert.deepEqual(subscriptions, [["camera", false], ["screen", false], ["screen-audio", false]]);

    subscriptions.length = 0;
    await media.watch(peer.identity, true);
    assert.deepEqual(subscriptions, [["camera", false], ["screen", true], ["screen-audio", true]]);
    assert.equal(room.localParticipant.attributes.watching, '["2"]');

    subscriptions.length = 0;
    await media.watch(peer.identity, false);
    assert.deepEqual(subscriptions, [["camera", false], ["screen", false], ["screen-audio", false]]);
    assert.equal(room.localParticipant.attributes.watching, "[]");

    subscriptions.length = 0;
    media.setCameraDisabled(peer.identity, false);
    assert.deepEqual(subscriptions, [["camera", true], ["screen", false], ["screen-audio", false]]);
});

test("the viewer learns when a screen stops even without a subscription", async () => {
    const screen = { source: "screen_share", setSubscribed(value) { assert.equal(value, false); } };
    const peer = {
        identity: "2", attributes: {}, isScreenShareEnabled: true,
        trackPublications: new Map([["screen", screen]]), getTrackPublication() {},
    };
    const { room, media, reports } = await join({ remoteParticipants: new Map([[peer.identity, peer]]) });
    assert.equal(media.snapshot().participants[1].screenSharing, true);
    peer.trackPublications.clear();
    peer.isScreenShareEnabled = false;
    room.emit(RoomEvent.TrackUnpublished, screen, peer);
    assert.equal(reports.at(-1)?.participants[1].screenSharing, false);
});

test("subscriber filters video/AV1 on software MediaCapabilities and preserves AV1 on hardware decode", async () => {
    const codecs = [
        { mimeType: "video/AV1", clockRate: 90000, sdpFmtpLine: "profile=0" },
        { mimeType: "video/rtx", clockRate: 90000 },
        { mimeType: "video/H264", clockRate: 90000, sdpFmtpLine: "profile-level-id=42001f;packetization-mode=1" },
        { mimeType: "video/VP9", clockRate: 90000 },
        { mimeType: "video/VP8", clockRate: 90000 },
    ];
    const offerSdp = [
        "v=0",
        "m=video 9 UDP/TLS/RTP/SAVPF 96 97 98 99",
        "a=mid:1",
        "a=rtpmap:96 AV1/90000",
        "a=rtpmap:97 rtx/90000",
        "a=rtpmap:98 H264/90000",
        "a=rtpmap:99 rtx/90000",
    ].join("\r\n");

    for (const powerEfficient of [false, true]) {
        const applied = [];
        const engine = new EventEmitter();
        const subscriber = {
            getRemoteDescription: () => ({ type: "offer", sdp: offerSdp }),
            getTransceivers: () => [{
                mid: "1",
                direction: "recvonly",
                receiver: { track: { kind: "video" } },
                setCodecPreferences(list) { applied.push(Array.from(list, c => c.mimeType)); },
            }],
            async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
        };
        const { media } = await join({
            duringConnect(room) {
                room.engine = engine;
                engine.pcManager = { subscriber };
                room.emit(RoomEvent.SignalConnected);
                engine.emit("transportsCreated", {}, subscriber);
                room.changeState("connected");
            },
            globals: {
                RTCRtpReceiver: { getCapabilities: () => ({ codecs }) },
                navigator: {
                    mediaCapabilities: {
                        decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient }),
                    },
                },
            },
        });
        await subscriber.createAndSetAnswer();
        if (powerEfficient) {
            assert.equal(applied.length, 0);
        } else {
            assert.deepEqual(applied, [["video/H264", "video/VP9", "video/VP8", "video/rtx"]]);
        }
        await media.leave(false);
    }
});

test("subscriber dynamically switches away from lagging AV1 screen share without flapping", async () => {
    const codecs = [
        { mimeType: "video/AV1", clockRate: 90000 },
        { mimeType: "video/H264", clockRate: 90000 },
        { mimeType: "video/rtx", clockRate: 90000 },
    ];
    const offerSdp = "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96 98\r\na=mid:1\r\na=rtpmap:96 AV1/90000\r\na=rtpmap:98 H264/90000";
    const applied = [];
    const subscriptions = [];
    const intervals = [];
    const engine = new EventEmitter();
    const subscriber = {
        getRemoteDescription: () => ({ type: "offer", sdp: offerSdp }),
        getTransceivers: () => [{
            mid: "1",
            direction: "recvonly",
            receiver: { track: { kind: "video" } },
            setCodecPreferences(list) { applied.push(Array.from(list, c => c.mimeType)); },
        }],
        async createAndSetAnswer() { return { type: "answer", sdp: "v=0" }; },
    };
    const screenPub = {
        trackSid: "TR_av1_screen",
        source: "screen_share",
        setSubscribed(value) { subscriptions.push(value); },
    };
    const peer = {
        identity: "2",
        name: "Streamer",
        attributes: {},
        isScreenShareEnabled: true,
        trackPublications: new Map([[screenPub.trackSid, screenPub]]),
        getTrackPublication(source) { return source === "screen_share" ? screenPub : undefined; },
    };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        watching: [peer.identity],
        duringConnect(activeRoom) {
            activeRoom.engine = engine;
            engine.pcManager = { subscriber };
            activeRoom.emit(RoomEvent.SignalConnected);
            engine.emit("transportsCreated", {}, subscriber);
            activeRoom.changeState("connected");
        },
        globals: {
            RTCRtpReceiver: { getCapabilities: () => ({ codecs }) },
            navigator: {
                mediaCapabilities: {
                    decodingInfo: async () => ({ supported: true, smooth: true, powerEfficient: true }),
                },
            },
            setInterval(fn) {
                const handle = { fn, cleared: false, unref() {} };
                intervals.push(handle);
                return handle;
            },
            clearInterval(handle) { if (handle) handle.cleared = true; },
        },
    });
    subscriptions.length = 0;

    let step = 0;
    const reports = [
        { timestamp: 1000, bytesReceived: 1000, framesReceived: 60, framesDecoded: 60, framesDropped: 0, totalDecodeTime: 0.4 },
        { timestamp: 3000, bytesReceived: 100000, framesReceived: 120, framesDecoded: 120, framesDropped: 0, totalDecodeTime: 2.2 },
        { timestamp: 5000, bytesReceived: 200000, framesReceived: 180, framesDecoded: 180, framesDropped: 0, totalDecodeTime: 4.0 },
        { timestamp: 7000, bytesReceived: 300000, framesReceived: 240, framesDecoded: 240, framesDropped: 0, totalDecodeTime: 5.8 },
    ];
    const track = {
        kind: "video",
        mediaStreamTrack: { getSettings: () => ({ width: 1920, height: 1080, frameRate: 30 }) },
        attach() {},
        detach() {},
        async getRTCStatsReport() {
            const current = reports[Math.min(step++, reports.length - 1)];
            return new Map([
                ["codec-av1", { id: "codec-av1", type: "codec", mimeType: "video/AV1" }],
                ["rtp-video", { id: "rtp-video", type: "inbound-rtp", kind: "video", codecId: "codec-av1", active: true, ...current }],
            ]);
        },
    };
    room.emit(RoomEvent.TrackSubscribed, track, screenPub, peer);
    assert.equal(intervals.length, 1);

    for (let i = 0; i < 4; i++) {
        intervals[0].fn();
        await new Promise(resolve => setImmediate(resolve));
    }
    assert.equal(intervals[0].cleared, true);
    assert.deepEqual(applied, [["video/H264", "video/rtx"]]);
    assert.deepEqual(subscriptions, [false]);

    await new Promise(resolve => setTimeout(resolve, 180));
    assert.deepEqual(subscriptions, [false, true]);

    // Subsequent renegotiation stays on non-AV1 without flapping back.
    await subscriber.createAndSetAnswer();
    assert.deepEqual(applied, [["video/H264", "video/rtx"], ["video/H264", "video/rtx"]]);
    await media.leave(false);
});

test("room uses webAudioMix false and openRoomAudio requests 48kHz playback with graceful fallback", async () => {
    const constructed = [];
    class RecordingAudioContext {
        constructor(options) {
            constructed.push(options ?? null);
            this.state = "running";
            this.sampleRate = options?.sampleRate ?? 48000;
            this.destination = {};
        }
        async close() { this.state = "closed"; }
    }
    const { room, media } = await join({
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: { AudioContext: RecordingAudioContext },
    });
    assert.equal(room.roomOptions.webAudioMix, false);
    assert.deepEqual(structuredClone(constructed), [{ sampleRate: 48000, latencyHint: "playback" }]);
    await media.leave(false);

    // Fallback 1: browser rejects sampleRate -> falls back to { latencyHint: "playback" }.
    const attempts1 = [];
    class FallbackLatencyContext {
        constructor(options) {
            attempts1.push(options ?? null);
            if (options?.sampleRate) throw new Error("Unsupported sampleRate");
            this.state = "running";
            this.destination = {};
        }
        async close() { this.state = "closed"; }
    }
    const second = await join({
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: { AudioContext: FallbackLatencyContext },
    });
    assert.equal(second.room.roomOptions.webAudioMix, false);
    assert.deepEqual(structuredClone(attempts1), [
        { sampleRate: 48000, latencyHint: "playback" },
        { latencyHint: "playback" },
    ]);
    await second.media.leave(false);

    // Fallback 2: browser rejects all options -> falls back to new AudioContext().
    const attempts2 = [];
    class FallbackBareContext {
        constructor(options) {
            attempts2.push(options ?? null);
            if (options) throw new Error("Options unsupported");
            this.state = "running";
            this.destination = {};
        }
        async close() { this.state = "closed"; }
    }
    const third = await join({
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: { AudioContext: FallbackBareContext },
    });
    assert.equal(third.room.roomOptions.webAudioMix, false);
    assert.deepEqual(structuredClone(attempts2), [
        { sampleRate: 48000, latencyHint: "playback" },
        { latencyHint: "playback" },
        null,
    ]);
    await third.media.leave(false);
});

test("remote voice and screen audio use native audio up to 100% and lazy WebAudio boost only above 100%", async () => {
    const contexts = [];
    const events = [];
    class TrackingAudioContext {
        constructor(options) {
            this.options = options;
            this.state = "running";
            this.sampleRate = options?.sampleRate ?? 48000;
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
            this.resumed = 0;
            contexts.push(this);
        }
        createMediaStreamSource(stream) {
            const node = {
                stream, connectedTo: [], disconnected: false,
                connect(target) { this.connectedTo.push(target); return target; },
                disconnect() { this.disconnected = true; events.push("source.disconnect"); },
            };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = {
                gain: { value: 1 }, connectedTo: [], disconnected: false,
                connect(target) { this.connectedTo.push(target); return target; },
                disconnect() { this.disconnected = true; events.push("gain.disconnect"); },
            };
            this.gains.push(node);
            return node;
        }
        async resume() { this.resumed++; this.state = "running"; }
        async close() { this.state = "closed"; events.push("context.close"); }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media, createdElements } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        watching: ["2"],
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AudioContext: TrackingAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });
    const playbackCtx = contexts[0];
    assert.deepEqual(structuredClone(playbackCtx.options), { sampleRate: 48000, latencyHint: "playback" });

    const voiceVolumes = [];
    const voiceTrack = {
        kind: "audio", mediaStreamTrack: { id: "mic-2", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {},
        setVolume(v) { assert.ok(v >= 0 && v <= 1, `native volume must stay in [0,1], got ${v}`); voiceVolumes.push(v); },
    };
    const voicePub = { trackSid: "TR_voice_2", source: "microphone" };
    room.emit(RoomEvent.TrackSubscribed, voiceTrack, voicePub, peer);

    const screenVolumes = [];
    const screenAudioTrack = {
        kind: "audio", mediaStreamTrack: { id: "scr-2", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {},
        setVolume(v) { assert.ok(v >= 0 && v <= 1, `native volume must stay in [0,1], got ${v}`); screenVolumes.push(v); },
    };
    const screenAudioPub = { trackSid: "TR_scr_audio_2", source: "screen_share_audio" };
    room.emit(RoomEvent.TrackSubscribed, screenAudioTrack, screenAudioPub, peer);

    const voiceEl = voiceTrack.el;
    const screenEl = screenAudioTrack.el;
    assert.ok(createdElements.includes(voiceEl) && createdElements.includes(screenEl));

    // At 100%, both voice and screen audio use native <audio> with zero WebAudio boost nodes.
    assert.equal(voiceEl.volume, 1);
    assert.equal(voiceEl.muted, false);
    assert.equal(screenEl.volume, 1);
    assert.equal(screenEl.muted, false);
    assert.equal(playbackCtx.sources.length, 0);
    assert.equal(playbackCtx.gains.length, 0);

    // Lowering to 60% and muting stay strictly native.
    media.setPeerSound("2", "voice", 0.6, false);
    assert.equal(voiceEl.volume, 0.6);
    assert.equal(voiceEl.muted, false);
    assert.equal(playbackCtx.sources.length, 0);

    media.setPeerSound("2", "voice", 0.6, true);
    assert.equal(voiceEl.volume, 0);
    assert.equal(voiceEl.muted, true);
    assert.equal(playbackCtx.sources.length, 0);

    // Boosting voice above 100% creates one boost chain and mutes native <audio> to prevent double audio.
    media.setPeerSound("2", "voice", 1.5, false);
    assert.equal(playbackCtx.sources.length, 1);
    assert.equal(playbackCtx.gains.length, 1);
    assert.equal(playbackCtx.sources[0].stream.tracks[0], voiceTrack.mediaStreamTrack);
    assert.equal(playbackCtx.sources[0].connectedTo[0], playbackCtx.gains[0]);
    assert.equal(playbackCtx.gains[0].connectedTo[0], playbackCtx.destination);
    assert.equal(playbackCtx.gains[0].gain.value, 1.5);
    assert.equal(voiceEl.muted, true);
    assert.equal(voiceEl.volume, 0);
    assert.equal(voiceVolumes.at(-1), 0);

    // Updating boosted gain reuses the existing nodes without recreation.
    media.setPeerSound("2", "voice", 1.85, false);
    assert.equal(playbackCtx.sources.length, 1);
    assert.equal(playbackCtx.gains.length, 1);
    assert.equal(playbackCtx.gains[0].gain.value, 1.85);
    assert.equal(voiceEl.muted, true);
    assert.equal(voiceEl.volume, 0);

    // startAudio restores muted state on boosted tracks even if LiveKit unmutes attached elements.
    playbackCtx.state = "suspended";
    room.startAudio = async () => { voiceEl.muted = false; screenEl.muted = false; };
    await media.startAudio();
    assert.equal(playbackCtx.state, "running");
    assert.equal(voiceEl.muted, true);
    assert.equal(voiceEl.volume, 0);
    assert.equal(screenEl.muted, false);
    assert.equal(screenEl.volume, 1);

    // Lowering voice back to <= 100% disconnects boost nodes and restores native <audio>.
    media.setPeerSound("2", "voice", 0.8, false);
    assert.equal(playbackCtx.sources[0].disconnected, true);
    assert.equal(playbackCtx.gains[0].disconnected, true);
    assert.equal(playbackCtx.state, "running");
    assert.equal(voiceEl.muted, false);
    assert.equal(voiceEl.volume, 0.8);

    // Boost screen_share_audio, then verify TrackUnsubscribed cleans up its boost chain.
    media.setPeerSound("2", "screen", 1.6, false);
    assert.equal(playbackCtx.sources.length, 2);
    assert.equal(playbackCtx.gains[1].gain.value, 1.6);
    assert.equal(screenEl.muted, true);
    room.emit(RoomEvent.TrackUnsubscribed, screenAudioTrack, screenAudioPub);
    assert.equal(playbackCtx.sources[1].disconnected, true);
    assert.equal(playbackCtx.gains[1].disconnected, true);

    // Boost voice again and verify Disconnected disconnects boost nodes before closing playback context.
    media.setPeerSound("2", "voice", 1.4, false);
    assert.equal(playbackCtx.sources.length, 3);
    events.length = 0;
    room.changeState("disconnected");
    room.emit(RoomEvent.Disconnected);
    assert.equal(playbackCtx.sources[2].disconnected, true);
    assert.equal(playbackCtx.gains[2].disconnected, true);
    assert.equal(playbackCtx.state, "closed");
    assert.ok(events.indexOf("source.disconnect") < events.indexOf("context.close"));
    assert.ok(events.indexOf("gain.disconnect") < events.indexOf("context.close"));
});

test("audio output setSinkId propagates to native audio elements and playback AudioContext", async () => {
    const contextSinks = [];
    const roomSwitches = [];
    const elementSinks = [];
    class SinkAudioContext {
        constructor() { this.state = "running"; this.destination = {}; }
        async setSinkId(id) { contextSinks.push(id); }
        async close() { this.state = "closed"; }
    }
    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setAudioOutputDevice("headphones"); },
        duringConnect(activeRoom) {
            activeRoom.switchActiveDevice = async (kind, id) => { roomSwitches.push([kind, id]); };
            activeRoom.changeState("connected");
        },
        globals: { AudioContext: SinkAudioContext },
    });

    assert.deepEqual(roomSwitches, [["audiooutput", "headphones"]]);
    assert.deepEqual(contextSinks, ["headphones"]);

    // Attaching a track after output selection applies setSinkId to its native <audio> element.
    let audioEl;
    const track = {
        kind: "audio", mediaStreamTrack: { getSettings: () => ({}) },
        attach(el) {
            audioEl = el;
            el.setSinkId = async id => { el.sinkId = id; elementSinks.push(id); };
        },
        detach() {}, setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_sink", source: "microphone" }, peer);
    assert.deepEqual(elementSinks, ["headphones"]);
    assert.equal(audioEl.sinkId, "headphones");

    // Switching output mid-call updates room, playback context, and attached <audio> elements.
    media.setAudioOutputDevice("speakers");
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(roomSwitches, [["audiooutput", "headphones"], ["audiooutput", "speakers"]]);
    assert.deepEqual(contextSinks, ["headphones", "speakers"]);
    assert.deepEqual(elementSinks, ["headphones", "speakers"]);

    // Switching back to default routes empty sinkId to all targets.
    media.setAudioOutputDevice("default");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(roomSwitches.at(-1)[1], "");
    assert.equal(contextSinks.at(-1), "");
    assert.equal(elementSinks.at(-1), "");
    await media.leave(false);
});

test("trusted user gesture unlocks both suspended playback AudioContext and paused audio elements", async () => {
    const contexts = [];
    class UnlockAudioContext {
        constructor() { this.state = "suspended"; this.resumes = 0; this.destination = {}; }
        async resume() { this.resumes++; this.state = "running"; }
        async close() { this.state = "closed"; }
    }
    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media, window } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        globals: { AudioContext: class extends UnlockAudioContext { constructor() { super(); contexts.push(this); } } },
    });
    let playCalls = 0;
    const track = {
        kind: "audio", mediaStreamTrack: { getSettings: () => ({}) },
        attach(el) {
            el.paused = true;
            el.play = async () => { playCalls++; el.paused = false; };
        },
        detach() {}, setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_unlock", source: "microphone" }, peer);
    const trusted = new Event("pointerup");
    Object.defineProperty(trusted, "isTrusted", { value: true });
    window.dispatchEvent(trusted);
    assert.equal(contexts[0].resumes, 1);
    assert.equal(playCalls, 1);
    await media.leave(false);
});

test("microphone capture AudioContext is isolated from playback AudioContext and closes on teardown", async () => {
    const contexts = [];
    const workletContexts = [];
    class IsolatedAudioContext {
        constructor(options) {
            this.options = options ?? null;
            this.state = "running";
            this.sampleRate = options?.sampleRate ?? 48000;
            this.destination = {};
            this.audioWorklet = { async addModule() {} };
            contexts.push(this);
        }
        createMediaStreamSource() { return { connect() {}, disconnect() {} }; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        createMediaStreamDestination() {
            return { connect() {}, disconnect() {}, stream: { getAudioTracks: () => [{ stop() {} }], getTracks: () => [{ stop() {} }] } };
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }
    class WorkletMock {
        constructor(context, name) {
            workletContexts.push({ context, name });
            this.port = { onmessage: null, postMessage() {} };
        }
        connect() {}
        disconnect() {}
    }

    const { room, media } = await join({
        initialVoiceMode: "active",
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AbortController,
            AudioContext: IsolatedAudioContext,
            AudioWorkletNode: WorkletMock,
            MediaStream: class {},
        },
    });
    assert.equal(contexts.length, 1);
    const playbackCtx = contexts[0];
    assert.deepEqual(structuredClone(playbackCtx.options), { sampleRate: 48000, latencyHint: "playback" });

    // LiveKit passes a separate 44.1kHz room context to setProcessor; capture must still isolate on its own 48kHz interactive context.
    const livekitCtx = { sampleRate: 44100, state: "running" };
    const micTrack = {
        getSettings: () => ({}), stop() {},
        async setProcessor(processor) { await processor.init({ audioContext: livekitCtx, track: micTrack }); },
    };
    room.localParticipant.createTracks = async () => [micTrack];
    room.localParticipant.publishTrack = async () => { room.localParticipant.isMicrophoneEnabled = true; };

    await media.setMicrophoneEnabled(true);
    assert.equal(contexts.length, 2);
    const captureCtx = contexts[1];
    assert.deepEqual(structuredClone(captureCtx.options), { sampleRate: 48000, latencyHint: "interactive" });
    assert.notEqual(captureCtx, playbackCtx);
    assert.notEqual(captureCtx, livekitCtx);
    assert.equal(workletContexts.length, 1);
    assert.equal(workletContexts[0].name, "driscord-input-sensitivity");
    assert.equal(workletContexts[0].context, captureCtx);

    // Leaving the room closes both playback and capture AudioContexts cleanly.
    await media.leave(false);
    assert.equal(playbackCtx.state, "closed");
    assert.equal(captureCtx.state, "closed");
});

test("HIGH-1: internal LiveKit room.startAudio and external volumechange cannot unmute boosted, muted, or deafened audio", async () => {
    const contexts = [];
    class BoostAudioContext {
        constructor() {
            this.state = "running";
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
            contexts.push(this);
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const attachedAudioElements = [];
    let internalStartCalls = 0;
    const peer2 = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const peer3 = { identity: "3", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer2.identity, peer2], [peer3.identity, peer3]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        roomStartAudio: async () => {
            internalStartCalls++;
            // Simulate LiveKit CoreRoom.startAudio() unmuting every attached <audio> element.
            for (const el of attachedAudioElements) {
                el.muted = false;
                el.volume = 1;
            }
        },
        globals: {
            AudioContext: BoostAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });

    const track2 = {
        kind: "audio", mediaStreamTrack: { id: "mic-2", getSettings: () => ({}) },
        attach(el) { this.el = el; attachedAudioElements.push(el); }, detach() {}, setVolume() {},
    };
    const track3 = {
        kind: "audio", mediaStreamTrack: { id: "mic-3", getSettings: () => ({}) },
        attach(el) { this.el = el; attachedAudioElements.push(el); }, detach() {}, setVolume() {},
    };
    const pub2 = { trackSid: "TR_p2", source: "microphone" };
    const pub3 = { trackSid: "TR_p3", source: "microphone" };
    room.emit(RoomEvent.TrackSubscribed, track2, pub2, peer2);
    room.emit(RoomEvent.TrackSubscribed, track3, pub3, peer3);

    // Boost peer 2 and mute peer 3.
    media.setPeerSound("2", "voice", 1.6, false);
    media.setPeerSound("3", "voice", 1.0, true);
    assert.equal(track2.el.muted, true);
    assert.equal(track3.el.muted, true);

    // Direct SDK-internal room.startAudio() call (bypassing media.startAudio()) must re-enforce mute policy.
    await room.startAudio();
    assert.equal(internalStartCalls, 1);
    assert.equal(track2.el.muted, true);
    assert.equal(track2.el.volume, 0);
    assert.equal(track3.el.muted, true);
    assert.equal(track3.el.volume, 0);

    // Deafening must also survive internal room.startAudio().
    media.setPeerSound("3", "voice", 0.5, false);
    await media.setVoiceMode("deafened");
    assert.equal(track2.el.muted, true);
    assert.equal(track3.el.muted, true);
    await room.startAudio();
    assert.equal(track2.el.muted, true);
    assert.equal(track3.el.muted, true);

    // External element unmute + volumechange event must be immediately reverted.
    track2.el.muted = false;
    track2.el.dispatchEvent(new Event("volumechange"));
    assert.equal(track2.el.muted, true);
    assert.equal(track2.el.volume, 0);

    // Undeafen and verify external volume tampering on a 50% native track is reverted by volumechange.
    await media.setVoiceMode("muted");
    assert.equal(track3.el.muted, false);
    assert.equal(track3.el.volume, 0.5);
    track3.el.volume = 1;
    track3.el.dispatchEvent(new Event("volumechange"));
    assert.equal(track3.el.volume, 0.5);

    // Unsubscribing cleans up the volumechange listener.
    assert.equal(track3.el.listeners.get("volumechange")?.size, 1);
    room.emit(RoomEvent.TrackUnsubscribed, track3, pub3);
    assert.equal(track3.el.listeners.get("volumechange")?.size, 0);

    await media.leave(false);
});

test("HIGH-1: read-only HTMLMediaElement.volume falls back to WebAudio GainNode for attenuation while keeping native mute", async () => {
    const contexts = [];
    class IosAudioContext {
        constructor() {
            this.state = "running";
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
            contexts.push(this);
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            // Simulate iOS Safari where HTMLMediaElement.volume is read-only and always returns 1.
            Object.defineProperty(el, "volume", { get: () => 1, set() {}, configurable: true });
        },
        globals: {
            AudioContext: IosAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });
    const ctx = contexts[0];

    const track = {
        kind: "audio", mediaStreamTrack: { id: "mic-ios", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {}, setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_ios", source: "microphone" }, peer);

    // At 100%, stays native with zero WebAudio nodes.
    assert.equal(track.el.muted, false);
    assert.equal(ctx.sources.length, 0);

    // Attenuating to 40% detects read-only volume and routes through WebAudio GainNode(0.4).
    media.setPeerSound("2", "voice", 0.4, false);
    assert.equal(ctx.sources.length, 1);
    assert.equal(ctx.gains[0].gain.value, 0.4);
    assert.equal(track.el.muted, true);

    // Muting (gain === 0) detaches WebAudio and uses native element.muted = true (works on iOS).
    media.setPeerSound("2", "voice", 0.4, true);
    assert.equal(ctx.sources[0].disconnected, true);
    assert.equal(ctx.gains[0].disconnected, true);
    assert.equal(track.el.muted, true);

    // Unmuting at 100% stays native.
    media.setPeerSound("2", "voice", 1, false);
    assert.equal(ctx.sources.length, 1);
    assert.equal(track.el.muted, false);

    await media.leave(false);
});

test("HIGH-2: retired room and timed-out output switches cannot overwrite active room or fallback sinks", async () => {
    const deferredSwitches = [];
    const timeouts = [];
    class SinkAudioContext {
        constructor() { this.state = "running"; this.destination = {}; this.sinks = []; }
        async setSinkId(id) { this.sinks.push(id); }
        async close() { this.state = "closed"; }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room: roomA, rooms, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        duringConnect(activeRoom) {
            activeRoom.switchActiveDevice = (kind, id) => new Promise(resolve => {
                deferredSwitches.push({ room: activeRoom, kind, id, resolve });
            });
            activeRoom.changeState("connected");
        },
        globals: {
            AudioContext: SinkAudioContext,
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            setTimeout(fn, ms) {
                if (ms === 1000) {
                    const entry = { fn, cleared: false };
                    timeouts.push(entry);
                    return entry;
                }
                return setTimeout(fn, ms);
            },
            clearTimeout(handle) {
                if (handle && typeof handle === "object") handle.cleared = true;
                else clearTimeout(handle);
            },
        },
    });

    // Trigger an output switch on Room A whose switchActiveDevice stays pending.
    media.setAudioOutputDevice("device-A");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(deferredSwitches.length, 1);
    assert.equal(deferredSwitches[0].room, roomA);
    assert.equal(deferredSwitches[0].id, "device-A");

    // Leave Room A, pick device-B, and join Room B.
    await media.leave(false);
    media.setAudioOutputDevice("device-B");
    const joinB = media.join({ token: "room-b", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    await new Promise(resolve => setImmediate(resolve));
    const roomB = rooms[1];
    assert.ok(roomB && roomB !== roomA);
    // Resolve Room B's device-B switch immediately.
    const switchB = deferredSwitches.find(s => s.room === roomB && s.id === "device-B");
    assert.ok(switchB);
    switchB.resolve();
    await joinB;

    const elementBSinks = [];
    const trackB = {
        kind: "audio", mediaStreamTrack: { id: "mic-b", getSettings: () => ({}) },
        attach(el) {
            this.el = el;
            el.setSinkId = async id => { el.sinkId = id; elementBSinks.push(id); };
        },
        detach() {}, setVolume() {},
    };
    roomB.emit(RoomEvent.TrackSubscribed, trackB, { trackSid: "TR_roomB", source: "microphone" }, peer);
    assert.equal(trackB.el.sinkId, "device-B");

    // Now resolve retired Room A's stale switchActiveDevice("audiooutput", "device-A").
    deferredSwitches[0].resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "device-B", "retired Room A must never overwrite Room B's sink");
    assert.deepEqual(elementBSinks, ["device-B"]);

    // Now test timeout + fallback race on the active Room B, where SDK switchActiveDevice mutates attached elements right before resolving.
    roomB.attachedAudioElements = [trackB.el];
    roomB.activeOutputDevice = "device-B";
    roomB.switchActiveDevice = (kind, id) => new Promise((resolve, reject) => {
        const entry = {
            room: roomB, kind, id,
            resolve() {
                roomB.activeOutputDevice = id;
                for (const el of roomB.attachedAudioElements) el.sinkId = id;
                resolve();
            },
            reject(error) {
                roomB.activeOutputDevice = id;
                for (const el of roomB.attachedAudioElements) el.sinkId = id;
                reject(error);
            },
        };
        deferredSwitches.push(entry);
    });

    media.setAudioOutputDevice("broken-device");
    await new Promise(resolve => setImmediate(resolve));
    const brokenSwitch = deferredSwitches.findLast(s => s.room === roomB && s.id === "broken-device");
    assert.ok(brokenSwitch);
    // Fire the 1000ms audioTimeout for broken-device.
    const activeTimeout = timeouts.findLast(t => !t.cleared);
    assert.ok(activeTimeout);
    activeTimeout.fn();
    await new Promise(resolve => setImmediate(resolve));
    // Fallback route("") runs on Room B.
    const fallbackSwitch = deferredSwitches.findLast(s => s.room === roomB && s.id === "");
    assert.ok(fallbackSwitch);
    fallbackSwitch.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "");
    assert.equal(roomB.activeOutputDevice, "");

    // Switch B ("device-C") succeeds on Room B before the timed-out broken-device switch settles.
    media.setAudioOutputDevice("device-C");
    await new Promise(resolve => setImmediate(resolve));
    const switchC = deferredSwitches.findLast(s => s.room === roomB && s.id === "device-C");
    assert.ok(switchC);
    switchC.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "device-C");
    assert.equal(roomB.activeOutputDevice, "device-C");

    // Now the timed-out broken-device switch settles late (mutating element + SDK back to "broken-device").
    // Reconciliation must immediately restore both SDK state and attached <audio> elements to "device-C".
    const beforeReconcileCount = deferredSwitches.length;
    brokenSwitch.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(deferredSwitches.length, beforeReconcileCount + 1);
    const reconcileToC = deferredSwitches.at(-1);
    assert.equal(reconcileToC.room, roomB);
    assert.equal(reconcileToC.id, "device-C");
    reconcileToC.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "device-C");
    assert.equal(roomB.activeOutputDevice, "device-C");

    // Also verify a timed-out switch that rejects late after mutating elements reconciles back to the latest sink.
    media.setAudioOutputDevice("flaky-device");
    await new Promise(resolve => setImmediate(resolve));
    const flakySwitch = deferredSwitches.findLast(s => s.room === roomB && s.id === "flaky-device");
    assert.ok(flakySwitch);
    const flakyTimeout = timeouts.findLast(t => !t.cleared);
    assert.ok(flakyTimeout);
    flakyTimeout.fn();
    await new Promise(resolve => setImmediate(resolve));
    const flakyFallback = deferredSwitches.findLast(s => s.room === roomB && s.id === "");
    assert.ok(flakyFallback);
    flakyFallback.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "");

    const beforeRejectReconcile = deferredSwitches.length;
    flakySwitch.reject(new Error("partial failure"));
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(deferredSwitches.length, beforeRejectReconcile + 1);
    const reconcileToDefault = deferredSwitches.at(-1);
    assert.equal(reconcileToDefault.id, "");
    reconcileToDefault.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "");
    assert.equal(roomB.activeOutputDevice, "");

    // Test late element.setSinkId settlement reconciling back to the latest effective sink.
    let resolveLateElementSink;
    let firstSlow = true;
    roomB.switchActiveDevice = (kind, id) => new Promise(resolve => {
        deferredSwitches.push({ room: roomB, kind, id, resolve });
    });
    trackB.el.setSinkId = id => {
        if (firstSlow && id === "slow-device") {
            firstSlow = false;
            return new Promise(resolve => {
                resolveLateElementSink = () => {
                    trackB.el.sinkId = id;
                    elementBSinks.push(id);
                    resolve();
                };
            });
        }
        trackB.el.sinkId = id;
        elementBSinks.push(id);
        return Promise.resolve();
    };
    media.setAudioOutputDevice("slow-device");
    await new Promise(resolve => setImmediate(resolve));
    const slowRoomSwitch = deferredSwitches.findLast(s => s.room === roomB && s.id === "slow-device");
    slowRoomSwitch.resolve();
    await new Promise(resolve => setImmediate(resolve));
    // Trigger timeout while element.setSinkId("slow-device") is still pending.
    const slowTimeout = timeouts.findLast(t => !t.cleared);
    assert.ok(slowTimeout);
    slowTimeout.fn();
    await new Promise(resolve => setImmediate(resolve));
    const fallbackSwitch2 = deferredSwitches.findLast(s => s.room === roomB && s.id === "");
    fallbackSwitch2.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "");

    // Now the stale element.setSinkId("slow-device") finishes late; serialized reconciliation restores "".
    const beforeLateElReconcile = deferredSwitches.length;
    resolveLateElementSink();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(deferredSwitches.length, beforeLateElReconcile + 1);
    const lateElReconcile = deferredSwitches.at(-1);
    assert.equal(lateElReconcile.id, "");
    lateElReconcile.resolve();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackB.el.sinkId, "");

    await media.leave(false);
});

test("HIGH-3: boosting >100% never leaks private audio to default speakers when AudioContext.setSinkId is unavailable or pending", async () => {
    // Part A: Browser supports HTMLMediaElement.setSinkId, but NOT AudioContext.setSinkId.
    const contextsA = [];
    class NoSinkAudioContext {
        constructor() {
            this.state = "running";
            this.destination = { kind: "default-speakers" };
            this.sources = [];
            this.gains = [];
            contextsA.push(this);
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const first = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AudioContext: NoSinkAudioContext,
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });
    const ctxA = contextsA[0];
    const trackA = {
        kind: "audio", mediaStreamTrack: { id: "mic-a", getSettings: () => ({}) },
        attach(el) {
            this.el = el;
            el.setSinkId = async id => { el.sinkId = id; };
        },
        detach() {}, setVolume() {},
    };
    first.room.emit(RoomEvent.TrackSubscribed, trackA, { trackSid: "TR_a", source: "microphone" }, peer);

    // On default output, boost >100% uses WebAudio.
    first.media.setPeerSound("2", "voice", 1.6, false);
    assert.equal(ctxA.sources.length, 1);
    assert.equal(trackA.el.muted, true);

    // Switching to headphones immediately tears down WebAudio boost so audio never leaks to default speakers.
    first.media.setAudioOutputDevice("headphones");
    assert.equal(ctxA.sources[0].disconnected, true);
    assert.equal(ctxA.gains[0].disconnected, true);
    assert.equal(trackA.el.muted, false);
    assert.equal(trackA.el.volume, 1);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(trackA.el.sinkId, "headphones");

    // Trying to boost higher while on headphones stays safely on native headphone <audio> at volume 1.0.
    first.media.setPeerSound("2", "voice", 2.0, false);
    assert.equal(ctxA.sources.length, 1);
    assert.equal(trackA.el.muted, false);
    assert.equal(trackA.el.volume, 1);

    // Switching back to default re-enables WebAudio boost cleanly.
    first.media.setAudioOutputDevice("default");
    assert.equal(ctxA.sources.length, 2);
    assert.equal(ctxA.gains[1].gain.value, 2.0);
    assert.equal(trackA.el.muted, true);
    await first.media.leave(false);

    // Part B: Browser supports AudioContext.setSinkId, but switching to headphones is still in-flight.
    const contextsB = [];
    let finishContextSink;
    class DeferredSinkAudioContext {
        constructor() {
            this.state = "running";
            this.destination = { kind: "routable" };
            this.sources = [];
            this.gains = [];
            this.sinks = [];
            contextsB.push(this);
        }
        setSinkId(id) {
            return new Promise(resolve => {
                finishContextSink = () => { this.sinks.push(id); resolve(); };
            });
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const second = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AudioContext: DeferredSinkAudioContext,
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });
    const ctxB = contextsB[0];
    const trackB = {
        kind: "audio", mediaStreamTrack: { id: "mic-b", getSettings: () => ({}) },
        attach(el) {
            this.el = el;
            el.setSinkId = async id => { el.sinkId = id; };
        },
        detach() {}, setVolume() {},
    };
    second.room.emit(RoomEvent.TrackSubscribed, trackB, { trackSid: "TR_b", source: "microphone" }, peer);

    second.media.setAudioOutputDevice("headphones");
    await new Promise(resolve => setImmediate(resolve));
    // While context.setSinkId("headphones") is pending, boosting stays on native <audio>.
    second.media.setPeerSound("2", "voice", 1.7, false);
    assert.equal(ctxB.sources.length, 0);
    assert.equal(trackB.el.muted, false);
    assert.equal(trackB.el.volume, 1);

    // Once context.setSinkId("headphones") completes, boost engages automatically on headphones.
    finishContextSink();
    await new Promise(resolve => setImmediate(resolve));
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(ctxB.sinks, ["headphones"]);
    assert.equal(ctxB.sources.length, 1);
    assert.equal(ctxB.gains[0].gain.value, 1.7);
    assert.equal(trackB.el.muted, true);
    await second.media.leave(false);
});

test("MEDIUM-1: microphone restart cannot recreate a leaked AudioContext or track after concurrent destroy", async () => {
    const contexts = [];
    let releaseClose;
    class DeferredCloseAudioContext {
        constructor(options) {
            this.options = options ?? null;
            this.state = "running";
            this.sampleRate = options?.sampleRate ?? 48000;
            this.destination = {};
            this.processedTracks = [];
            contexts.push(this);
        }
        createMediaStreamSource() { return { connect() {}, disconnect() {} }; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        createMediaStreamDestination() {
            const track = { stopped: false, stop() { this.stopped = true; } };
            this.processedTracks.push(track);
            return { connect() {}, disconnect() {}, stream: { getAudioTracks: () => [track], getTracks: () => [track] } };
        }
        async resume() { this.state = "running"; }
        close() {
            if (this.options?.latencyHint === "interactive") {
                return new Promise(resolve => {
                    releaseClose = () => { this.state = "closed"; resolve(); };
                });
            }
            this.state = "closed";
            return Promise.resolve();
        }
    }

    const { room, media } = await join({
        initialVoiceMode: "active",
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AbortController,
            AudioContext: DeferredCloseAudioContext,
            MediaStream: class {},
        },
    });
    assert.equal(contexts.length, 1);

    let processor;
    const livekitCtx = { sampleRate: 44100, state: "running" };
    const track1 = {
        getSettings: () => ({}), stop() {},
        async setProcessor(value) { processor = value; await processor.init({ audioContext: livekitCtx, track: track1 }); },
    };
    const track2 = { getSettings: () => ({}), stop() {} };
    room.localParticipant.createTracks = async () => [track1];
    room.localParticipant.publishTrack = async () => { room.localParticipant.isMicrophoneEnabled = true; };

    await media.setMicrophoneEnabled(true);
    assert.equal(contexts.length, 2);
    const captureCtx = contexts[1];
    assert.equal(captureCtx.processedTracks.length, 1);
    assert.equal(captureCtx.processedTracks[0].stopped, false);

    // Start restart(), which detaches the graph and awaits captureCtx.close().
    const restarting = processor.restart({ audioContext: livekitCtx, track: track2 });
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(releaseClose, "restart must begin closing the previous capture context");

    // Concurrent destroy() arrives while captureCtx.close() is still pending.
    const destroying = processor.destroy();
    releaseClose();
    await Promise.all([restarting, destroying]);

    // No new AudioContext or processedTrack may be created after destroy().
    assert.equal(captureCtx.state, "closed");
    assert.equal(captureCtx.processedTracks[0].stopped, true);
    assert.equal(contexts.length, 2);
    assert.equal(processor.processedTrack, undefined);

    // Subsequent restart/init after destroy must also remain a no-op.
    await processor.restart({ audioContext: livekitCtx, track: track2 });
    await processor.init({ audioContext: livekitCtx, track: track2 });
    assert.equal(contexts.length, 2);
    assert.equal(processor.processedTrack, undefined);

    await media.leave(false);
});

test("MEDIUM-2: suspended boost AudioContext keeps native audio audible, upgrades on statechange, and stuck resume never blocks startAudio", async () => {
    const contexts = [];
    let resumeBehavior = () => Promise.reject(new Error("NotAllowedError"));
    class StateChangeAudioContext {
        constructor() {
            this.state = "suspended";
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
            this.listeners = new Map();
            this.resumes = 0;
            contexts.push(this);
        }
        addEventListener(type, fn) {
            if (!this.listeners.has(type)) this.listeners.set(type, new Set());
            this.listeners.get(type).add(fn);
        }
        removeEventListener(type, fn) {
            this.listeners.get(type)?.delete(fn);
        }
        setState(next) {
            this.state = next;
            for (const fn of [...(this.listeners.get("statechange") ?? [])]) fn(new Event("statechange"));
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        resume() {
            this.resumes++;
            return resumeBehavior(this);
        }
        async close() { this.state = "closed"; }
    }

    const resumeTimers = [];
    let roomStartAudioCalls = 0;
    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        roomStartAudio: async () => { roomStartAudioCalls++; },
        globals: {
            AudioContext: StateChangeAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
            setTimeout(fn, ms) {
                if (ms === 250) {
                    const entry = { fn, cleared: false };
                    resumeTimers.push(entry);
                    return entry;
                }
                return setTimeout(fn, ms);
            },
            clearTimeout(handle) {
                if (handle && typeof handle === "object") handle.cleared = true;
                else clearTimeout(handle);
            },
        },
    });
    const ctx = contexts[0];
    assert.equal(ctx.listeners.get("statechange")?.size, 1);

    const track = {
        kind: "audio", mediaStreamTrack: { id: "mic-med2", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {}, setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_med2", source: "microphone" }, peer);

    // Boost while AudioContext is suspended and resume() rejects -> native <audio> must stay audible at volume 1.
    media.setPeerSound("2", "voice", 1.6, false);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(ctx.sources.length, 0);
    assert.equal(track.el.muted, false);
    assert.equal(track.el.volume, 1);

    // When AudioContext transitions to running via statechange, boost activates automatically.
    ctx.setState("running");
    assert.equal(ctx.sources.length, 1);
    assert.equal(ctx.gains[0].gain.value, 1.6);
    assert.equal(track.el.muted, true);
    assert.equal(track.el.volume, 0);

    // If AudioContext leaves running state later, boost detaches and native <audio> becomes audible again.
    ctx.setState("suspended");
    assert.equal(ctx.sources[0].disconnected, true);
    assert.equal(ctx.gains[0].disconnected, true);
    assert.equal(track.el.muted, false);
    assert.equal(track.el.volume, 1);

    // A permanently hanging context.resume() must NEVER block selected.startAudio() from unlocking native audio.
    resumeBehavior = () => new Promise(() => {});
    const unlocking = media.startAudio();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(roomStartAudioCalls, 1, "selected.startAudio() must run immediately without waiting on resume()");
    assert.equal(track.el.muted, false);
    assert.equal(track.el.volume, 1);
    // Bounded timeout lets startAudio() finish cleanly instead of hanging forever.
    const activeResumeTimer = resumeTimers.findLast(t => !t.cleared);
    assert.ok(activeResumeTimer);
    activeResumeTimer.fn();
    await unlocking;

    // Leaving cleans up the statechange listener on the playback AudioContext.
    await media.leave(false);
    assert.equal(ctx.listeners.get("statechange")?.size, 0);
});

test("Phase-2 HIGH-1: pending room.startAudio synchronously re-mutes muted, deafened, and boosted tracks on read-only volume", async () => {
    class ReadOnlyVolAudioContext {
        constructor() {
            this.state = "running";
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const attachedAudioElements = [];
    let finishStartAudio;
    const peerMuted = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const peerBoosted = { identity: "3", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const peerNormal = { identity: "4", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([
            [peerMuted.identity, peerMuted],
            [peerBoosted.identity, peerBoosted],
            [peerNormal.identity, peerNormal],
        ]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            // Read-only volume (e.g. iOS Safari) always returns 1.
            Object.defineProperty(el, "volume", { get: () => 1, set() {}, configurable: true });
        },
        roomStartAudio() {
            // LiveKit synchronously unmutes every attached <audio> element before awaiting play().
            for (const el of attachedAudioElements) el.muted = false;
            return new Promise(resolve => { finishStartAudio = resolve; });
        },
        globals: {
            AudioContext: ReadOnlyVolAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });

    const makeTrack = id => ({
        kind: "audio", mediaStreamTrack: { id, getSettings: () => ({}) },
        attach(el) { this.el = el; attachedAudioElements.push(el); }, detach() {}, setVolume() {},
    });
    const mutedTrack = makeTrack("mic-muted");
    const boostedTrack = makeTrack("mic-boosted");
    const normalTrack = makeTrack("mic-normal");
    room.emit(RoomEvent.TrackSubscribed, mutedTrack, { trackSid: "TR_muted", source: "microphone" }, peerMuted);
    room.emit(RoomEvent.TrackSubscribed, boostedTrack, { trackSid: "TR_boosted", source: "microphone" }, peerBoosted);
    room.emit(RoomEvent.TrackSubscribed, normalTrack, { trackSid: "TR_normal", source: "microphone" }, peerNormal);

    media.setPeerSound("2", "voice", 1.0, true);
    media.setPeerSound("3", "voice", 1.6, false);
    assert.equal(mutedTrack.el.muted, true);
    assert.equal(boostedTrack.el.muted, true);
    assert.equal(normalTrack.el.muted, false);

    // Invoke room.startAudio() and inspect element.muted SYNCHRONOUSLY while the returned promise is still pending.
    const pending1 = room.startAudio();
    assert.equal(mutedTrack.el.muted, true, "muted track must stay muted synchronously while startAudio is pending");
    assert.equal(boostedTrack.el.muted, true, "boosted track must stay muted synchronously while startAudio is pending");
    assert.equal(normalTrack.el.muted, false, "unmuted 100% track remains audible");
    finishStartAudio();
    await pending1;
    assert.equal(mutedTrack.el.muted, true);
    assert.equal(boostedTrack.el.muted, true);
    assert.equal(normalTrack.el.muted, false);

    // Also verify deafened voice mode stays synchronously muted during pending startAudio().
    await media.setVoiceMode("deafened");
    const pending2 = room.startAudio();
    assert.equal(mutedTrack.el.muted, true);
    assert.equal(boostedTrack.el.muted, true);
    assert.equal(normalTrack.el.muted, true, "deafened track must stay muted synchronously while startAudio is pending");
    finishStartAudio();
    await pending2;
    assert.equal(normalTrack.el.muted, true);

    await media.leave(false);
});

test("Phase-2 HIGH-3: retrying microphone publication after failure allocates a fresh processor with a live processedTrack", async () => {
    const contexts = [];
    class CaptureAudioContext {
        constructor(options) {
            this.options = options ?? null;
            this.state = "running";
            this.sampleRate = options?.sampleRate ?? 48000;
            this.destination = {};
            this.processedTracks = [];
            contexts.push(this);
        }
        createMediaStreamSource() { return { connect() {}, disconnect() {} }; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        createMediaStreamDestination() {
            const processed = { id: `processed-${contexts.length}`, stopped: false, stop() { this.stopped = true; } };
            this.processedTracks.push(processed);
            return { connect() {}, disconnect() {}, stream: { getAudioTracks: () => [processed], getTracks: () => [processed] } };
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
    }

    const { room, media } = await join({
        initialVoiceMode: "active",
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AbortController,
            AudioContext: CaptureAudioContext,
            MediaStream: class {},
        },
    });
    assert.equal(contexts.length, 1);

    const livekitCtx = { sampleRate: 44100, state: "running" };
    const processors = [];
    const publishedProcessedTracks = [];
    let attempt = 0;

    const makeCaptureTrack = index => ({
        id: `raw-${index}`,
        processor: null,
        stopped: false,
        getSettings: () => ({}),
        async setProcessor(proc) {
            this.processor = proc;
            processors.push(proc);
            await proc.init({ audioContext: livekitCtx, track: this });
        },
        stop() {
            this.stopped = true;
            void this.processor?.destroy();
        },
    });

    room.localParticipant.createTracks = async () => [makeCaptureTrack(++attempt)];
    room.localParticipant.unpublishTrack = async track => {
        await track.processor?.destroy();
    };
    room.localParticipant.publishTrack = async track => {
        if (attempt === 1) throw new Error("transient publish failure");
        publishedProcessedTracks.push(track.processor?.processedTrack);
        room.localParticipant.isMicrophoneEnabled = true;
    };

    // First attempt fails after setProcessor(); cleanup destroys processor 1.
    await assert.rejects(media.setMicrophoneEnabled(true), /transient publish failure/);
    assert.equal(processors.length, 1);
    const firstProcessor = processors[0];
    assert.equal(firstProcessor.processedTrack, undefined);
    assert.equal(contexts.length, 2);
    assert.equal(contexts[1].state, "closed");

    // Retrying in the SAME room must allocate a brand-new processor with a live processedTrack.
    await media.setMicrophoneEnabled(true);
    assert.equal(processors.length, 2);
    const secondProcessor = processors[1];
    assert.notEqual(secondProcessor, firstProcessor);
    assert.ok(secondProcessor.processedTrack, "retry must produce a live processedTrack");
    assert.equal(secondProcessor.processedTrack.stopped, false);
    assert.equal(publishedProcessedTracks.length, 1);
    assert.equal(publishedProcessedTracks[0], secondProcessor.processedTrack);
    assert.equal(contexts.length, 3);
    assert.equal(contexts[2].state, "running");

    // Retired first processor must stay permanently invalidated.
    await firstProcessor.init({ audioContext: livekitCtx, track: { getSettings: () => ({}) } });
    assert.equal(firstProcessor.processedTrack, undefined);

    // If LiveKit later destroys the processor externally (e.g. track ended/unpublished), next enable also allocates fresh.
    await secondProcessor.destroy();
    assert.equal(secondProcessor.processedTrack, undefined);
    await media.setMicrophoneEnabled(true);
    assert.equal(processors.length, 3);
    const thirdProcessor = processors[2];
    assert.notEqual(thirdProcessor, secondProcessor);
    assert.ok(thirdProcessor.processedTrack);
    assert.equal(thirdProcessor.processedTrack.stopped, false);

    await media.leave(false);
});

test("Phase-2 MEDIUM-1: read-only volume keeps attenuated tracks muted until WebAudio runs instead of blasting at 100%", async () => {
    const contexts = [];
    class SuspendedIosAudioContext {
        constructor() {
            this.state = "suspended";
            this.destination = { kind: "destination" };
            this.sources = [];
            this.gains = [];
            this.listeners = new Map();
            this.resumes = 0;
            contexts.push(this);
        }
        addEventListener(type, fn) {
            if (!this.listeners.has(type)) this.listeners.set(type, new Set());
            this.listeners.get(type).add(fn);
        }
        removeEventListener(type, fn) {
            this.listeners.get(type)?.delete(fn);
        }
        setState(next) {
            this.state = next;
            for (const fn of [...(this.listeners.get("statechange") ?? [])]) fn(new Event("statechange"));
        }
        createMediaStreamSource(stream) {
            const node = { stream, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.sources.push(node);
            return node;
        }
        createGain() {
            const node = { gain: { value: 1 }, connect() { return this; }, disconnect() { this.disconnected = true; } };
            this.gains.push(node);
            return node;
        }
        resume() {
            this.resumes++;
            return Promise.reject(new Error("NotAllowedError"));
        }
        async close() { this.state = "closed"; }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { room, media } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            Object.defineProperty(el, "volume", { get: () => 1, set() {}, configurable: true });
        },
        globals: {
            AudioContext: SuspendedIosAudioContext,
            MediaStream: class { constructor(tracks) { this.tracks = tracks; } },
        },
    });
    const ctx = contexts[0];

    const track = {
        kind: "audio", mediaStreamTrack: { id: "mic-ios-att", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {}, setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_ios_att", source: "microphone" }, peer);

    // At 5% volume with read-only element.volume and suspended AudioContext, keep element muted (never blast 100%).
    media.setPeerSound("2", "voice", 0.05, false);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(track.el.muted, true);
    assert.equal(ctx.sources.length, 0);
    assert.ok(ctx.resumes >= 1, "must trigger best-effort context.resume()");

    // Boost (>100%) while suspended still falls back safely to capped 100% native <audio>.
    media.setPeerSound("2", "voice", 1.5, false);
    assert.equal(track.el.muted, false);
    assert.equal(ctx.sources.length, 0);

    // Returning to 5% attenuation while still suspended immediately re-mutes native <audio>.
    media.setPeerSound("2", "voice", 0.05, false);
    assert.equal(track.el.muted, true);
    assert.equal(ctx.sources.length, 0);

    // Once AudioContext transitions to running via statechange, promote cleanly to GainNode(0.05) with native muted.
    ctx.setState("running");
    assert.equal(ctx.sources.length, 1);
    assert.equal(ctx.gains[0].gain.value, 0.05);
    assert.equal(track.el.muted, true);

    // If AudioContext suspends again, detach WebAudio and keep element muted (never blast 100%).
    ctx.setState("suspended");
    assert.equal(ctx.sources[0].disconnected, true);
    assert.equal(ctx.gains[0].disconnected, true);
    assert.equal(track.el.muted, true);

    await media.leave(false);

    // Also verify read-only volume when AudioContext is completely unavailable.
    const noCtx = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            Object.defineProperty(el, "volume", { get: () => 1, set() {}, configurable: true });
        },
    });
    const trackNoCtx = {
        kind: "audio", mediaStreamTrack: { id: "mic-no-ctx", getSettings: () => ({}) },
        attach(el) { this.el = el; }, detach() {}, setVolume() {},
    };
    noCtx.room.emit(RoomEvent.TrackSubscribed, trackNoCtx, { trackSid: "TR_no_ctx", source: "microphone" }, peer);
    noCtx.media.setPeerSound("2", "voice", 0.05, false);
    assert.equal(trackNoCtx.el.muted, true, "unavailable AudioContext with read-only volume must not blast 100%");
    noCtx.media.setPeerSound("2", "voice", 1.0, false);
    assert.equal(trackNoCtx.el.muted, false);
    await noCtx.media.leave(false);
});

test("Phase-3 HIGH-1: serialized output reconciliation cannot overwrite a newer device selection", async () => {
    const timeouts = [];
    const deferredSwitches = [];
    const peer = { identity: "2", name: "Bob", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { media, room } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            setTimeout(fn, ms) {
                if (ms === 1000) {
                    const entry = { fn, ms, cleared: false };
                    timeouts.push(entry);
                    return entry;
                }
                return setTimeout(fn, ms);
            },
            clearTimeout(id) {
                if (id && typeof id === "object" && "cleared" in id) { id.cleared = true; return; }
                return clearTimeout(id);
            },
        },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            el.sinkId = "";
            el.setSinkId = async id => { el.sinkId = id; };
        },
    });
    const track = {
        kind: "audio",
        mediaStreamTrack: { id: "mic-p3-h1", getSettings: () => ({}) },
        attach(el) { this.el = el; },
        detach() {},
        setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_p3_h1", source: "microphone" }, peer);
    room.activeOutputDevice = "";
    room.switchActiveDevice = (kind, id) => new Promise(resolve => {
        deferredSwitches.push({
            id,
            resolve() {
                room.activeOutputDevice = id;
                if (track.el) track.el.sinkId = id;
                resolve();
            },
        });
    });

    // 1. Switch to A times out; fallback to default succeeds.
    media.setAudioOutputDevice("dev-A");
    await new Promise(r => setImmediate(r));
    const swA = deferredSwitches.findLast(s => s.id === "dev-A");
    assert.ok(swA);
    timeouts.findLast(t => !t.cleared).fn();
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "").resolve();
    await new Promise(r => setImmediate(r));

    // 2. Switch to C succeeds.
    media.setAudioOutputDevice("dev-C");
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "dev-C").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-C");
    assert.equal(track.el.sinkId, "dev-C");

    // 3. Delayed A settles late (mutating SDK + element to A), queuing serialized reconcile to C.
    swA.resolve();
    await new Promise(r => setImmediate(r));
    const reconcileC = deferredSwitches.findLast(s => s.id === "dev-C");
    assert.ok(reconcileC);

    // 4. While reconcile to C is pending, user selects D. Reconcile C times out without overwriting D, and D succeeds.
    media.setAudioOutputDevice("dev-D");
    timeouts.findLast(t => !t.cleared).fn();
    await new Promise(r => setImmediate(r));
    const swD = deferredSwitches.findLast(s => s.id === "dev-D");
    assert.ok(swD);
    swD.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-D");
    assert.equal(track.el.sinkId, "dev-D");

    // 5. Delayed reconcileC finally settles late (mutating SDK + element back to C).
    // Serialized reconciliation must queue another switch to dev-D and restore both SDK and element to dev-D.
    const beforeRestoreCount = deferredSwitches.length;
    reconcileC.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(deferredSwitches.length, beforeRestoreCount + 1);
    const restoreD = deferredSwitches.at(-1);
    assert.equal(restoreD.id, "dev-D");
    restoreD.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-D");
    assert.equal(track.el.sinkId, "dev-D");

    await media.leave(false);
});

test("Phase-3 HIGH-2: concurrent microphone retry during slow failure cleanup allocates a fresh live processor", async () => {
    const contexts = [];
    class MockMicAudioContext {
        constructor(opts = {}) {
            this.state = "running";
            this.sampleRate = opts.sampleRate || 48000;
            this.destination = { kind: "destination" };
            contexts.push(this);
        }
        createMediaStreamSource() { return { connect() {}, disconnect() {} }; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        createMediaStreamDestination() {
            const track = { id: `processed-${contexts.length}`, stopped: false, stop() { this.stopped = true; } };
            return {
                stream: { getAudioTracks: () => [track], getTracks: () => [track] },
                connect() {},
                disconnect() {},
            };
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
        addEventListener() {}
        removeEventListener() {}
    }
    const { media, room } = await join({
        initialVoiceMode: "active",
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AbortController,
            AudioContext: MockMicAudioContext,
            MediaStream: class {},
        },
    });

    let attempt = 0;
    let notifyUnpublishStarted;
    const unpublishStarted = new Promise(resolve => { notifyUnpublishStarted = resolve; });
    let releaseSlowUnpublish;
    const slowUnpublish = new Promise(resolve => { releaseSlowUnpublish = resolve; });
    const processors = [];
    const publishedProcessedTracks = [];
    const livekitCtx = contexts[0];
    room.localParticipant.createTracks = async () => [{
        kind: "audio",
        processor: null,
        stopped: false,
        getSettings: () => ({}),
        async setProcessor(proc) {
            this.processor = proc;
            processors.push(proc);
            await proc.init({ audioContext: livekitCtx, track: this });
        },
        stop() { this.stopped = true; void this.processor?.destroy(); },
    }];
    room.localParticipant.unpublishTrack = async () => {
        notifyUnpublishStarted();
        await slowUnpublish;
    };
    room.localParticipant.publishTrack = async track => {
        if (++attempt === 1) throw new Error("transient publish failure");
        publishedProcessedTracks.push(track.processor?.processedTrack);
        room.localParticipant.isMicrophoneEnabled = true;
    };

    // First attempt fails in publishTrack and blocks inside slow unpublishTrack cleanup.
    const firstAttempt = media.setMicrophoneEnabled(true);
    await unpublishStarted;
    assert.equal(processors.length, 1);

    // Concurrent retry BEFORE first attempt's unpublishTrack completes must allocate a brand-new processor.
    await media.setMicrophoneEnabled(true);
    assert.equal(processors.length, 2);
    assert.notEqual(processors[1], processors[0]);
    assert.equal(publishedProcessedTracks.length, 1);
    assert.ok(publishedProcessedTracks[0], "retry must publish with a live processedTrack");
    assert.equal(publishedProcessedTracks[0].stopped, false);

    // Completing slow failure cleanup from attempt 1 must NOT dispose or stop attempt 2's processor or track.
    releaseSlowUnpublish();
    await assert.rejects(firstAttempt, /transient publish failure/);
    assert.equal(processors[0].disposed, true);
    assert.equal(processors[1].disposed, false);
    assert.ok(processors[1].processedTrack);
    assert.equal(processors[1].processedTrack.stopped, false);

    await media.leave(false);
});

test("Phase-4 HIGH-1: attachment-time setSinkId late settlement reconciles through serialized queue without overwriting newer D", async () => {
    const timeouts = [];
    const deferredSwitches = [];
    const deferredElementSinks = [];
    const peer = { identity: "2", name: "Bob", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { media, room } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            setTimeout(fn, ms) {
                if (ms === 1000) {
                    const entry = { fn, ms, cleared: false };
                    timeouts.push(entry);
                    return entry;
                }
                return setTimeout(fn, ms);
            },
            clearTimeout(id) {
                if (id && typeof id === "object" && "cleared" in id) { id.cleared = true; return; }
                return clearTimeout(id);
            },
        },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            el.sinkId = "";
            el.setSinkId = id => new Promise(resolve => {
                deferredElementSinks.push({
                    el,
                    id,
                    resolve() {
                        el.sinkId = id;
                        resolve();
                    },
                });
            });
        },
    });
    room.activeOutputDevice = "";
    room.switchActiveDevice = (kind, id) => new Promise(resolve => {
        deferredSwitches.push({
            id,
            resolve() {
                room.activeOutputDevice = id;
                resolve();
            },
        });
    });

    // Select dev-A before attaching track.
    media.setAudioOutputDevice("dev-A");
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "dev-A").resolve();
    await new Promise(r => setImmediate(r));

    // Attach track: attachment-time setSinkId("dev-A") stays pending.
    const track = {
        kind: "audio",
        mediaStreamTrack: { id: "mic-p4-h1", getSettings: () => ({}) },
        attach(el) { this.el = el; },
        detach() {},
        setVolume() {},
    };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_p4_h1", source: "microphone" }, peer);
    const attachA = deferredElementSinks.findLast(s => s.id === "dev-A");
    assert.ok(attachA);

    // User switches to dev-C and both SDK + element succeed.
    media.setAudioOutputDevice("dev-C");
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "dev-C").resolve();
    await new Promise(r => setImmediate(r));
    deferredElementSinks.findLast(s => s.id === "dev-C").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(track.el.sinkId, "dev-C");

    // Attachment-time setSinkId("dev-A") completes late -> queues serialized reconcile to dev-C.
    const switchesBeforeAttachLate = deferredSwitches.length;
    attachA.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(deferredSwitches.length, switchesBeforeAttachLate + 1);
    const reconcileC = deferredSwitches.at(-1);
    assert.equal(reconcileC.id, "dev-C");
    reconcileC.resolve();
    await new Promise(r => setImmediate(r));
    const reconcileElemC = deferredElementSinks.findLast(s => s.id === "dev-C");
    assert.ok(reconcileElemC);

    // While reconcileElemC is pending, user selects dev-D -> reconcile times out, dev-D succeeds.
    media.setAudioOutputDevice("dev-D");
    timeouts.findLast(t => !t.cleared).fn();
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "dev-D").resolve();
    await new Promise(r => setImmediate(r));
    deferredElementSinks.findLast(s => s.id === "dev-D").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-D");
    assert.equal(track.el.sinkId, "dev-D");

    // Delayed reconcileElemC settles late (mutating element back to dev-C) -> serialized reconcile restores dev-D.
    const switchesBeforeReconcileLate = deferredSwitches.length;
    reconcileElemC.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(deferredSwitches.length, switchesBeforeReconcileLate + 1);
    const restoreD = deferredSwitches.at(-1);
    assert.equal(restoreD.id, "dev-D");
    restoreD.resolve();
    await new Promise(r => setImmediate(r));
    deferredElementSinks.findLast(s => s.id === "dev-D").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-D");
    assert.equal(track.el.sinkId, "dev-D");

    await media.leave(false);
});

test("Phase-4 HIGH-2: partial SDK Promise.all failure reconciles outstanding element setSinkId settling late", async () => {
    const peer1 = { identity: "2", name: "Alice", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const peer2 = { identity: "3", name: "Bob", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const createdAudio = [];
    let resolveStalledA;
    const { media, room } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer1.identity, peer1], [peer2.identity, peer2]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            const index = createdAudio.length;
            createdAudio.push(el);
            el.sinkId = "";
            el.setSinkId = id => {
                if (id === "dev-A" && index === 0) {
                    return new Promise(resolve => {
                        resolveStalledA = () => {
                            el.sinkId = id;
                            resolve();
                        };
                    });
                }
                if (id === "dev-A" && index === 1) {
                    return Promise.reject(new Error("device A rejected on second track"));
                }
                el.sinkId = id;
                return Promise.resolve();
            };
        },
    });

    const track1 = { kind: "audio", mediaStreamTrack: { id: "m1", getSettings: () => ({}) }, attach(el) { this.el = el; }, detach() {}, setVolume() {} };
    const track2 = { kind: "audio", mediaStreamTrack: { id: "m2", getSettings: () => ({}) }, attach(el) { this.el = el; }, detach() {}, setVolume() {} };
    room.emit(RoomEvent.TrackSubscribed, track1, { trackSid: "TR_p4_h2_1", source: "microphone" }, peer1);
    room.emit(RoomEvent.TrackSubscribed, track2, { trackSid: "TR_p4_h2_2", source: "microphone" }, peer2);

    // Simulate LiveKit Room.switchActiveDevice using Promise.all across remote audio tracks.
    room.activeOutputDevice = "";
    room.switchActiveDevice = async (kind, id) => {
        await Promise.all([track1.el.setSinkId(id), track2.el.setSinkId(id)]);
        room.activeOutputDevice = id;
    };

    // 1. Device A stalls on track1 and rejects on track2 -> Promise.all rejects -> fallback "" succeeds.
    media.setAudioOutputDevice("dev-A");
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.ok(resolveStalledA);
    assert.equal(track1.el.sinkId, "");
    assert.equal(track2.el.sinkId, "");

    // 2. Device B succeeds for both tracks.
    media.setAudioOutputDevice("dev-B");
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-B");
    assert.equal(track1.el.sinkId, "dev-B");
    assert.equal(track2.el.sinkId, "dev-B");

    // 3. Outstanding track1 setSinkId("dev-A") finally settles -> guarded wrapper triggers serialized reconcile to dev-B.
    resolveStalledA();
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-B");
    assert.equal(track1.el.sinkId, "dev-B");
    assert.equal(track2.el.sinkId, "dev-B");

    await media.leave(false);
});

test("Phase-4 HIGH-3: signal-only reconnect restores output device after stale switch settles during reconnecting", async () => {
    const timeouts = [];
    const deferredSwitches = [];
    const peer = { identity: "2", name: "Alice", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { media, room } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            setTimeout(fn, ms) {
                if (ms === 1000) {
                    const entry = { fn, ms, cleared: false };
                    timeouts.push(entry);
                    return entry;
                }
                return setTimeout(fn, ms);
            },
            clearTimeout(id) {
                if (id && typeof id === "object" && "cleared" in id) { id.cleared = true; return; }
                return clearTimeout(id);
            },
        },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            el.sinkId = "";
            el.setSinkId = async id => { el.sinkId = id; };
        },
    });

    const track = { kind: "audio", mediaStreamTrack: { id: "m-p4-h3", getSettings: () => ({}) }, attach(el) { this.el = el; }, detach() {}, setVolume() {} };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_p4_h3", source: "microphone" }, peer);
    room.activeOutputDevice = "";
    room.switchActiveDevice = (kind, id) => new Promise(resolve => {
        deferredSwitches.push({
            id,
            resolve() {
                room.activeOutputDevice = id;
                if (track.el) track.el.sinkId = id;
                resolve();
            },
        });
    });

    // 1. Switch to dev-A times out; fallback "" succeeds; switch to dev-B succeeds.
    media.setAudioOutputDevice("dev-A");
    await new Promise(r => setImmediate(r));
    const swA = deferredSwitches.findLast(s => s.id === "dev-A");
    timeouts.findLast(t => !t.cleared).fn();
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "").resolve();
    await new Promise(r => setImmediate(r));
    media.setAudioOutputDevice("dev-B");
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "dev-B").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-B");
    assert.equal(track.el.sinkId, "dev-B");

    // 2. Room enters signalReconnecting; timed-out dev-A completes late, mutating SDK and element to dev-A.
    room.changeState("signalReconnecting");
    swA.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-A");
    assert.equal(track.el.sinkId, "dev-A");

    // 3. Reconnected fires -> deferred output reconciliation restores both SDK and element to dev-B.
    const switchesBeforeReconnect = deferredSwitches.length;
    room.changeState("connected");
    room.emit(RoomEvent.Reconnected);
    await new Promise(r => setImmediate(r));
    assert.equal(deferredSwitches.length, switchesBeforeReconnect + 1);
    const reconnectRestoreB = deferredSwitches.at(-1);
    assert.equal(reconnectRestoreB.id, "dev-B");
    reconnectRestoreB.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "dev-B");
    assert.equal(track.el.sinkId, "dev-B");

    // 4. Also verify stale switch settling during signalReconnecting when effective output is default ("").
    media.setAudioOutputDevice("dev-C");
    await new Promise(r => setImmediate(r));
    const swC = deferredSwitches.findLast(s => s.id === "dev-C");
    timeouts.findLast(t => !t.cleared).fn();
    await new Promise(r => setImmediate(r));
    deferredSwitches.findLast(s => s.id === "").resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(track.el.sinkId, "");

    room.changeState("signalReconnecting");
    swC.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(track.el.sinkId, "dev-C");

    const switchesBeforeReconnectDefault = deferredSwitches.length;
    room.changeState("connected");
    room.emit(RoomEvent.Reconnected);
    await new Promise(r => setImmediate(r));
    assert.equal(deferredSwitches.length, switchesBeforeReconnectDefault + 1);
    const reconnectRestoreDefault = deferredSwitches.at(-1);
    assert.equal(reconnectRestoreDefault.id, "");
    reconnectRestoreDefault.resolve();
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "");
    assert.equal(track.el.sinkId, "");

    await media.leave(false);
});

test("Phase-4 LOW-1: failed microphone publication synchronously resets input meter, gate, and speaking state", async () => {
    const worklets = [];
    class MeterAudioWorkletNode {
        constructor() {
            this.port = { onmessage: null, postMessage() {} };
            worklets.push(this);
        }
        connect() { return this; }
        disconnect() {}
    }
    class MeterAudioContext {
        constructor(opts = {}) {
            this.state = "running";
            this.sampleRate = opts.sampleRate || 48000;
            this.destination = { kind: "destination" };
            this.audioWorklet = { async addModule() {} };
        }
        createMediaStreamSource() { return { connect() {}, disconnect() {} }; }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        createMediaStreamDestination() {
            const track = { id: "processed-low1", stopped: false, stop() { this.stopped = true; } };
            return { stream: { getAudioTracks: () => [track], getTracks: () => [track] }, connect() {}, disconnect() {} };
        }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
        addEventListener() {}
        removeEventListener() {}
    }

    const { media, room } = await join({
        initialVoiceMode: "active",
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: {
            AbortController,
            AudioContext: MeterAudioContext,
            AudioWorkletNode: MeterAudioWorkletNode,
            MediaStream: class { constructor(tracks = []) { this.tracks = tracks; } },
            URL: Object.assign(URL, { createObjectURL: () => "blob:meter", revokeObjectURL() {} }),
        },
    });
    const settingsUpdates = [];
    media.observeAudioSettings(s => settingsUpdates.push(s));

    const livekitCtx = new MeterAudioContext();
    room.localParticipant.createTracks = async () => [{
        kind: "audio",
        getSettings: () => ({}),
        async setProcessor(proc) {
            this.processor = proc;
            await proc.init({ audioContext: livekitCtx, track: this });
            // Simulate a live sensitivity meter sample arriving before publishTrack fails.
            room.localParticipant.isMicrophoneEnabled = true;
            assert.ok(worklets.length >= 1);
            worklets.at(-1).port.onmessage?.({ data: { levelDbfs: -20, outputRms: 0.1, gateOpen: true } });
            assert.equal(settingsUpdates.at(-1).inputLevelDbfs, -20);
            assert.equal(settingsUpdates.at(-1).inputGateOpen, true);
            assert.equal(media.snapshot().inputLevelDbfs, -20);
            assert.equal(media.snapshot().inputGateOpen, true);
        },
        stop() {},
    }];
    room.localParticipant.unpublishTrack = async () => {};
    room.localParticipant.publishTrack = async () => {
        throw new Error("publish failed after meter sample");
    };

    await assert.rejects(media.setMicrophoneEnabled(true), /publish failed after meter sample/);

    const latestSettings = settingsUpdates.at(-1);
    assert.equal(latestSettings.inputLevelDbfs, -100);
    assert.equal(latestSettings.inputGateOpen, null);
    const snap = media.snapshot();
    assert.equal(snap.inputLevelDbfs, -100);
    assert.equal(snap.inputGateOpen, null);

    media.observeAudioSettings(null);
    await media.leave(false);
});

test("Phase-5 HIGH-1: notification AudioContext routing failure never redirects working call audio to default speakers", async () => {
    const contexts = [];
    class MultiSinkAudioContext {
        constructor() {
            this.state = "running";
            this.sinkId = "";
            this.destination = { kind: "destination" };
            this.index = contexts.length;
            contexts.push(this);
        }
        createGain() { return { gain: { value: 1 }, connect() {}, disconnect() {} }; }
        async decodeAudioData(bytes) { return { url: new TextDecoder().decode(bytes), duration: 0.1 }; }
        createBufferSource() { return { connect() {}, disconnect() {}, start() {}, stop() {} }; }
        async resume() { this.state = "running"; }
        async close() { this.state = "closed"; }
        setSinkId(id) {
            if (this.failSetSinkId) return this.failSetSinkId(id);
            this.sinkId = id;
            return Promise.resolve();
        }
    }

    let resolveCallElemHeadset;
    const peer = { identity: "2", name: "Alice", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const { media, room } = await join({
        remoteParticipants: new Map([[peer.identity, peer]]),
        globals: {
            AudioContext: MultiSinkAudioContext,
            HTMLMediaElement: { prototype: { setSinkId() {} } },
            fetch: async path => ({ ok: true, arrayBuffer: async () => new TextEncoder().encode(path).buffer }),
        },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            el.sinkId = "";
            el.setSinkId = id => {
                if (id === "headset" && !resolveCallElemHeadset) {
                    return new Promise(resolve => {
                        resolveCallElemHeadset = () => {
                            el.sinkId = id;
                            resolve();
                        };
                    });
                }
                el.sinkId = id;
                return Promise.resolve();
            };
        },
    });
    // Trigger notification AudioContext creation before switching devices.
    await new Promise(r => setImmediate(r));
    assert.ok(contexts.length >= 2, "expected both room and notification AudioContexts");
    const notifCtx = contexts.find(c => c !== contexts[0]);
    assert.ok(notifCtx);
    notifCtx.failSetSinkId = id => (id ? Promise.reject(new Error("notif sink error")) : Promise.resolve());

    const track = { kind: "audio", mediaStreamTrack: { id: "m-p5-h1", getSettings: () => ({}) }, attach(el) { this.el = el; }, detach() {}, setVolume() {} };
    room.emit(RoomEvent.TrackSubscribed, track, { trackSid: "TR_p5_h1", source: "microphone" }, peer);
    room.activeOutputDevice = "";
    room.switchActiveDevice = async (kind, id) => {
        await track.el.setSinkId(id);
        room.activeOutputDevice = id;
    };

    // Switch to headset: notification context rejects immediately, while call element switch is still pending.
    media.setAudioOutputDevice("headset");
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.ok(resolveCallElemHeadset);

    // Call element switch to headset completes -> must stay on headset, NEVER reconcile back to default "".
    resolveCallElemHeadset();
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.equal(room.activeOutputDevice, "headset");
    assert.equal(track.el.sinkId, "headset");
    assert.equal(contexts[0].sinkId, "headset");

    await media.leave(false);
});

test("Phase-5 MEDIUM-1: removing or reusing an audio element restores setSinkId and rebinds ownership cleanly", async () => {
    const peer = { identity: "2", name: "Alice", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    let createdOwnSetSinkId;
    const { media, room } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        decorateElement(el, tag) {
            if (tag !== "audio") return;
            el.sinkId = "";
            createdOwnSetSinkId = async id => { el.sinkId = id; };
            el.setSinkId = createdOwnSetSinkId;
        },
    });

    const track1 = { kind: "audio", mediaStreamTrack: { id: "m-p5-m1", getSettings: () => ({}) }, attach(el) { this.el = el; }, detach() {}, setVolume() {} };
    room.emit(RoomEvent.TrackSubscribed, track1, { trackSid: "TR_p5_m1", source: "microphone" }, peer);
    const el1 = track1.el;
    assert.notEqual(el1.setSinkId, createdOwnSetSinkId, "attached audio element must be guarded");
    const guardState = el1.setSinkId.__driscordSinkGuard;
    assert.equal(guardState.room, room);

    // Removing the track must restore the original setSinkId and clear retired room/entry references.
    room.emit(RoomEvent.TrackUnsubscribed, track1, { trackSid: "TR_p5_m1", source: "microphone" }, peer);
    assert.equal(el1.setSinkId, createdOwnSetSinkId, "removeTrack must restore original setSinkId");
    assert.equal(guardState.room, null);
    assert.equal(guardState.entry, null);

    // Also verify prototype-inherited setSinkId deletes own wrapper on removeTrack and rebinds cleanly if reused across rooms.
    await media.leave(false);

    class ProtoAudio {
        constructor() {
            this.tag = "audio";
            this.style = {};
            this.dataset = {};
            this.volume = 1;
            this.muted = false;
            this.paused = false;
            this.sinkId = "";
            this.listeners = new Map();
        }
        setAttribute() {}
        append() {}
        remove() {}
        addEventListener(type, fn) {
            if (!this.listeners.has(type)) this.listeners.set(type, new Set());
            this.listeners.get(type).add(fn);
        }
        removeEventListener(type, fn) { this.listeners.get(type)?.delete(fn); }
        async setSinkId(id) { this.sinkId = id; }
    }
    const recycled = new ProtoAudio();
    const { media: media2, room: roomA, rooms: rooms2 } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: { HTMLMediaElement: ProtoAudio },
    });
    // Attach recycled element into roomA's remoteParticipants (simulating SDK-managed element reuse across rooms).
    roomA.remoteParticipants.set("2", {
        identity: "2",
        attributes: {},
        trackPublications: new Map(),
        audioTrackPublications: new Map([["trA", { track: { attachedElements: [recycled], kind: "audio" } }]]),
        getTrackPublication() {},
    });
    roomA.switchActiveDevice = async (kind, id) => { await recycled.setSinkId(id); };
    media2.setAudioOutputDevice("dev-1");
    await new Promise(r => setImmediate(r));
    assert.equal(Object.prototype.hasOwnProperty.call(recycled, "setSinkId"), true);
    assert.equal(recycled.setSinkId.__driscordSinkGuard.room, roomA);

    // Leaving roomA must restore prototype-inherited setSinkId and release roomA.
    await media2.leave(false);
    assert.equal(Object.prototype.hasOwnProperty.call(recycled, "setSinkId"), false);

    // Join a new roomB that reuses the same recycled element.
    await media2.join({ token: "room-b", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    const roomB = rooms2.at(-1);
    assert.notEqual(roomB, roomA);
    roomB.remoteParticipants.set("2", {
        identity: "2",
        attributes: {},
        trackPublications: new Map(),
        audioTrackPublications: new Map([["trB", { track: { attachedElements: [recycled], kind: "audio" } }]]),
        getTrackPublication() {},
    });
    roomB.switchActiveDevice = async (kind, id) => { await recycled.setSinkId(id); };
    media2.setAudioOutputDevice("dev-2");
    await new Promise(r => setImmediate(r));
    assert.equal(recycled.setSinkId.__driscordSinkGuard.room, roomB, "guard must rebind to the new room");
    assert.equal(recycled.sinkId, "dev-2");

    await media2.leave(false);
    assert.equal(Object.prototype.hasOwnProperty.call(recycled, "setSinkId"), false);
});

test("Phase-6 MEDIUM-1 & LOW-1: pending sink write reconciles recycled element under new room and unsubscribe releases SDK-only guards", async () => {
    let resolvePendingDev1;
    class RecycledAudio {
        constructor() {
            this.tag = "audio";
            this.style = {};
            this.dataset = {};
            this.volume = 1;
            this.muted = false;
            this.paused = false;
            this.sinkId = "";
        }
        setSinkId(id) {
            if (id === "dev-1" && !resolvePendingDev1) {
                return new Promise(resolve => {
                    resolvePendingDev1 = () => {
                        this.sinkId = id;
                        resolve();
                    };
                });
            }
            this.sinkId = id;
            return Promise.resolve();
        }
    }

    const peer = { identity: "2", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
    const recycled = new RecycledAudio();
    const { media, room: roomA, rooms } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peer.identity, peer]]),
        beforeJoin(m) { m.setNotificationVolume(0); },
        globals: { HTMLMediaElement: RecycledAudio },
    });
    roomA.remoteParticipants.set("2", {
        identity: "2",
        attributes: {},
        trackPublications: new Map(),
        audioTrackPublications: new Map([["trA", { trackSid: "trA", track: { attachedElements: [recycled], kind: "audio" } }]]),
        getTrackPublication() {},
    });
    roomA.switchActiveDevice = async (kind, id) => { await recycled.setSinkId(id); };

    // 1. Room A starts switching recycled element to dev-1 (stays pending).
    media.setAudioOutputDevice("dev-1");
    await new Promise(r => setImmediate(r));
    assert.ok(resolvePendingDev1);

    // 2. Room A leaves and Room B reuses the same recycled element and selects dev-2.
    await media.leave(false);
    assert.equal(Object.prototype.hasOwnProperty.call(recycled, "setSinkId"), false);
    await media.join({ token: "room-b", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    const roomB = rooms.at(-1);
    const trackB = { attachedElements: [recycled], kind: "audio" };
    roomB.remoteParticipants.set("2", {
        identity: "2",
        attributes: {},
        trackPublications: new Map(),
        audioTrackPublications: new Map([["trB", { trackSid: "trB", track: trackB }]]),
        getTrackPublication() {},
    });
    const roomBSwitches = [];
    roomB.switchActiveDevice = async (kind, id) => {
        roomBSwitches.push(id);
        await recycled.setSinkId(id);
    };
    media.setAudioOutputDevice("dev-2");
    await new Promise(r => setImmediate(r));
    assert.equal(recycled.sinkId, "dev-2");
    assert.deepEqual(roomBSwitches, ["dev-2"]);

    // 3. Room A's pending setSinkId("dev-1") finally completes -> reconciles Room B's recycled element back to dev-2.
    resolvePendingDev1();
    await new Promise(r => setImmediate(r));
    await new Promise(r => setImmediate(r));
    assert.equal(recycled.sinkId, "dev-2");
    assert.deepEqual(roomBSwitches, ["dev-2", "dev-2"]);

    // 4. LOW-1: Unsubscribing SDK-only publication releases guard immediately and ignores delayed settlements.
    let resolveDelayedDetached;
    recycled.setSinkId = id => {
        if (id === "dev-0") {
            return new Promise(resolve => {
                resolveDelayedDetached = () => {
                    recycled.sinkId = id;
                    resolve();
                };
            });
        }
        recycled.sinkId = id;
        return Promise.resolve();
    };
    // Re-guard after replacing setSinkId on the element.
    media.setAudioOutputDevice("dev-3");
    await new Promise(r => setImmediate(r));
    assert.ok(recycled.setSinkId.__driscordSinkGuard);
    const pendingDetached = recycled.setSinkId("dev-0");
    assert.ok(resolveDelayedDetached);

    trackB.attachedElements = [];
    roomB.remoteParticipants.get("2").audioTrackPublications.clear();
    roomB.emit(RoomEvent.TrackUnsubscribed, trackB, { trackSid: "trB" }, roomB.remoteParticipants.get("2"));
    assert.equal(recycled.setSinkId.__driscordSinkGuard, undefined, "unsubscribe must release SDK-only sink guard");

    const switchesBeforeDetachedSettle = roomBSwitches.length;
    resolveDelayedDetached();
    await pendingDetached;
    await new Promise(r => setImmediate(r));
    assert.equal(roomBSwitches.length, switchesBeforeDetachedSettle, "detached SDK element must not trigger reconcile");

    await media.leave(false);
});

test("Phase-7 MEDIUM-1: startup attachTrack preserves active SDK-managed sink guard on recycled element for custom and default outputs", async () => {
    for (const [roomBDevice, expectedSink] of [["new", "new"], ["default", ""]]) {
        for (const settleEarly of [false, true]) {
            let resolveRoomAOld;
            class RecycledStartupAudio {
                constructor() {
                    this.tag = "audio";
                    this.style = {};
                    this.dataset = {};
                    this.volume = 1;
                    this.muted = false;
                    this.paused = false;
                    this.sinkId = "";
                    this.listeners = new Map();
                }
                setAttribute() {}
                append() {}
                remove() {}
                addEventListener(type, fn) {
                    if (!this.listeners.has(type)) this.listeners.set(type, new Set());
                    this.listeners.get(type).add(fn);
                }
                removeEventListener(type, fn) { this.listeners.get(type)?.delete(fn); }
                setSinkId(id) {
                    if (id === "old" && !resolveRoomAOld) {
                        return new Promise(resolve => {
                            resolveRoomAOld = () => {
                                this.sinkId = id;
                                resolve();
                            };
                        });
                    }
                    this.sinkId = id;
                    return Promise.resolve();
                }
            }

            const peer = { identity: "2", name: "Alice", attributes: {}, trackPublications: new Map(), getTrackPublication() {} };
            const recycled = new RecycledStartupAudio();
            const { media, room: roomA, rooms } = await join({
                audioMocks: true,
                remoteParticipants: new Map([[peer.identity, peer]]),
                beforeJoin(m) { m.setNotificationVolume(0); },
                globals: { HTMLMediaElement: RecycledStartupAudio },
            });
            roomA.remoteParticipants.set("2", {
                identity: "2",
                attributes: {},
                trackPublications: new Map(),
                audioTrackPublications: new Map([["trA", { trackSid: "trA", track: { attachedElements: [recycled], kind: "audio" } }]]),
                getTrackPublication() {},
            });
            roomA.switchActiveDevice = async (kind, id) => { await recycled.setSinkId(id); };

            // 1. Room A starts pending setSinkId("old") on recycled element and leaves.
            media.setAudioOutputDevice("old");
            await new Promise(r => setImmediate(r));
            assert.ok(resolveRoomAOld);
            await media.leave(false);

            if (settleEarly) {
                // Pending write settles after Room A leaves, before Room B joins.
                resolveRoomAOld();
                await new Promise(r => setImmediate(r));
                assert.equal(recycled.sinkId, "old");
            }

            // 2. User selects roomBDevice ("new" or "default") and joins Room B where TrackSubscribed fires DURING connect.
            media.setAudioOutputDevice(roomBDevice);
            let trackB;
            const roomBSwitches = [];
            roomA.constructor.prototype.connect = async function connectRoomB() {
                this.state = "connected";
                this.emit(RoomEvent.ConnectionStateChanged, "connected");
                trackB = {
                    kind: "audio",
                    attachedElements: [recycled],
                    mediaStreamTrack: { id: `m-p7-m1-${roomBDevice}-${settleEarly}`, getSettings: () => ({}) },
                    attach(el) { this.attachedElements.push(el); },
                    detach() {},
                    setVolume() {},
                };
                const pubB = { trackSid: "trB", source: "microphone", track: trackB, isDesired: true };
                this.remoteParticipants.set("2", {
                    identity: "2",
                    attributes: {},
                    trackPublications: new Map([["trB", pubB]]),
                    audioTrackPublications: new Map([["trB", pubB]]),
                    getTrackPublication: src => (src === "microphone" ? pubB : undefined),
                });
                this.switchActiveDevice = async (kind, id) => {
                    roomBSwitches.push(id);
                    await Promise.all(trackB.attachedElements.map(el => el.setSinkId?.(id)));
                };
                // Emitted during connect so bindRoom buffers it until after initial routing -> startPlayback().
                this.emit(RoomEvent.TrackSubscribed, trackB, pubB, this.remoteParticipants.get("2"));
            };

            await media.join({ token: `room-b-${roomBDevice}-${settleEarly}`, url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
            const roomB = rooms.at(-1);
            assert.notEqual(roomB, roomA);
            assert.ok(recycled.setSinkId.__driscordSinkGuard, `must keep active SDK-managed guard for ${roomBDevice}`);
            assert.equal(recycled.setSinkId.__driscordSinkGuard.room, roomB);

            if (!settleEarly) {
                assert.equal(recycled.sinkId, expectedSink);
                // 3. Delayed Room A write settles -> reconciles recycled element under Room B back to expectedSink.
                resolveRoomAOld();
            }
            await new Promise(r => setImmediate(r));
            await new Promise(r => setImmediate(r));
            assert.equal(recycled.sinkId, expectedSink);
            assert.equal(roomBSwitches.at(-1), expectedSink);

            await media.leave(false);
            assert.equal(recycled.setSinkId.__driscordSinkGuard, undefined);
        }
    }
});

test("voice protection pauses congested screen video via livekit-media while keeping watch/audio state, snapshot screenPaused, stats paused, and SDK isDesired invariants", async () => {
    const enabledCalls = [];
    let t = 1000;
    let subRtt = 0.01;
    let aEmit = 0, aDel = 0, aTgt = 0, aRx = 0;
    let vBytes = 0, vNack = 0, vRx = 0, vLost = 0;

    const micTrack = {
        kind: "audio",
        mediaStreamTrack: { id: "m-vp-1", getSettings: () => ({}) },
        attach() {},
        detach() {},
        setVolume() {},
        async getRTCStatsReport() {
            return new Map([
                ["a1", {
                    id: "a1", type: "inbound-rtp", kind: "audio", timestamp: t,
                    jitterBufferDelay: aDel, jitterBufferTargetDelay: aTgt, jitterBufferMinimumDelay: aTgt,
                    jitterBufferEmittedCount: aEmit, packetsReceived: aRx, packetsLost: 0,
                }],
            ]);
        },
    };
    const micPub = {
        trackSid: "TR_vp_mic", source: "microphone", isMuted: false, isDesired: true, track: micTrack,
        setSubscribed(v) { this.isDesired = Boolean(v); },
    };

    const screenVideoTrack = {
        kind: "video",
        mediaStreamTrack: { id: "v-vp-1", getSettings: () => ({ width: 1920, height: 1080 }) },
        attach() {},
        detach() {},
        async getRTCStatsReport() {
            return new Map([
                ["c1", { id: "c1", type: "codec", mimeType: "video/H264" }],
                ["v1", {
                    id: "v1", type: "inbound-rtp", kind: "video", codecId: "c1", timestamp: t,
                    bytesReceived: vBytes, nackCount: vNack, framesDecoded: 60, framesPerSecond: 0,
                    frameWidth: 1920, frameHeight: 1080, packetsReceived: vRx, packetsLost: vLost,
                    jitterBufferEmittedCount: 60, jitterBufferDelay: 1.2,
                }],
            ]);
        },
    };
    const screenAudioTrack = {
        kind: "audio",
        mediaStreamTrack: { id: "sa-vp-1", getSettings: () => ({}) },
        attach() {},
        detach() {},
        setVolume() {},
        async getRTCStatsReport() { return new Map(); },
    };
    // Mirror LiveKit JS SDK 2.26.0 RemoteTrackPublication.setEnabled() isDesired guard.
    const screenVideoPub = {
        trackSid: "TR_vp_scr", source: "screen_share", kind: "video",
        isMuted: false, isDesired: false, isEnabled: true, isSubscribed: false, track: screenVideoTrack,
        setSubscribed(v) {
            this.isDesired = Boolean(v);
            this.isSubscribed = Boolean(v);
        },
        setEnabled(v) {
            if (!this.isDesired) return;
            this.isEnabled = Boolean(v);
            enabledCalls.push(this.isEnabled);
        },
    };
    const screenAudioPub = {
        trackSid: "TR_vp_sa", source: "screen_share_audio", kind: "audio",
        isMuted: false, isDesired: false, isEnabled: true, isSubscribed: false, track: screenAudioTrack,
        setSubscribed(v) { this.isDesired = Boolean(v); this.isSubscribed = Boolean(v); },
        setEnabled(v) { if (this.isDesired) this.isEnabled = Boolean(v); },
    };

    const peer = {
        identity: "2",
        name: "Streamer",
        attributes: {},
        isMicrophoneEnabled: true,
        trackPublications: new Map([
            [micPub.trackSid, micPub],
            [screenVideoPub.trackSid, screenVideoPub],
            [screenAudioPub.trackSid, screenAudioPub],
        ]),
        getTrackPublication(source) {
            for (const pub of this.trackPublications.values()) {
                if (pub.source === source) return pub;
            }
            return undefined;
        },
    };

    let vpPollCallback = null;
    const realSetInterval = globalThis.setInterval;
    const realClearInterval = globalThis.clearInterval;
    let fakeTimerId = 9000;
    const { media, room } = await join({
        remoteParticipants: new Map(),
        globals: {
            setInterval(fn, ms) {
                if (ms === 750) {
                    vpPollCallback = fn;
                    return ++fakeTimerId;
                }
                return realSetInterval(fn, ms);
            },
            clearInterval(id) {
                if (id > 9000) { vpPollCallback = null; return; }
                realClearInterval(id);
            },
        },
    });
    room.remoteParticipants.set(peer.identity, peer);
    room.engine = {
        pcManager: {
            subscriber: {
                async getStats() {
                    return new Map([
                        ["t1", { id: "t1", type: "transport", selectedCandidatePairId: "cp1" }],
                        ["cp1", { id: "cp1", type: "candidate-pair", state: "succeeded", nominated: true, currentRoundTripTime: subRtt, timestamp: t }],
                    ]);
                },
            },
        },
    };

    // Subscribe remote microphone and watch peer's screen share.
    room.emit(RoomEvent.TrackSubscribed, micTrack, micPub, peer);
    await media.watch("2", true);
    room.emit(RoomEvent.TrackSubscribed, screenVideoTrack, screenVideoPub, peer);
    room.emit(RoomEvent.TrackSubscribed, screenAudioTrack, screenAudioPub, peer);
    await new Promise(r => setImmediate(r));
    assert.ok(vpPollCallback, "voice protection poller should start when remote mic and screen are active");

    // Seed baseline + 2 congested intervals -> pauses screen video while keeping watch & screen_share_audio alive!
    subRtt = 0.85;
    for (let i = 0; i < 2; i++) {
        t += 1000;
        aEmit += 1000; aDel += 450; aTgt += 900; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        vpPollCallback();
        await new Promise(r => setImmediate(r));
    }

    assert.equal(screenVideoPub.isEnabled, false, "congested screen video should be paused via setEnabled(false)");
    assert.equal(screenVideoPub.isDesired, true, "screen video subscription remains desired while paused");
    assert.equal(screenAudioPub.isDesired, true, "screen share audio subscription remains desired");
    assert.equal(screenAudioPub.isEnabled, true, "screen share audio must remain enabled");
    assert.equal(media.snapshot().participants.find(p => p.identity === "2")?.screenPaused, true, "snapshot projects screenPaused");
    const stats = await media.screenStreamStats("screen:2", "2");
    assert.equal(stats.state, "paused", "screenStreamStats reports paused state");

    // Viewport resize while voice-protected (correct signature: identity, source, width, height)
    // must exercise updateScreenVideoEnabled() and NOT accidentally re-enable paused video!
    media.setViewport("2", "screen_share", 1280, 720);
    assert.equal(screenVideoPub.isEnabled, false, "viewport update must respect voice protection pause");

    // Unwatching then rewatching must restore video (respecting SDK isDesired guard on setEnabled)!
    await media.watch("2", false);
    assert.equal(screenVideoPub.isDesired, false);
    await media.watch("2", true);
    assert.equal(screenVideoPub.isDesired, true);
    assert.equal(screenVideoPub.isEnabled, true, "rewatching after unwatch must re-enable video after isDesired=true");

    // Re-trigger voice protection pause, then emit signal-only Reconnected to verify stale paused state clears!
    for (let i = 0; i < 3; i++) {
        t += 1000;
        aEmit += 1000; aDel += 450; aTgt += 900; aRx += 50;
        vBytes += 375_000; vNack += 120; vRx += 300; vLost += 40;
        vpPollCallback();
        await new Promise(r => setImmediate(r));
    }
    assert.equal(screenVideoPub.isEnabled, false, "re-triggered congestion should pause video before reconnect test");
    assert.equal(media.snapshot().participants.find(p => p.identity === "2")?.screenPaused, true);

    room.emit(RoomEvent.Reconnected);
    assert.equal(screenVideoPub.isEnabled, true, "signal-only Reconnected must release paused video");
    assert.equal(media.snapshot().participants.find(p => p.identity === "2")?.screenPaused, false);

    await media.leave(false);
});

function createAudioDomTracker() {
    let docBody = null;
    const attachedAudioHistory = [];
    let peakTotalAudio = 0;
    const peakPerTrackSid = new Map();

    function collectConnectedAudio(root, list = []) {
        if (!root?.children) return list;
        for (const child of root.children) {
            if (child.tag === "audio") list.push(child);
            collectConnectedAudio(child, list);
        }
        return list;
    }

    function recordConcurrency() {
        const live = collectConnectedAudio(docBody);
        if (live.length > peakTotalAudio) peakTotalAudio = live.length;
        const perSid = new Map();
        for (const el of live) {
            const sid = el.dataset.trackSid ?? "";
            perSid.set(sid, (perSid.get(sid) ?? 0) + 1);
        }
        for (const [sid, count] of perSid) {
            if (count > (peakPerTrackSid.get(sid) ?? 0)) peakPerTrackSid.set(sid, count);
        }
    }

    function decorateElement(el, tag, body) {
        docBody = body;
        el.children = [];
        el.parent = null;
        el.isConnected = false;
        el.removedCount = 0;
        const updateConnected = (node, connected) => {
            node.isConnected = connected;
            for (const child of node.children ?? []) updateConnected(child, connected);
        };
        el.append = (...nodes) => {
            for (const node of nodes) {
                if (!node) continue;
                if (node.parent) node.remove();
                node.parent = el;
                el.children.push(node);
                updateConnected(node, Boolean(el.isConnected));
                if (node.tag === "audio" && !attachedAudioHistory.includes(node)) {
                    attachedAudioHistory.push(node);
                }
                recordConcurrency();
            }
        };
        el.remove = () => {
            if (el.parent) {
                const index = el.parent.children.indexOf(el);
                if (index >= 0) el.parent.children.splice(index, 1);
                el.parent = null;
            }
            updateConnected(el, false);
            el.removedCount++;
            recordConcurrency();
        };
        if (tag === "audio") {
            el.sinkId = "";
            el.setSinkId = async id => { el.sinkId = id; };
        }
    }
    function liveAudioElements() {
        return collectConnectedAudio(docBody);
    }
    function resetPeaks() {
        peakTotalAudio = liveAudioElements().length;
        peakPerTrackSid.clear();
        recordConcurrency();
    }
    return {
        decorateElement,
        liveAudioElements,
        attachedAudioHistory,
        get peakTotalAudio() { return peakTotalAudio; },
        peakPerTrackSid,
        resetPeaks,
    };
}

function makeAudioTrack(id) {
    const attached = [];
    const detached = [];
    return {
        kind: "audio",
        mediaStreamTrack: { id, getSettings: () => ({}) },
        attached,
        detached,
        attach(el) { this.el = el; attached.push(el); },
        detach(el) { detached.push(el); },
        setVolume() {},
    };
}

test("loadeddata only publishes state for the current track and room", async () => {
    const { media, room, states } = await join();
    const peer = { identity: "2" };
    const pub = { trackSid: "mic", source: "microphone" };
    const first = makeAudioTrack("first");
    const next = makeAudioTrack("next");
    room.emit(RoomEvent.TrackSubscribed, first, pub, peer);
    const [loaded] = first.el.listeners.get("loadeddata");
    const before = states.length;
    first.el.dispatchEvent(new Event("loadeddata"));
    assert.equal(states.length, before + 1);

    room.emit(RoomEvent.TrackSubscribed, next, pub, peer);
    assert.equal(first.el.listeners.get("loadeddata").size, 0);
    const replaced = states.length;
    loaded();
    assert.equal(states.length, replaced);
    const [nextLoaded] = next.el.listeners.get("loadeddata");
    room.changeState("disconnected");
    const disconnected = states.length;
    nextLoaded();
    assert.equal(states.length, disconnected);
    await media.leave();
    assert.equal(next.el.listeners.get("loadeddata").size, 0);
    const retired = states.length;
    nextLoaded();
    assert.equal(states.length, retired);
});

test("VOICE-07-WEB: retired room events are ignored after leave and direct rejoin without corrupting active room or audio elements", async () => {
    const dom = createAudioDomTracker();
    const peerA = {
        identity: "2", name: "Alice", attributes: { voice: "active" }, isMicrophoneEnabled: true,
        trackPublications: new Map(),
        getTrackPublication() {},
    };
    const { media, room: roomA, rooms, reports, states, playedSounds } = await join({
        audioMocks: true,
        remoteParticipants: new Map([[peerA.identity, peerA]]),
        decorateElement: dom.decorateElement,
    });
    const trackA = makeAudioTrack("m-room-a");
    const pubA = { trackSid: "TR_shared_mic", source: "microphone", track: trackA, isDesired: true, setSubscribed() {} };
    peerA.trackPublications.set(pubA.trackSid, pubA);
    peerA.getTrackPublication = source => source === "microphone" ? pubA : undefined;

    roomA.emit(RoomEvent.TrackSubscribed, trackA, pubA, peerA);
    roomA.emit(RoomEvent.ActiveSpeakersChanged, [peerA]);
    assert.equal(dom.liveAudioElements().length, 1);
    const elA = trackA.el;

    // Path 1: explicit leave followed by joining roomB with colliding identity "2" and trackSid "TR_shared_mic".
    await media.leave(false);
    assert.equal(dom.liveAudioElements().length, 0, "leave must remove all active audio elements");
    assert.deepEqual(trackA.detached, [elA]);
    assert.equal(elA.removedCount, 1);

    const peerBSubCalls = [];
    const trackB = makeAudioTrack("m-room-b");
    const pubB = {
        trackSid: "TR_shared_mic", source: "microphone", track: trackB, isDesired: true,
        setSubscribed(value) { this.isDesired = Boolean(value); peerBSubCalls.push(value); },
    };
    const peerB = {
        identity: "2", name: "Alice", attributes: { voice: "active" }, isMicrophoneEnabled: true,
        trackPublications: new Map([[pubB.trackSid, pubB]]),
        getTrackPublication: source => source === "microphone" ? pubB : undefined,
    };
    await media.join({ token: "room-b", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    const roomB = rooms.at(-1);
    assert.notEqual(roomB, roomA);
    const roomBSwitches = [];
    roomB.remoteParticipants = new Map([[peerB.identity, peerB]]);
    roomB.switchActiveDevice = async (_kind, id) => { roomBSwitches.push(id); };
    roomB.emit(RoomEvent.TrackSubscribed, trackB, pubB, peerB);
    roomB.emit(RoomEvent.ActiveSpeakersChanged, [peerB]);
    await new Promise(resolve => setImmediate(resolve));

    assert.equal(dom.liveAudioElements().length, 1);
    const elB = trackB.el;
    assert.equal(dom.liveAudioElements()[0], elB);
    assert.equal(media.snapshot().participants.find(p => p.identity === "2")?.speaking, true);

    const reportsBefore = reports.length;
    const statesBefore = states.length;
    const soundsBefore = playedSounds.length;
    const switchesBefore = roomBSwitches.length;
    // Mark roomB's microphone undesired so stale SignalConnected on roomA would subscribe if unguarded (M1).
    pubB.isDesired = false;
    const subCallsBefore = peerBSubCalls.length;

    // Emit stale lifecycle and track events from retired roomA (including colliding identity and trackSid).
    const staleTrackNew = makeAudioTrack("m-stale-new");
    const staleTrackColliding = makeAudioTrack("m-stale-colliding");
    roomA.emit(RoomEvent.SignalConnected);
    assert.equal(peerBSubCalls.length, subCallsBefore, "stale roomA SignalConnected must not reconcile roomB subscriptions");
    assert.equal(pubB.isDesired, false);
    roomA.emit(RoomEvent.ConnectionStateChanged, "reconnecting");
    roomA.emit(RoomEvent.Reconnected);
    roomA.emit(RoomEvent.TrackSubscribed, staleTrackNew, { trackSid: "TR_stale_only", source: "microphone" }, peerA);
    roomA.emit(RoomEvent.TrackSubscribed, staleTrackColliding, { trackSid: "TR_shared_mic", source: "microphone" }, peerA);
    roomA.emit(RoomEvent.TrackUnsubscribed, trackA, pubA, peerA);
    roomA.emit(RoomEvent.ActiveSpeakersChanged, []);
    roomA.emit(RoomEvent.ParticipantDisconnected, peerA);
    roomA.emit(RoomEvent.ConnectionStateChanged, "disconnected");
    roomA.emit(RoomEvent.Disconnected, DisconnectReason.ROOM_DELETED);
    await new Promise(resolve => setImmediate(resolve));

    const snapB = media.snapshot();
    assert.equal(snapB.connection, "connected");
    assert.equal(snapB.disconnectReason, null);
    assert.equal(snapB.disconnectCause, "");
    assert.equal(snapB.participants.find(p => p.identity === "2")?.speaking, true);
    assert.deepEqual(dom.liveAudioElements(), [elB], "stale roomA events must not add or remove roomB audio elements");
    assert.equal(elB.isConnected, true);
    assert.equal(elB.removedCount, 0);
    assert.deepEqual(trackB.detached, []);
    assert.equal(staleTrackNew.attached.length, 0);
    assert.equal(staleTrackColliding.attached.length, 0);
    assert.equal(reports.length, reportsBefore);
    assert.equal(states.length, statesBefore);
    assert.equal(playedSounds.length, soundsBefore);
    assert.equal(roomBSwitches.length, switchesBefore);
    assert.equal(peerBSubCalls.length, subCallsBefore);

    // Positive control: SignalConnected on the active roomB DOES reconcile the undesired microphone.
    roomB.emit(RoomEvent.SignalConnected);
    assert.equal(peerBSubCalls.length, subCallsBefore + 1);
    assert.equal(pubB.isDesired, true);

    // Path 2: direct rejoin without explicit leave() replacing roomB with roomC.
    await media.join({ token: "room-c", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    const roomC = rooms.at(-1);
    assert.notEqual(roomC, roomB);
    assert.deepEqual(trackB.detached, [elB]);
    assert.equal(elB.removedCount, 1);
    assert.equal(dom.liveAudioElements().length, 0);

    const trackC = makeAudioTrack("m-room-c");
    const pubC = { trackSid: "TR_roomC_mic", source: "microphone", track: trackC, isDesired: true, setSubscribed() {} };
    const peerC = {
        identity: "2", name: "Alice", attributes: { voice: "active" }, isMicrophoneEnabled: true,
        trackPublications: new Map([[pubC.trackSid, pubC]]),
        getTrackPublication: source => source === "microphone" ? pubC : undefined,
    };
    roomC.remoteParticipants = new Map([[peerC.identity, peerC]]);
    roomC.emit(RoomEvent.TrackSubscribed, trackC, pubC, peerC);
    const elC = trackC.el;
    assert.deepEqual(dom.liveAudioElements(), [elC]);

    roomB.emit(RoomEvent.Reconnected);
    roomB.emit(RoomEvent.TrackSubscribed, makeAudioTrack("m-stale-b"), { trackSid: "TR_roomC_mic", source: "microphone" }, peerB);
    roomB.emit(RoomEvent.TrackUnsubscribed, trackB, { trackSid: "TR_roomC_mic", source: "microphone" }, peerB);
    roomB.emit(RoomEvent.ParticipantDisconnected, peerB);
    roomB.emit(RoomEvent.Disconnected, DisconnectReason.PARTICIPANT_REMOVED);
    await new Promise(resolve => setImmediate(resolve));

    assert.equal(media.snapshot().connection, "connected");
    assert.equal(media.snapshot().disconnectCause, "");
    assert.deepEqual(dom.liveAudioElements(), [elC]);
    assert.equal(elC.removedCount, 0);
    assert.equal(dom.peakTotalAudio, 1, "retired room events must never create transient duplicate audio elements");

    await media.leave(false);
    assert.deepEqual(trackC.detached, [elC], "final leave must detach active roomC audio track");
    assert.equal(dom.liveAudioElements().length, 0);
    assert.equal(elC.removedCount, 1);
    assert.equal(elC.isConnected, false);
});

test("VOICE-07-WEB: reconnect and track re-subscription reconcile output sink and subscriptions with zero duplicate audio elements", async () => {
    const dom = createAudioDomTracker();
    const micSubCalls = [];
    const screenAudioSubCalls = [];
    const micTrack1 = makeAudioTrack("m-reconn-1");
    const screenAudioTrack1 = makeAudioTrack("sa-reconn-1");
    const micPub1 = {
        trackSid: "TR_mic_1", source: "microphone", track: micTrack1, isDesired: true, isMuted: false,
        setSubscribed(value) { this.isDesired = Boolean(value); micSubCalls.push(value); },
    };
    const screenAudioPub1 = {
        trackSid: "TR_scr_audio_1", source: "screen_share_audio", track: screenAudioTrack1, isDesired: true, isMuted: false,
        setSubscribed(value) { this.isDesired = Boolean(value); screenAudioSubCalls.push(value); },
    };
    const peer = {
        identity: "2", name: "Bob", attributes: { voice: "active" }, isMicrophoneEnabled: true,
        trackPublications: new Map([
            [micPub1.trackSid, micPub1],
            [screenAudioPub1.trackSid, screenAudioPub1],
        ]),
        getTrackPublication: source => [...peer.trackPublications.values()].find(pub => pub.source === source),
    };

    const { media, room, rooms } = await join({
        audioMocks: true,
        watching: ["2"],
        remoteParticipants: new Map(),
        beforeJoin(m) {
            m.setNotificationVolume(0);
        },
        globals: {
            HTMLMediaElement: { prototype: { setSinkId() {} } },
        },
        decorateElement: dom.decorateElement,
    });
    const roomSwitches = [];
    room.remoteParticipants.set(peer.identity, peer);
    room.switchActiveDevice = async (_kind, id) => {
        roomSwitches.push(id);
        for (const el of dom.liveAudioElements()) await el.setSinkId(id);
    };
    media.setAudioOutputDevice("headset");
    await new Promise(resolve => setImmediate(resolve));

    room.emit(RoomEvent.TrackSubscribed, micTrack1, micPub1, peer);
    room.emit(RoomEvent.TrackSubscribed, screenAudioTrack1, screenAudioPub1, peer);
    await new Promise(resolve => setImmediate(resolve));

    const elMic1 = micTrack1.el;
    const elScr1 = screenAudioTrack1.el;
    assert.deepEqual(dom.liveAudioElements(), [elMic1, elScr1]);
    assert.equal(elMic1.sinkId, "headset");
    assert.equal(elScr1.sinkId, "headset");
    assert.equal(dom.peakPerTrackSid.get("TR_mic_1"), 1);
    assert.equal(dom.peakPerTrackSid.get("TR_scr_audio_1"), 1);
    assert.equal(dom.peakTotalAudio, 2);

    // Signal-only reconnect must force subscription reconciliation and output sink reconciliation
    // without creating even transient duplicate audio elements.
    dom.resetPeaks();
    const micSubsBefore = micSubCalls.length;
    const screenSubsBefore = screenAudioSubCalls.length;
    const switchesBefore = roomSwitches.length;
    room.changeState("reconnecting");
    room.changeState("connected");
    room.emit(RoomEvent.Reconnected);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(micSubCalls.length, micSubsBefore + 1, "Reconnected must force microphone subscription reconciliation");
    assert.equal(micSubCalls.at(-1), true);
    assert.equal(screenAudioSubCalls.length, screenSubsBefore + 1, "Reconnected must force watched screen audio reconciliation");
    assert.equal(screenAudioSubCalls.at(-1), true);
    assert.ok(roomSwitches.length > switchesBefore, "Reconnected must reconcile audio output sink");
    assert.equal(roomSwitches.at(-1), "headset");
    assert.deepEqual(dom.liveAudioElements(), [elMic1, elScr1], "signal-only Reconnected must keep existing audio elements unchanged");
    assert.equal(dom.peakPerTrackSid.get("TR_mic_1"), 1, "signal-only Reconnected must never create a transient duplicate for TR_mic_1");
    assert.equal(dom.peakPerTrackSid.get("TR_scr_audio_1"), 1, "signal-only Reconnected must never create a transient duplicate for TR_scr_audio_1");
    assert.equal(dom.peakTotalAudio, 2, "signal-only Reconnected must never exceed 2 concurrent audio elements");

    // Case A: Re-subscription for the same trackSid without intervening TrackUnsubscribed must cleanly replace elMic1
    // with zero transient duplicate elements at any instant during replacement.
    dom.resetPeaks();
    const micTrack1Rebuilt = makeAudioTrack("m-reconn-1-rebuilt");
    micPub1.track = micTrack1Rebuilt;
    room.emit(RoomEvent.TrackSubscribed, micTrack1Rebuilt, micPub1, peer);
    await new Promise(resolve => setImmediate(resolve));

    const elMic2 = micTrack1Rebuilt.el;
    assert.notEqual(elMic2, elMic1);
    assert.deepEqual(micTrack1.detached, [elMic1], "superseded track must detach its old audio element");
    assert.equal(elMic1.removedCount, 1, "superseded audio element must be removed from DOM");
    assert.equal(elMic1.isConnected, false);
    assert.equal(elMic1.parent, null);
    assert.equal(elMic2.isConnected, true);
    assert.equal(elMic2.sinkId, "headset", "replacement audio element must inherit selected output sink");
    assert.deepEqual(dom.liveAudioElements(), [elScr1, elMic2], "must contain strictly 2 audio elements with zero duplicates");
    assert.equal(dom.peakPerTrackSid.get("TR_mic_1"), 1, "same-SID replacement must never create even a transient duplicate");
    assert.equal(dom.peakPerTrackSid.get("TR_scr_audio_1"), 1);
    assert.equal(dom.peakTotalAudio, 2);

    room.emit(RoomEvent.TrackUnsubscribed, micTrack1, micPub1, peer);
    assert.deepEqual(dom.liveAudioElements(), [elScr1, elMic2], "late unsubscribe must preserve the replacement");
    assert.deepEqual(micTrack1Rebuilt.detached, []);

    // Case B: TrackUnsubscribed followed by TrackSubscribed with a new trackSid for the same participant.
    dom.resetPeaks();
    room.emit(RoomEvent.TrackUnsubscribed, micTrack1Rebuilt, micPub1, peer);
    assert.deepEqual(micTrack1Rebuilt.detached, [elMic2]);
    assert.equal(elMic2.removedCount, 1);
    assert.equal(elMic2.isConnected, false);
    assert.deepEqual(dom.liveAudioElements(), [elScr1]);

    const micTrack2 = makeAudioTrack("m-reconn-2");
    const micPub2 = {
        trackSid: "TR_mic_2", source: "microphone", track: micTrack2, isDesired: true, isMuted: false,
        setSubscribed(value) { this.isDesired = Boolean(value); },
    };
    peer.trackPublications.delete(micPub1.trackSid);
    peer.trackPublications.set(micPub2.trackSid, micPub2);
    room.emit(RoomEvent.TrackSubscribed, micTrack2, micPub2, peer);
    await new Promise(resolve => setImmediate(resolve));

    const elMic3 = micTrack2.el;
    assert.equal(elMic3.isConnected, true);
    assert.equal(elMic3.sinkId, "headset");
    assert.deepEqual(dom.liveAudioElements(), [elScr1, elMic3]);
    assert.equal(dom.peakPerTrackSid.get("TR_mic_2"), 1);
    assert.equal(dom.peakPerTrackSid.get("TR_scr_audio_1"), 1);
    assert.equal(dom.peakTotalAudio, 2);

    // Case C: Full rejoin where duplicate TrackSubscribed fires during connect (pendingAudio) and again after Reconnected.
    dom.resetPeaks();
    const rejoinTrackA = makeAudioTrack("m-rejoin-a");
    const rejoinTrackB = makeAudioTrack("m-rejoin-b");
    const rejoinPub = {
        trackSid: "TR_rejoin_mic", source: "microphone", track: rejoinTrackB, isDesired: true, isMuted: false,
        setSubscribed(value) { this.isDesired = Boolean(value); },
    };
    const rejoinPeer = {
        identity: "2", name: "Bob", attributes: { voice: "active" }, isMicrophoneEnabled: true,
        trackPublications: new Map([[rejoinPub.trackSid, rejoinPub]]),
        getTrackPublication: source => source === "microphone" ? rejoinPub : undefined,
    };
    let sawRejoinAttach = false;
    const origRejoinAttach = rejoinTrackB.attach.bind(rejoinTrackB);
    rejoinTrackB.attach = el => {
        origRejoinAttach(el);
        sawRejoinAttach = true;
        assert.deepEqual(screenAudioTrack1.detached, [elScr1], "old screen audio must already be detached before rejoin audio attaches");
        assert.deepEqual(micTrack2.detached, [elMic3], "old microphone must already be detached before rejoin audio attaches");
        assert.deepEqual(dom.liveAudioElements(), [el], "rejoin microphone must never overlap with old room audio elements");
    };
    const originalConnect = room.constructor.prototype.connect;
    room.constructor.prototype.connect = async function connectWithQueuedAudio() {
        this.remoteParticipants = new Map([[rejoinPeer.identity, rejoinPeer]]);
        this.state = "connected";
        this.emit(RoomEvent.ConnectionStateChanged, "connected");
        // Emit two TrackSubscribed events for the same trackSid before startPlayback runs.
        this.emit(RoomEvent.TrackSubscribed, rejoinTrackA, rejoinPub, rejoinPeer);
        this.emit(RoomEvent.TrackSubscribed, rejoinTrackB, rejoinPub, rejoinPeer);
        this.emit(RoomEvent.TrackUnsubscribed, rejoinTrackA, rejoinPub, rejoinPeer);
    };
    try {
        await media.join({ token: "rejoin-room", url: "ws://127.0.0.1" }, { microphone: false, autoSubscribe: false });
    } finally {
        room.constructor.prototype.connect = originalConnect;
    }
    const room2 = rooms.at(-1);
    assert.notEqual(room2, room);
    assert.equal(sawRejoinAttach, true, "rejoinTrackB.attach must run during rejoin");
    assert.deepEqual(screenAudioTrack1.detached, [elScr1]);
    assert.deepEqual(micTrack2.detached, [elMic3]);
    assert.equal(elScr1.removedCount, 1);
    assert.equal(elMic3.removedCount, 1);
    assert.equal(rejoinTrackA.attached.length, 0, "superseded pendingAudio track must never attach");
    assert.equal(rejoinTrackB.attached.length, 1, "active pendingAudio track must attach exactly once");
    assert.equal(dom.liveAudioElements().length, 1, "rejoin must attach strictly 1 audio element");
    const elRejoin1 = rejoinTrackB.el;
    assert.equal(dom.liveAudioElements()[0], elRejoin1);
    assert.equal(elRejoin1.isConnected, true);
    assert.equal(dom.peakPerTrackSid.get("TR_rejoin_mic"), 1, "initial rejoin must never create transient duplicates for TR_rejoin_mic");
    assert.equal(dom.peakTotalAudio, 2, "old room elements must tear down before rejoin attaches new audio");

    // Signal-only Reconnected on room2 must not create transient duplicates before or during replacement.
    dom.resetPeaks();
    room2.emit(RoomEvent.Reconnected);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(dom.liveAudioElements(), [elRejoin1], "room2 Reconnected must keep elRejoin1 before replacement");
    assert.equal(dom.peakPerTrackSid.get("TR_rejoin_mic"), 1, "room2 Reconnected must never create transient duplicates");
    assert.equal(dom.peakTotalAudio, 1, "room2 Reconnected must never exceed 1 concurrent audio element");

    const rejoinTrackC = makeAudioTrack("m-rejoin-c");
    rejoinPub.track = rejoinTrackC;
    room2.emit(RoomEvent.TrackSubscribed, rejoinTrackC, rejoinPub, rejoinPeer);
    await new Promise(resolve => setImmediate(resolve));
    const elRejoin2 = rejoinTrackC.el;
    assert.deepEqual(rejoinTrackB.detached, [elRejoin1]);
    assert.equal(elRejoin1.removedCount, 1);
    assert.equal(elRejoin1.isConnected, false);
    assert.deepEqual(dom.liveAudioElements(), [elRejoin2], "post-reconnect re-subscription must leave strictly 1 audio element");
    assert.equal(dom.peakPerTrackSid.get("TR_rejoin_mic"), 1, "post-reconnect replacement must never have transient duplicates");
    assert.equal(dom.peakTotalAudio, 1);

    await media.leave(false);
    assert.deepEqual(rejoinTrackC.detached, [elRejoin2], "final leave must detach the final active audio track");
    assert.ok(dom.attachedAudioHistory.includes(elRejoin2), "attached audio history must include the final active element");
    assert.equal(dom.liveAudioElements().length, 0, "final leave must leave zero audio elements");
    for (const el of dom.attachedAudioHistory) {
        assert.equal(el.isConnected, false, "every previously attached audio element must be disconnected after leave");
        assert.equal(el.parent, null, "every previously attached audio element must be unparented after leave");
        assert.equal(el.removedCount, 1, "every previously attached audio element must be removed exactly once");
    }
});
