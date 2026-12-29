import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import vm from "node:vm";
import { createMicrophoneProcessor } from "./microphone.js";

const rnnoiseWorkletSource = readFileSync(new URL("../rnnoise-worklet.js", import.meta.url), "utf8");

let freshCounter = 0;
function importFreshRnnoise() {
    return import(`./rnnoise.js?case=${++freshCounter}`);
}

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

function installFakeTimers(t) {
    let now = 0;
    let nextId = 1;
    const timeouts = new Map();
    t.mock.method(globalThis, "setTimeout", (fn, delay = 0) => {
        const id = nextId++;
        timeouts.set(id, { fn, deadline: now + delay });
        return id;
    });
    t.mock.method(globalThis, "clearTimeout", id => { timeouts.delete(id); });
    return {
        timeouts,
        advance(ms) {
            now += ms;
            for (const [id, entry] of [...timeouts]) {
                if (entry.deadline > now) continue;
                timeouts.delete(id);
                entry.fn();
            }
        },
    };
}

function makeMockAudioWorkletNode(onCreate) {
    return class MockAudioWorkletNode {
        constructor(context, name, options) {
            this.context = context;
            this.name = name;
            this.options = options;
            this.connected = [];
            this.disconnected = 0;
            this.onprocessorerror = null;
            this.port = {
                onmessage: null,
                messages: [],
                closed: false,
                postMessage(data) { this.messages.push(data); },
                close() { this.closed = true; },
            };
            onCreate?.(this);
        }

        connect(target) { this.connected.push(target); }
        disconnect() { this.disconnected++; }
    };
}

test("createRnnoiseNode rejects when AudioWorklet or AudioWorkletNode is unavailable", async t => {
    const { createRnnoiseNode } = await importFreshRnnoise();
    // Missing AudioWorkletNode while context.audioWorklet is present.
    setGlobal(t, "AudioWorkletNode", undefined);
    await assert.rejects(
        () => createRnnoiseNode({ audioWorklet: { addModule: async () => {} } }, 0.5, new AbortController().signal),
        /AudioWorklet is unavailable/,
    );

    // Missing context.audioWorklet while AudioWorkletNode is present.
    setGlobal(t, "AudioWorkletNode", makeMockAudioWorkletNode());
    await assert.rejects(
        () => createRnnoiseNode({ audioWorklet: null }, 0.5, new AbortController().signal),
        /AudioWorklet is unavailable/,
    );
});

