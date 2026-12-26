import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import vm from "node:vm";
import { createCamera } from "./camera.js";

const cameraEffectsSource = readFileSync(new URL("../camera-effects.js", import.meta.url), "utf8");
const workerSource = readFileSync(new URL("../camera-effects-worker.mjs", import.meta.url), "utf8");
const plain = value => JSON.parse(JSON.stringify(value));

function makeFakeIndexedDB() {
    const store = new Map();
    return {
        store,
        open() {
            const req = { result: null, error: null, onupgradeneeded: null, onsuccess: null, onerror: null };
            queueMicrotask(() => {
                req.result = {
                    createObjectStore() {},
                    close() {},
                    transaction(_name, _mode) {
                        const tx = { oncomplete: null, onabort: null, error: null };
                        tx.objectStore = () => ({
                            get(key) {
                                const r = { result: store.get(key) };
                                queueMicrotask(() => tx.oncomplete?.());
                                return r;
                            },
                            put(value, key) {
                                store.set(key, value);
                                const r = { result: key };
                                queueMicrotask(() => tx.oncomplete?.());
                                return r;
                            },
                        });
                        return tx;
                    },
                };
                req.onupgradeneeded?.();
                req.onsuccess?.();
            });
            return req;
        },
    };
}

function createCameraEffectsContext({ secure = true, hasWorker = true, bitmapSize = { width: 640, height: 360 } } = {}) {
    const workers = [];
    const generators = [];
    const processors = [];
    const timeouts = new Map();
    let now = 0;
    let nextTimer = 1;
    const indexedDB = makeFakeIndexedDB();
    const closedBitmaps = [];

    class FakeWorker {
        constructor(url, options) {
            this.url = url;
            this.options = options;
            this.onmessage = null;
            this.onerror = null;
            this.onmessageerror = null;
            this.posted = [];
            this.terminated = false;
            workers.push(this);
        }

        postMessage(data, transfer) {
            this.posted.push({ data, transfer });
        }

        terminate() {
            this.terminated = true;
        }
    }

    class FakeProcessor {
        constructor(options) {
            this.options = options;
            this.readable = { tag: "readable" };
            processors.push(this);
        }
    }

    class FakeGenerator {
        constructor(options) {
            this.options = options;
            this.writable = { tag: "writable" };
            this.stopped = false;
            generators.push(this);
        }

        stop() { this.stopped = true; }
    }

    const windowObj = {};
    const globals = {
        window: windowObj,
        document: {},
        isSecureContext: secure,
        Worker: hasWorker ? FakeWorker : undefined,
        OffscreenCanvas: function OffscreenCanvas() {},
        MediaStreamTrackProcessor: FakeProcessor,
        MediaStreamTrackGenerator: FakeGenerator,
        VideoFrame: function VideoFrame() {},
        Blob,
        RangeError,
        DOMException,
        indexedDB,
        async createImageBitmap() {
            const bitmap = {
                width: bitmapSize.width,
                height: bitmapSize.height,
                close() { closedBitmaps.push(this); },
            };
            return bitmap;
        },
        setTimeout(fn, delay = 0) {
            const id = nextTimer++;
            timeouts.set(id, { fn, deadline: now + delay });
            return id;
        },
        clearTimeout(id) { timeouts.delete(id); },
    };
    const context = vm.createContext(globals);
    vm.runInContext(cameraEffectsSource, context, { filename: "camera-effects.js" });

    return {
        api: windowObj.driscordCameraEffects,
        workers,
        generators,
        processors,
        indexedDB,
        closedBitmaps,
        timeouts,
        setBitmapSize(size) { bitmapSize = size; },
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

function makeFakeTrack() {
    const target = new EventTarget();
    return {
        addEventListener: target.addEventListener.bind(target),
        removeEventListener: target.removeEventListener.bind(target),
        dispatchEvent: target.dispatchEvent.bind(target),
    };
}

test("camera-effects supported() check and IndexedDB image validation and persistence", async () => {
    const insecure = createCameraEffectsContext({ secure: false });
    assert.equal(insecure.api.supported(), false);

    const noWorker = createCameraEffectsContext({ hasWorker: false });
    assert.equal(noWorker.api.supported(), false);

    const h = createCameraEffectsContext({ bitmapSize: { width: 1280, height: 720 } });
    assert.equal(h.api.supported(), true);
    assert.equal(await h.api.loadImage(), undefined);

    const saved = await h.api.saveImage("office.png", new Uint8Array([1, 2, 3]));
    assert.equal(saved.name, "office.png");
    assert.equal(h.closedBitmaps.length, 1);
    const loaded = await h.api.loadImage();
    assert.equal(loaded.name, "office.png");

    // Oversized dimensions (> 8192 side or > 24 MP) throw RangeError and close decoded bitmap.
    h.setBitmapSize({ width: 9000, height: 100 });
    await assert.rejects(() => h.api.saveImage("huge.png", new Uint8Array([1])), RangeError);
    assert.equal(h.closedBitmaps.length, 2);

    h.setBitmapSize({ width: 6000, height: 5000 });
    await assert.rejects(() => h.api.saveImage("huge-mp.png", new Uint8Array([1])), RangeError);
    assert.equal(h.closedBitmaps.length, 3);
});

test("CameraEffects controller handles init, blur-to-replace updates, failure reporting, and worker teardown", async () => {
    const h = createCameraEffectsContext();
    const failures = [];
    const controller = new h.api.CameraEffects(null, code => failures.push(code));
    const track = makeFakeTrack();

    const initPromise = controller.init({ track });
    assert.equal(h.workers.length, 1);
    const worker = h.workers[0];
    assert.equal(worker.url, "/camera-effects-worker.mjs");
    assert.deepEqual(plain(worker.options), { type: "module" });
    assert.equal(worker.posted.length, 1);
    assert.equal(worker.posted[0].data.revision, 1);
    assert.equal(worker.posted[0].data.image, null);
    assert.equal(worker.posted[0].transfer.length, 2);

    worker.onmessage({ data: { revision: 1 } });
    await initPromise;
    assert.ok(controller.processedTrack);

    // Updating to the same image is a no-op.
    await controller.update(null);
    assert.equal(worker.posted.length, 1);

    // Updating to a replacement image sends revision 2 and resolves when acknowledged.
    const bgBlob = new Blob([new Uint8Array([9, 8, 7])]);
    const updatePromise = controller.update(bgBlob);
    assert.equal(worker.posted.length, 2);
    assert.equal(worker.posted[1].data.revision, 2);
    assert.equal(worker.posted[1].data.image, bgBlob);
    worker.onmessage({ data: { revision: 2 } });
    await updatePromise;

    // Runtime worker error invokes onFailure once and stops processedTrack.
    // Regression: a subsequent { stopped: true } message arriving before destroy() replaces onmessage
    // must NOT throw when #pending is undefined.
    worker.onmessage({ data: { error: "runtime" } });
    assert.doesNotThrow(() => worker.onmessage({ data: { stopped: true } }));
    worker.onerror();
    assert.deepEqual(failures, ["runtime"]);
    assert.equal(h.generators[0].stopped, true);

    // Destroy posts stop, waits for { stopped: true }, and terminates worker.
    const destroyPromise = controller.destroy();
    assert.deepEqual(plain(worker.posted.at(-1).data), { stop: true });
    assert.equal(worker.terminated, false);
    worker.onmessage({ data: { stopped: true } });
    await destroyPromise;
    assert.equal(worker.terminated, true);
    assert.equal(controller.processedTrack, undefined);
});

test("CameraEffects init cleans up on worker error or 15 s timeout, and destroy falls back to 250 ms timer", async () => {
    const h = createCameraEffectsContext();
    const failures = [];
    const controller = new h.api.CameraEffects(null, code => failures.push(code));
    const track = makeFakeTrack();

    // Init fails on 15 s timeout -> destroys worker (falling back to 250 ms stop timeout) without calling onFailure.
    const initPromise = controller.init({ track });
    const worker = h.workers[0];
    h.advance(15000);
    await new Promise(resolve => setImmediate(resolve));
    h.advance(250);
    await assert.rejects(() => initPromise, /runtime/);
    assert.deepEqual(failures, []);
    assert.equal(worker.terminated, true);
    assert.equal(h.generators[0].stopped, true);

    // Source track ended while active reports "capture" failure.
    const controller2 = new h.api.CameraEffects(null, code => failures.push(code));
    const track2 = makeFakeTrack();
    const p2 = controller2.init({ track: track2 });
    h.workers[1].onmessage({ data: { revision: 1 } });
    await p2;
    track2.dispatchEvent(new Event("ended"));
    assert.deepEqual(failures, ["capture"]);

    const d2 = controller2.destroy();
    h.advance(250);
    await d2;
    assert.equal(h.workers[1].terminated, true);
});

test("camera-effects-worker runs WASM segmentation, resets on mode/size/gap, closes frames, and cleans up on stop", async () => {
    const posted = [];
    const resetCalls = [];
    const processModes = [];
    let blurCalls = 0;
    let destroyCalls = 0;
    const closedFrames = [];
    const closedBitmaps = [];
    let nowMs = 1000;

    const wasmMemory = new WebAssembly.Memory({ initial: 4 });
    const mockExports = {
        memory: wasmMemory,
        _initialize() {},
        driscord_cam_mask_width: () => 256,
        driscord_cam_mask_height: () => 144,
        driscord_cam_alloc: () => 1024,
        driscord_cam_free() {},
        driscord_cam_create: () => 42,
        driscord_cam_destroy: ptr => { assert.equal(ptr, 42); destroyCalls++; },
        driscord_cam_reset: ptr => { resetCalls.push({ ptr, nowMs }); },
        driscord_cam_input_ptr: () => 4096,
        driscord_cam_process_mask: (_ptr, isReplace) => { processModes.push(isReplace); return 1; },
        driscord_cam_mask_alpha_ptr: () => 4096,
        driscord_cam_blur_in_ptr: () => 4096,
        driscord_cam_blur_bg: () => { blurCalls++; return 4096; },
    };

    class FakeOffscreenCanvas {
        constructor(width, height) {
            this.width = width;
            this.height = height;
        }

        getContext() {
            return {
                canvas: this,
                globalCompositeOperation: "source-over",
                fillStyle: "",
                createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }),
                getImageData: (x, y, w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }),
                putImageData() {},
                drawImage() {},
                clearRect() {},
                fillRect() {},
            };
        }
    }

    class FakeVideoFrame {
        constructor(source, init) {
            this.source = source;
            this.timestamp = init.timestamp;
            this.duration = init.duration;
            this.closed = false;
        }

        close() {
            this.closed = true;
            closedFrames.push(this);
        }
    }

    const selfObj = {
        onmessage: null,
        postMessage(msg) { posted.push(msg); },
    };

    const globals = {
        self: selfObj,
        URL,
        Uint8Array,
        Uint8ClampedArray,
        RangeError,
        OffscreenCanvas: FakeOffscreenCanvas,
        VideoFrame: FakeVideoFrame,
        performance: { now: () => nowMs },
        async fetch(url) {
            assert.match(String(url), /driscord_camera_effects\.wasm|portrait_pp_humansegv2_lite\.dseg/);
            return { ok: true, async arrayBuffer() { return new ArrayBuffer(16); } };
        },
        WebAssembly: {
            async instantiate() { return { instance: { exports: mockExports } }; },
        },
        async createImageBitmap(image) {
            const bitmap = {
                width: image.width ?? 640,
                height: image.height ?? 360,
                close() { closedBitmaps.push(this); },
            };
            return bitmap;
        },
    };
    const rewritten = workerSource.replaceAll("import.meta.url", JSON.stringify("https://app.driscord.test/camera-effects-worker.mjs"));
    const context = vm.createContext(globals);
    vm.runInContext(rewritten, context, { filename: "camera-effects-worker.mjs" });

    // Create a controllable frame queue.
    const queuedReads = [];
    const writtenFrames = [];
    let cancelled = false;
    let aborted = false;
    const readable = {
        getReader() {
            return {
                read() {
                    return new Promise(resolve => queuedReads.push(resolve));
                },
                async cancel() {
                    cancelled = true;
                    while (queuedReads.length) queuedReads.shift()({ done: true, value: undefined });
                },
                releaseLock() {},
            };
        },
    };
    const writable = {
        getWriter() {
            return {
                async write(frame) { writtenFrames.push(frame); },
                async close() {},
                async abort() { aborted = true; },
                releaseLock() {},
            };
        },
    };

    function makeInputFrame(width, height, timestamp) {
        const frame = {
            displayWidth: width,
            displayHeight: height,
            timestamp,
            duration: 33333,
            closed: false,
            close() {
                this.closed = true;
                closedFrames.push(this);
            },
        };
        return frame;
    }

    // Start in blur mode (image: null).
    selfObj.onmessage({
        data: { readable, writable, revision: 1, image: null, imageSideLimit: 8192, imagePixelLimit: 24 * 1024 * 1024 },
    });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(queuedReads.length, 1);

    // Frame 1 (blur): resets processor, runs normalized blur, writes output, closes both input and processed VideoFrames.
    const f1 = makeInputFrame(640, 360, 100);
    queuedReads.shift()({ value: f1, done: false });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(resetCalls.length, 1);
    assert.deepEqual(processModes, [0]);
    assert.equal(blurCalls, 1);
    assert.equal(f1.closed, true);
    assert.equal(writtenFrames.length, 1);
    assert.equal(writtenFrames[0].closed, true);
    assert.deepEqual(plain(posted), [{ revision: 1 }]);

    // Switch to replace image mode -> next frame resets temporal state and skips blur.
    selfObj.onmessage({
        data: { revision: 2, image: { width: 640, height: 360 }, imageSideLimit: 8192, imagePixelLimit: 24 * 1024 * 1024 },
    });
    await new Promise(resolve => setImmediate(resolve));
    nowMs += 33;
    const f2 = makeInputFrame(640, 360, 200);
    queuedReads.shift()({ value: f2, done: false });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(resetCalls.length, 2);
    assert.deepEqual(processModes, [0, 1]);
    assert.equal(blurCalls, 1);
    assert.deepEqual(plain(posted.at(-1)), { revision: 2 });

    // Temporal gap > 500 ms triggers driscord_cam_reset even with same size and mode.
    nowMs += 600;
    const f3 = makeInputFrame(640, 360, 800);
    queuedReads.shift()({ value: f3, done: false });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(resetCalls.length, 3);

    // Dimension change (640x360 -> 1280x720) with small gap triggers driscord_cam_reset.
    nowMs += 33;
    const f4 = makeInputFrame(1280, 720, 833);
    queuedReads.shift()({ value: f4, done: false });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(resetCalls.length, 4);
    assert.equal(f4.closed, true);

    // Oversized replacement image posts { error: "image" } and closes bitmap.
    selfObj.onmessage({
        data: { revision: 3, image: { width: 9000, height: 100 }, imageSideLimit: 8192, imagePixelLimit: 24 * 1024 * 1024 },
    });
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(plain(posted.at(-1)), { error: "image" });
    assert.equal(closedBitmaps.length, 1);

    // Stop tears down WASM processor, closes active background bitmap, cancels reader, aborts writer, and posts stopped.
    selfObj.onmessage({ data: { stop: true } });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(destroyCalls, 1);
    assert.equal(closedBitmaps.length, 2);
    assert.equal(cancelled, true);
    assert.equal(aborted, true);
    assert.deepEqual(plain(posted.at(-1)), { stopped: true });
});

