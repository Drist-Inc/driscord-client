#pragma once

#include <string>
#include <string_view>

namespace utils {

    [[nodiscard]] std::string percent_decoded(std::string_view text);

    [[nodiscard]] std::string percent_encoded(std::string_view text);

} // namespace utils
