import { createMicrophoneProcessor } from "./microphone.js";
import { audioTimeout } from "./audio-timeout.js";
import { createInputSensitivityProcessor, kSilenceDbfs } from "./audio-sensitivity.js";

function warnMicrophone() {
    console.warn("Microphone processing failed");
}

function supportsInputSensitivityGate() {
    const Context = window.AudioContext || window.webkitAudioContext;
    return !!Context && typeof (window.AudioWorkletNode || globalThis.AudioWorkletNode) === "function" &&
        !!Context.prototype?.createMediaStreamSource && !!Context.prototype?.createMediaStreamDestination;
}

function createAudioContext(Context, candidates) {
    if (!Context) return null;
    for (const options of candidates) {
        try {
            return options ? new Context(options) : new Context();
        } catch {
            // Retry with less restrictive options if the browser rejects sampleRate or latencyHint.
        }
    }
    return null;
}

export function createAudio(session, { getNotificationAudio, refreshPlayback, applyAudioOutput, guardAudioElements, hasElementSinkId, updateScreenBitrateMode } = {}) {
    let localSpeakingFromMeter = false;
    let masterVolume = 1;
    let inputVolume = 1;
    let inputSensitivityDbfs = readInputSensitivity();
    let inputLevelDbfs = kSilenceDbfs;
    let inputGateOpen = null;
    let sensitivityGateAvailable = supportsInputSensitivityGate();
    let roomAudio = null;
    let inputProcessor = null;
    let microphoneSampleRate;
    let audioSettingsObserver = null;
    let audioDevices = { inputs: [], outputs: [] };
    let deviceEnumeration = 0;
    let audioInputDevice = "default";
    let audioOutputDevice = "default";
    let outputRoutingGeneration = 0;
    let roomOutputSinkState = null;
    let pendingOutputReconcile = false;
    let pendingReconcileTarget = null;
    let inputDeviceError = false;
    let outputDeviceError = false;
    let callOutputDeviceError = false;
    let inputDeviceSwitch = Promise.resolve();
    let echoCancellation = true;
    let autoGainControl = true;
    let microphoneTest = null;
    let microphoneTestState = "off";
    let noiseSuppression = "webrtc";
    let rnnoiseThreshold;
    let noiseSuppressionUnavailable = false;
    let microphoneCapture = null;
    let microphoneDesired = false;

    function readInputSensitivity() {
        try {
            const value = JSON.parse(localStorage.getItem("driscord.audio-sensitivity") ?? "{}").dbfs;
            return Number.isFinite(value) ? Math.max(kSilenceDbfs, Math.min(0, value)) : -50;
        } catch { return -50; }
    }

    function sensitivityThreshold() {
        return noiseSuppression === "off" ? inputSensitivityDbfs : null;
    }

    function setNoiseSuppression(mode, threshold) {
        noiseSuppression = ["off", "rnnoise"].includes(mode) ? mode : "webrtc";
        rnnoiseThreshold = Number.isFinite(threshold) ? Math.min(1, Math.max(0, threshold / 100)) : undefined;
        inputProcessor?.setSensitivityThreshold();
        microphoneTest?.processor?.setSensitivityThreshold();
        microphoneTest?.processor?.updateNoiseSuppression().catch(warnMicrophone);
        const updated = inputProcessor?.updateNoiseSuppression();
        inputGateOpen = null;
        reportAudioSettings();
        return updated;
    }

    function setInputSensitivity(dbfs) {
        if (!Number.isFinite(dbfs)) return;
        inputSensitivityDbfs = Math.max(kSilenceDbfs, Math.min(0, dbfs));
        try { localStorage.setItem("driscord.audio-sensitivity", JSON.stringify({ dbfs: inputSensitivityDbfs })); }
        catch { /* The value remains active for this page when storage is disabled. */ }
        inputProcessor?.setSensitivityThreshold();
        microphoneTest?.processor?.setSensitivityThreshold();
        reportAudioSettings();
    }

    function microphoneProcessor(sampleRate, monitor) {
        function reportUnavailable(unavailable) {
            if (monitor) {
                if (microphoneTest === monitor && monitor.noiseSuppressionUnavailable !== unavailable) {
                    monitor.noiseSuppressionUnavailable = unavailable;
                    reportAudioSettings();
                }
                return;
            }
            if (inputProcessor !== wrapper || noiseSuppressionUnavailable === unavailable) return;
            noiseSuppressionUnavailable = unavailable;
            session.changed();
        }

        const base = createMicrophoneProcessor(sampleRate, {
            get mode() { return noiseSuppression; },
            get threshold() { return rnnoiseThreshold; },
            get volume() { return monitor || !microphoneTest ? inputVolume : 0; },
            browserAudioProcessing,
        }, reportUnavailable, undefined, { isolateContext: !monitor });
        let sensitivity;
        let wrapper;
        // A live input may require reacquisition for AEC, AGC or noise suppression.
        // Keep the published track and the test meter alive while opening the same device.
        async function replaceInput(request) {
            const selected = session.room;
            const published = selected?.localParticipant.getTrackPublication("microphone")?.audioTrack;
            const current = () => !disposed && base.replacement === request && request.track.readyState === "live"
                && (monitor ? microphoneTest === monitor : microphoneDesired && selected === session.room &&
                    inputProcessor === wrapper && published?.replaceTrack && !published.isMuted &&
                    selected.localParticipant.getTrackPublication("microphone")?.audioTrack === published);
            if (!current()) return;
            const { deviceId } = request.track.getSettings();
            const audio = { channelCount: 1, ...request.desired };
            if (deviceId) audio.deviceId = { exact: deviceId };
            const stream = await navigator.mediaDevices.getUserMedia({ audio });
            const track = stream.getAudioTracks()[0];
            let adopted = false;
            try {
                if (!track || !current()) return;
                const actual = track.getSettings();
                if (Object.entries(request.desired).some(([key, value]) => key in actual && actual[key] !== value))
                    return;
                if (monitor) {
                    base.replaceTestInput(track);
                    monitor.stream = stream;
                    watchTestInput(monitor, track);
                    request.track.stop();
                } else {
                    await published.replaceTrack(track, { userProvidedTrack: false });
                }
                adopted = true;
            } finally {
                if (!adopted) stream.getTracks().forEach(item => item.stop());
            }
        }

        let lifecycle = 0;
        let disposed = false;

        async function initializeSensitivity(options, token) {
            try {
                const next = await createInputSensitivityProcessor(base.context || options.audioContext, base.processedTrack,
                    sensitivityThreshold, sampled);
                if (disposed || token !== lifecycle) {
                    next?.destroy();
                    return;
                }
                sensitivity = next;
            } catch {
                console.warn("The input sensitivity gate is unavailable");
                sensitivity = null;
            }
            if (disposed || token !== lifecycle) return;
            sensitivityGateAvailable = !!sensitivity;
            if (!sensitivity) reportAudioSettings();
        }

        function sampled({ levelDbfs, gateOpen, rms }) {
            if (monitor) {
                if (microphoneTest !== monitor || monitor.processor !== wrapper) return;
                monitor.inputLevelDbfs = levelDbfs;
                monitor.inputGateOpen = gateOpen;
            } else {
                if (inputProcessor !== wrapper) return;
                inputLevelDbfs = levelDbfs;
                inputGateOpen = gateOpen;
                const threshold = localSpeakingFromMeter ? 0.015 : 0.03;
                const speaking = session.room?.state === "connected" && session.voiceMode === "active"
                    && !!session.room.localParticipant?.isMicrophoneEnabled && rms >= threshold;
                if (speaking !== localSpeakingFromMeter) {
                    localSpeakingFromMeter = speaking;
                    session.changed();
                }
            }
            if (audioSettingsObserver) reportAudioSettings();
        }

        async function initialize(options) {
            if (disposed) return;
            const token = ++lifecycle;
            await base.init(options);
            if (disposed || token !== lifecycle) return;
            await initializeSensitivity(options, token);
        }

        wrapper = {
            get disposed() { return disposed; },
            get processedTrack() { return sensitivity?.processedTrack ?? base.processedTrack; },
            async init(options) { await initialize(options); },
            async restart(options) {
                if (disposed) return;
                const token = ++lifecycle;
                sensitivity?.destroy();
                sensitivity = null;
                await base.restart(options);
                if (disposed || token !== lifecycle) return;
                await initializeSensitivity(options, token);
                reportAudioSettings();
            },
            async destroy() {
                disposed = true;
                ++lifecycle;
                sensitivity?.destroy();
                sensitivity = null;
                await base.destroy();
                if (!monitor && inputProcessor === wrapper) {
                    resetInputMeter();
                }
            },
            resume() { base.resume(); sensitivity?.resume(); },
            setSensitivityThreshold() { sensitivity?.setThreshold(); },
            setVolume(volume) { base.setVolume(volume); },
            async updateNoiseSuppression() {
                await base.updateNoiseSuppression();
                const request = base.replacement;
                if (!request) return;
                inputDeviceSwitch = inputDeviceSwitch.then(() => replaceInput(request))
                    .catch(() => console.warn("Could not switch audio input"));
                await inputDeviceSwitch;
            },
        };
        return wrapper;
    }

    function watchTestInput(current, track) {
        track.addEventListener("ended", () => {
            if (current.stream?.getAudioTracks()[0] === track) finishMicrophoneTest(current, "failed");
        }, { once: true });
    }

    function setAudioGains(master, input) {
        masterVolume = master;
        inputVolume = input;
        inputProcessor?.setVolume(microphoneTest ? 0 : input);
        microphoneTest?.processor?.setVolume(input);
        if (microphoneTest?.playbackGain) microphoneTest.playbackGain.gain.value = master;
        if (roomAudio?.gain)
            roomAudio.gain.gain.value = masterVolume * roomAudio.volume;
        refreshPlayback?.();
    }

    function reportAudioSettings() {
        audioSettingsObserver?.({
            ...audioDevices, inputDeviceError, outputDeviceError, microphoneTest: microphoneTestState,
            connected: session.room?.state === "connected",
            inputLevelDbfs: microphoneTest?.inputLevelDbfs ?? inputLevelDbfs,
            inputGateOpen: microphoneTest ? microphoneTest.inputGateOpen ?? null : inputGateOpen,
            inputSensitivityDbfs,
            inputSensitivityAutomatic: noiseSuppression !== "off",
            sensitivityGateAvailable,
            testNoiseSuppressionUnavailable: microphoneTest?.noiseSuppressionUnavailable ?? false,
        });
    }

    function observeAudioSettings(observer) {
        audioSettingsObserver = observer;
        if (observer) {
            reportAudioSettings();
            void refreshAudioDevices();
        } else {
            stopMicrophoneTest();
        }
    }

    async function refreshAudioDevices() {
        if (!audioSettingsObserver || !navigator.mediaDevices?.enumerateDevices) return;
        const request = ++deviceEnumeration;
        try {
            const devices = await navigator.mediaDevices.enumerateDevices();
            if (request !== deviceEnumeration || !audioSettingsObserver) return;
            const outputsSupported = typeof (window.AudioContext || window.webkitAudioContext)?.prototype.setSinkId === "function"
                || typeof window.HTMLMediaElement?.prototype?.setSinkId === "function";
            const listed = kind => devices.filter(device => device.kind === kind && device.deviceId &&
                device.deviceId !== "default" && device.label)
                .map(device => ({ id: device.deviceId, name: device.label }));
            audioDevices = { inputs: listed("audioinput"), outputs: outputsSupported ? listed("audiooutput") : [] };
            reportAudioSettings();
        } catch {
            // Browsers can refuse enumeration while the page is inactive.
        }
    }

    function browserAudioProcessing(mode = noiseSuppression) {
        return { noiseSuppression: mode === "webrtc", echoCancellation, autoGainControl };
    }

    function setAudioProcessing(echo, gain) {
        if (echoCancellation === echo && autoGainControl === gain) return;
        echoCancellation = echo;
        autoGainControl = gain;
        inputProcessor?.updateNoiseSuppression().catch(warnMicrophone);
        microphoneTest?.processor?.updateNoiseSuppression().catch(warnMicrophone);
    }

    async function captureMicrophone(device, capture) {
        const constraints = { channelCount: 1, ...browserAudioProcessing() };
        try {
            const stream = await capture(device === "default" ? constraints : { ...constraints, deviceId: { exact: device } });
            if (audioInputDevice === device && inputDeviceError) {
                inputDeviceError = false;
                reportAudioSettings();
            }
            return stream;
        } catch (error) {
            if (device === "default" || !["NotFoundError", "OverconstrainedError", "NotReadableError"].includes(error.name))
                throw error;
            if (audioInputDevice === device) {
                inputDeviceError = true;
                reportAudioSettings();
            }
            return await capture(constraints);
        } finally {
            void refreshAudioDevices();
        }
    }

    function queueAudioInput(selected) {
        const requested = audioInputDevice;
        inputDeviceSwitch = inputDeviceSwitch.then(async () => {
            const current = () => selected === session.room && requested === audioInputDevice;
            const track = selected?.localParticipant.getTrackPublication("microphone")?.audioTrack;
            if (!current() || !track) return;
            const previous = await track.getDeviceId(false).catch(() => undefined);
            if (!current()) return;
            try {
                const switched = await selected.switchActiveDevice("audioinput", requested, requested !== "default");
                if (!switched && requested !== "default") throw new Error("The requested microphone was not acquired");
            } catch {
                if (!current()) return;
                inputDeviceError = true;
                reportAudioSettings();
                try {
                    const restore = previous && previous !== requested ? previous : "default";
                    await selected.switchActiveDevice("audioinput", restore, restore !== "default");
                } catch {
                    if (current()) await selected.switchActiveDevice("audioinput", "default", false).catch(() => {});
                }
                return;
            }
            if (!current()) return;
            inputDeviceError = false;
            reportAudioSettings();
            void refreshAudioDevices();
        }).catch(() => console.warn("Could not switch audio input"));
    }

    function setAudioInputDevice(id) {
        if (id === audioInputDevice && !inputDeviceError) return;
        audioInputDevice = id;
        inputDeviceError = false;
        stopMicrophoneTest();
        if (session.room) queueAudioInput(session.room);
        reportAudioSettings();
    }

    function supportsElementSinkId() {
        return typeof window.HTMLMediaElement?.prototype?.setSinkId === "function" || Boolean(hasElementSinkId?.());
    }

    function effectiveOutputSink() {
        const target = callOutputDeviceError ? "default" : audioOutputDevice;
        return target === "default" ? "" : target;
    }

    function canUsePlaybackContext(audio = roomAudio) {
        if (!audio || audio.closed || !audio.context || audio.context.state === "closed") return false;
        const targetSink = effectiveOutputSink();
        if (typeof audio.context.setSinkId !== "function")
            return targetSink === "";
        return (audio.sinkId ?? "") === targetSink;
    }

    function detachPlaybackStateListener(audio) {
        if (!audio?.onStateChange) return;
        audio.context?.removeEventListener?.("statechange", audio.onStateChange);
        audio.onStateChange = null;
    }

    function attachPlaybackStateListener(audio) {
        if (!audio?.context || typeof audio.context.addEventListener !== "function") return;
        detachPlaybackStateListener(audio);
        const onStateChange = () => {
            if (audio === roomAudio && !audio.closed) refreshPlayback?.();
        };
        audio.onStateChange = onStateChange;
        audio.context.addEventListener("statechange", onStateChange);
    }

    function scheduleReconcile(targetRoom = session.room, staleSink = null, { force = false } = {}) {
        const audio = roomOutputSinkState;
        if (!audio || audio.closed || !targetRoom || targetRoom !== session.room)
            return;
        const targetSink = effectiveOutputSink();
        if (targetRoom.state !== "connected") {
            pendingOutputReconcile = true;
            return;
        }
        if (!force && staleSink !== null && targetSink === staleSink) return;
        if (force && !pendingOutputReconcile && targetSink === "") return;
        pendingOutputReconcile = false;
        if (pendingReconcileTarget === targetSink) return;
        pendingReconcileTarget = targetSink;
        void queueAudioOutput(audio, { useEffective: true, isReconcile: true });
    }

    // Serialize switches on each context separately so a stuck alert cannot delay a call.
    function queueAudioOutput(audio, { useEffective = false, isReconcile = false } = {}) {
        if (!audio) return;
        const call = audio === roomOutputSinkState;
        const canRouteContext = typeof audio.context?.setSinkId === "function";
        if (!call && !canRouteContext) return;
        if (call && !canRouteContext && !supportsElementSinkId()) return;
        const requested = audioOutputDevice;
        const selected = session.room;
        if (call && selected && selected === session.room && selected.state !== "connected") {
            pendingOutputReconcile = true;
            return;
        }
        const generation = call
            ? ++outputRoutingGeneration
            : (audio.routingGeneration = (audio.routingGeneration ?? 0) + 1);
        const isCurrent = () => {
            if (requested !== audioOutputDevice || audio.closed) return false;
            if (call) {
                return generation === outputRoutingGeneration
                    && audio === roomOutputSinkState
                    && selected === session.room
                    && selected?.state === "connected";
            }
            return generation === audio.routingGeneration
                && (audio === microphoneTest || audio === getNotificationAudio());
        };
        const route = id => {
            let active = true;
            const stillCurrent = () => active && isCurrent();
            if (!call) {
                return audioTimeout((async () => {
                    if (!stillCurrent()) return;
                    await audio.context.setSinkId(id);
                    if (!stillCurrent()) return;
                    audio.sinkId = id;
                })()).finally(() => { active = false; });
            }
            const routeElements = async () => {
                if (!stillCurrent()) return;
                guardAudioElements?.(selected);
                if (typeof selected?.switchActiveDevice === "function") {
                    let switchError;
                    let hasSwitchError = false;
                    try {
                        await selected.switchActiveDevice("audiooutput", id);
                    } catch (error) {
                        switchError = error;
                        hasSwitchError = true;
                    }
                    if (!stillCurrent()) {
                        scheduleReconcile(selected, id);
                        return;
                    }
                    if (hasSwitchError) throw switchError;
                }
                await applyAudioOutput?.(id, selected, stillCurrent);
            };
            const routeContext = async () => {
                if (!stillCurrent()) return;
                let sinkError;
                let hasSinkError = false;
                try {
                    await audio.context.setSinkId(id);
                } catch (error) {
                    sinkError = error;
                    hasSinkError = true;
                }
                if (stillCurrent()) {
                    if (hasSinkError) throw sinkError;
                    audio.sinkId = id;
                    return;
                }
                scheduleReconcile(selected, id);
            };
            const tasks = [routeElements()];
            if (canRouteContext)
                tasks.push(routeContext());
            return audioTimeout(Promise.all(tasks)).finally(() => { active = false; });
        };
        audio.routing = (audio.routing ?? Promise.resolve()).then(async () => {
            if (isReconcile) pendingReconcileTarget = null;
            if (!isCurrent()) {
                if (call && !audio.closed && audio === roomOutputSinkState
                    && selected === session.room && generation === outputRoutingGeneration
                    && requested === audioOutputDevice && selected?.state !== "connected") {
                    pendingOutputReconcile = true;
                }
                return;
            }
            const sink = (call && useEffective) ? effectiveOutputSink() : (requested === "default" ? "" : requested);
            let routed = false;
            try {
                await route(sink);
                routed = isCurrent();
            } catch {
                if (!isCurrent()) return;
                if (call) callOutputDeviceError = true;
                outputDeviceError = true;
                if (call && selected === session.room)
                    session.diagnostics?.lifecycle("output_failed", "voice", "in", undefined, selected);
                reportAudioSettings();
                if (sink) await route("").catch(() => {});
                if (call && audio === roomOutputSinkState && selected === session.room) refreshPlayback?.();
                return;
            }
            if (routed && call && audio === roomOutputSinkState && selected === session.room) refreshPlayback?.();
        }).catch(() => console.warn("Could not switch audio output"));
        return audio.routing;
    }

    function queueRoomAudioOutput() {
        return queueAudioOutput(roomOutputSinkState);
    }

    async function waitForAudioOutput(audio, current) {
        while (current()) {
            const routing = audio.routing;
            await routing;
            if (routing === audio.routing) return;
        }
    }

    function setAudioOutputDevice(id) {
        if (id === audioOutputDevice && !outputDeviceError && !callOutputDeviceError) return;
        audioOutputDevice = id;
        outputDeviceError = false;
        callOutputDeviceError = false;
        pendingReconcileTarget = null;
        ++outputRoutingGeneration;
        refreshPlayback?.();
        reportAudioSettings();
        void queueAudioOutput(roomOutputSinkState);
        void queueAudioOutput(microphoneTest);
        void queueAudioOutput(getNotificationAudio());
    }

    function finishMicrophoneTest(current, state) {
        if (microphoneTest !== current) return;
        microphoneTest = null;
        microphoneTestState = state;
        clearInterval(current?.meter);
        current?.stream?.getTracks().forEach(track => track.stop());
        current?.processor?.destroy().catch(warnMicrophone);
        if (current?.context?.state !== "closed") current?.context?.close().catch(warnMicrophone);
        setAudioGains(masterVolume, inputVolume);
        reportAudioSettings();
    }

    function stopMicrophoneTest() {
        if (microphoneTestState !== "off") finishMicrophoneTest(microphoneTest, "off");
    }

    async function startMicrophoneTest(delayMs, sampleRate, meterIntervalMs) {
        if (microphoneTest) return;
        const current = { noiseSuppressionUnavailable: false };
        microphoneTest = current;
        microphoneTestState = "starting";
        setAudioGains(masterVolume, inputVolume);
        reportAudioSettings();
        try {
            const Context = window.AudioContext || window.webkitAudioContext;
            current.context = createAudioContext(Context, [
                { sampleRate: sampleRate || 48000, latencyHint: "interactive" },
                { latencyHint: "interactive" },
                null,
            ]);
            if (!current.context) throw new Error("AudioContext is unavailable");
            const running = current.context.resume().then(() => true, () => false);
            void queueAudioOutput(current);
            const stream = await captureMicrophone(audioInputDevice, audio => navigator.mediaDevices.getUserMedia({ audio }));
            if (current !== microphoneTest) {
                stream.getTracks().forEach(track => track.stop());
                return;
            }
            current.stream = stream;
            const track = stream.getAudioTracks()[0];
            watchTestInput(current, track);
            if (track.readyState !== "live") throw new Error("The microphone ended during setup");
            const processor = microphoneProcessor(sampleRate, current);
            current.processor = processor;
            await processor.init({ track, audioContext: current.context });
            if (current !== microphoneTest) return;
            if (!await running) throw new Error("Could not start microphone playback");
            await waitForAudioOutput(current, () => current === microphoneTest);
            if (current !== microphoneTest) return;

            const context = current.context;
            const source = context.createMediaStreamSource(new MediaStream([processor.processedTrack]));
            const delay = context.createDelay();
            delay.delayTime.value = delayMs / 1000;
            const playbackGain = context.createGain();
            current.playbackGain = playbackGain;
            playbackGain.gain.value = masterVolume;
            source.connect(delay).connect(playbackGain).connect(context.destination);
            if (!sensitivityGateAvailable) {
                // Older contexts have no AudioWorklet. Only the meter uses a timer.
                const analyser = context.createAnalyser();
                source.connect(analyser);
                const samples = new Float32Array(analyser.fftSize);
                current.meter = setInterval(() => {
                    analyser.getFloatTimeDomainData(samples);
                    let sum = 0;
                    for (const sample of samples) sum += sample * sample;
                    const rms = Math.sqrt(sum / samples.length);
                    current.inputLevelDbfs = rms ? Math.max(kSilenceDbfs, 20 * Math.log10(rms)) : kSilenceDbfs;
                    reportAudioSettings();
                }, meterIntervalMs);
            }
            microphoneTestState = "on";
            reportAudioSettings();
        } catch {
            finishMicrophoneTest(current, "failed");
        }
    }

    navigator.mediaDevices?.addEventListener?.("devicechange", refreshAudioDevices);

    function openRoomAudio() {
        const Context = window.AudioContext || window.webkitAudioContext;
        const context = createAudioContext(Context, [
            { sampleRate: 48000, latencyHint: "playback" },
            { latencyHint: "playback" },
            null,
        ]);
        if (!context) return null;
        return { context, gain: null, source: null, volume: 1, closed: false, sinkId: "", onStateChange: null };
    }

    function stopSoundboard(audio = roomAudio) {
        const source = audio?.source;
        if (!source) return;
        audio.source = null;
        source.onended = null;
        source.stop();
        source.disconnect();
    }

    function setSoundboardVolume(volume) {
        if (!roomAudio) return;
        roomAudio.volume = volume;
        if (roomAudio.gain)
            roomAudio.gain.gain.value = masterVolume * volume;
    }

    function playSoundboard(samples, sampleRate, volume) {
        const audio = roomAudio;
        if (session.room?.state !== "connected" || audio?.context.state !== "running" ||
            session.voiceMode === "deafened" || volume * masterVolume <= 0)
            return;
        const context = audio.context;
        const buffer = context.createBuffer(1, samples.length, sampleRate);
        const pcm = buffer.getChannelData(0);
        for (let index = 0; index < pcm.length; ++index)
            pcm[index] = samples[index] / 32768;
        stopSoundboard(audio);
        if (!audio.gain) {
            audio.gain = context.createGain();
            audio.gain.connect(context.destination);
        }
        setSoundboardVolume(volume);
        const source = context.createBufferSource();
        source.buffer = buffer;
        source.connect(audio.gain);
        source.onended = () => {
            if (audio.source === source) audio.source = null;
            source.disconnect();
        };
        source.start();
        audio.source = source;
    }

    async function closeRoomAudio(audio) {
        if (!audio || audio.closed) return;
        audio.closed = true;
        if (audio === roomAudio) ++outputRoutingGeneration;
        detachPlaybackStateListener(audio);
        stopSoundboard(audio);
        audio.gain?.disconnect();
        audio.gain = null;
        await audio.context.close().catch(() => {});
    }

    function resetInputMeter() {
        inputLevelDbfs = kSilenceDbfs;
        inputGateOpen = null;
        if (localSpeakingFromMeter) {
            localSpeakingFromMeter = false;
            session.changed();
        }
        reportAudioSettings();
    }

    function detachInputProcessor(processor) {
        if (inputProcessor !== processor) return;
        inputProcessor = null;
        resetInputMeter();
    }

    function ensureInputProcessor() {
        if (inputProcessor && !inputProcessor.disposed)
            return inputProcessor;
        const next = microphoneProcessor(microphoneSampleRate);
        inputProcessor = next;
        noiseSuppressionUnavailable = false;
        return next;
    }

    async function setMicrophoneEnabled(enabled) {
        const selected = session.connectedRoom();
        microphoneDesired = Boolean(enabled);
        session.clearError();
        try {
            if (selected.localParticipant.getTrackPublication("microphone")) {
                await selected.localParticipant.setMicrophoneEnabled(Boolean(enabled));
                if (enabled && selected === session.room) inputProcessor?.updateNoiseSuppression().catch(warnMicrophone);
            } else if (enabled) {
                if (!microphoneCapture || microphoneCapture.room !== selected) {
                    const processor = ensureInputProcessor();
                    const pending = { room: selected, promise: null, tracks: [] };
                    pending.stop = () => {
                        pending.tracks.forEach(track => track.stop());
                        detachInputProcessor(processor);
                        processor.destroy().catch(warnMicrophone);
                        if (microphoneCapture === pending) microphoneCapture = null;
                    };
                    microphoneCapture = pending;
                    pending.promise = (async () => {
                        const device = audioInputDevice;
                        let captured = [];
                        try {
                            captured = await captureMicrophone(device, audio => selected.localParticipant.createTracks({ audio }));
                            pending.tracks = captured;
                            if (selected !== session.room || !microphoneDesired) {
                                detachInputProcessor(processor);
                                if (microphoneCapture === pending) microphoneCapture = null;
                                captured.forEach(track => track.stop());
                                await processor.destroy().catch(warnMicrophone);
                                return;
                            }
                            let publishedAny = false;
                            for (const track of captured) {
                                await track.setProcessor(processor);
                                if (selected !== session.room || !microphoneDesired) {
                                    track.stop();
                                    continue;
                                }
                                await selected.localParticipant.publishTrack(track);
                                publishedAny = true;
                            }
                            if (!publishedAny) {
                                detachInputProcessor(processor);
                                if (microphoneCapture === pending) microphoneCapture = null;
                                await processor.destroy().catch(warnMicrophone);
                                return;
                            }
                            if (selected === session.room && device !== audioInputDevice) queueAudioInput(selected);
                            if (selected !== session.room || !microphoneDesired)
                                await selected.localParticipant.setMicrophoneEnabled(false);
                        } catch (error) {
                            detachInputProcessor(processor);
                            if (microphoneCapture === pending) microphoneCapture = null;
                            await Promise.all(captured.map(track => (async () => {
                                await selected.localParticipant.unpublishTrack?.(track, true);
                            })().catch(() => {})));
                            captured.forEach(track => track.stop());
                            await processor.destroy().catch(warnMicrophone);
                            throw error;
                        } finally {
                            if (microphoneCapture === pending) microphoneCapture = null;
                        }
                    })().finally(() => {
                        if (microphoneCapture === pending) microphoneCapture = null;
                        updateScreenBitrateMode(selected);
                    });
                }
                await microphoneCapture.promise;
            }
            session.changed();
            return session.snapshot();
        } catch (error) {
            session.diagnostics?.lifecycle("capture_failed", "voice", "out", undefined, selected);
            session.failed(error, selected);
            throw error;
        }
    }

    function attachRoomAudio(audio, sampleRate) {
        microphoneSampleRate = sampleRate;
        inputProcessor = null;
        roomAudio = audio;
        roomOutputSinkState = audio ?? { context: null, closed: false, sinkId: "" };
        callOutputDeviceError = false;
        pendingOutputReconcile = false;
        pendingReconcileTarget = null;
        attachPlaybackStateListener(audio);
    }

    function detachRoomAudio() {
        const previous = roomAudio;
        const previousInput = inputProcessor;
        roomAudio = null;
        if (roomOutputSinkState && roomOutputSinkState !== previous) roomOutputSinkState.closed = true;
        roomOutputSinkState = null;
        callOutputDeviceError = false;
        pendingOutputReconcile = false;
        pendingReconcileTarget = null;
        microphoneSampleRate = undefined;
        ++outputRoutingGeneration;
        detachPlaybackStateListener(previous);
        localSpeakingFromMeter = false;
        stopSoundboard(previous);
        microphoneCapture?.stop();
        inputProcessor = null;
        void previousInput?.destroy().catch(warnMicrophone);
        noiseSuppressionUnavailable = false;
        inputLevelDbfs = kSilenceDbfs;
        inputGateOpen = null;
        reportAudioSettings();
        return previous;
    }

    function isCapturingMicrophone(selected) {
        return microphoneCapture?.room === selected;
    }

    function resetSpeaking() {
        localSpeakingFromMeter = false;
    }

    function resumeInput() {
        inputProcessor?.resume();
    }

    return {
        get noiseSuppressionUnavailable() { return noiseSuppressionUnavailable; },
        get localSpeakingFromMeter() { return localSpeakingFromMeter; },
        stopMicrophoneTest,
        get microphoneTest() { return microphoneTest; },
        get inputSensitivityDbfs() { return inputSensitivityDbfs; },
        get inputSensitivityAutomatic() { return noiseSuppression !== "off"; },
        get inputLevelDbfs() { return inputLevelDbfs; },
        get inputGateOpen() { return inputGateOpen; },
        get sensitivityGateAvailable() { return sensitivityGateAvailable; },
        setInputSensitivity,
        get masterVolume() { return masterVolume; },
        get audioOutputDevice() { return audioOutputDevice; },
        get effectiveAudioOutputDevice() { return callOutputDeviceError ? "default" : audioOutputDevice; },
        canUsePlaybackContext,
        queueAudioOutput, queueRoomAudioOutput, reconcileAudioOutput: scheduleReconcile, waitForAudioOutput, closeRoomAudio,
        get roomAudio() { return roomAudio; },
        stopSoundboard, setAudioGains,
        get inputVolume() { return inputVolume; },
        setNoiseSuppression, openRoomAudio, setMicrophoneEnabled, playSoundboard, setSoundboardVolume,
        observeAudioSettings, refreshAudioDevices, setAudioInputDevice, setAudioOutputDevice,
        setAudioProcessing, startMicrophoneTest, attachRoomAudio, detachRoomAudio,
        isCapturingMicrophone, resetSpeaking, resumeInput,
    };
}
