#include "environment.hpp"
#include <cstdlib>

namespace test_util {
    ScopedEnv::ScopedEnv(const char* name, std::optional<std::string> value)
        : name_(name) {
        if (const auto* before = std::getenv(name))
            saved_ = before;
        apply(value);
    }
    ScopedEnv::~ScopedEnv() { apply(saved_); }
    void ScopedEnv::apply(const std::optional<std::string>& value) const {
#ifdef _WIN32
        _putenv_s(name_, value ? value->c_str() : "");
#else
        if (value)
            ::setenv(name_, value->c_str(), 1);
        else
            ::unsetenv(name_);
#endif
    }
} // namespace test_util
