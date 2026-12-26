#include "utils/log.hpp"

namespace {
    using driscord::LogLevel;

    const char* level_tag(LogLevel l) {
        switch (l) {
            case LogLevel::Info:
                return "INFO";
            case LogLevel::Warning:
                return "WARN";
            case LogLevel::Error:
                return "ERROR";
            case LogLevel::None:
                return "";
        }
        std::cerr << "log: unknown level " << static_cast<int>(l) << '\n';
        return "";
    }

    LogLevel min_log_level() {
        const char* env = std::getenv("DRISCORD_LOG_LEVEL");
        const std::string_view value = env ? env : "";
        if (value == "warn" || value == "warning")
            return LogLevel::Warning;
        if (value == "error")
            return LogLevel::Error;
        if (value == "none" || value == "silent" || value == "off")
            return LogLevel::None;
        return LogLevel::Info;
    }
} // namespace

namespace driscord {

    namespace detail {

        std::mutex& log_mutex() {
            static std::mutex mutex;
            return mutex;
        }

        std::ofstream& log_file() {
            static std::ofstream file;
            return file;
        }

    } // namespace detail

    bool set_log_file(const std::filesystem::path& path) {
        std::scoped_lock lock(detail::log_mutex());
        auto& file = detail::log_file();
        if (file.is_open()) {
            file.close();
        }
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        file.open(path, std::ios::app | std::ios::binary);
        return file.is_open();
    }

    LogMessage::LogMessage(LogLevel level)
        : level_(level) {}

    LogMessage::~LogMessage() {
        if (level_ < min_log_level()) {
            return;
        }

        const auto now = std::chrono::system_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
        const auto tt = std::chrono::system_clock::to_time_t(now);

        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &tt);
#else
        localtime_r(&tt, &tm);
#endif

        std::ostringstream line;
        line << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '.' << std::setfill('0') << std::setw(3) << ms << " ["
             << level_tag(level_) << "] " << ss_.str() << '\n';
        const std::string text = line.str();

        std::scoped_lock lk(detail::log_mutex());
        auto& out = (level_ == LogLevel::Error) ? std::cerr : std::cout;
        out << text;
        out.flush();
        if (auto& file = detail::log_file(); file.is_open()) {
            file << text;
            file.flush();
        }
    }

} // namespace driscord
