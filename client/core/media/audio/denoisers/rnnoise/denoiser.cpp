#include "media/audio/denoisers/rnnoise/denoiser.hpp"

#include <bit>
#include <cstdint>
#include <limits>
#include <rnnoise.h>
#include <utility>

namespace driscord::media::denoisers::rnnoise {
    namespace {
        static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == sizeof(uint32_t));

        bool all_finite(std::span<const float> samples) noexcept {
            constexpr uint32_t kExponentMask = 0x7f800000u;
            uint32_t non_finite = 0;
            for (const float sample : samples) {
                non_finite |= static_cast<uint32_t>((std::bit_cast<uint32_t>(sample) & kExponentMask) == kExponentMask);
            }
            return non_finite == 0;
        }

        struct StateDeleter {
            void operator()(DenoiseState* state) const { rnnoise_destroy(state); }
        };
        using State = std::unique_ptr<DenoiseState, StateDeleter>;

        class Processor final : public Denoiser {
        public:
            explicit Processor(State state)
                : state_(std::move(state)) {}

            std::expected<std::optional<float>, std::string> process(std::span<float> samples) override {
                if (samples.size() != kFrame)
                    return std::unexpected("RNNoise needs one 480-sample frame");
                if (!all_finite(samples))
                    return std::unexpected("Non-finite microphone input");
                return rnnoise_process_frame(state_.get(), samples.data(), samples.data());
            }

            void reset() noexcept override { rnnoise_init(state_.get(), nullptr); }

        private:
            State state_;
        };
    } // namespace

    std::expected<std::unique_ptr<Denoiser>, std::string> create() {
        State state(rnnoise_create(nullptr));
        if (!state)
            return std::unexpected("RNNoise initialization failed");
        return std::make_unique<Processor>(std::move(state));
    }
} // namespace driscord::media::denoisers::rnnoise
