import { audioTimeout } from "./audio-timeout.js";

export const kSilenceDbfs = -100;
export const kInputGateHoldMs = 300;
const kWorkletUrl = "/audio-sensitivity-worklet.js";
const kWorkletName = "driscord-input-sensitivity";

export async function createInputSensitivityProcessor(context, track, threshold, onSample) {
    if (!context?.createMediaStreamSource || !context.createMediaStreamDestination ||
        !context.audioWorklet?.addModule || typeof AudioWorkletNode !== "function") return null;

    await audioTimeout(context.audioWorklet.addModule(kWorkletUrl));
    const source = context.createMediaStreamSource(new MediaStream([track]));
    const destination = context.createMediaStreamDestination();
    destination.channelCount = 1;
    let worklet;
    let destroyed = false;
    let currentThreshold = threshold();

    try {
        worklet = new AudioWorkletNode(context, kWorkletName, {
            numberOfInputs: 1,
            numberOfOutputs: 1,
            outputChannelCount: [1],
            processorOptions: { thresholdDbfs: currentThreshold, holdMs: kInputGateHoldMs },
        });
        source.connect(worklet);
        worklet.connect(destination);
        worklet.port.onmessage = event => {
            if (destroyed) return;
            const data = event.data;
            if (!data || !Number.isFinite(data.levelDbfs)) return;
            onSample({ levelDbfs: data.levelDbfs, gateOpen: data.gateOpen, rms: data.outputRms });
        };
    } catch (error) {
        source.disconnect();
        worklet?.disconnect();
        destination.stream.getTracks().forEach(output => output.stop());
        throw error;
    }

    return {
        get processedTrack() { return destination.stream.getAudioTracks()[0]; },
        setThreshold() {
            if (destroyed) return;
            const next = threshold();
            if (currentThreshold === next) return;
            currentThreshold = next;
            worklet.port.postMessage({ thresholdDbfs: next });
        },
        destroy() {
            if (destroyed) return;
            destroyed = true;
            worklet.port.onmessage = null;
            worklet.port.postMessage({ destroy: true });
            source.disconnect();
            worklet.disconnect();
            destination.disconnect();
            destination.stream.getTracks().forEach(output => output.stop());
        },
        resume() {
            if (context.state === "suspended") context.resume().catch(() => console.warn("Could not resume audio processing"));
        },
    };
}
