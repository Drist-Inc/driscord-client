#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace stream_defaults {

    inline constexpr std::array kScreenFrameRates{240, 160, 144, 120, 60, 30, 15};
    inline constexpr int kDefaultScreenFps = 60;

    struct ScreenResolution {
        std::string_view label;
        int width;
        int height;
        int max_fps;
    };

    inline constexpr std::array kScreenResolutions{
        ScreenResolution{"4K", 3840, 2160, 120},
        ScreenResolution{"2K", 2560, 1440, 160},
        ScreenResolution{"1080p", 1920, 1080, 240},
        ScreenResolution{"720p", 1280, 720, 240},
        ScreenResolution{"480p", 854, 480, 60},
        ScreenResolution{"360p", 640, 360, 30},
    };

    inline constexpr int kVoiceBitrateBps = 64'000;

    inline constexpr int kMaxCameraBitrateBps = 8'000'000;
    inline constexpr int kStartPublisherBitrateBps = 2'000'000;
    inline constexpr double kVideoBitrateExponent = 0.75;
    inline constexpr int kMaxScreenBitrateBps = 30'000'000;
    inline constexpr int kMaxDualCodecScreenBitrateBps = 32'000'000;
    inline constexpr int kScreenH264Budget4K120Bps = 18'000'000;
    inline constexpr int kScreenBitrateReferenceFps = 120;
    inline constexpr double kScreenH264BitrateMultiplier = 5.0 / 3.0;
    inline constexpr double kScreenBitrateFpsExponent = 0.75;
    inline constexpr int kSystemAudioBitrateBps = 128'000;

    inline constexpr int kCameraMaxWidth = 1280;
    inline constexpr int kCameraMaxHeight = 720;
    inline constexpr int kCameraMaxFps = 30;

} // namespace stream_defaults

namespace driscord::client_config {
    inline constexpr auto kCefGpuRetryInterval = std::chrono::milliseconds(16);
    inline constexpr auto kMemoryLogInterval = std::chrono::seconds(10);
    inline constexpr auto kRequestTimeout = std::chrono::seconds(15);
    inline constexpr auto kSocketRetireTimeout = std::chrono::seconds(2);
    inline constexpr auto kResumeAttemptTimeout = std::chrono::seconds(5);
    inline constexpr std::size_t kMaxSignalBytes = 1024 * 1024;
    inline constexpr int kLiveKitProtocol = 17;
    inline constexpr std::array<std::chrono::milliseconds, 5> kResumeBackoff{std::chrono::milliseconds(0),
                                                                             std::chrono::milliseconds(250),
                                                                             std::chrono::milliseconds(500),
                                                                             std::chrono::milliseconds(1000),
                                                                             std::chrono::milliseconds(2000)};
    inline constexpr std::array<std::chrono::milliseconds, 5> kBackoff{std::chrono::seconds(1),
                                                                       std::chrono::seconds(2),
                                                                       std::chrono::seconds(4),
                                                                       std::chrono::seconds(8),
                                                                       std::chrono::seconds(15)};
    inline constexpr auto kReconnectJitter = std::chrono::milliseconds(500);
    inline constexpr auto kNetworkSettle = std::chrono::milliseconds(2500);
    inline constexpr auto kResumeTimeout = std::chrono::seconds(12);
    inline constexpr auto kResumeNotice = std::chrono::milliseconds{1500};
    inline constexpr auto kTokenTimeout = std::chrono::seconds(30);
    inline constexpr auto kSpeakingInterval = std::chrono::milliseconds(100);
    inline constexpr auto kStatsInterval = std::chrono::seconds(2);
    inline constexpr std::size_t kRttHistory = 60;
    inline constexpr auto kGatewayRestartDelay = std::chrono::milliseconds(250);
    inline constexpr auto kGatewayRenewBefore = std::chrono::seconds(30);
    inline constexpr auto kGatewayTimeout = std::chrono::seconds(30);
    inline constexpr auto kIncomingCallRingTimeout = std::chrono::seconds(12);
    inline constexpr std::size_t kGatewayPokeCache = 128;
    inline constexpr std::size_t kDecodeQueueJobs = 128;
    inline constexpr std::size_t kDecodeQueueBytes = 64 * 1024 * 1024;
    inline constexpr int kPingsPerSilence = 2;
    inline constexpr auto kTokenRenewAhead = std::chrono::seconds(60);
    inline constexpr auto kRoomClockTolerance = std::chrono::seconds(2);
    inline constexpr auto kDetachedPreviewIdleTimeout = std::chrono::seconds(10);
    inline constexpr int kRequestTimeoutMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(kRequestTimeout).count();
    inline constexpr int kAvatarTimeoutMs = 10000;
    inline constexpr std::array<std::chrono::milliseconds, 4> kAvatarRetryBackoff{std::chrono::milliseconds(500),
                                                                                  std::chrono::seconds(1),
                                                                                  std::chrono::seconds(2),
                                                                                  std::chrono::seconds(4)};
    inline constexpr int kSearchPauseMs = 250;
    inline constexpr int kRoomTickMs = 1000;
    inline constexpr int kMeterIntervalMs = 50;
    inline constexpr int kStreamStatsRefreshMs = 500;
    inline constexpr int kNetworkPollMs = 2000;
    inline constexpr std::size_t kNetworkCacheBytes = 64 * 1024 * 1024;
    inline constexpr std::size_t kMetadataSnapshotBytes = 16 * 1024 * 1024;
    inline constexpr std::size_t kAccountMetadataCacheBytes = 64 * 1024 * 1024;
    inline constexpr std::size_t kAccountAvatarCacheBytes = 64 * 1024 * 1024;
    inline constexpr std::size_t kAvatarMemoryBytes = 64 * 1024 * 1024;
    inline constexpr std::size_t kCachedServerDocuments = 32;
    inline constexpr int kAvatarSize = 256;
} // namespace driscord::client_config