test("createRnnoiseNode loads WASM and worklet once, retries independently after fetch failure or addModule timeout, and disposes cleanly", async t => {
    const timers = installFakeTimers(t);
    const { createRnnoiseNode, destroyRnnoiseNode } = await importFreshRnnoise();

    let fetchCalls = 0;
    let compileCalls = 0;
    const compiledModule = { tag: "wasm-module" };
    let failFetch = true;
    setGlobal(t, "fetch", async url => {
        fetchCalls++;
        assert.equal(url, "/driscord_rnnoise.wasm");
        if (failFetch) throw new Error("network down");
        return { ok: true };
    });
    t.mock.method(WebAssembly, "compileStreaming", async responsePromise => {
        compileCalls++;
        await responsePromise;
        return compiledModule;
    });

    const createdNodes = [];
    setGlobal(t, "AudioWorkletNode", makeMockAudioWorkletNode(node => {
        createdNodes.push(node);
        queueMicrotask(() => node.port.onmessage?.({ data: "ready" }));
    }));

    // 1. Fetch failure clears rnnoiseModule cache independently while worklet succeeds.
    let addModuleCalls = 0;
    const okContext = {
        audioWorklet: {
            addModule(url) {
                addModuleCalls++;
                assert.equal(url, "/rnnoise-worklet.js");
                return Promise.resolve();
            },
        },
    };
    await assert.rejects(
        () => createRnnoiseNode(okContext, 0.7, new AbortController().signal),
        /network down/,
    );
    assert.equal(fetchCalls, 1);
    assert.equal(addModuleCalls, 1);

    // Retry with fetch restored succeeds and reuses already-loaded worklet on okContext.
    failFetch = false;
    const node1 = await createRnnoiseNode(okContext, 0.65, new AbortController().signal);
    assert.equal(fetchCalls, 2);
    assert.equal(compileCalls, 2);
    assert.equal(addModuleCalls, 1);
    assert.equal(node1.name, "driscord-rnnoise");
    assert.deepEqual(node1.options.processorOptions, { module: compiledModule, threshold: 0.65 });
    assert.equal(node1.port.onmessage, null);
    assert.equal(node1.onprocessorerror, null);

    // 2. addModule timeout on a second context clears per-context cache independently and succeeds on retry.
    let secondAddModuleCalls = 0;
    const flakyContext = {
        audioWorklet: {
            addModule(url) {
                secondAddModuleCalls++;
                assert.equal(url, "/rnnoise-worklet.js");
                if (secondAddModuleCalls === 1) return new Promise(() => {});
                return Promise.resolve();
            },
        },
    };
    const timedOutAttempt = createRnnoiseNode(flakyContext, 0.8, new AbortController().signal);
    const timeoutErrPromise = timedOutAttempt.catch(err => err);
    timers.advance(4000);
    assert.match((await timeoutErrPromise).message, /Audio setup timed out/);
    assert.equal(secondAddModuleCalls, 1);

    const node2 = await createRnnoiseNode(flakyContext, 0.8, new AbortController().signal);
    assert.equal(secondAddModuleCalls, 2);
    assert.equal(fetchCalls, 2);

    // Third attempt on flakyContext reuses both cached WASM module and cached context worklet.
    const node3 = await createRnnoiseNode(flakyContext, 0.85, new AbortController().signal);
    assert.equal(secondAddModuleCalls, 2);
    assert.equal(fetchCalls, 2);
    assert.equal(createdNodes.length, 3);

    destroyRnnoiseNode(node1);
    destroyRnnoiseNode(node2);
    destroyRnnoiseNode(node3);
    assert.deepEqual(node1.port.messages, ["dispose"]);
    assert.equal(node1.port.closed, true);
    assert.equal(node1.disconnected, 1);
});

test("createRnnoiseNode honors cold pre-abort and mid-load abort without blocking or breaking other callers", async t => {
    const { createRnnoiseNode, destroyRnnoiseNode } = await importFreshRnnoise();
    let fetchCalls = 0;
    let addModuleCalls = 0;
    let finishWorklet;
    const compiledModule = { tag: "cold-wasm" };

    setGlobal(t, "fetch", async () => {
        fetchCalls++;
        return { ok: true };
    });
    t.mock.method(WebAssembly, "compileStreaming", async responsePromise => {
        await responsePromise;
        return compiledModule;
    });
    setGlobal(t, "AudioWorkletNode", makeMockAudioWorkletNode(node => {
        queueMicrotask(() => node.port.onmessage?.({ data: "ready" }));
    }));

    const context = {
        audioWorklet: {
            addModule() {
                addModuleCalls++;
                return new Promise(resolve => { finishWorklet = resolve; });
            },
        },
    };

    // Cold pre-aborted signal rejects immediately without starting fetch or addModule.
    const preAborted = new AbortController();
    preAborted.abort(new Error("pre-aborted-cold"));
    await assert.rejects(() => createRnnoiseNode(context, 0.5, preAborted.signal), /pre-aborted-cold/);
    assert.equal(fetchCalls, 0);
    assert.equal(addModuleCalls, 0);

    // Caller A aborts while worklet registration is pending -> rejects immediately without cancelling Caller B.
    const abortA = new AbortController();
    const callerA = createRnnoiseNode(context, 0.5, abortA.signal);
    const callerB = createRnnoiseNode(context, 0.6, new AbortController().signal);
    assert.equal(fetchCalls, 1);
    assert.equal(addModuleCalls, 1);

    abortA.abort(new Error("caller-a-aborted"));
    await assert.rejects(() => callerA, /caller-a-aborted/);

    finishWorklet();
    const nodeB = await callerB;
    assert.equal(nodeB.options.processorOptions.threshold, 0.6);
    destroyRnnoiseNode(nodeB);
});