test("camera controller transitions off -> blur -> image -> off and unpublishes on worker failure", async t => {
    const prevWindow = Object.getOwnPropertyDescriptor(globalThis, "window");
    const prevNavigator = Object.getOwnPropertyDescriptor(globalThis, "navigator");
    const createdProcessors = [];
    const savedImage = { name: "room.png", image: { tag: "blob" } };

    class FakeEffects {
        constructor(image, onFailure) {
            this.image = image;
            this.onFailure = onFailure;
            this.updates = [];
            createdProcessors.push(this);
        }

        async update(next) {
            this.image = next;
            this.updates.push(next);
        }
    }

    globalThis.window = {
        driscordCameraEffects: {
            supported: () => true,
            loadImage: async () => savedImage,
            saveImage: async (name, bytes) => ({ name, image: bytes }),
            CameraEffects: FakeEffects,
        },
    };
    Object.defineProperty(globalThis, "navigator", {
        configurable: true,
        value: { mediaDevices: { getUserMedia: async () => {}, enumerateDevices: async () => [] } },
    });
    t.after(() => {
        if (prevWindow) Object.defineProperty(globalThis, "window", prevWindow);
        else delete globalThis.window;
        if (prevNavigator) Object.defineProperty(globalThis, "navigator", prevNavigator);
        else delete globalThis.navigator;
    });

    let activeProcessor = null;
    const events = [];
    const publishedTrack = {
        isUpstreamPaused: false,
        getProcessor: () => activeProcessor,
        async pauseUpstream() { this.isUpstreamPaused = true; events.push("pause"); },
        async resumeUpstream() { this.isUpstreamPaused = false; events.push("resume"); },
        async setProcessor(proc) { activeProcessor = proc; events.push(["setProcessor", proc.image]); },
        async stopProcessor() { activeProcessor = null; events.push("stopProcessor"); },
        stop() { events.push("stop"); },
    };
    let unpublished = 0;
    let changed = 0;
    const room = {
        state: "connected",
        localParticipant: {
            getTrackPublication: source => source === "camera" ? { videoTrack: publishedTrack } : null,
            async unpublishTrack() { unpublished++; },
        },
    };
    const camera = createCamera({ room, connectedRoom: () => room, changed: () => { changed++; }, snapshot: () => ({}) }, { videoOutput: null });
    const reports = [];
    camera.observeCameraSettings(state => reports.push(state));
    await new Promise(resolve => setImmediate(resolve));

    // off -> blur installs processor with null image while pausing/resuming upstream.
    camera.setCameraBackgroundMode("blur");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(createdProcessors.length, 1);
    assert.equal(activeProcessor.image, null);
    assert.deepEqual(events, ["pause", ["setProcessor", null], "resume"]);

    // blur -> image updates existing processor in place with saved background image.
    camera.setCameraBackgroundMode("image");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(createdProcessors.length, 1);
    assert.deepEqual(activeProcessor.updates, [savedImage.image]);

    // image -> off stops processor cleanly.
    camera.setCameraBackgroundMode("off");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(activeProcessor, null);
    assert.equal(events.at(-1), "stopProcessor");

    // Re-enable blur and simulate worker runtime failure -> records backgroundError and unpublishes camera track.
    camera.setCameraBackgroundMode("blur");
    await new Promise(resolve => setImmediate(resolve));
    createdProcessors.at(-1).onFailure("runtime");
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(unpublished, 1);
    assert.ok(changed >= 1);
    assert.equal(reports.at(-1).backgroundError, "runtime");
});
