import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import vm from "node:vm";
import { createInputSensitivityProcessor } from "./audio-sensitivity.js";
import { createAudio } from "./audio.js";

test("a stuck notification sink cannot hold the call output queue", async t => {
    const original = Object.getOwnPropertyDescriptor(globalThis, "window");
    const navigator = Object.getOwnPropertyDescriptor(globalThis, "navigator");
    globalThis.window = {};
    if (!navigator) globalThis.navigator = {};
    t.after(() => {
        if (original) Object.defineProperty(globalThis, "window", original);
        else delete globalThis.window;
        if (!navigator) delete globalThis.navigator;
    });
    const attempts = [], alerts = [], timers = [];
    t.mock.method(globalThis, "setTimeout", fn => { timers.push(fn); return fn; });
    t.mock.method(globalThis, "clearTimeout", fn => timers.splice(timers.indexOf(fn), 1));
    const room = {state:"connected", async switchActiveDevice(type, id) { attempts.push([type, id]); }};
    const notification = {context:{setSinkId(id) { alerts.push(id); return new Promise(() => {}); }}};
    const audio = createAudio({room}, {getNotificationAudio:() => notification});
    const call = {context:{setSinkId() {}}};
    audio.attachRoomAudio(call);
    for (const id of ["speakers", "headphones"]) {
        audio.setAudioOutputDevice(id);
        await new Promise(resolve => setImmediate(resolve));
    }
    assert.deepEqual(attempts, [["audiooutput", "speakers"], ["audiooutput", "headphones"]]);
    assert.deepEqual(alerts, ["speakers"]);
    assert.equal(timers.length, 1);
    timers[0]();
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(alerts, ["speakers", "headphones"]);
});

test("worklet opens on the first loud audio block, holds, fades closed, and passes automatic mode", async () => {
    const source = await readFile(new URL("./audio-sensitivity-worklet.js", import.meta.url), "utf8");
    let Processor;
    class WorkletBase {
        constructor() {
            this.messages = [];
            this.port = { onmessage: null, postMessage: value => this.messages.push(value) };
        }
    }
    vm.runInNewContext(source, {
        AudioWorkletProcessor: WorkletBase,
        sampleRate: 48000,
        registerProcessor(_name, constructor) { Processor = constructor; },
        Math, Object,
    });
    // Automatic is also the initial WebRTC mode, before any settings change.
    const automatic = new Processor({ processorOptions: { thresholdDbfs: null } });
    const lowInput = new Float32Array(128).fill(.0001);
    const lowOutput = new Float32Array(128);
    automatic.process([[lowInput]], [[lowOutput]]);
    assert.deepEqual(lowOutput, lowInput);
    const processor = new Processor({ processorOptions: { thresholdDbfs: -50, holdMs: 300 } });
    const input = new Float32Array(128).fill(.01);
    const output = new Float32Array(128);
    const run = samples => {
        processor.process([[samples]], [[output]]);
        return [...output];
    };

    assert.deepEqual(run(input), [...input]);
    for (let block = 0; block < 18; block++) run(input);
    assert.ok(processor.messages.length > 0);
    assert.equal(processor.messages.at(-1).gateOpen, true);

    const quiet = new Float32Array(128).fill(.001);
    for (let block = 0; block < 112; block++) run(quiet);
    assert.equal(processor.remainingSamples, 64);
    const closing = run(quiet);
    run(quiet);
    run(quiet);
    assert.equal(processor.messages.at(-1).gateOpen, false);
    assert.ok(closing[0] > 0 && closing[1] < closing[0]);
    assert.equal(run(quiet).at(-1), 0);

    processor.port.onmessage({ data: { thresholdDbfs: null } });
    assert.deepEqual(run(quiet), [...quiet]);
    for (let block = 0; block < 18; block++) run(quiet);
    assert.equal(processor.messages.at(-1).gateOpen, null);
});

test("sensitivity graph loads a static worklet, updates threshold, resumes, and fully releases", async () => {
    const original = { MediaStream: globalThis.MediaStream, AudioWorkletNode: globalThis.AudioWorkletNode };
    let moduleUrl;
    let latest;
    let node;
    let outputStopped = false;
    let resumed = false;
    let sourceDisconnected = false;
    let workletDisconnected = false;
    let destinationDisconnected = false;
    class WorkletNodeMock {
        constructor(context, name, options) {
            assert.equal(name, "driscord-input-sensitivity");
            this.options = options;
            node = this;
            this.connected = false;
            this.port = { onmessage: null, messages: [], postMessage(value) { this.messages.push(value); } };
        }
        connect() { this.connected = true; }
        disconnect() { workletDisconnected = true; }
    }
    globalThis.AudioWorkletNode = WorkletNodeMock;
    globalThis.MediaStream = class { constructor(tracks) { this.tracks = tracks; } };
    const output = { stop() { outputStopped = true; } };
    const source = { connect() {}, disconnect() { sourceDisconnected = true; } };
    const destination = {
        connect() {}, disconnect() { destinationDisconnected = true; },
        stream: { getAudioTracks: () => [output], getTracks: () => [output] },
    };
    const context = {
        state: "suspended",
        audioWorklet: { async addModule(url) { moduleUrl = url; } },
        createMediaStreamSource(stream) { assert.equal(stream.tracks[0].id, "source"); return source; },
        createMediaStreamDestination() { return destination; },
        async resume() { resumed = true; },
    };
    let threshold = -50;
    try {
        const graph = await createInputSensitivityProcessor(context, { id: "source" }, () => threshold, value => { latest = value; });
        assert.ok(graph);
        assert.equal(moduleUrl, "/audio-sensitivity-worklet.js");
        assert.equal(graph.processedTrack, output);
        assert.equal(node.options.processorOptions.thresholdDbfs, -50);
        node.port.onmessage({ data: { levelDbfs: -45, gateOpen: true, outputRms: .02 } });
        assert.deepEqual(latest, { levelDbfs: -45, gateOpen: true, rms: .02 });
        graph.setThreshold();
        threshold = -42;
        graph.setThreshold();
        assert.deepEqual(node.port.messages, [{ thresholdDbfs: -42 }]);
        graph.resume();
        await Promise.resolve();
        assert.equal(resumed, true);
        assert.equal(sourceDisconnected, false);
        graph.destroy();
        graph.destroy();
        assert.equal(sourceDisconnected, true);
        assert.equal(workletDisconnected, true);
        assert.equal(destinationDisconnected, true);
        assert.equal(outputStopped, true);
    } finally {
        globalThis.MediaStream = original.MediaStream;
        globalThis.AudioWorkletNode = original.AudioWorkletNode;
    }
});
