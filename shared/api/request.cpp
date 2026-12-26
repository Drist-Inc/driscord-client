#include "api/request.hpp"

#include "utils/log.hpp"

namespace driscord::api {

    std::string_view to_string(Method method) {
        switch (method) {
            case Method::Get:
                return "GET";
            case Method::Post:
                return "POST";
            case Method::Put:
                return "PUT";
            case Method::Patch:
                return "PATCH";
            case Method::Delete:
                return "DELETE";
        }
        LOG_ERROR() << "API: unknown method " << static_cast<int>(method);
        return "GET";
    }

} // namespace driscord::api
