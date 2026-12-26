#include "media/media_config.hpp"

#include <array>
#include <cstdlib>
#include <emscripten/emscripten.h>
#include <new>
#include <rnnoise.h>

namespace {
    using namespace driscord::media;

    struct Processor {
        DenoiseState* state;
        std::array<float, kFramesPer10ms> samples{};
    };
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE int driscord_rnnoise_sample_rate() { return kSampleRateHz; }

EMSCRIPTEN_KEEPALIVE int driscord_rnnoise_frame_size() { return rnnoise_get_frame_size(); }

EMSCRIPTEN_KEEPALIVE int driscord_rnnoise_hold_frames() { return kInputGateHoldFrames; }

EMSCRIPTEN_KEEPALIVE float driscord_rnnoise_default_threshold() { return kSpeechProbability; }

EMSCRIPTEN_KEEPALIVE Processor* driscord_rnnoise_create() {
    if (rnnoise_get_frame_size() != static_cast<int>(kFramesPer10ms))
        return nullptr;
    // Check allocation before initializing the opaque upstream state.
    auto* state = static_cast<DenoiseState*>(std::malloc(static_cast<std::size_t>(rnnoise_get_size())));
    if (!state)
        return nullptr;
    if (rnnoise_init(state, nullptr) != 0) {
        std::free(state);
        return nullptr;
    }
    auto* processor = new (std::nothrow) Processor{state};
    if (!processor)
        std::free(state);
    return processor;
}

EMSCRIPTEN_KEEPALIVE float* driscord_rnnoise_frame(Processor* processor) { return processor->samples.data(); }

EMSCRIPTEN_KEEPALIVE float driscord_rnnoise_process(Processor* processor) {
    auto& samples = processor->samples;
    for (auto& sample : samples) sample *= kInt16FullScale;
    const auto probability = rnnoise_process_frame(processor->state, samples.data(), samples.data());
    for (auto& sample : samples) sample /= kInt16FullScale;
    return probability;
}

EMSCRIPTEN_KEEPALIVE void driscord_rnnoise_destroy(Processor* processor) {
    std::free(processor->state);
    delete processor;
}
}
