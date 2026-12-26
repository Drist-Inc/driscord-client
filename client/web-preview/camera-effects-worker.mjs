const maskWidth = 256;
const maskHeight = 144;
const maskPixels = maskWidth * maskHeight;
const blurMaxDimension = 320;
const temporalGapResetMs = 500;

const pixels = new OffscreenCanvas(maskWidth, maskHeight).getContext("2d", { willReadFrequently: true });
const mask = new OffscreenCanvas(maskWidth, maskHeight).getContext("2d");
const maskImage = mask.createImageData(maskWidth, maskHeight);
const blurCanvas = new OffscreenCanvas(1, 1);
const blurCtx = blurCanvas.getContext("2d", { willReadFrequently: true });
const output = new OffscreenCanvas(1, 1).getContext("2d");

let effect;
let requested = 0;
let rendered = 0;
let reader;
let stopping = false;
let lastFrameWidth = 0;
let lastFrameHeight = 0;
let lastModeReplace = null;
let lastFrameTime = 0;

function cover(image, width, height) {
    const scale = Math.max(width / image.width, height / image.height);
    const drawnWidth = image.width * scale;
    const drawnHeight = image.height * scale;
    output.drawImage(image, (width - drawnWidth) / 2, (height - drawnHeight) / 2, drawnWidth, drawnHeight);
}

async function setEffect({ revision, image, imageSideLimit, imagePixelLimit }) {
    requested = revision;
    const bitmap = image ? await createImageBitmap(image) : null;
    if (revision !== requested) {
        bitmap?.close();
        return;
    }
    if (bitmap && (bitmap.width > imageSideLimit || bitmap.height > imageSideLimit ||
        bitmap.width * bitmap.height > imagePixelLimit)) {
        bitmap.close();
        throw new RangeError("Camera background image dimensions exceed the supported limits");
    }
    effect?.bitmap?.close();
    effect = { revision, bitmap };
}

async function loadEngine() {
    const wasmUrl = new URL("./driscord_camera_effects.wasm", import.meta.url);
    const modelUrl = new URL("./portrait_pp_humansegv2_lite.dseg", import.meta.url);
    const imports = {
        env: {
            emscripten_notify_memory_growth() {},
        },
        wasi_snapshot_preview1: {
            proc_exit() {},
            fd_close() { return 0; },
            fd_seek() { return 0; },
            fd_write() { return 0; },
        },
    };

    const [wasmResp, modelResp] = await Promise.all([fetch(wasmUrl), fetch(modelUrl)]);
    if (!wasmResp.ok || !modelResp.ok) throw new Error("Failed to fetch camera effects assets");
    const [wasmBytes, modelBuffer] = await Promise.all([wasmResp.arrayBuffer(), modelResp.arrayBuffer()]);
    const { instance } = await WebAssembly.instantiate(wasmBytes, imports);
    const exports = instance.exports;
    const memory = exports.memory;
    exports._initialize?.();

    if (exports.driscord_cam_mask_width() !== maskWidth || exports.driscord_cam_mask_height() !== maskHeight) {
        throw new Error("Camera effects WASM dimensions mismatch");
    }

    const modelBytes = new Uint8Array(modelBuffer);
    const modelPtr = exports.driscord_cam_alloc(modelBytes.byteLength);
    if (!modelPtr) throw new Error("Failed to allocate WASM model buffer");
    let processor = 0;
    try {
        new Uint8Array(memory.buffer, modelPtr, modelBytes.byteLength).set(modelBytes);
        processor = exports.driscord_cam_create(modelPtr, modelBytes.byteLength);
    } finally {
        exports.driscord_cam_free(modelPtr);
    }
    if (!processor) throw new Error("Failed to initialize camera segmentation model");
    return { exports, memory, processor };
}

function blurDimensions(width, height) {
    const longest = Math.max(width, height);
    if (longest <= blurMaxDimension) return { bw: Math.max(1, width), bh: Math.max(1, height) };
    return {
        bw: Math.max(1, Math.trunc((width * blurMaxDimension) / longest)),
        bh: Math.max(1, Math.trunc((height * blurMaxDimension) / longest)),
    };
}