namespace driscord::message_config {
    inline constexpr std::int64_t kPage = 50;
    inline constexpr std::size_t kCachedConversations = 32;
    inline constexpr std::size_t kCachedMessages = 200;
    inline constexpr auto kTypingTTL = std::chrono::seconds(6);
    inline constexpr auto kTypingRefresh = std::chrono::seconds(4);
    inline constexpr auto kSendPause = std::chrono::milliseconds(550);
    inline constexpr std::int64_t kFileBytes = 50 * 1024 * 1024;
    inline constexpr std::int64_t kLogReportBytes = 300 * 1024 * 1024;
    inline constexpr std::int64_t kAutoGifBytes = 8 * 1024 * 1024;
    inline constexpr std::int64_t kCacheBytes = 512 * 1024 * 1024;
    inline constexpr int kTransferIdleTimeoutMs = 60000;
    inline constexpr std::int64_t kStreamBlockBytes = 256 * 1024;
} // namespace driscord::message_config

namespace driscord::gif_config {
    inline constexpr int kSearchPage = 24;
    inline constexpr std::size_t kSearchReplyBytes = 2 * 1024 * 1024;
    inline constexpr int kSearchTimeoutMs = 15000;
    inline constexpr std::array<std::string_view, 3> kLinkedHosts{
        "static.klipy.com",
        "static1.klipy.com",
        "static2.klipy.com",
    };
    inline constexpr int kLinkedMaxSide = 4096;
} // namespace driscord::gif_config

namespace driscord::activity_config {
    inline constexpr int kPresentationActions = 4;
    inline constexpr int kPresentationTitleCharacters = 256;
    inline constexpr int kPresentationLabelCharacters = 80;
    inline constexpr int kPresentationIdentityCharacters = 128;
    inline constexpr double kPresentationMaxRate = 16;
    inline constexpr double kPresentationMaxDuration = 365 * 24 * 60 * 60;
    inline constexpr auto kAudioJoinRetryDelay = std::chrono::milliseconds(750);
    inline constexpr unsigned kAudioJoinRetries = 2;
    inline constexpr unsigned kVoiceVerificationRetries = 2;
    inline constexpr int kDiagnosticCharacters = 1024;
    inline constexpr int kDiagnosticInputCharacters = 4096;
    inline constexpr unsigned kBrowserDiagnostics = 20;
    inline constexpr std::size_t kCommandBytes = 16 * 1024;
    inline constexpr std::size_t kFrameBytes = 256 * 1024;
    inline constexpr std::size_t kResourceBytes = 64 * 1024;
    inline constexpr std::size_t kRequestIdBytes = 64;
    inline constexpr std::size_t kPendingCommands = 32;
    inline constexpr std::size_t kJsonDepth = 16;
    inline constexpr std::size_t kJsonNodes = 2048;
    inline constexpr unsigned kCommandsPerSecond = 10;
    inline constexpr auto kCommandTimeout = std::chrono::seconds(10);
    inline constexpr auto kSnapshotTimeout = std::chrono::seconds(15);
    inline constexpr int kSdkVersion = 1;
} // namespace driscord::activity_config