test("createRnnoiseNode cleans up AudioWorkletNode on processorerror, startup timeout, and abort", async t => {
    const timers = installFakeTimers(t);
    const { createRnnoiseNode } = await importFreshRnnoise();

    setGlobal(t, "fetch", async () => ({ ok: true }));
    t.mock.method(WebAssembly, "compileStreaming", async () => ({ tag: "wasm-module" }));

    const nodes = [];
    setGlobal(t, "AudioWorkletNode", makeMockAudioWorkletNode(node => { nodes.push(node); }));
    const context = { audioWorklet: { addModule: async () => {} } };

    // 1. processorerror during startup destroys the node.
    const errPromise = createRnnoiseNode(context, 0.5, new AbortController().signal);
    await new Promise(resolve => setImmediate(resolve));
    const errNode = nodes.at(-1);
    errNode.onprocessorerror();
    await assert.rejects(() => errPromise, /RNNoise processor failed to start/);
    assert.deepEqual(errNode.port.messages, ["dispose"]);
    assert.equal(errNode.port.closed, true);
    assert.equal(errNode.disconnected, 1);

    // 2. Startup timeout (4000 ms) destroys the node.
    const timeoutPromise = createRnnoiseNode(context, 0.5, new AbortController().signal);
    await new Promise(resolve => setImmediate(resolve));
    const timeoutNode = nodes.at(-1);
    timers.advance(4000);
    await assert.rejects(() => timeoutPromise, /RNNoise startup timed out/);
    assert.deepEqual(timeoutNode.port.messages, ["dispose"]);
    assert.equal(timeoutNode.port.closed, true);
    assert.equal(timeoutNode.disconnected, 1);

    // 3. Abort during startup destroys the node and rejects with abort reason.
    const controller = new AbortController();
    const abortPromise = createRnnoiseNode(context, 0.5, controller.signal);
    await new Promise(resolve => setImmediate(resolve));
    const abortNode = nodes.at(-1);
    controller.abort(new Error("cancelled-by-caller"));
    await assert.rejects(() => abortPromise, /cancelled-by-caller/);
    assert.deepEqual(abortNode.port.messages, ["dispose"]);
    assert.equal(abortNode.port.closed, true);
    assert.equal(abortNode.disconnected, 1);

    // 4. Already-aborted signal rejects before instantiating AudioWorkletNode.
    const preAborted = new AbortController();
    preAborted.abort(new Error("already-aborted"));
    const beforeCount = nodes.length;
    await assert.rejects(() => createRnnoiseNode(context, 0.5, preAborted.signal), /already-aborted/);
    assert.equal(nodes.length, beforeCount);
});

