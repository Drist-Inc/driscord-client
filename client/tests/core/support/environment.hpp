#pragma once
#include <optional>
#include <string>

namespace test_util {
    class ScopedEnv {
    public:
        ScopedEnv(const char* name, std::optional<std::string> value);
        ~ScopedEnv();
        ScopedEnv(const ScopedEnv&) = delete;
        ScopedEnv& operator=(const ScopedEnv&) = delete;

    private:
        void apply(const std::optional<std::string>& value) const;
        const char* name_;
        std::optional<std::string> saved_;
    };
} // namespace test_util
