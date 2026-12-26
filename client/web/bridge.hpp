#pragma once

#include <emscripten/val.h>
#include <string>
#include <string_view>

namespace driscord::api {
    struct Failure;
}

namespace driscord::web {
    void emit(const char* type, emscripten::val data);
    std::string notice_text(std::string_view action, const api::Failure* failure = nullptr);
} // namespace driscord::web
