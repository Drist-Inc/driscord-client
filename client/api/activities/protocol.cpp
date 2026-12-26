#include "api/activities/protocol.hpp"

#include "config.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

namespace driscord::activities {

    namespace {
        struct Envelope {
            std::string source;
            std::string type;
            std::string requestId;
            std::optional<rfl::Generic> payload;
        };

        bool bounded_value(yyjson_val* value, std::size_t depth, std::size_t& nodes) {
            if (!value || depth > activity_config::kJsonDepth || ++nodes > activity_config::kJsonNodes)
                return false;
            if (yyjson_is_obj(value)) {
                std::size_t index, count;
                yyjson_val* key;
                yyjson_val* child;
                yyjson_obj_foreach(value, index, count, key, child) {
                    if (!bounded_value(child, depth + 1, nodes))
                        return false;
                }
            } else if (yyjson_is_arr(value)) {
                std::size_t index, count;
                yyjson_val* child;
                yyjson_arr_foreach(value, index, count, child) {
                    if (!bounded_value(child, depth + 1, nodes))
                        return false;
                }
            }
            return true;
        }
    } // namespace

    bool valid_request_id(std::string_view value) {
        return !value.empty() && value.size() <= activity_config::kRequestIdBytes &&
               std::ranges::all_of(value, [](unsigned char c) { return c >= 0x21 && c <= 0x7e; });
    }

    bool bounded_object(std::string_view text, std::size_t max_bytes) {
        if (text.empty() || text.size() > max_bytes)
            return false;
        const auto document = api::detail::read_document(text);
        if (!document)
            return false;
        auto* root = yyjson_doc_get_root(document.get());
        std::size_t nodes = 0;
        return yyjson_is_obj(root) && bounded_value(root, 0, nodes);
    }

    std::expected<AppRequest, std::string> app_request(std::string_view text) {
        if (!bounded_object(text, activity_config::kCommandBytes))
            return std::unexpected("invalid_message");
        auto envelope = api::parse<Envelope>(text);
        if (!envelope || envelope->source != "driscord-activity-app" || !valid_request_id(envelope->requestId))
            return std::unexpected("invalid_message");
        if (envelope->type == "getContext")
            return AppRequest{RequestKind::GetContext, std::move(envelope->requestId), std::nullopt};
        if (envelope->type == "readState")
            return AppRequest{RequestKind::ReadState, std::move(envelope->requestId), std::nullopt};
        if (envelope->type == "readSettings")
            return AppRequest{RequestKind::ReadSettings, std::move(envelope->requestId), std::nullopt};
        if (envelope->type == "requestPictureInPicture") {
            if (envelope->payload)
                return std::unexpected("invalid_message");
            return AppRequest{RequestKind::RequestPictureInPicture, std::move(envelope->requestId), std::nullopt};
        }
        if (envelope->type == "requestAudio")
            return AppRequest{RequestKind::RequestAudio, std::move(envelope->requestId), std::nullopt};
        if ((envelope->type != "sendCommand" && envelope->type != "openAuthorization" &&
             envelope->type != "writeSettings" && envelope->type != "runtimeRequest" &&
             envelope->type != "publishPresentation" && envelope->type != "publishAudio" &&
             envelope->type != "publishVideo") ||
            !envelope->payload || !bounded_object(api::write(*envelope->payload), activity_config::kCommandBytes))
            return std::unexpected("invalid_message");
        if (envelope->type == "publishAudio")
            return AppRequest{RequestKind::PublishAudio, std::move(envelope->requestId), std::move(envelope->payload)};
        if (envelope->type == "publishVideo")
            return AppRequest{RequestKind::PublishVideo, std::move(envelope->requestId), std::move(envelope->payload)};
        if (envelope->type == "publishPresentation")
            return AppRequest{RequestKind::PublishPresentation,
                              std::move(envelope->requestId),
                              std::move(envelope->payload)};
        if (envelope->type == "writeSettings")
            return AppRequest{RequestKind::WriteSettings, std::move(envelope->requestId), std::move(envelope->payload)};
        if (envelope->type == "openAuthorization")
            return AppRequest{RequestKind::OpenAuthorization,
                              std::move(envelope->requestId),
                              std::move(envelope->payload)};
        if (envelope->type == "runtimeRequest")
            return AppRequest{RequestKind::RuntimeRequest,
                              std::move(envelope->requestId),
                              std::move(envelope->payload)};
        return AppRequest{RequestKind::SendCommand, std::move(envelope->requestId), std::move(envelope->payload)};
    }

} // namespace driscord::activities
