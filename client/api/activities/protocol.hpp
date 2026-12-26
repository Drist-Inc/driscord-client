#pragma once

#include "api/gen_support.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace driscord::activities {

    enum class RequestKind
    {
        GetContext,
        ReadState,
        ReadSettings,
        WriteSettings,
        SendCommand,
        OpenAuthorization,
        RuntimeRequest,
        PublishPresentation,
        RequestPictureInPicture,
        PublishAudio,
        PublishVideo,
        RequestAudio,
    };

    struct AppRequest {
        RequestKind kind;
        std::string request_id;
        std::optional<rfl::Generic> payload;
    };

    [[nodiscard]] bool valid_request_id(std::string_view value);
    [[nodiscard]] bool bounded_object(std::string_view text, std::size_t max_bytes);
    [[nodiscard]] std::expected<AppRequest, std::string> app_request(std::string_view text);

} // namespace driscord::activities