function compose(engine, frame, selected) {
    const { exports, memory, processor } = engine;
    const { displayWidth: width, displayHeight: height, timestamp, duration } = frame;
    const isReplace = Boolean(selected.bitmap);
    const now = performance.now();

    if (width !== lastFrameWidth || height !== lastFrameHeight ||
        lastModeReplace !== isReplace || (lastFrameTime > 0 && now - lastFrameTime > temporalGapResetMs)) {
        exports.driscord_cam_reset(processor);
        lastFrameWidth = width;
        lastFrameHeight = height;
        lastModeReplace = isReplace;
    }
    lastFrameTime = now;

    // 1. Copy 256x144 frame into WASM and run PP-HumanSegV2-Lite + Guided Filter + Temporal EMA.
    pixels.drawImage(frame, 0, 0, maskWidth, maskHeight);
    const inputData = pixels.getImageData(0, 0, maskWidth, maskHeight).data;
    const inPtr = exports.driscord_cam_input_ptr(processor);
    if (!inPtr) throw new Error("Missing WASM input buffer");
    new Uint8Array(memory.buffer, inPtr, maskPixels * 4).set(inputData);

    if (!exports.driscord_cam_process_mask(processor, isReplace ? 1 : 0)) {
        throw new Error("Camera segmentation inference failed");
    }
    if (effect !== selected) return null;

    // Reacquire view after WASM execution in case memory grew.
    const alphaPtr = exports.driscord_cam_mask_alpha_ptr(processor);
    if (!alphaPtr) throw new Error("Missing WASM mask buffer");
    maskImage.data.set(new Uint8Array(memory.buffer, alphaPtr, maskPixels * 4));
    mask.putImageData(maskImage, 0, 0);

    // 2. Composite full-resolution foreground over either replacement image or halo-free normalized blur.
    if (output.canvas.width !== width || output.canvas.height !== height) {
        output.canvas.width = width;
        output.canvas.height = height;
    }
    output.clearRect(0, 0, width, height);
    output.drawImage(mask.canvas, 0, 0, width, height);
    output.globalCompositeOperation = "source-in";
    output.drawImage(frame, 0, 0, width, height);
    output.globalCompositeOperation = "destination-over";

    if (selected.bitmap) {
        cover(selected.bitmap, width, height);
    } else {
        const { bw, bh } = blurDimensions(width, height);
        if (blurCanvas.width !== bw || blurCanvas.height !== bh) {
            blurCanvas.width = bw;
            blurCanvas.height = bh;
        }
        blurCtx.drawImage(frame, 0, 0, bw, bh);
        const smallData = blurCtx.getImageData(0, 0, bw, bh);
        const blurInPtr = exports.driscord_cam_blur_in_ptr(processor, bw, bh);
        if (!blurInPtr) throw new Error("Failed to allocate WASM blur buffer");
        new Uint8Array(memory.buffer, blurInPtr, bw * bh * 4).set(smallData.data);
        const blurOutPtr = exports.driscord_cam_blur_bg(processor, bw, bh);
        if (!blurOutPtr) throw new Error("Camera normalized background blur failed");
        smallData.data.set(new Uint8Array(memory.buffer, blurOutPtr, bw * bh * 4));
        blurCtx.putImageData(smallData, 0, 0);
        output.drawImage(blurCanvas, 0, 0, width, height);
    }

    output.fillStyle = "black";
    output.fillRect(0, 0, width, height);
    output.globalCompositeOperation = "source-over";
    return new VideoFrame(output.canvas, duration == null ? { timestamp } : { timestamp, duration });
}

async function run({ readable, writable, ...configuration }) {
    reader = readable.getReader();
    const writer = writable.getWriter();
    let engine;
    try {
        await setEffect(configuration);
        engine = await loadEngine();
        while (!stopping) {
            const { value: frame, done } = await reader.read();
            if (done) break;
            try {
                const selected = effect;
                const processed = compose(engine, frame, selected);
                if (!processed) continue;
                try {
                    if (!stopping) await writer.write(processed);
                } finally {
                    processed.close();
                }
                if (rendered !== selected.revision) {
                    rendered = selected.revision;
                    self.postMessage({ revision: rendered });
                }
            } finally {
                frame.close();
            }
        }
        if (!stopping) {
            await writer.close();
            self.postMessage({ error: "capture" });
        }
    } catch {
        if (!stopping) self.postMessage({ error: "runtime" });
    } finally {
        effect?.bitmap?.close();
        if (engine) engine.exports.driscord_cam_destroy(engine.processor);
        await Promise.allSettled([reader.cancel(), writer.abort()]);
        reader.releaseLock();
        writer.releaseLock();
        self.postMessage({ stopped: true });
    }
}

self.onmessage = ({ data }) => {
    if (data.stop) {
        stopping = true;
        void reader?.cancel().catch(() => {});
    } else if (data.readable) void run(data);
    else void setEffect(data).catch(() => self.postMessage({ error: "image" }));
};
