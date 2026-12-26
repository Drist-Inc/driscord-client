#pragma once

#include "media/audio/denoisers/denoiser.hpp"

namespace driscord::media::denoisers::rnnoise {
    std::expected<std::unique_ptr<Denoiser>, std::string> create();
}
