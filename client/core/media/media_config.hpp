#pragma once

#include "config.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace driscord::media {

    enum class VideoCodec;

    inline constexpr size_t kInjectedAudioBufferedFrames = 500;
    inline constexpr int kSampleRateHz = 48'000;
    inline constexpr auto kFrameDuration = std::chrono::milliseconds(10);
    inline constexpr std::size_t kFramesPer10ms = kSampleRateHz / 100;
    inline constexpr std::size_t kSystemAudioChannels = 2;
    inline constexpr auto kStereoRedMinimumPlayoutDelay = std::chrono::milliseconds(80);
    inline constexpr float kMaxGain = 2.0f;
    inline constexpr float kSilenceDbfs = -100.0f;
    inline constexpr float kInt16FullScale = 32768.0f;
    inline constexpr float kDefaultInputSensitivityDbfs = -50.0f;
    inline constexpr std::chrono::milliseconds kMicrophoneTestDelay{400};
    inline constexpr int kInputGateHoldFrames = 30;
    inline constexpr auto kMicrophoneStale = std::chrono::milliseconds(250);
    inline constexpr float kMeterFallDbPerFrame = 0.5f;
    inline constexpr auto kProcessingGap = std::chrono::milliseconds(100);
    inline constexpr float kSpeechProbability = 0.8f;
    inline constexpr size_t kMonitorSlackFrames = 10;
    inline constexpr double kMaxTrackVolume = 10.0;
    inline constexpr auto kCaptureStallAfter = std::chrono::milliseconds(1000);
    inline constexpr auto kCaptureRetryEvery = std::chrono::milliseconds(500);
    inline constexpr auto kCaptureIdleRepeatEvery = std::chrono::milliseconds(100);
    inline constexpr auto kCaptureWindowCheckInterval = std::chrono::milliseconds(100);
    inline constexpr auto kWgcMinUpdateInterval = std::chrono::milliseconds(1);
    inline constexpr auto kScreenTraceInterval = std::chrono::seconds(5);
    inline constexpr auto kThumbnailTimeout = std::chrono::seconds(2);
    inline constexpr auto kScreenStatsStale = std::chrono::seconds(5);
    inline constexpr auto kScreenPlayoutStableMin = std::chrono::milliseconds(15);
    inline constexpr auto kScreenPlayoutStableMax = std::chrono::milliseconds(25);
    inline constexpr auto kScreenPlayoutModerateMin = std::chrono::milliseconds(35);
    inline constexpr auto kScreenPlayoutModerateMax = std::chrono::milliseconds(50);
    inline constexpr auto kScreenPlayoutUnstableMin = std::chrono::milliseconds(60);
    inline constexpr auto kScreenPlayoutUnstableMax = std::chrono::milliseconds(80);
    inline constexpr auto kScreenSlowRepairMax = std::chrono::milliseconds(120);
    inline constexpr auto kScreenFastRepairMin = std::chrono::milliseconds(54);
    inline constexpr auto kScreenFastRepairMaxRtt = std::chrono::milliseconds(15);
    inline constexpr double kScreenFastRepairMaxLossFraction = 0.01;
    inline constexpr unsigned kScreenFastRepairMinIntervals = 10;
    inline constexpr auto kScreenFastRepairStep = std::chrono::milliseconds(4);
    inline constexpr auto kScreenPlayoutRecoveryStep = std::chrono::milliseconds(10);
    inline constexpr double kScreenPlayoutMaxStepFraction = 0.60;
    inline constexpr auto kScreenPlayoutHold = std::chrono::seconds(4);
    inline constexpr auto kScreenPlayoutSampleMin = std::chrono::milliseconds(500);
    inline constexpr auto kScreenPlayoutDeadband = std::chrono::milliseconds(3);
    inline constexpr auto kScreenCadenceTolerance = std::chrono::milliseconds(4);
    inline constexpr double kScreenDecodeBusyFraction = 0.70;
    inline constexpr double kScreenDecodeDropBusyFraction = 0.45;
    inline constexpr auto kScreenDecodeExcessDelay = std::chrono::milliseconds(150);
    inline constexpr auto kScreenDecodeBacklogGrowth = std::chrono::milliseconds(150);
    inline constexpr auto kScreenDecodeSevereExcessDelay = std::chrono::milliseconds(500);
    inline constexpr auto kScreenDecodeSlowFrameTime = std::chrono::milliseconds(35);
    inline constexpr double kScreenLateFrameFraction = 0.05;
    inline constexpr double kScreenModerateLossFraction = 0.001;
    inline constexpr double kScreenUnstableLossFraction = 0.005;
    inline constexpr double kScreenModerateNacksPerSecond = 2.0;
    inline constexpr double kScreenUnstableNacksPerSecond = 8.0;
    inline constexpr auto kScreenModerateJitter = std::chrono::milliseconds(8);
    inline constexpr auto kScreenUnstableJitter = std::chrono::milliseconds(20);
    inline constexpr uint32_t kVideoRtpClockHz = 90'000;
    inline constexpr size_t kScreenStatsHistory = 48;
    inline constexpr int kDefaultScreenFps = stream_defaults::kDefaultScreenFps;
    inline constexpr int kMaxScreenFps = stream_defaults::kScreenFrameRates.front();
    inline constexpr int kMinMonitorSampleRateHz = 8'000;
    inline constexpr size_t kEchoReferenceFrames = 20;
    inline constexpr auto kEchoReferenceStale = std::chrono::milliseconds(200);
    inline constexpr size_t kEchoCaptureDelayFrames = 4;
    inline constexpr double kSmoothCameraFps = 24.0;
    inline constexpr int kLargestCameraSide = 16'384;
    inline constexpr auto kAudioStartRetry = std::chrono::seconds(15);
    inline constexpr auto kAudioStartRetryMax = std::chrono::minutes(4);
    inline constexpr auto kAudioCaptureTimeout = std::chrono::seconds(3);
    inline constexpr int64_t kAudioCaptureMinRateHz = 4'000;
    inline constexpr auto kNotificationPlayoutTail = std::chrono::milliseconds(100);
    inline constexpr auto kPulseConnectTimeout = std::chrono::seconds(5);
    inline constexpr auto kPublicationFrameRetry = std::chrono::milliseconds(100);
    inline constexpr float kRemoteVoiceDbfs = -60.0f;
    inline constexpr double kSilentSourceDbfs = -127.0;
    inline constexpr auto kRemoteVoiceHold = std::chrono::milliseconds(250);
    inline constexpr unsigned kHandoffAudioBlocks = 3;
    inline constexpr auto kHandoffAudioFresh = 10 * kFrameDuration;
    inline constexpr auto kHandoffVideoFresh = 3 * kCaptureIdleRepeatEvery;
    inline constexpr auto kHandoffQuietWait = std::chrono::milliseconds(350);
    inline constexpr auto kHandoffPublishOverlap = std::chrono::milliseconds(500);
    inline constexpr auto kHandoffMissingTrackWait = std::chrono::seconds(1);
    inline constexpr auto kHardwareInitDeadline = std::chrono::seconds(3);
    inline constexpr auto kHardwareRetryInterval = std::chrono::seconds(30);
    inline constexpr auto kHardwareFrameDeadline = std::chrono::seconds(1);
    inline constexpr auto kCodecProbeTimeout = std::chrono::seconds(5);
    inline constexpr auto kCodecProbeNegativeTtl = std::chrono::minutes(10);
    inline constexpr size_t kCodecProbeMaxOutputBytes = 256 * 1024;
    inline constexpr size_t kCodecProbeMaxCacheEntries = 16;
    inline constexpr uint32_t kEncoderRateBitrateHysteresisPercent = 5;
    inline constexpr double kEncoderRateFpsHysteresis = 2.0;
    inline constexpr auto kWgcGpuRetryInterval = std::chrono::seconds(2);
    inline constexpr auto kWgcGpuRetryMaxInterval = std::chrono::seconds(16);
    inline constexpr auto kWgcGpuFirstFrameTimeout = std::chrono::seconds(2);
    inline constexpr int kWgcGpuRetryMaxAttempts = 10;
    inline constexpr int kScreenGpuThreadPriority = 7;
    inline constexpr size_t kCaptureTextureSlots = 9;
    inline constexpr int kVideoToolboxFramesInFlight = 3;
    inline constexpr double kVideoToolboxDataRateLimitFactor = 1.5;
    inline constexpr size_t kScreenCaptureKitQueueDepth = 8;
    inline constexpr auto kDisplayModeCheckInterval = std::chrono::seconds(1);
    inline constexpr size_t kEncoderTextureRing = 4;
    inline constexpr size_t kEncoderConversionViews = 3;
    inline constexpr size_t kLocalPreviewStagingSlots = 3;
    inline constexpr size_t kDecodedTextureRing = 16;
    inline constexpr size_t kGpuReadTextures = 32;
    inline constexpr int kH264DecodeSurfaceMargin = 4;
    inline constexpr int kLocalPreviewMaxWidth = 1280;
    inline constexpr int kLocalPreviewMaxHeight = 720;
    inline constexpr int kLocalPreviewFollowsStream = 0;
    inline constexpr int kDefaultLocalPreviewFps = 30;
    inline constexpr bool is_supported_local_preview_fps(int fps) {
        if (fps == kLocalPreviewFollowsStream)
            return true;
        for (const int stream_fps : stream_defaults::kScreenFrameRates) {
            if (fps == stream_fps)
                return true;
        }
        return false;
    }
    inline constexpr int kRemotePreviewMaxWidth = 960;
    inline constexpr int kRemotePreviewMaxHeight = 540;
    inline constexpr int kRemotePreviewMaxFps = 15;
    inline constexpr int kRemotePreviewMaxBitrateBps = 700'000;
    inline constexpr int kActivityVideoMaxSide = 3840;
    inline constexpr int kActivityVideoMaxPixels = 1920 * 1080;
    inline constexpr int kActivityVideoMaxFps = 60;
    inline constexpr int kActivityVideoDefaultWidth = 960;
    inline constexpr int kActivityVideoDefaultHeight = 540;
    inline constexpr int kActivityVideoDefaultFps = 30;
    inline constexpr auto kRemotePreviewJitterTolerance = std::chrono::milliseconds(2);
    inline constexpr int kRemotePreviewJpegQuality = 90;
    inline constexpr size_t kRemotePreviewJpegMaxBytes = 512 * 1024;
    inline constexpr size_t kRemotePreviewActivityMaxIdBytes = 64;
    inline constexpr size_t kRemotePreviewChunkBytes = 12 * 1024;
    inline constexpr auto kRemotePreviewAssemblyTimeout = std::chrono::milliseconds(500);

    namespace livekit_config {

        inline constexpr unsigned kVoicePriority = 1;
        inline constexpr unsigned kStreamAudioPriority = 2;
        inline constexpr unsigned kPinnedScreenPriority = 3;
        inline constexpr unsigned kSpeakerPriority = 4;
        inline constexpr unsigned kCameraPriority = 5;

        inline constexpr auto kStatsInterval = std::chrono::seconds(10);
        inline constexpr auto kPublishTimeout = std::chrono::seconds(15);
        inline constexpr int kStaticBitrateHeadroomDivisor = 10;
        inline constexpr double kDualScreenLossHigh = 0.02;
        inline constexpr double kDualScreenLossSevere = 0.05;
        inline constexpr double kDualScreenLossLow = 0.01;
        inline constexpr auto kDualScreenRecovery = std::chrono::seconds(10);
        inline constexpr double kVoiceLossHigh = 0.05;
        inline constexpr double kVoiceLossLow = 0.01;
        inline constexpr auto kVoiceSendDelayHigh = std::chrono::milliseconds(60);
        inline constexpr auto kVoiceSendDelayLow = std::chrono::milliseconds(20);
        inline constexpr auto kVoiceRecovery = std::chrono::seconds(6);
        inline constexpr auto kScreenRecoveryStart = std::chrono::seconds(4);
        inline constexpr auto kScreenRecoveryStep = std::chrono::seconds(2);
        inline constexpr auto kScreenRecoveryConfirm = std::chrono::seconds(6);
        inline constexpr int kScreenRecoveryMaxStepBps = 3'000'000;
        inline constexpr double kScreenRecoveryGrowth = 0.25;
        inline constexpr double kScreenRecoveryEstimateDrop = 0.15;
        inline constexpr double kScreenRecoveryPayloadShare = 0.85;
        inline constexpr auto kScreenRecoveryQueueLimit = std::chrono::milliseconds(40);
        inline constexpr auto kNegotiationTimeout = std::chrono::seconds(15);
        inline constexpr auto kPreviewRenewInterval = std::chrono::seconds(1);
        inline constexpr auto kPreviewLease = std::chrono::seconds(3);
        inline constexpr size_t kDataPacketMaxBytes = 16 * 1024;
        inline constexpr size_t kMaxPendingCandidates = 256;
    } // namespace livekit_config

    inline constexpr int kMinVoiceBitrateKbps = 8;
    inline constexpr int kMaxVoiceBitrateKbps = 384;
    inline constexpr int kMinStreamAudioBitrateKbps = 32;
    inline constexpr int kMaxStreamAudioBitrateKbps = 384;
    inline constexpr int kMinStreamBitrateKbps = 500;
    inline constexpr int kMaxStreamBitrateKbps = stream_defaults::kMaxScreenBitrateBps / 1000;

    int max_video_bitrate_bps(int width, int height);
    int max_screen_bitrate_bps(int width, int height, int max_fps, VideoCodec codec);
} // namespace driscord::media
