#include "api/gen_support.hpp"

namespace driscord::api::detail {
    Document read_document(std::string_view text) {
        return {yyjson_read(text.data(), text.size(), 0), &yyjson_doc_free};
    }

    bool blank(std::string_view text) { return text.find_first_not_of(" \t\r\n") == std::string_view::npos; }

    Failure unreadable(Fault fault, const Reply& reply) {
        return Failure{.fault = fault, .status = reply.status, .detail = {}};
    }

} // namespace driscord::api::detail