test("rnnoise-worklet validates 48 kHz sample rate, gates by VAD probability, updates threshold, and disposes", () => {
    let Processor;
    let nextProbability = 0;
    let destroyCalls = 0;
    const frameSize = 4;
    const wasmMemory = new Float32Array(16);

    class FakeInstance {
        constructor() {
            this.exports = {
                memory: { buffer: wasmMemory.buffer },
                _initialize() {},
                driscord_rnnoise_sample_rate: () => 48000,
                driscord_rnnoise_create: () => 1,
                driscord_rnnoise_destroy: () => { destroyCalls++; },
                driscord_rnnoise_frame_size: () => frameSize,
                driscord_rnnoise_frame: () => 0,
                driscord_rnnoise_hold_frames: () => 1,
                driscord_rnnoise_default_threshold: () => 0.5,
                driscord_rnnoise_process: () => nextProbability,
            };
        }
    }

    class WorkletBase {
        constructor() {
            this.messages = [];
            this.port = {
                onmessage: null,
                closed: false,
                postMessage: value => this.messages.push(value),
                close() { this.closed = true; },
            };
        }
    }

    function compileWorklet(sampleRate) {
        let ctor;
        vm.runInNewContext(rnnoiseWorkletSource, {
            AudioWorkletProcessor: WorkletBase,
            sampleRate,
            Float32Array,
            WebAssembly: { Instance: FakeInstance },
            registerProcessor(_name, cls) { ctor = cls; },
        });
        return ctor;
    }

    // Wrong sample rate throws.
    const BadRate = compileWorklet(44100);
    assert.throws(() => new BadRate({ processorOptions: { module: {}, threshold: 0.5 } }), /48 kHz/);

    // 48 kHz processor posts ready, gates speech, respects threshold updates, and stops on dispose.
    Processor = compileWorklet(48000);
    const proc = new Processor({ processorOptions: { module: {}, threshold: 0.6 } });
    assert.deepEqual(proc.messages, ["ready"]);

    // Below threshold: frame stays muted (gain 0).
    nextProbability = 0.2;
    const out1 = new Float32Array(frameSize);
    assert.equal(proc.process([[new Float32Array([1, 1, 1, 1])]], [[out1]]), true);
    assert.deepEqual([...out1], [0, 0, 0, 0]);

    // Raise probability above threshold: next frame ramps gain up from 0 to 1.
    nextProbability = 0.8;
    const out2 = new Float32Array(frameSize);
    proc.process([[new Float32Array([1, 1, 1, 1])]], [[out2]]);
    const out3 = new Float32Array(frameSize);
    proc.process([[new Float32Array([1, 1, 1, 1])]], [[out3]]);
    assert.deepEqual([...out3], [0.25, 0.5, 0.75, 1]);

    // Raise threshold above current probability via port message -> hold expires -> fades back to 0.
    proc.port.onmessage({ data: 0.95 });
    const out4 = new Float32Array(frameSize);
    proc.process([[new Float32Array([1, 1, 1, 1])]], [[out4]]);
    const out5 = new Float32Array(frameSize);
    proc.process([[new Float32Array([1, 1, 1, 1])]], [[out5]]);
    assert.deepEqual([...out5], [0.75, 0.5, 0.25, 0]);

    // Dispose destroys native state, closes port, and stops audio processing.
    proc.port.onmessage({ data: "dispose" });
    assert.equal(destroyCalls, 1);
    assert.equal(proc.port.closed, true);
    assert.equal(proc.process([[new Float32Array(frameSize)]], [[new Float32Array(frameSize)]]), false);
});

