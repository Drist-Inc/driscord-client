import { audioTimeout } from "./audio-timeout.js";

let rnnoiseModule;
const rnnoiseWorklets = new WeakMap();

function awaitWithAbort(promise, signal) {
    signal.throwIfAborted();
    return new Promise((resolve, reject) => {
        const onAbort = () => reject(signal.reason);
        signal.addEventListener("abort", onAbort, { once: true });
        promise.then(
            value => {
                signal.removeEventListener("abort", onAbort);
                resolve(value);
            },
            error => {
                signal.removeEventListener("abort", onAbort);
                reject(error);
            },
        );
    });
}

export async function createRnnoiseNode(context, threshold, signal) {
    if (!context.audioWorklet || typeof AudioWorkletNode === "undefined")
        throw new Error("AudioWorklet is unavailable");
    signal.throwIfAborted();
    rnnoiseModule ??= WebAssembly.compileStreaming(fetch("/driscord_rnnoise.wasm", {
        signal: AbortSignal.timeout(4000),
    })).catch(error => {
        rnnoiseModule = undefined;
        throw error;
    });
    if (!rnnoiseWorklets.has(context)) {
        const loading = context.audioWorklet.addModule("/rnnoise-worklet.js");
        rnnoiseWorklets.set(context, audioTimeout(loading, 4000)
            .catch(error => {
                rnnoiseWorklets.delete(context);
                throw error;
            }));
    }
    const [module] = await awaitWithAbort(Promise.all([rnnoiseModule, rnnoiseWorklets.get(context)]), signal);
    signal.throwIfAborted();
    const node = new AudioWorkletNode(context, "driscord-rnnoise", {
        channelCount: 1,
        channelCountMode: "explicit",
        outputChannelCount: [1],
        processorOptions: { module, threshold },
    });
    try {
        await new Promise((resolve, reject) => {
            const finish = callback => value => {
                clearTimeout(timeout);
                signal.removeEventListener("abort", abort);
                node.port.onmessage = null;
                node.onprocessorerror = null;
                callback(value);
            };
            const abort = finish(() => reject(signal.reason));
            const timeout = setTimeout(finish(() => reject(new Error("RNNoise startup timed out"))), 4000);
            node.port.onmessage = finish(resolve);
            node.onprocessorerror = finish(() => reject(new Error("RNNoise processor failed to start")));
            signal.addEventListener("abort", abort, { once: true });
        });
    } catch (error) {
        destroyRnnoiseNode(node);
        throw error;
    }
    return node;
}

export function destroyRnnoiseNode(node) {
    node.onprocessorerror = null;
    node.port.onmessage = null;
    node.port.postMessage("dispose");
    node.port.close();
    node.disconnect();
}
