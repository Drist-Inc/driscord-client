import { createRnnoiseNode, destroyRnnoiseNode } from "./rnnoise.js";

// A processor belongs to one LiveKit audio track. Device restarts replace its
// graph, so asynchronous filter setup and level sampling must check ownership.
export function createMicrophoneProcessor(sampleRate, settings, reportUnavailable, measure, { isolateContext = false } = {}) {
    let graph;
    let lifecycleGen = 0;
    let destroyed = false;
    let closing = Promise.resolve();

    function createCaptureContext(fallback) {
        const targetSampleRate = sampleRate || (isolateContext ? 48000 : undefined);
        const needsOwnContext = isolateContext || (targetSampleRate && fallback?.sampleRate !== targetSampleRate);
        if (!needsOwnContext) return fallback;
        const Context = (typeof window !== "undefined" && (window.AudioContext || window.webkitAudioContext))
            || globalThis.AudioContext || globalThis.webkitAudioContext;
        if (!Context) return fallback;
        const candidates = targetSampleRate
            ? [{ sampleRate: targetSampleRate, latencyHint: "interactive" }, { latencyHint: "interactive" }, null]
            : [{ latencyHint: "interactive" }, null];
        for (const options of candidates) {
            try {
                return options ? new Context(options) : new Context();
            } catch {
                // Retry with less restrictive options if the browser rejects sampleRate or latencyHint.
            }
        }
        console.warn("Could not set the microphone processing sample rate");
        return fallback;
    }

    async function configureCapture(current, mode) {
        const { track } = current;
        current.replacement = null;
        try {
            const desired = settings.browserAudioProcessing(mode);
            const capabilities = track.getCapabilities?.();
            let captured = track.getSettings();
            // Boolean AEC may cover only remote voices. Keep the ordinary constraints
            // independent so a rejected system-wide mode cannot disable them.
            if (desired.echoCancellation && captured.echoCancellation !== "all" &&
                capabilities?.echoCancellation?.includes("all")) {
                try {
                    await track.applyConstraints({ ...track.getConstraints(), echoCancellation: "all" });
                } catch {
                    // Some devices advertise the mode but reject it on a live track.
                }
                if (graph !== current || current.track !== track) return;
                captured = track.getSettings();
            }
            if (desired.echoCancellation && captured.echoCancellation === "all")
                desired.echoCancellation = "all";
            const changes = Object.fromEntries(Object.entries(desired).filter(([key, value]) => {
                if (captured[key] === value) return false;
                if (key === "echoCancellation" && !capabilities?.echoCancellation)
                    return typeof captured.echoCancellation === "boolean";
                return capabilities?.[key]?.includes(value);
            }));
            if (!Object.keys(changes).length) return;
            try {
                await track.applyConstraints({ ...track.getConstraints(), ...changes });
            } finally {
                // Some browsers acknowledge constraints but retain the old capture settings.
                const actual = track.getSettings();
                if (Object.keys(changes).some(key => actual[key] !== desired[key]))
                    current.replacement = { track, desired };
            }
        } catch {
            console.warn("The microphone could not change browser audio processing");
        }
    }

    function removeFilter(current) {
        if (!current.filter) return;
        current.gain.disconnect(current.filter);
        current.gain.connect(current.destination);
        destroyRnnoiseNode(current.filter);
        current.filter = undefined;
    }

    async function configure(current) {
        if (graph !== current) return;
        const mode = settings.mode;
        if (mode === "rnnoise" && current.filter) {
            if (settings.threshold !== undefined) current.filter.port.postMessage(settings.threshold);
            await configureCapture(current, "rnnoise");
            return;
        }

        let filter;
        try {
            if (mode !== "rnnoise") {
                removeFilter(current);
                reportUnavailable(false);
            }
            if (mode === "rnnoise")
                filter = await createRnnoiseNode(current.context, settings.threshold, current.controller.signal);
            if (graph !== current) return;
            await configureCapture(current, mode);
            if (graph !== current) return;
            if (filter) {
                current.gain.disconnect(current.destination);
                current.gain.connect(filter);
                filter.connect(current.destination);
                filter.onprocessorerror = () => {
                    if (graph !== current) return;
                    removeFilter(current);
                    reportUnavailable(true);
                    current.pending = current.pending.then(() => {
                        if (graph === current && !current.filter && settings.mode === "rnnoise")
                            return configureCapture(current, "webrtc");
                    });
                };
                current.filter = filter;
                filter = undefined;
            }
            reportUnavailable(false);
        } catch (error) {
            if (graph !== current) return;
            if (mode !== "rnnoise") throw error;
            console.warn("RNNoise could not start");
            reportUnavailable(true);
            await configureCapture(current, "webrtc");
        } finally {
            if (filter) destroyRnnoiseNode(filter);
        }
    }

    async function teardownGraph(current) {
        if (!current) return;
        if (graph === current) graph = undefined;
        current.controller.abort();
        clearInterval(current.levelMeter);
        current.analyser?.disconnect();
        current.source?.disconnect();
        current.gain?.disconnect();
        if (current.filter) destroyRnnoiseNode(current.filter);
        current.destination?.disconnect();
        current.processedTrack?.stop();
        if (processor.processedTrack === current.processedTrack)
            processor.processedTrack = undefined;
        measure?.(0);
        if (current.ownsContext && current.context?.state !== "closed") {
            const closePromise = current.context.close().catch(() => {});
            closing = closing.then(() => closePromise);
            await closePromise;
        }
    }

    async function initGraph({ track, audioContext }, gen) {
        if (destroyed || gen !== lifecycleGen) return;
        const context = createCaptureContext(audioContext);
        const current = {
            track, context, ownsContext: context !== audioContext,
            controller: new AbortController(), pending: Promise.resolve(),
            processedTrack: undefined,
        };
        graph = current;
        try {
            current.source = context.createMediaStreamSource(new MediaStream([track]));
            current.gain = context.createGain();
            current.gain.gain.value = settings.volume;
            current.destination = context.createMediaStreamDestination();
            current.destination.channelCount = 1;
            current.source.connect(current.gain);
            current.gain.connect(current.destination);
            if (measure) {
                current.analyser = context.createAnalyser();
                current.analyser.fftSize = 1024;
                current.gain.connect(current.analyser);
                current.levelSamples = new Float32Array(current.analyser.fftSize);
                current.levelMeter = setInterval(() => {
                    if (graph !== current) return;
                    current.analyser.getFloatTimeDomainData(current.levelSamples);
                    let sum = 0;
                    for (const sample of current.levelSamples) sum += sample * sample;
                    measure(Math.sqrt(sum / current.levelSamples.length));
                }, 50);
            }
            current.processedTrack = current.destination.stream.getAudioTracks()[0];
            processor.processedTrack = current.processedTrack;
            if (destroyed || gen !== lifecycleGen) {
                await teardownGraph(current);
                return;
            }
            processor.resume();
            await processor.updateNoiseSuppression();
            if (destroyed || gen !== lifecycleGen) {
                await teardownGraph(current);
                return;
            }
        } catch (error) {
            await teardownGraph(current);
            if (!destroyed && gen === lifecycleGen) throw error;
        }
    }

    const processor = {
        name: "driscord-microphone",
        processedTrack: undefined,
        get context() { return graph?.context; },
        async init(options) {
            if (destroyed) return;
            const gen = ++lifecycleGen;
            const previous = graph;
            if (previous) {
                graph = undefined;
                await teardownGraph(previous);
                if (destroyed || gen !== lifecycleGen) return;
            }
            await initGraph(options, gen);
        },
        async restart(options) {
            if (destroyed) return;
            const gen = ++lifecycleGen;
            const previous = graph;
            graph = undefined;
            if (previous) {
                await teardownGraph(previous);
                if (destroyed || gen !== lifecycleGen) return;
            }
            await initGraph(options, gen);
        },
        async destroy() {
            destroyed = true;
            ++lifecycleGen;
            const current = graph;
            graph = undefined;
            if (current) {
                await teardownGraph(current);
            } else {
                processor.processedTrack?.stop();
                processor.processedTrack = undefined;
            }
            await closing;
        },
        resume() {
            const current = graph;
            if (!destroyed && current?.ownsContext && current.context.state === "suspended") {
                const gen = lifecycleGen;
                current.context.resume().then(() => {
                    if ((destroyed || gen !== lifecycleGen) && current.context.state !== "closed")
                        return current.context.close().catch(() => {});
                }).catch(() => console.warn("Could not resume audio processing"));
            }
        },
        setVolume(volume) { if (graph?.gain) graph.gain.gain.value = volume; },
        get replacement() { return graph?.replacement; },
        replaceTestInput(track) {
            const source = graph.context.createMediaStreamSource(new MediaStream([track]));
            source.connect(graph.gain);
            graph.source.disconnect();
            graph.source = source;
            graph.track = track;
            graph.replacement = null;
        },
        updateNoiseSuppression() {
            const current = graph;
            if (!current) return;
            const update = current.pending.then(() => configure(current));
            current.pending = update.catch(() => {});
            return update;
        },
    };
    return processor;
}
