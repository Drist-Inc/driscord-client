const kSilenceDbfs = -100;
const kReportIntervalMs = 50;
const kCloseFadeMs = 3;

class DriscordInputSensitivityProcessor extends AudioWorkletProcessor {
    constructor(options) {
        super();
        // null means the upstream noise suppressor already handles speech detection.
        const threshold = options.processorOptions?.thresholdDbfs;
        this.thresholdDbfs = threshold === null || Number.isFinite(threshold) ? threshold : -50;
        this.holdSamples = Math.max(0, Math.round((options.processorOptions?.holdMs ?? 300) * sampleRate / 1000));
        this.remainingSamples = 0;
        this.reportSamples = 0;
        this.reportSquares = 0;
        this.reportOutputSquares = 0;
        this.fadeSamples = Math.max(1, Math.round(kCloseFadeMs * sampleRate / 1000));
        this.closeFadeRemaining = 0;
        this.destroyed = false;
        this.port.onmessage = event => {
            if (event.data?.destroy) {
                this.destroyed = true;
                this.remainingSamples = 0;
                return;
            }
            if (event.data && Object.hasOwn(event.data, "thresholdDbfs")) {
                const threshold = event.data.thresholdDbfs;
                this.thresholdDbfs = threshold === null || Number.isFinite(threshold) ? threshold : -50;
                this.remainingSamples = 0;
            }
        };
    }

    process(inputs, outputs) {
        const input = inputs[0] || [];
        const output = outputs[0] || [];
        const inputChannel = input[0];
        const outputChannel = output[0];
        if (!outputChannel) return !this.destroyed;

        if (this.destroyed || !inputChannel) {
            output.forEach(channel => channel.fill(0));
            return !this.destroyed;
        }

        let squares = 0;
        for (let i = 0; i < inputChannel.length; i++) squares += inputChannel[i] * inputChannel[i];
        const rms = Math.sqrt(squares / Math.max(1, inputChannel.length));
        const levelDbfs = rms > 0 ? Math.max(kSilenceDbfs, 20 * Math.log10(rms)) : kSilenceDbfs;
        const automatic = this.thresholdDbfs === null;
        const wasOpen = automatic || this.remainingSamples > 0;
        if (automatic) {
            this.remainingSamples = 0;
        } else if (levelDbfs > this.thresholdDbfs) {
            this.remainingSamples = this.holdSamples;
        } else {
            this.remainingSamples = Math.max(0, this.remainingSamples - inputChannel.length);
        }
        const open = automatic || this.remainingSamples > 0;
        if (wasOpen && !open) this.closeFadeRemaining = this.fadeSamples;
        if (open) this.closeFadeRemaining = 0;

        let outputSquares = 0;
        for (let i = 0; i < outputChannel.length; i++) {
            const sourceIndex = Math.min(i, inputChannel.length - 1);
            const inputSample = inputChannel[sourceIndex] || 0;
            let gain = open ? 1 : 0;
            if (!open && this.closeFadeRemaining > 0) {
                gain = this.closeFadeRemaining / this.fadeSamples;
                this.closeFadeRemaining--;
            }
            const result = inputSample * gain;
            outputChannel[i] = result;
            outputSquares += result * result;
        }
        for (let channel = 1; channel < output.length; channel++) output[channel].set(outputChannel);

        this.reportSamples += inputChannel.length;
        this.reportSquares += squares;
        this.reportOutputSquares += outputSquares;
        if (this.reportSamples >= sampleRate * kReportIntervalMs / 1000) {
            const measuredRms = Math.sqrt(this.reportSquares / this.reportSamples);
            const outputRms = Math.sqrt(this.reportOutputSquares / this.reportSamples);
            this.port.postMessage({
                levelDbfs: measuredRms > 0 ? Math.max(kSilenceDbfs, 20 * Math.log10(measuredRms)) : kSilenceDbfs,
                gateOpen: automatic ? null : open,
                outputRms,
            });
            this.reportSamples = 0;
            this.reportSquares = 0;
            this.reportOutputSquares = 0;
        }
        return true;
    }
}

registerProcessor("driscord-input-sensitivity", DriscordInputSensitivityProcessor);
