#include "media/video/codecs/ffmpeg_decoder.hpp"

#if defined(HWVIDEO_HAVE_FFMPEG) && HWVIDEO_HAVE_FFMPEG
#include "media/video/codecs/decoder_recovery.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"
#include "media/video/sinks.hpp"

#include "api/make_ref_counted.h"
#include "api/video/color_space.h"
#include "api/video/encoded_image.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "utils/log.hpp"

#include <optional>
#include <span>
#include <utility>

namespace driscord::media::detail {
    namespace {
        webrtc::VideoCodecType codec_type(VideoCodec codec) {
            return codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264;
        }

        std::optional<VideoColor> to_hwvideo_color(const webrtc::ColorSpace* space) {
            if (!space)
                return std::nullopt;
            const bool full = space->range() == webrtc::ColorSpace::RangeID::kFull;
            switch (space->matrix()) {
                case webrtc::ColorSpace::MatrixID::kSMPTE170M:
                case webrtc::ColorSpace::MatrixID::kBT470BG:
                case webrtc::ColorSpace::MatrixID::kSMPTE240M:
                    return full ? VideoColor::Bt601Full : VideoColor::Bt601Limited;
                case webrtc::ColorSpace::MatrixID::kBT2020_NCL:
                case webrtc::ColorSpace::MatrixID::kBT2020_CL:
                    return full ? VideoColor::Bt2020Full : VideoColor::Bt2020Limited;
                default:
                    return full ? VideoColor::Bt709Full : VideoColor::Bt709Limited;
            }
        }

        webrtc::ColorSpace to_webrtc_color(VideoColor color) {
            using P = webrtc::ColorSpace::PrimaryID;
            using T = webrtc::ColorSpace::TransferID;
            using M = webrtc::ColorSpace::MatrixID;
            using R = webrtc::ColorSpace::RangeID;
            switch (color) {
                case VideoColor::Bt601Limited:
                    return webrtc::ColorSpace(P::kSMPTE170M, T::kSMPTE170M, M::kSMPTE170M, R::kLimited);
                case VideoColor::Bt601Full:
                    return webrtc::ColorSpace(P::kSMPTE170M, T::kSMPTE170M, M::kSMPTE170M, R::kFull);
                case VideoColor::Bt2020Limited:
                    return webrtc::ColorSpace(P::kBT2020, T::kBT709, M::kBT2020_NCL, R::kLimited);
                case VideoColor::Bt2020Full:
                    return webrtc::ColorSpace(P::kBT2020, T::kBT709, M::kBT2020_NCL, R::kFull);
                case VideoColor::Bt709Full:
                    return webrtc::ColorSpace(P::kBT709, T::kBT709, M::kBT709, R::kFull);
                case VideoColor::Bt709Limited:
                    return webrtc::ColorSpace(P::kBT709, T::kBT709, M::kBT709, R::kLimited);
            }
            return webrtc::ColorSpace(P::kBT709, T::kBT709, M::kBT709, R::kLimited);
        }

        class WebRtcFfmpegDecoder final : public webrtc::VideoDecoder {
        public:
            WebRtcFfmpegDecoder(VideoCodec codec, std::unique_ptr<::hwvideo::VideoDecoder> decoder)
                : codec_(codec)
                , decoder_(std::move(decoder)) {}

            ~WebRtcFfmpegDecoder() override { Release(); }

            bool Configure(const Settings& settings) override {
                Release();
                if (settings.codec_type() != codec_type(codec_) && settings.codec_type() != webrtc::kVideoCodecGeneric)
                    return false;
                return decoder_->configure();
            }

            int32_t RegisterDecodeCompleteCallback(webrtc::DecodedImageCallback* callback) override {
                callback_ = callback;
                if (!callback_) {
                    decoder_->set_callback({});
                    return WEBRTC_VIDEO_CODEC_OK;
                }
                decoder_->set_callback([this](const GpuVideoFrameView& view, int32_t decode_ms) {
                    if (!callback_ || !view.frame)
                        return;
                    recovery_.frame_delivered(view.timestamp);
                    auto buffer = webrtc::make_ref_counted<GpuFrameBuffer>(view.frame, view.width, view.height);
                    auto frame = webrtc::VideoFrame::Builder()
                                     .set_video_frame_buffer(buffer)
                                     .set_rtp_timestamp(view.timestamp)
                                     .set_ntp_time_ms(view.timestamp_us / 1000)
                                     .set_color_space(to_webrtc_color(view.color))
                                     .build();
                    callback_->Decoded(frame, decode_ms, std::nullopt);
                });
                return WEBRTC_VIDEO_CODEC_OK;
            }

            int32_t Decode(const webrtc::EncodedImage& image, int64_t) override {
                if (!callback_)
                    return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
                const ::hwvideo::EncodedInput input{
                    .data = image.data() ? std::span<const uint8_t>(image.data(), image.size())
                                         : std::span<const uint8_t>{},
                    .timestamp = image.RtpTimestamp(),
                    .ntp_time_ms = image.ntp_time_ms_,
                    .keyframe = image._frameType == webrtc::VideoFrameType::kVideoFrameKey,
                    .encoded_width = image._encodedWidth,
                    .encoded_height = image._encodedHeight,
                    .color = to_hwvideo_color(image.ColorSpace()),
                };
                switch (recovery_.decode(*decoder_, input)) {
                    case ::hwvideo::DecodeStatus::Ok:
                        return WEBRTC_VIDEO_CODEC_OK;
                    case ::hwvideo::DecodeStatus::NeedKeyframe:
                        return WEBRTC_VIDEO_CODEC_ERROR;
                    case ::hwvideo::DecodeStatus::NoOutput:
                        return WEBRTC_VIDEO_CODEC_NO_OUTPUT;
                    case ::hwvideo::DecodeStatus::InvalidInput:
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                    case ::hwvideo::DecodeStatus::Uninitialized:
                        return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
                    case ::hwvideo::DecodeStatus::FallbackSoftware:
                        return WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE;
                }
                return WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE;
            }

            int32_t Release() override {
                decoder_->release();
                recovery_ = {};
                return WEBRTC_VIDEO_CODEC_OK;
            }

            DecoderInfo GetDecoderInfo() const override {
                DecoderInfo info;
                info.is_hardware_accelerated = true;
                info.implementation_name = ImplementationName();
                return info;
            }

            const char* ImplementationName() const override { return decoder_->name(); }

        private:
            const VideoCodec codec_;
            const std::unique_ptr<::hwvideo::VideoDecoder> decoder_;
            DecoderRecovery recovery_;
            webrtc::DecodedImageCallback* callback_ = nullptr;
        };
    } // namespace

    std::unique_ptr<webrtc::VideoDecoder> create_ffmpeg_decoder(std::shared_ptr<const FfmpegApi> api,
                                                                VideoCodec codec,
                                                                std::unique_ptr<FfmpegFrames> frames) {
        auto decoder = ::hwvideo::create_ffmpeg_decoder(std::move(api), to_hwvideo_codec(codec), std::move(frames));
        if (!decoder)
            return nullptr;
        return std::make_unique<WebRtcFfmpegDecoder>(codec, std::move(decoder));
    }

} // namespace driscord::media::detail
#endif
