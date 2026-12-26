#include "media/runtime_internal.hpp"
#include "utils/log.hpp"

#include "rtc_base/logging.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace {
    struct LoggingGuard final {
        webrtc::LoggingConfig previous;
        ~LoggingGuard() { webrtc::ResetLoggingForTesting(std::move(previous)); }
    };

    class ScopedLogFile final {
    public:
        explicit ScopedLogFile(std::string_view tag) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path_ = std::filesystem::temp_directory_path() /
                    ("driscord-webrtc-log-" + std::string(tag) + "-" + std::to_string(stamp) + ".log");
            EXPECT_TRUE(driscord::set_log_file(path_));
        }

        ~ScopedLogFile() {
            std::error_code error;
            std::filesystem::remove(path_, error);
        }

        [[nodiscard]] std::string read_all() const {
            std::ifstream input(path_, std::ios::binary);
            std::ostringstream buffer;
            buffer << input.rdbuf();
            return buffer.str();
        }

        [[nodiscard]] size_t count(std::string_view needle) const {
            const std::string text = read_all();
            size_t hits = 0;
            for (size_t pos = 0; (pos = text.find(needle, pos)) != std::string::npos; pos += needle.size()) {
                ++hits;
            }
            return hits;
        }

    private:
        std::filesystem::path path_;
    };
} // namespace

TEST(WebRtcLogging, ForwardingWarningsLeavesInfoAndStderrOff) {
    LoggingGuard guard{webrtc::ResetLoggingForTesting()};
    ScopedLogFile log("primary");

    driscord::media::WebRtcLogSink sink;

    EXPECT_EQ(webrtc::LogMessage::GetMinLogSeverity(), webrtc::LS_WARNING);
    const auto& config = webrtc::GetLoggingConfig();
    EXPECT_FALSE(config.log_to_stderr());
    EXPECT_EQ(config.debug_severity(), webrtc::LS_NONE);
    EXPECT_EQ(config.sinks().size(), 1u);

    RTC_LOG(LS_INFO) << "driscord-primary-info";
    RTC_LOG(LS_WARNING) << "driscord-primary-warn";
    RTC_LOG(LS_ERROR) << "driscord-primary-err";

    EXPECT_EQ(log.count("driscord-primary-info"), 0u);
    EXPECT_EQ(log.count("[WARN] [webrtc]"), 1u);
    EXPECT_EQ(log.count("driscord-primary-warn"), 1u);
    EXPECT_EQ(log.count("[ERROR] [webrtc]"), 1u);
    EXPECT_EQ(log.count("driscord-primary-err"), 1u);
}

TEST(WebRtcLogging, PriorImplicitInitializationFallsBackToDynamicSink) {
    LoggingGuard guard{webrtc::ResetLoggingForTesting()};
    ScopedLogFile log("fallback");

    // Lock in an earlier default LoggingConfig before WebRtcLogSink runs so that
    // WebRtcLogSink's InitializeLogging() returns false (matching prior implicit init).
    ASSERT_TRUE(webrtc::InitializeLogging(webrtc::LoggingConfig{}));
    ASSERT_TRUE(webrtc::GetLoggingConfig().sinks().empty());
    ASSERT_TRUE(webrtc::GetLoggingConfig().log_to_stderr());

    {
        driscord::media::WebRtcLogSink first;
        std::optional<driscord::media::WebRtcLogSink> second;
        second.emplace();

        // Confirm static logging configuration was not replaced and the dynamic fallback is active.
        EXPECT_TRUE(webrtc::GetLoggingConfig().sinks().empty());
        EXPECT_TRUE(webrtc::GetLoggingConfig().log_to_stderr());

        RTC_LOG(LS_INFO) << "driscord-fallback-info";
        RTC_LOG(LS_WARNING) << "driscord-fallback-overlap-warn";
        RTC_LOG(LS_ERROR) << "driscord-fallback-overlap-err";

        EXPECT_EQ(log.count("driscord-fallback-info"), 0u);
        EXPECT_EQ(log.count("driscord-fallback-overlap-warn"), 1u);
        EXPECT_EQ(log.count("driscord-fallback-overlap-err"), 1u);

        second.reset();
        RTC_LOG(LS_WARNING) << "driscord-fallback-remaining-warn";
        EXPECT_EQ(log.count("driscord-fallback-remaining-warn"), 1u);
    }

    RTC_LOG(LS_WARNING) << "driscord-fallback-after-teardown";
    EXPECT_EQ(log.count("driscord-fallback-after-teardown"), 0u);
}

TEST(WebRtcLogging, OverlappingPrimaryOwnersForwardOnceAndStopAfterLastTeardown) {
    LoggingGuard guard{webrtc::ResetLoggingForTesting()};
    ScopedLogFile log("overlap");

    {
        driscord::media::WebRtcLogSink first;
        std::optional<driscord::media::WebRtcLogSink> second;
        second.emplace();

        RTC_LOG(LS_WARNING) << "driscord-overlap-both";
        EXPECT_EQ(log.count("driscord-overlap-both"), 1u);

        second.reset();
        RTC_LOG(LS_WARNING) << "driscord-overlap-one";
        EXPECT_EQ(log.count("driscord-overlap-one"), 1u);
    }

    RTC_LOG(LS_WARNING) << "driscord-overlap-none";
    EXPECT_EQ(log.count("driscord-overlap-none"), 0u);
}
