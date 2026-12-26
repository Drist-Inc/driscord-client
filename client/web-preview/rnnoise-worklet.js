class DriscordRnnoise extends AudioWorkletProcessor {
    constructor({ processorOptions }) {
        super();
        const { module, threshold } = processorOptions;
        this.dsp = new WebAssembly.Instance(module).exports;
        this.dsp._initialize();
        if (sampleRate !== this.dsp.driscord_rnnoise_sample_rate())
            throw new Error("RNNoise requires a 48 kHz audio context");
        this.state = this.dsp.driscord_rnnoise_create();
        if (!this.state) throw new Error("RNNoise initialization failed");
        const frames = this.dsp.driscord_rnnoise_frame_size();
        this.frame = new Float32Array(this.dsp.memory.buffer, this.dsp.driscord_rnnoise_frame(this.state), frames);
        this.output = new Float32Array(frames);
        this.holdFrames = this.dsp.driscord_rnnoise_hold_frames();
        this.threshold = threshold ?? this.dsp.driscord_rnnoise_default_threshold();
        this.offset = 0;
        this.remainingHold = 0;
        this.gateGain = 0;
        this.port.onmessage = ({ data }) => {
            if (data === "dispose") {
                this.dsp.driscord_rnnoise_destroy(this.state);
                this.state = 0;
                this.port.close();
            } else {
                this.threshold = data;
            }
        };
        this.port.postMessage("ready");
    }

    process(inputs, outputs) {
        if (!this.state) return false;
        const input = inputs[0][0];
        const output = outputs[0][0];
        for (let i = 0; i < output.length; ++i) {
            output[i] = this.output[this.offset];
            this.frame[this.offset++] = input?.[i] ?? 0;
            if (this.offset === this.frame.length) {
                this.processFrame();
                this.offset = 0;
            }
        }
        return true;
    }

    processFrame() {
        const probability = this.dsp.driscord_rnnoise_process(this.state);
        if (probability >= this.threshold) this.remainingHold = this.holdFrames;
        else if (this.remainingHold > 0) --this.remainingHold;
        const gain = this.remainingHold > 0 ? 1 : 0;
        const step = (gain - this.gateGain) / this.frame.length;
        for (let i = 0; i < this.frame.length; ++i)
            this.output[i] = this.frame[i] * (this.gateGain + step * (i + 1));
        this.gateGain = gain;
    }
}

registerProcessor("driscord-rnnoise", DriscordRnnoise);