test("microphone processor toggles RNNoise on/off, falls back on runtime processorerror, and cleans up on destroy", async t => {
    setGlobal(t, "fetch", async () => ({ ok: true }));
    t.mock.method(WebAssembly, "compileStreaming", async () => ({ tag: "wasm-module" }));
    setGlobal(t, "MediaStream", class { constructor(tracks) { this.tracks = tracks; } });

    const createdNodes = [];
    setGlobal(t, "AudioWorkletNode", makeMockAudioWorkletNode(node => {
        createdNodes.push(node);
        queueMicrotask(() => node.port.onmessage?.({ data: "ready" }));
    }));

    const appliedConstraints = [];
    const outputTrack = { stopped: false, stop() { this.stopped = true; } };
    const connections = [];
    const makeAudioNode = name => ({
        name,
        gain: { value: 1 },
        connect(target) { connections.push(["connect", name, target.name ?? "worklet"]); },
        disconnect(target) { connections.push(["disconnect", name, target?.name ?? (target ? "worklet" : "all")]); },
    });
    const sourceNode = makeAudioNode("source");
    const gainNode = makeAudioNode("gain");
    const destinationNode = {
        ...makeAudioNode("destination"),
        stream: { getAudioTracks: () => [outputTrack] },
    };
    const audioContext = {
        sampleRate: 48000,
        state: "running",
        audioWorklet: { addModule: async () => {} },
        createMediaStreamSource: () => sourceNode,
        createGain: () => gainNode,
        createMediaStreamDestination: () => destinationNode,
        close: async () => {},
    };
    let captureSettings = { noiseSuppression: true, echoCancellation: true, autoGainControl: true };
    const track = {
        getCapabilities: () => ({ noiseSuppression: [true, false], echoCancellation: [true, false, "all"], autoGainControl: [true, false] }),
        getSettings: () => ({ ...captureSettings }),
        getConstraints: () => ({}),
        async applyConstraints(next) {
            appliedConstraints.push(next);
            captureSettings = { ...captureSettings, ...next };
        },
    };

    let mode = "webrtc";
    let threshold = 0.5;
    const unavailableEvents = [];
    const processor = createMicrophoneProcessor(
        48000,
        {
            get mode() { return mode; },
            get threshold() { return threshold; },
            get volume() { return 1; },
            browserAudioProcessing: m => ({ noiseSuppression: m === "webrtc", echoCancellation: true, autoGainControl: true }),
        },
        value => unavailableEvents.push(value),
    );

    await processor.init({ track, audioContext });
    assert.equal(createdNodes.length, 0);

    // Toggle RNNoise on -> inserts worklet node and turns off browser WebRTC NS.
    connections.length = 0;
    mode = "rnnoise";
    await processor.updateNoiseSuppression();
    assert.equal(createdNodes.length, 1);
    const firstFilter = createdNodes[0];
    assert.equal(captureSettings.noiseSuppression, false);
    assert.equal(captureSettings.echoCancellation, "all");
    assert.equal(unavailableEvents.at(-1), false);
    assert.deepEqual(connections, [
        ["disconnect", "gain", "destination"],
        ["connect", "gain", "driscord-rnnoise"],
    ]);
    assert.deepEqual(firstFilter.connected, [destinationNode]);

    // Updating threshold while RNNoise is active forwards value to existing worklet port.
    threshold = 0.75;
    await processor.updateNoiseSuppression();
    assert.equal(createdNodes.length, 1);
    assert.deepEqual(firstFilter.port.messages, [0.75]);

    // Toggle RNNoise off -> disposes worklet node and reconnects gain directly to destination.
    connections.length = 0;
    mode = "off";
    await processor.updateNoiseSuppression();
    assert.deepEqual(firstFilter.port.messages, [0.75, "dispose"]);
    assert.equal(firstFilter.port.closed, true);
    assert.deepEqual(connections, [
        ["disconnect", "gain", "driscord-rnnoise"],
        ["connect", "gain", "destination"],
    ]);

    // Re-enable RNNoise, then simulate runtime processorerror -> removes filter, reconnects direct audio graph,
    // marks unavailable, and restores WebRTC NS.
    mode = "rnnoise";
    await processor.updateNoiseSuppression();
    assert.equal(createdNodes.length, 2);
    const secondFilter = createdNodes[1];
    connections.length = 0;
    secondFilter.onprocessorerror();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(secondFilter.port.closed, true);
    assert.equal(secondFilter.disconnected, 1);
    assert.deepEqual(connections, [
        ["disconnect", "gain", "driscord-rnnoise"],
        ["connect", "gain", "destination"],
    ]);
    assert.equal(unavailableEvents.at(-1), true);
    assert.equal(captureSettings.noiseSuppression, true);
    assert.equal(captureSettings.echoCancellation, "all");

    // Re-enable RNNoise and destroy -> disposes active filter and stops processed output track.
    await processor.updateNoiseSuppression();
    assert.equal(createdNodes.length, 3);
    const thirdFilter = createdNodes[2];
    await processor.destroy();
    assert.equal(thirdFilter.port.closed, true);
    assert.deepEqual(thirdFilter.port.messages, ["dispose"]);
    assert.equal(outputTrack.stopped, true);
    assert.equal(processor.processedTrack, undefined);
});
