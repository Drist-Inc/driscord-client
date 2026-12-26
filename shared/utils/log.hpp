#pragma once

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>

namespace driscord {

    enum class LogLevel
    {
        Info,
        Warning,
        Error,
        None,
    };

    bool set_log_file(const std::filesystem::path& path);

    class LogMessage {
    public:
        explicit LogMessage(LogLevel level);
        ~LogMessage();

        LogMessage(const LogMessage&) = delete;
        LogMessage& operator=(const LogMessage&) = delete;
        LogMessage(LogMessage&&) = default;

        template<typename T>
        LogMessage& operator<<(const T& val) {
            ss_ << val;
            return *this;
        }

    private:
        LogLevel level_;
        std::ostringstream ss_;
    };

} // namespace driscord

#define LOG_INFO() driscord::LogMessage(driscord::LogLevel::Info)
#define LOG_WARNING() driscord::LogMessage(driscord::LogLevel::Warning)
#define LOG_ERROR() driscord::LogMessage(driscord::LogLevel::Error)
