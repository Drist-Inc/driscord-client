#pragma once

#include "api/gen/schemas.hpp"
#include "api/retry.hpp"

#include <type_traits>

namespace driscord::api {

    template<class Op>
    [[nodiscard]] Reply success(const typename Op::Reply& value) {
        if constexpr (std::is_same_v<typename Op::Reply, NoContent>)
            return {
                .status = value.status.value_or(Op::kSuccessStatus),
                .body = {},
                .retry_after = value.retry_after,
            };
        else if constexpr (std::is_same_v<typename Op::Reply, Binary>)
            return {.status = Op::kSuccessStatus, .body = value.bytes};
        else
            return {.status = Op::kSuccessStatus, .body = write(value)};
    }

} // namespace driscord::api
