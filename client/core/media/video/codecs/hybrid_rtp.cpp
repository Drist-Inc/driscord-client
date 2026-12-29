#include "hybrid_rtp.hpp"
#include "media/video/sinks.hpp"

#include <hwvideo/tilecodec.h>

#include "libyuv/convert.h"
#include "libyuv/convert_argb.h"
#include "libyuv/convert_from_argb.h"
#include "libyuv/scale_argb.h"
#include <algorithm>
#include <api/make_ref_counted.h>
#include <api/video/i420_buffer.h>
#include <api/video/nv12_buffer.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <modules/video_coding/include/video_codec_interface.h>
#include <modules/video_coding/include/video_error_codes.h>
#include <modules/video_coding/svc/scalable_video_controller_no_layering.h>
#include <mutex>
#include <optional>
#include <thread>

namespace rdp {
    namespace {

        using namespace webrtc;

        /* HTC2 unified RTP access unit header (36 bytes, little-endian, fixed layout) */
        static constexpr uint32_t kHtcMagic = 0x32435448u; /* "HTC2" */
        static constexpr uint8_t kHtcVersion = 1u;
        static constexpr size_t kHtcHeaderSize = 36u;
        static constexpr uint8_t kHtcFlagReset = 1u << 0;
        static constexpr uint8_t kHtcFlagBase = 1u << 1;
        static constexpr uint8_t kHtcFlagBaseKey = 1u << 2;
        static constexpr uint8_t kHtcValidFlags = kHtcFlagReset | kHtcFlagBase | kHtcFlagBaseKey;
        static constexpr uint8_t kHtcBaseNone = 0u;
        static constexpr uint8_t kHtcBaseH264 = 1u;

        /* Hard cap well below WebRTC PacketBuffer 2048-packet (~2.25 MiB) ceiling */
        static constexpr uint32_t kMaxRtpAccessUnitBytes = 900u * 1024u;
        static constexpr uint32_t kMinRtpAccessUnitBytes = 4u * 1024u;
        static constexpr size_t kMaxPendingFrames = 4u;
        /* Zero-filled tail padding matching FFmpeg AV_INPUT_BUFFER_PADDING_SIZE (64 bytes). */
        static constexpr size_t kBitstreamInputPaddingBytes = 64u;

        inline void put_u16(uint8_t* p, uint16_t v) {
            p[0] = (uint8_t) (v & 0xFFu);
            p[1] = (uint8_t) ((v >> 8) & 0xFFu);
        }
        inline uint16_t get_u16(const uint8_t* p) { return (uint16_t) p[0] | ((uint16_t) p[1] << 8); }
        inline void put_u32(uint8_t* p, uint32_t v) {
            p[0] = (uint8_t) (v & 0xFFu);
            p[1] = (uint8_t) ((v >> 8) & 0xFFu);
            p[2] = (uint8_t) ((v >> 16) & 0xFFu);
            p[3] = (uint8_t) ((v >> 24) & 0xFFu);
        }
        inline uint32_t get_u32(const uint8_t* p) {
            return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
        }

        const libyuv::YuvConstants* yuvConstantsForColorSpace(const std::optional<ColorSpace>& space) {
            const bool full = space && space->range() == ColorSpace::RangeID::kFull;
            const auto matrix = space ? space->matrix() : ColorSpace::MatrixID::kBT709;
            switch (matrix) {
                case ColorSpace::MatrixID::kSMPTE170M:
                case ColorSpace::MatrixID::kBT470BG:
                case ColorSpace::MatrixID::kSMPTE240M:
                    return full ? &libyuv::kYuvJPEGConstants : &libyuv::kYuvI601Constants;
                case ColorSpace::MatrixID::kBT2020_NCL:
                case ColorSpace::MatrixID::kBT2020_CL:
                    return full ? &libyuv::kYuvV2020Constants : &libyuv::kYuv2020Constants;
                case ColorSpace::MatrixID::kRGB:
                case ColorSpace::MatrixID::kBT709:
                case ColorSpace::MatrixID::kFCC:
                case ColorSpace::MatrixID::kYCOCG:
                case ColorSpace::MatrixID::kSMPTE2085:
                case ColorSpace::MatrixID::kCDNCLS:
                case ColorSpace::MatrixID::kCDCLS:
                case ColorSpace::MatrixID::kBT2100_ICTCP:
                case ColorSpace::MatrixID::kUnspecified:
                    return full ? &libyuv::kYuvF709Constants : &libyuv::kYuvH709Constants;
            }
            return full ? &libyuv::kYuvF709Constants : &libyuv::kYuvH709Constants;
        }

        class BgraBuffer : public VideoFrameBuffer {
        public:
            std::shared_ptr<const std::vector<uint8_t>> pixels;
            uint32_t w = 0, h = 0, stride = 0;
            std::once_flag i420_once;
            scoped_refptr<I420BufferInterface> cached_i420;

            BgraBuffer(std::shared_ptr<const std::vector<uint8_t>> p, uint32_t width, uint32_t height, uint32_t st)
                : pixels(std::move(p))
                , w(width)
                , h(height)
                , stride(st) {}

            Type type() const override { return Type::kNative; }
            std::string storage_representation() const override { return "screen-bgra"; }
            int width() const override { return static_cast<int>(w); }
            int height() const override { return static_cast<int>(h); }

            scoped_refptr<VideoFrameBuffer> CropAndScale(int offset_x,
                                                         int offset_y,
                                                         int crop_width,
                                                         int crop_height,
                                                         int scaled_width,
                                                         int scaled_height) override {
                if (offset_x < 0 || offset_y < 0 || crop_width <= 0 || crop_height <= 0 || scaled_width <= 0 ||
                    scaled_height <= 0 || static_cast<uint32_t>(offset_x + crop_width) > w ||
                    static_cast<uint32_t>(offset_y + crop_height) > h) {
                    return nullptr;
                }
                if (offset_x == 0 && offset_y == 0 && static_cast<uint32_t>(crop_width) == w &&
                    static_cast<uint32_t>(crop_height) == h && static_cast<uint32_t>(scaled_width) == w &&
                    static_cast<uint32_t>(scaled_height) == h) {
                    return scoped_refptr<VideoFrameBuffer>(this);
                }
                const uint32_t dst_stride = static_cast<uint32_t>(scaled_width) * 4u;
                auto dst = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(dst_stride) * scaled_height);
                const uint8_t* src =
                    pixels->data() + static_cast<size_t>(offset_y) * stride + static_cast<size_t>(offset_x) * 4u;
                if (libyuv::ARGBScale(src,
                                      static_cast<int>(stride),
                                      crop_width,
                                      crop_height,
                                      dst->data(),
                                      static_cast<int>(dst_stride),
                                      scaled_width,
                                      scaled_height,
                                      libyuv::kFilterBox) != 0) {
                    return nullptr;
                }
                return makeBgraFrameBuffer(std::move(dst),
                                           static_cast<uint32_t>(scaled_width),
                                           static_cast<uint32_t>(scaled_height),
                                           dst_stride);
            }

            scoped_refptr<I420BufferInterface> ToI420() override {
                std::call_once(i420_once, [this] {
                    auto out = I420Buffer::Create(static_cast<int>(w), static_cast<int>(h));
                    if (out && libyuv::ARGBToI420Matrix(pixels->data(),
                                                        static_cast<int>(stride),
                                                        out->MutableDataY(),
                                                        out->StrideY(),
                                                        out->MutableDataU(),
                                                        out->StrideU(),
                                                        out->MutableDataV(),
                                                        out->StrideV(),
                                                        &libyuv::kArgbH709Constants,
                                                        static_cast<int>(w),
                                                        static_cast<int>(h)) == 0) {
                        cached_i420 = std::move(out);
                    }
                });
                return cached_i420;
            }
        };

        class AuBuffer : public EncodedImageBufferInterface {
            std::vector<uint8_t> bytes;
            size_t payload_size = 0;

        public:
            explicit AuBuffer(std::vector<uint8_t>&& b)
                : bytes(std::move(b))
                , payload_size(bytes.size()) {}
            AuBuffer(std::vector<uint8_t>&& b, size_t payload_bytes)
                : bytes(std::move(b))
                , payload_size(payload_bytes) {}
            const uint8_t* data() const override { return bytes.data(); }
            size_t size() const override { return payload_size; }
        };

        class HybridRtpEncoder final
            : public VideoEncoder
            , private EncodedImageCallback {
            struct PendingFrame {
                uint64_t generation = 0;
                uint32_t rtp_timestamp = 0;
                uint32_t w = 0;
                uint32_t h = 0;
                bool is_reset = false;
                bool needs_base = false;
                bool base_ready = false;
                bool base_key = false;
                bool include_tiles = false;
                bool deferred_submit_pending = false;
                uint32_t max_au_budget = 0;
                std::shared_ptr<const std::vector<uint8_t>> bgra_pixels;
                uint32_t bgra_stride = 0;
                std::vector<uint8_t> base_data;
                std::vector<uint8_t> pre_encoded_tiles;
                uint32_t pre_encoded_records = 0;
            };

            struct OutgoingAu {
                EncodedImage image;
                CodecSpecificInfo info;
                uint64_t generation = 0;
            };

            std::unique_ptr<VideoEncoder> base_enc;
            /* Strictly acyclic lock graph:
       - Callbacks (OnEncodedImage / OnFrameDropped) ONLY acquire state_mtx (NEVER base_enc_mtx!).
       - InitEncode / Encode / SetRates / Release / deferred_worker acquire base_enc_mtx -> state_mtx.
       - Sink callbacks (sink->OnEncodedImage / sink->OnFrameDropped) are ALWAYS invoked after
         releasing state_mtx so reentrant SetRates / RegisterEncodeCompleteCallback cannot deadlock. */
            std::mutex base_enc_mtx;
            std::mutex state_mtx;
            std::condition_variable delivery_cv;
            std::condition_variable deferred_cv;
            std::thread deferred_worker;
            bool worker_stop = false;
            bool deferred_needed = false;
            EncodedImageCallback* sink = nullptr;
            uint64_t sink_generation = 0;
            std::thread::id delivering_thread{};
            std::optional<RateControlParameters> pending_rates;
            std::function<void(uint32_t)> on_rates_queued_hook;
            ScalableVideoControllerNoLayering layers;

            tc_encoder_t* tc_enc = nullptr;
            uint32_t tc_w = 0, tc_h = 0;
            uint32_t last_w = 0, last_h = 0;
            bool last_was_bgra = false;
            bool have_encoded_any = false;
            bool force_reset_next = true;
            uint32_t epoch = 0;
            uint32_t frame_id = 0;
            uint64_t queue_generation = 0;
            uint32_t frame_budget = 256u * 1024u;
            uint32_t ema_base_bytes = 0;
            double nominal_fps = 30.0;
            bool base_initialized = false;
            bool base_needs_idr = true;
            bool releasing = false;
            std::atomic<bool> base_hw_accelerated{false};
            std::vector<uint8_t> tc_scratch;
            std::deque<PendingFrame> pending_frames;

            void waitDeliveryIdleLocked(std::unique_lock<std::mutex>& lock) {
                if (delivering_thread != std::this_thread::get_id())
                    delivery_cv.wait(lock, [this] { return delivering_thread == std::thread::id{}; });
            }

            struct DeliveryGuard {
                HybridRtpEncoder& owner;
                std::thread::id previous;
                bool active = false;
                DeliveryGuard(HybridRtpEncoder& self, std::unique_lock<std::mutex>& lock)
                    : owner(self) {
                    owner.waitDeliveryIdleLocked(lock);
                    previous = std::exchange(owner.delivering_thread, std::this_thread::get_id());
                    active = true;
                }
                void release() {
                    if (!active)
                        return;
                    active = false;
                    std::lock_guard lock(owner.state_mtx);
                    owner.delivering_thread = previous;
                    owner.delivery_cv.notify_all();
                }
                ~DeliveryGuard() { release(); }
            };

            /* P1: Cleanly flush stale queued frames, collect timestamps to drop outside state_mtx, and advance generation */
            void collectFlushPendingFramesLocked(std::vector<uint32_t>& dropped_out) {
                ++queue_generation;
                while (!pending_frames.empty()) {
                    dropped_out.push_back(pending_frames.front().rtp_timestamp);
                    pending_frames.pop_front();
                }
                if (tc_enc)
                    tc_encoder_reset(tc_enc);
            }

            bool sinkStillValid(uint64_t expected_sink_gen) {
                std::lock_guard lock(state_mtx);
                return !releasing && sink_generation == expected_sink_gen && sink != nullptr;
            }

            RateControlParameters updateRatesLocked(const RateControlParameters& rates) {
                RateControlParameters base_rates = rates;
                const double fps = std::max(1.0, rates.framerate_fps > 0.0 ? rates.framerate_fps : nominal_fps);
                const uint64_t bps = rates.bitrate.get_sum_bps();
                frame_budget = static_cast<uint32_t>(std::clamp<uint64_t>(bps / static_cast<uint64_t>(8.0 * fps),
                                                                          kMinRtpAccessUnitBytes,
                                                                          kMaxRtpAccessUnitBytes));
                if (tc_enc)
                    tc_encoder_set_max_frame_bytes(tc_enc, computeDeltaTileBudgetLocked());
                /* Reserve headroom for tile section when operating on BGRA desktop frames */
                if (last_was_bgra) {
                    const uint32_t h264_bps = std::max<uint32_t>(100'000u, static_cast<uint32_t>(bps * 6u / 10u));
                    base_rates.bitrate.SetBitrate(0, 0, h264_bps);
                }
                return base_rates;
            }

            // Must be called under base_enc_mtx and NEVER from a delivery callback thread.
            void flushPendingRatesUnderBaseLock() {
                for (;;) {
                    std::optional<RateControlParameters> next_base_rates;
                    {
                        std::lock_guard lock(state_mtx);
                        if (releasing || !base_initialized || !pending_rates)
                            return;
                        next_base_rates = updateRatesLocked(*pending_rates);
                        pending_rates.reset();
                    }
                    if (base_enc && next_base_rates)
                        base_enc->SetRates(*next_base_rates);
                }
            }

            void flushPendingRatesIfNeeded() {
                bool needed = false;
                {
                    std::lock_guard lock(state_mtx);
                    needed = !releasing && base_initialized && pending_rates.has_value() &&
                             delivering_thread != std::this_thread::get_id();
                }
                if (!needed)
                    return;
                std::lock_guard base_lock(base_enc_mtx);
                flushPendingRatesUnderBaseLock();
            }

            // Must be called with DeliveryGuard active on this thread and state_mtx UNLOCKED.
            void deliverCallbacks(EncodedImageCallback* cb,
                                  uint64_t expected_sink_gen,
                                  std::vector<OutgoingAu>& outgoing,
                                  std::vector<uint32_t>& dropped) {
                const auto invalidate_discarded = [&](uint64_t au_generation) {
                    std::lock_guard lock(state_mtx);
                    if (releasing)
                        return;
                    force_reset_next = true;
                    base_needs_idr = true;
                    if (queue_generation == au_generation) {
                        std::vector<uint32_t> discarded;
                        collectFlushPendingFramesLocked(discarded);
                    } else if (tc_enc) {
                        tc_encoder_reset(tc_enc);
                    }
                };
                if (!cb) {
                    if (!outgoing.empty())
                        invalidate_discarded(outgoing.front().generation);
                    return;
                }
                for (const uint32_t ts : dropped) {
                    if (!sinkStillValid(expected_sink_gen))
                        break;
                    cb->OnFrameDropped(ts, 0, true);
                }
                for (size_t i = 0; i < outgoing.size(); ++i) {
                    if (!sinkStillValid(expected_sink_gen)) {
                        // Popped AU(s) were never delivered to a sink: force RESET/IDR on the next frame
                        // so subsequent deltas cannot reference an undelivered frame.
                        invalidate_discarded(outgoing[i].generation);
                        return;
                    }
                    const auto res = cb->OnEncodedImage(outgoing[i].image, &outgoing[i].info);
                    if (res.error != Result::OK) {
                        std::vector<uint32_t> extra_dropped;
                        for (size_t j = i + 1; j < outgoing.size(); ++j)
                            extra_dropped.push_back(outgoing[j].image.RtpTimestamp());
                        {
                            std::lock_guard lock(state_mtx);
                            if (!releasing) {
                                force_reset_next = true;
                                base_needs_idr = true;
                                if (queue_generation == outgoing[i].generation)
                                    collectFlushPendingFramesLocked(extra_dropped);
                            }
                        }
                        for (const uint32_t ts : extra_dropped) {
                            if (!sinkStillValid(expected_sink_gen))
                                return;
                            cb->OnFrameDropped(ts, 0, true);
                        }
                        break;
                    }
                }
            }

            /* Reserve base-encoder headroom so MIXED frames fit within frame_budget without cyclic RESETs (P1-1) */
            uint32_t computeDeltaTileBudgetLocked() const {
                const uint32_t cap = std::min<uint32_t>(frame_budget, kMaxRtpAccessUnitBytes);
                if (cap <= kHtcHeaderSize + 1024u)
                    return 1024u;
                const uint32_t default_base = (cap * 6u) / 10u;
                const uint32_t est_base = (ema_base_bytes > 0) ? ema_base_bytes : default_base;
                const uint32_t reserved_base =
                    std::min<uint32_t>((cap * 75u) / 100u, std::max<uint32_t>(cap / 2u, est_base));
                const uint32_t rem = (cap > kHtcHeaderSize + reserved_base)
                                         ? (cap - static_cast<uint32_t>(kHtcHeaderSize) - reserved_base)
                                         : 1024u;
                return std::max<uint32_t>(1024u, std::min<uint32_t>(rem, cap - static_cast<uint32_t>(kHtcHeaderSize)));
            }

            bool ensureTileEncoderLocked(uint32_t w, uint32_t h, uint32_t max_bytes) {
                if (tc_enc && tc_w == w && tc_h == h) {
                    tc_encoder_set_max_frame_bytes(tc_enc, max_bytes);
                    return true;
                }
                tc_encoder_destroy(tc_enc);
                tc_config_t cfg{};
                cfg.width = w;
                cfg.height = h;
                cfg.max_frame_bytes = max_bytes;
                cfg.near_lossless_shift = 0;
                cfg.entropy_mode = TC_ENTROPY_AUTO;
                cfg.enable_scroll = 1;
                cfg.enable_hybrid_video_routing = 1;
                cfg.video_bypass_threshold_pct = 65;
                // Keep tile encoder single-threaded: on typical UI delta frames, multi-thread
                // dispatch overhead outweighs parallel tile gain.
                cfg.num_threads = 1;
                tc_enc = tc_encoder_create(&cfg);
                if (!tc_enc)
                    return false;
                tc_w = w;
                tc_h = h;
                const size_t cap = std::min<size_t>(tc_max_encoded_size(w, h), kMaxRtpAccessUnitBytes);
                if (tc_scratch.size() < cap)
                    tc_scratch = std::vector<uint8_t>(cap);
                return true;
            }

            void prepareAccessUnitLocked(uint32_t rtp_ts,
                                         uint32_t w,
                                         uint32_t h,
                                         uint8_t flags,
                                         uint8_t base_codec,
                                         const uint8_t* base_ptr,
                                         uint32_t base_bytes,
                                         const uint8_t* tile_ptr,
                                         uint32_t tile_bytes,
                                         uint32_t record_count,
                                         std::vector<OutgoingAu>& outgoing,
                                         std::vector<uint32_t>& dropped) {
                if (!sink) {
                    // Popped frame cannot be delivered without a sink: invalidate reference chain
                    // so the next encoded frame forces a fresh RESET/IDR once a sink is registered.
                    force_reset_next = true;
                    base_needs_idr = true;
                    collectFlushPendingFramesLocked(dropped);
                    return;
                }

                // Never emit an empty AU or exceed the WebRTC PacketBuffer limit.
                if ((base_bytes == 0 && tile_bytes == 0) ||
                    kHtcHeaderSize + static_cast<size_t>(base_bytes) + static_cast<size_t>(tile_bytes) >
                        kMaxRtpAccessUnitBytes) {
                    force_reset_next = true;
                    base_needs_idr = true;
                    dropped.push_back(rtp_ts);
                    collectFlushPendingFramesLocked(dropped);
                    return;
                }

                if (flags & kHtcFlagReset) {
                    ++epoch;
                    frame_id = 0;
                }
                const uint32_t ref_id = (flags & kHtcFlagReset) ? 0u : frame_id;
                const uint32_t cur_fid = ++frame_id;

                std::vector<uint8_t> au(kHtcHeaderSize + base_bytes + tile_bytes);
                put_u32(au.data() + 0, kHtcMagic);
                au[4] = kHtcVersion;
                au[5] = flags;
                au[6] = base_codec;
                au[7] = 6u; /* tile_log2 = 6 -> 64x64 */
                put_u16(au.data() + 8, static_cast<uint16_t>(w));
                put_u16(au.data() + 10, static_cast<uint16_t>(h));
                put_u32(au.data() + 12, epoch);
                put_u32(au.data() + 16, cur_fid);
                put_u32(au.data() + 20, ref_id);
                put_u32(au.data() + 24, base_bytes);
                put_u32(au.data() + 28, tile_bytes);
                put_u32(au.data() + 32, record_count);

                if (base_bytes > 0)
                    std::memcpy(au.data() + kHtcHeaderSize, base_ptr, base_bytes);
                if (tile_bytes > 0)
                    std::memcpy(au.data() + kHtcHeaderSize + base_bytes, tile_ptr, tile_bytes);

                OutgoingAu item;
                item.generation = queue_generation;
                item.image.SetEncodedData(make_ref_counted<AuBuffer>(std::move(au)));
                item.image.SetRtpTimestamp(rtp_ts);
                item.image.SetSimulcastIndex(0);
                item.image._encodedWidth = w;
                item.image._encodedHeight = h;
                item.image._frameType =
                    (flags & kHtcFlagReset) ? VideoFrameType::kVideoFrameKey : VideoFrameType::kVideoFrameDelta;

                item.info.codecType = kVideoCodecGeneric;
                item.info.scalability_mode = ScalabilityMode::kL1T1;
                ScalableVideoController::LayerFrameConfig layer;
                if (flags & kHtcFlagReset) {
                    layer.Keyframe().Update(0);
                    item.info.template_structure = layers.DependencyStructure();
                } else {
                    layer.ReferenceAndUpdate(0);
                }
                item.info.generic_frame_info = layers.OnEncodeDone(layer);
                outgoing.push_back(std::move(item));
            }

            /* P0: Strictly drain ready frames from the head of pending_frames in submission order!
       Called ONLY under state_mtx. NEVER acquires base_enc_mtx and NEVER calls base_enc->Encode() or sink!
       If a deferred BGRA frame turns out to need H.264 base, hands it off to deferred_worker via deferred_cv. */
            void drainReadyFramesLocked(std::vector<OutgoingAu>& outgoing, std::vector<uint32_t>& dropped) {
                while (!releasing && !pending_frames.empty() && pending_frames.front().base_ready) {
                    if (!sink) {
                        force_reset_next = true;
                        base_needs_idr = true;
                        collectFlushPendingFramesLocked(dropped);
                        break;
                    }
                    PendingFrame& head = pending_frames.front();

                    /* Deferred BGRA frame (queued behind an earlier async H.264 frame):
               classify/encode tiles now that tc_enc reflects the previous frame. */
                    if (!head.needs_base && head.include_tiles && head.bgra_pixels) {
                        const uint32_t tile_budget = computeDeltaTileBudgetLocked();
                        size_t tc_written = 0;
                        tc_frame_stats_t fstats{};
                        int rc = TC_ERR_BUFFER_SMALL;
                        if (ensureTileEncoderLocked(head.w, head.h, tile_budget)) {
                            rc = tc_encode_frame(tc_enc,
                                                 head.bgra_pixels->data(),
                                                 head.bgra_stride,
                                                 tc_scratch.data(),
                                                 std::min<size_t>(tc_scratch.size(), tile_budget),
                                                 &tc_written,
                                                 &fstats,
                                                 nullptr);
                        }

                        if (rc == TC_OK && !fstats.bypass_video && fstats.video_rect_tiles == 0 && tc_written > 0 &&
                            kHtcHeaderSize + tc_written <= kMaxRtpAccessUnitBytes) {
                            /* Confirmed UI_ONLY: pop and emit in strict FIFO order! */
                            PendingFrame pf = std::move(head);
                            pending_frames.pop_front();
                            prepareAccessUnitLocked(pf.rtp_timestamp,
                                                    pf.w,
                                                    pf.h,
                                                    0u,
                                                    kHtcBaseNone,
                                                    nullptr,
                                                    0u,
                                                    tc_scratch.data(),
                                                    static_cast<uint32_t>(tc_written),
                                                    fstats.ui_444_tiles + fstats.copy_rect_tiles,
                                                    outgoing,
                                                    dropped);
                            continue;
                        }

                        /* Deferred frame requires H.264 base (MIXED / VIDEO_RECT / bypass / TC_ERR_BUFFER_SMALL):
                   mark for deferred_worker and return immediately without touching base_enc_mtx! */
                        head.needs_base = true;
                        head.base_ready = false;
                        head.include_tiles = false;
                        head.deferred_submit_pending = true;
                        if (rc == TC_OK && !fstats.bypass_video && tc_written > 0) {
                            const uint32_t recs =
                                fstats.ui_444_tiles + fstats.copy_rect_tiles + fstats.video_rect_tiles;
                            if (recs > 0) {
                                head.pre_encoded_tiles.assign(tc_scratch.data(), tc_scratch.data() + tc_written);
                                head.pre_encoded_records = recs;
                            } else if (tc_enc) {
                                tc_encoder_reset(tc_enc);
                            }
                        } else if (rc != TC_OK && tc_enc) {
                            tc_encoder_reset(tc_enc);
                        }
                        deferred_needed = true;
                        deferred_cv.notify_one();
                        break;
                    }

                    PendingFrame pf = std::move(head);
                    pending_frames.pop_front();

                    const uint32_t base_bytes = static_cast<uint32_t>(pf.base_data.size());
                    if (pf.needs_base) {
                        if (base_bytes == 0 ||
                            kHtcHeaderSize + static_cast<size_t>(base_bytes) > kMaxRtpAccessUnitBytes) {
                            force_reset_next = true;
                            base_needs_idr = true;
                            dropped.push_back(pf.rtp_timestamp);
                            collectFlushPendingFramesLocked(dropped);
                            break;
                        }
                        if (!pf.is_reset) {
                            ema_base_bytes =
                                (ema_base_bytes == 0) ? base_bytes : ((ema_base_bytes * 3u + base_bytes) / 4u);
                        }
                    }

                    uint8_t flags = 0u;
                    uint8_t base_codec = kHtcBaseNone;
                    if (pf.needs_base) {
                        flags |= kHtcFlagBase;
                        if (pf.base_key)
                            flags |= kHtcFlagBaseKey;
                        base_codec = kHtcBaseH264;
                    }
                    if (pf.is_reset)
                        flags |= kHtcFlagReset;

                    const uint8_t* tile_ptr = nullptr;
                    uint32_t tile_bytes = 0;
                    uint32_t record_count = 0;

                    const uint32_t hard_rem =
                        (kMaxRtpAccessUnitBytes > kHtcHeaderSize + base_bytes)
                            ? (kMaxRtpAccessUnitBytes - static_cast<uint32_t>(kHtcHeaderSize) - base_bytes)
                            : 0u;
                    const uint32_t effective_cap = std::min<uint32_t>(pf.max_au_budget, kMaxRtpAccessUnitBytes);
                    const uint32_t target_rem =
                        (effective_cap > kHtcHeaderSize + base_bytes)
                            ? (effective_cap - static_cast<uint32_t>(kHtcHeaderSize) - base_bytes)
                            : 0u;

                    if (!pf.pre_encoded_tiles.empty()) {
                        if (pf.pre_encoded_tiles.size() <= hard_rem) {
                            tile_ptr = pf.pre_encoded_tiles.data();
                            tile_bytes = static_cast<uint32_t>(pf.pre_encoded_tiles.size());
                            record_count = pf.pre_encoded_records;
                        } else {
                            if (tc_enc)
                                tc_encoder_reset(tc_enc);
                            force_reset_next = true;
                        }
                    } else if (pf.include_tiles && pf.bgra_pixels) {
                        if (pf.is_reset && tc_enc)
                            tc_encoder_reset(tc_enc);
                        const uint32_t enc_budget =
                            pf.needs_base ? target_rem : std::min<uint32_t>(pf.max_au_budget, hard_rem);
                        if (enc_budget >= 256u && ensureTileEncoderLocked(pf.w, pf.h, enc_budget)) {
                            if (pf.is_reset)
                                tc_encoder_reset(tc_enc);
                            size_t tc_written = 0;
                            tc_frame_stats_t fstats{};
                            const int rc = tc_encode_frame(tc_enc,
                                                           pf.bgra_pixels->data(),
                                                           pf.bgra_stride,
                                                           tc_scratch.data(),
                                                           std::min<size_t>(tc_scratch.size(), enc_budget),
                                                           &tc_written,
                                                           &fstats,
                                                           nullptr);
                            if (rc == TC_OK && tc_written <= hard_rem) {
                                const uint32_t recs =
                                    fstats.ui_444_tiles + fstats.copy_rect_tiles + fstats.video_rect_tiles;
                                if (!fstats.bypass_video && (!pf.needs_base || recs > 0)) {
                                    tile_ptr = tc_scratch.data();
                                    tile_bytes = static_cast<uint32_t>(tc_written);
                                    record_count = recs;
                                } else if (!fstats.bypass_video && tc_enc) {
                                    tc_encoder_reset(tc_enc);
                                }
                            } else if (tc_enc) {
                                tc_encoder_reset(tc_enc);
                            }
                        } else if (tc_enc) {
                            tc_encoder_reset(tc_enc);
                        }
                    }

                    prepareAccessUnitLocked(pf.rtp_timestamp,
                                            pf.w,
                                            pf.h,
                                            flags,
                                            base_codec,
                                            base_bytes > 0 ? pf.base_data.data() : nullptr,
                                            base_bytes,
                                            tile_ptr,
                                            tile_bytes,
                                            record_count,
                                            outgoing,
                                            dropped);
                }
            }

            /* Dedicated worker for submitting deferred MIXED frames to base_enc->Encode() under base_enc_mtx,
       completely breaking any possible callback -> base_enc_mtx deadlock cycle (even on SetRates NeedsReopen!). */
            void deferredWorkerLoop() {
                for (;;) {
                    {
                        std::unique_lock lock(state_mtx);
                        deferred_cv.wait(lock, [&] { return worker_stop || deferred_needed; });
                        if (worker_stop)
                            return;
                        deferred_needed = false;
                    }
                    for (;;) {
                        std::optional<VideoFrame> vf_to_encode;
                        uint64_t gen = 0;
                        uint32_t ts = 0;
                        bool need_idr = false;
                        int32_t enc_rc = WEBRTC_VIDEO_CODEC_OK;
                        {
                            std::lock_guard base_lock(base_enc_mtx);
                            {
                                std::lock_guard lock(state_mtx);
                                if (releasing || worker_stop || !base_enc || !base_initialized ||
                                    pending_frames.empty())
                                    break;
                                PendingFrame& head = pending_frames.front();
                                if (!head.deferred_submit_pending)
                                    break;
                                head.deferred_submit_pending = false;
                                gen = head.generation;
                                ts = head.rtp_timestamp;
                                need_idr = base_needs_idr;
                                base_needs_idr = false;
                                vf_to_encode =
                                    VideoFrame::Builder()
                                        .set_video_frame_buffer(
                                            makeBgraFrameBuffer(head.bgra_pixels, head.w, head.h, head.bgra_stride))
                                        .set_rtp_timestamp(ts)
                                        .build();
                            }
                            std::vector<VideoFrameType> base_types = {need_idr ? VideoFrameType::kVideoFrameKey
                                                                               : VideoFrameType::kVideoFrameDelta};
                            flushPendingRatesUnderBaseLock();
                            enc_rc = base_enc->Encode(*vf_to_encode, &base_types);
                            flushPendingRatesUnderBaseLock();
                        }
                        if (enc_rc != WEBRTC_VIDEO_CODEC_OK) {
                            EncodedImageCallback* cb = nullptr;
                            uint64_t expected_sink_gen = 0;
                            std::vector<uint32_t> dropped;
                            std::optional<DeliveryGuard> delivery;
                            {
                                std::unique_lock lock(state_mtx);
                                delivery.emplace(*this, lock);
                                auto it = std::find_if(pending_frames.begin(),
                                                       pending_frames.end(),
                                                       [&](const PendingFrame& f) {
                                                           return f.generation == gen && f.rtp_timestamp == ts;
                                                       });
                                if (it != pending_frames.end()) {
                                    cb = sink;
                                    expected_sink_gen = sink_generation;
                                    // Flush all dependent queued frames and reset tc_enc so no stale delta can emit.
                                    collectFlushPendingFramesLocked(dropped);
                                    force_reset_next = true;
                                    base_needs_idr = true;
                                }
                            }
                            std::vector<OutgoingAu> no_outgoing;
                            deliverCallbacks(cb, expected_sink_gen, no_outgoing, dropped);
                        }
                    }
                }
            }

            // Callbacks acquire only state_mtx to avoid deadlock with base encoder teardown.
            Result OnEncodedImage(const EncodedImage& img, const CodecSpecificInfo*) override {
                EncodedImageCallback* cb = nullptr;
                uint64_t expected_sink_gen = 0;
                std::vector<OutgoingAu> outgoing;
                std::vector<uint32_t> dropped;
                std::optional<DeliveryGuard> delivery;
                {
                    std::unique_lock lock(state_mtx);
                    if (releasing)
                        return Result(Result::OK);
                    delivery.emplace(*this, lock);
                    if (releasing)
                        return Result(Result::OK);
                    auto it = std::find_if(pending_frames.begin(), pending_frames.end(), [&](const PendingFrame& f) {
                        return f.generation == queue_generation && f.needs_base && !f.base_ready &&
                               f.rtp_timestamp == img.RtpTimestamp();
                    });
                    if (it == pending_frames.end())
                        return Result(Result::OK);

                    cb = sink;
                    expected_sink_gen = sink_generation;
                    it->base_data.assign(img.data(), img.data() + img.size());
                    it->base_key = (img._frameType == VideoFrameType::kVideoFrameKey);
                    it->base_ready = true;
                    drainReadyFramesLocked(outgoing, dropped);
                }
                deliverCallbacks(cb, expected_sink_gen, outgoing, dropped);
                return Result(Result::OK);
            }

            void OnFrameDropped(uint32_t rtp_timestamp, int, bool) override {
                EncodedImageCallback* cb = nullptr;
                uint64_t expected_sink_gen = 0;
                std::vector<uint32_t> dropped;
                std::optional<DeliveryGuard> delivery;
                {
                    std::unique_lock lock(state_mtx);
                    if (releasing)
                        return;
                    delivery.emplace(*this, lock);
                    if (releasing)
                        return;
                    auto it = std::find_if(pending_frames.begin(), pending_frames.end(), [&](const PendingFrame& f) {
                        return f.generation == queue_generation && f.rtp_timestamp == rtp_timestamp;
                    });
                    if (it == pending_frames.end())
                        return;
                    cb = sink;
                    expected_sink_gen = sink_generation;
                    // Invalidate all dependent queued frames and reset tc_enc so no frame emits on a dropped reference.
                    collectFlushPendingFramesLocked(dropped);
                    force_reset_next = true;
                    base_needs_idr = true;
                }
                std::vector<OutgoingAu> no_outgoing;
                deliverCallbacks(cb, expected_sink_gen, no_outgoing, dropped);
            }

        public:
            explicit HybridRtpEncoder(std::unique_ptr<VideoEncoder> h264,
                                      std::function<void(uint32_t)> rates_queued_hook = {})
                : base_enc(std::move(h264))
                , on_rates_queued_hook(std::move(rates_queued_hook))
                , base_hw_accelerated(base_enc ? base_enc->GetEncoderInfo().is_hardware_accelerated : false) {}

            ~HybridRtpEncoder() override { Release(); }

            int InitEncode(const VideoCodec* config, const Settings& settings) override {
                if (!config || config->width == 0 || config->height == 0 || !base_enc)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (deferred_worker.joinable())
                    Release();

                {
                    std::lock_guard base_lock(base_enc_mtx);
                    std::lock_guard lock(state_mtx);
                    nominal_fps =
                        std::max(1.0, static_cast<double>(config->maxFramerate > 0 ? config->maxFramerate : 30));
                    const uint64_t bps =
                        static_cast<uint64_t>(config->startBitrate > 0 ? config->startBitrate : 8000u) * 1000ull;
                    frame_budget =
                        static_cast<uint32_t>(std::clamp<uint64_t>(bps / static_cast<uint64_t>(8.0 * nominal_fps),
                                                                   kMinRtpAccessUnitBytes,
                                                                   kMaxRtpAccessUnitBytes));

                    VideoCodec h264_cfg = *config;
                    h264_cfg.codecType = kVideoCodecH264;
                    h264_cfg.SetScalabilityMode(ScalabilityMode::kL1T1);
                    if (base_enc->InitEncode(&h264_cfg, settings) != WEBRTC_VIDEO_CODEC_OK)
                        return WEBRTC_VIDEO_CODEC_ERROR;
                    base_enc->RegisterEncodeCompleteCallback(this);
                    base_hw_accelerated.store(base_enc->GetEncoderInfo().is_hardware_accelerated,
                                              std::memory_order_release);
                    base_initialized = true;
                    releasing = false;
                    worker_stop = false;
                    deferred_needed = false;

                    ++queue_generation;
                    pending_frames.clear();
                    pending_rates.reset();
                    ema_base_bytes = 0;
                    ++epoch;
                    frame_id = 0;
                    last_w = last_h = 0;
                    last_was_bgra = false;
                    have_encoded_any = false;
                    force_reset_next = true;
                    base_needs_idr = true;
                    if (tc_enc)
                        tc_encoder_reset(tc_enc);
                }
                deferred_worker = std::thread(&HybridRtpEncoder::deferredWorkerLoop, this);
                return WEBRTC_VIDEO_CODEC_OK;
            }

            int32_t RegisterEncodeCompleteCallback(EncodedImageCallback* callback) override {
                std::unique_lock lock(state_mtx);
                sink = callback;
                ++sink_generation;
                waitDeliveryIdleLocked(lock);
                return WEBRTC_VIDEO_CODEC_OK;
            }

            int32_t Release() override {
                {
                    std::unique_lock lock(state_mtx);
                    releasing = true;
                    worker_stop = true;
                    deferred_needed = false;
                    ++queue_generation;
                    pending_frames.clear();
                    ++sink_generation;
                    waitDeliveryIdleLocked(lock);
                }
                deferred_cv.notify_all();
                /* 1) Join deferred_worker first so no concurrent worker Encode() can race with teardown. */
                if (deferred_worker.joinable())
                    deferred_worker.join();
                /* 2) Flip base_initialized=false under base_enc_mtx -> state_mtx so concurrent SetRates()/Encode()
                      stop calling base_enc, then release base_enc_mtx BEFORE unregistering callbacks/releasing
                      base_enc so async callbacks calling SetRates() can never deadlock with teardown. */
                bool need_rel = false;
                {
                    std::lock_guard base_lock(base_enc_mtx);
                    std::lock_guard lock(state_mtx);
                    need_rel = base_initialized;
                    base_initialized = false;
                }
                if (base_enc && need_rel) {
                    base_enc->RegisterEncodeCompleteCallback(nullptr);
                    base_enc->Release();
                }
                std::unique_lock lock(state_mtx);
                waitDeliveryIdleLocked(lock);
                ++queue_generation;
                pending_frames.clear();
                pending_rates.reset();
                ema_base_bytes = 0;
                tc_encoder_destroy(tc_enc);
                tc_enc = nullptr;
                tc_w = tc_h = 0;
                std::vector<uint8_t>().swap(tc_scratch);
                last_w = last_h = 0;
                have_encoded_any = false;
                releasing = false;
                return WEBRTC_VIDEO_CODEC_OK;
            }

            void SetRates(const RateControlParameters& rates) override {
                {
                    std::lock_guard lock(state_mtx);
                    if (releasing || !base_initialized)
                        return;
                    (void) updateRatesLocked(rates);
                    // Always funnel through a single latest-value slot so a preempted caller
                    // can never apply an older bitrate after a newer update was queued.
                    pending_rates = rates;
                    if (delivering_thread == std::this_thread::get_id())
                        return;
                }
                if (on_rates_queued_hook)
                    on_rates_queued_hook(rates.bitrate.get_sum_bps());
                std::lock_guard base_lock(base_enc_mtx);
                flushPendingRatesUnderBaseLock();
            }

            int32_t Encode(const VideoFrame& frame, const std::vector<VideoFrameType>* types) override {
                const auto& buf = frame.video_frame_buffer();
                const uint32_t w = static_cast<uint32_t>(buf->width());
                const uint32_t h = static_cast<uint32_t>(buf->height());
                if (w == 0 || h == 0 || w > 8192 || h > 8192)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;

                flushPendingRatesIfNeeded();

                BgraFrameView bgra{};
                const bool has_bgra = getBgraFrameView(*buf, bgra);

                bool need_base_encode = false;
                bool base_key_req = false;
                uint64_t submit_gen = 0;
                EncodedImageCallback* cb = nullptr;
                uint64_t expected_sink_gen = 0;
                std::vector<OutgoingAu> immediate_outgoing;
                std::vector<uint32_t> immediate_dropped;
                {
                    std::optional<DeliveryGuard> delivery;
                    {
                        std::unique_lock lock(state_mtx);
                        delivery.emplace(*this, lock);
                        if (!sink || !base_initialized || releasing)
                            return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
                        cb = sink;
                        expected_sink_gen = sink_generation;

                        /* P1: Bound pending_frames FIFO depth <= kMaxPendingFrames (4) to prevent unbounded RAM growth
                   (e.g. 4K60 BGRA = 1.85 GiB/s) if an async hardware callback stalls! */
                        if (pending_frames.size() >= kMaxPendingFrames) {
                            collectFlushPendingFramesLocked(immediate_dropped);
                            force_reset_next = true;
                            base_needs_idr = true;
                        }

                        /* P0-2: Track last_w/last_h/last_was_bgra independently of tc_enc so GPU-only never loops keyframes! */
                        const bool dim_changed = (w != last_w || h != last_h);
                        const bool mode_changed = (last_w != 0 && has_bgra != last_was_bgra);
                        const bool explicit_key =
                            types && std::ranges::find(*types, VideoFrameType::kVideoFrameKey) != types->end();
                        const bool is_reset =
                            force_reset_next || !have_encoded_any || dim_changed || mode_changed || explicit_key;

                        /* P0: A forced RESET (PLI / resize / mode switch / overflow) supersedes stale queued frames so
                   H.264 encode order is ALWAYS strictly monotonic (never encodes a deferred MIXED after a newer RESET)! */
                        if (is_reset && !pending_frames.empty()) {
                            collectFlushPendingFramesLocked(immediate_dropped);
                            base_needs_idr = true;
                        }

                        last_w = w;
                        last_h = h;
                        last_was_bgra = has_bgra;
                        have_encoded_any = true;
                        force_reset_next = false;
                        submit_gen = queue_generation;

                        if (!has_bgra) {
                            /* P0-1 & P0-2: GPU-only (Windows/macOS NV12 / I420) -> VIDEO_ONLY H.264 (RESET only on frame 1/resize/PLI) */
                            if (tc_enc)
                                tc_encoder_reset(tc_enc);
                            PendingFrame pf;
                            pf.generation = submit_gen;
                            pf.rtp_timestamp = frame.rtp_timestamp();
                            pf.w = w;
                            pf.h = h;
                            pf.is_reset = is_reset;
                            pf.needs_base = true;
                            pf.base_ready = false;
                            pf.include_tiles = false;
                            pf.max_au_budget = std::min<uint32_t>(frame_budget, kMaxRtpAccessUnitBytes);
                            pending_frames.push_back(std::move(pf));
                            need_base_encode = true;
                            base_key_req = is_reset || base_needs_idr;
                            base_needs_idr = false;
                        } else if (is_reset) {
                            /* Independent RESET: encode H.264 IDR first, then budget-capped TC44 tiles in drainReadyFrames */
                            PendingFrame pf;
                            pf.generation = submit_gen;
                            pf.rtp_timestamp = frame.rtp_timestamp();
                            pf.w = w;
                            pf.h = h;
                            pf.is_reset = true;
                            pf.needs_base = true;
                            pf.base_ready = false;
                            pf.include_tiles = true;
                            /* Keyframes (RESET) get 8x steady-state per-frame budget (capped at kMaxRtpAccessUnitBytes) */
                            pf.max_au_budget = std::min<uint32_t>(std::max<uint32_t>(frame_budget * 8u, 128u * 1024u),
                                                                  kMaxRtpAccessUnitBytes);
                            pf.bgra_pixels = static_cast<const BgraBuffer&>(*buf).pixels;
                            pf.bgra_stride = bgra.stride;
                            pending_frames.push_back(std::move(pf));
                            need_base_encode = true;
                            base_key_req = true;
                            base_needs_idr = false;
                        } else if (!pending_frames.empty()) {
                            /* P0-1: Earlier async frame(s) are still in-flight -> enqueue BGRA delta behind them!
                       It will be encoded against the updated tc_enc reference and emitted in strict FIFO order. */
                            PendingFrame pf;
                            pf.generation = submit_gen;
                            pf.rtp_timestamp = frame.rtp_timestamp();
                            pf.w = w;
                            pf.h = h;
                            pf.is_reset = false;
                            pf.needs_base = false;
                            pf.base_ready = true;
                            pf.include_tiles = true;
                            pf.max_au_budget = std::min<uint32_t>(frame_budget, kMaxRtpAccessUnitBytes);
                            pf.bgra_pixels = static_cast<const BgraBuffer&>(*buf).pixels;
                            pf.bgra_stride = bgra.stride;
                            pending_frames.push_back(std::move(pf));
                        } else {
                            /* Delta BGRA frame with empty queue: reserve H.264 headroom before TC44 (P1-1) */
                            const uint32_t tile_budget = computeDeltaTileBudgetLocked();
                            if (!ensureTileEncoderLocked(w, h, tile_budget))
                                return WEBRTC_VIDEO_CODEC_ERROR;

                            size_t tc_written = 0;
                            tc_frame_stats_t fstats{};
                            const int rc = tc_encode_frame(tc_enc,
                                                           bgra.data,
                                                           bgra.stride,
                                                           tc_scratch.data(),
                                                           std::min<size_t>(tc_scratch.size(), tile_budget),
                                                           &tc_written,
                                                           &fstats,
                                                           nullptr);
                            if (rc == TC_OK && !fstats.bypass_video && fstats.video_rect_tiles == 0) {
                                /* UI_ONLY with empty queue: emit immediately outside state_mtx with zero H.264 overhead! */
                                prepareAccessUnitLocked(frame.rtp_timestamp(),
                                                        w,
                                                        h,
                                                        0u,
                                                        kHtcBaseNone,
                                                        nullptr,
                                                        0u,
                                                        tc_scratch.data(),
                                                        static_cast<uint32_t>(tc_written),
                                                        fstats.ui_444_tiles + fstats.copy_rect_tiles,
                                                        immediate_outgoing,
                                                        immediate_dropped);
                            } else {
                                /* MIXED or bypass -> encode H.264 base and assemble in drainReadyFrames */
                                PendingFrame pf;
                                pf.generation = submit_gen;
                                pf.rtp_timestamp = frame.rtp_timestamp();
                                pf.w = w;
                                pf.h = h;
                                pf.is_reset = false;
                                pf.needs_base = true;
                                pf.base_ready = false;
                                pf.include_tiles = false;
                                pf.max_au_budget = std::min<uint32_t>(frame_budget, kMaxRtpAccessUnitBytes);
                                if (rc == TC_OK && !fstats.bypass_video && tc_written > 0) {
                                    const uint32_t recs =
                                        fstats.ui_444_tiles + fstats.copy_rect_tiles + fstats.video_rect_tiles;
                                    if (recs > 0) {
                                        pf.pre_encoded_tiles.assign(tc_scratch.data(), tc_scratch.data() + tc_written);
                                        pf.pre_encoded_records = recs;
                                    } else if (tc_enc) {
                                        tc_encoder_reset(tc_enc);
                                    }
                                } else if (rc != TC_OK && tc_enc) {
                                    tc_encoder_reset(tc_enc);
                                }
                                pending_frames.push_back(std::move(pf));
                                need_base_encode = true;
                                base_key_req = base_needs_idr;
                                base_needs_idr = false;
                            }
                        }
                    }
                    deliverCallbacks(cb, expected_sink_gen, immediate_outgoing, immediate_dropped);
                }
                flushPendingRatesIfNeeded();

                if (need_base_encode) {
                    std::vector<VideoFrameType> base_types = {base_key_req ? VideoFrameType::kVideoFrameKey
                                                                           : VideoFrameType::kVideoFrameDelta};
                    int32_t rc = WEBRTC_VIDEO_CODEC_OK;
                    bool submitted = false;
                    {
                        std::lock_guard base_lock(base_enc_mtx);
                        flushPendingRatesUnderBaseLock();
                        bool still_valid = false;
                        {
                            std::lock_guard lock(state_mtx);
                            still_valid =
                                !releasing && base_enc && base_initialized &&
                                std::any_of(pending_frames.begin(), pending_frames.end(), [&](const PendingFrame& f) {
                                    return f.generation == submit_gen && f.rtp_timestamp == frame.rtp_timestamp() &&
                                           f.needs_base && !f.base_ready;
                                });
                        }
                        if (still_valid) {
                            submitted = true;
                            rc = base_enc->Encode(frame, &base_types);
                        }
                        flushPendingRatesUnderBaseLock();
                    }
                    if (submitted && rc != WEBRTC_VIDEO_CODEC_OK) {
                        std::vector<uint32_t> failed_dropped;
                        EncodedImageCallback* fail_cb = nullptr;
                        uint64_t fail_sink_gen = 0;
                        std::optional<DeliveryGuard> delivery;
                        {
                            std::unique_lock lock(state_mtx);
                            delivery.emplace(*this, lock);
                            auto it =
                                std::find_if(pending_frames.begin(), pending_frames.end(), [&](const PendingFrame& f) {
                                    return f.generation == submit_gen && f.rtp_timestamp == frame.rtp_timestamp();
                                });
                            if (it != pending_frames.end()) {
                                fail_cb = sink;
                                fail_sink_gen = sink_generation;
                                pending_frames.erase(it);
                                collectFlushPendingFramesLocked(failed_dropped);
                                force_reset_next = true;
                                base_needs_idr = true;
                            }
                        }
                        std::vector<OutgoingAu> no_outgoing;
                        deliverCallbacks(fail_cb, fail_sink_gen, no_outgoing, failed_dropped);
                        return rc;
                    }
                }
                return WEBRTC_VIDEO_CODEC_OK;
            }

            EncoderInfo GetEncoderInfo() const override {
                EncoderInfo info;
                info.implementation_name = "HybridTile444";
                info.is_hardware_accelerated = base_hw_accelerated.load(std::memory_order_acquire);
                info.supports_native_handle = true;
                info.has_trusted_rate_controller = false;
                info.requested_resolution_alignment = 2;
                return info;
            }
        };

        class HybridRtpDecoder final
            : public VideoDecoder
            , private DecodedImageCallback {
            std::unique_ptr<VideoDecoder> base_dec;
            DecodedImageCallback* sink = nullptr;
            tc_decoder_t* tc_dec = nullptr;
            uint32_t cur_w = 0, cur_h = 0;
            uint32_t cur_epoch = 0;
            uint32_t last_fid = 0;
            bool base_configured = false;
            bool tc_reset_pending = false;
            bool expecting_base_decode = false;
            bool capture_base_zerocopy = false;
            uint32_t expected_base_rtp_ts = 0;
            uint32_t expected_base_w = 0;
            uint32_t expected_base_h = 0;
            uint32_t matched_base_callbacks = 0;

            struct BgraBufferPool : std::enable_shared_from_this<BgraBufferPool> {
                static constexpr size_t kMaxPooled = 4;
                std::mutex mu;
                size_t expected_bytes = 0;
                std::vector<std::unique_ptr<std::vector<uint8_t>>> free_list;

                std::shared_ptr<std::vector<uint8_t>> acquire(size_t bytes) {
                    std::unique_ptr<std::vector<uint8_t>> buf;
                    {
                        std::lock_guard<std::mutex> lock(mu);
                        if (expected_bytes != bytes) {
                            free_list.clear();
                            expected_bytes = bytes;
                        } else if (!free_list.empty()) {
                            buf = std::move(free_list.back());
                            free_list.pop_back();
                        }
                    }
                    if (!buf) {
                        buf = std::make_unique<std::vector<uint8_t>>(bytes);
                    }
                    std::weak_ptr<BgraBufferPool> weak_pool = shared_from_this();
                    return std::shared_ptr<std::vector<uint8_t>>(
                        buf.release(),
                        [weak_pool = std::move(weak_pool), bytes](std::vector<uint8_t>* raw) {
                            std::unique_ptr<std::vector<uint8_t>> owned(raw);
                            if (auto pool = weak_pool.lock()) {
                                std::lock_guard<std::mutex> lock(pool->mu);
                                if (pool->expected_bytes == bytes && pool->free_list.size() < kMaxPooled) {
                                    pool->free_list.push_back(std::move(owned));
                                    return;
                                }
                            }
                        });
                }
                void clear() {
                    std::lock_guard<std::mutex> lock(mu);
                    free_list.clear();
                    expected_bytes = 0;
                }
                void clear_if_size_mismatch(size_t bytes) {
                    std::lock_guard<std::mutex> lock(mu);
                    if (expected_bytes != 0 && expected_bytes != bytes) {
                        free_list.clear();
                        expected_bytes = 0;
                    }
                }
            };

            std::shared_ptr<BgraBufferPool> bgra_pool = std::make_shared<BgraBufferPool>();
            std::vector<uint8_t> decoded_base_bgra;
            uint32_t decoded_base_w = 0, decoded_base_h = 0;
            scoped_refptr<VideoFrameBuffer> decoded_base_buffer;
            std::optional<ColorSpace> decoded_base_color_space;
            std::optional<int32_t> decoded_base_decode_ms;
            std::optional<uint8_t> decoded_base_qp;

            void clearDecodedBase() {
                decoded_base_w = decoded_base_h = 0;
                decoded_base_buffer = nullptr;
                decoded_base_color_space.reset();
                decoded_base_decode_ms.reset();
                decoded_base_qp.reset();
            }

            int32_t decodeBaseFrame(const EncodedImage& image,
                                    const uint8_t* base_ptr,
                                    uint32_t base_bytes,
                                    uint32_t w,
                                    uint32_t h,
                                    bool base_key,
                                    int64_t render_time_ms) {
                EncodedImage base_img;
                std::vector<uint8_t> base_copy(static_cast<size_t>(base_bytes) + kBitstreamInputPaddingBytes, 0u);
                if (base_bytes > 0)
                    std::memcpy(base_copy.data(), base_ptr, base_bytes);
                base_img.SetEncodedData(make_ref_counted<AuBuffer>(std::move(base_copy), base_bytes));
                base_img.SetRtpTimestamp(image.RtpTimestamp());
                base_img.ntp_time_ms_ = image.ntp_time_ms_;
                if (const auto* cs = image.ColorSpace())
                    base_img.SetColorSpace(*cs);
                base_img._encodedWidth = w;
                base_img._encodedHeight = h;
                base_img._frameType = base_key ? VideoFrameType::kVideoFrameKey : VideoFrameType::kVideoFrameDelta;
                return base_dec->Decode(base_img, render_time_ms);
            }

            int32_t Decoded(VideoFrame& frame) override {
                Decoded(frame, std::nullopt, std::nullopt);
                return 0;
            }
            void Decoded(VideoFrame& frame, std::optional<int32_t> decode_time_ms, std::optional<uint8_t> qp) override {
                if (!expecting_base_decode || frame.rtp_timestamp() != expected_base_rtp_ts)
                    return;
                ++matched_base_callbacks;
                if (matched_base_callbacks > 1u) {
                    // Reject ambiguous multiple outputs for the same RTP timestamp.
                    clearDecodedBase();
                    return;
                }
                clearDecodedBase();
                auto buf = frame.video_frame_buffer();
                if (!buf)
                    return;
                if (buf->width() <= 0 || buf->height() <= 0 || static_cast<uint32_t>(buf->width()) != expected_base_w ||
                    static_cast<uint32_t>(buf->height()) != expected_base_h) {
                    return;
                }
                decoded_base_decode_ms = decode_time_ms;
                decoded_base_qp = qp;
                if (capture_base_zerocopy) {
                    const int w = buf->width();
                    const int h = buf->height();
                    const int chroma_w = (w + 1) / 2;
                    if (const auto* gpu = driscord::media::detail::GpuFrameBuffer::from(*buf)) {
                        if (!gpu->frame())
                            return;
                    } else if (buf->type() == VideoFrameBuffer::Type::kNV12) {
                        const auto* nv12 = buf->GetNV12();
                        if (!nv12 || !nv12->DataY() || !nv12->DataUV() || nv12->StrideY() < w ||
                            nv12->StrideUV() < chroma_w * 2) {
                            return;
                        }
                    } else if (buf->type() == VideoFrameBuffer::Type::kI420) {
                        const auto* i420 = buf->GetI420();
                        if (!i420 || !i420->DataY() || !i420->DataU() || !i420->DataV() || i420->StrideY() < w ||
                            i420->StrideU() < chroma_w || i420->StrideV() < chroma_w) {
                            return;
                        }
                    } else {
                        auto i420 = buf->ToI420();
                        if (!i420 || i420->width() != w || i420->height() != h || !i420->DataY() || !i420->DataU() ||
                            !i420->DataV() || i420->StrideY() < w || i420->StrideU() < chroma_w ||
                            i420->StrideV() < chroma_w) {
                            return;
                        }
                        buf = std::move(i420);
                    }
                    decoded_base_w = static_cast<uint32_t>(w);
                    decoded_base_h = static_cast<uint32_t>(h);
                    decoded_base_buffer = std::move(buf);
                    decoded_base_color_space = frame.color_space();
                    return;
                }
                const libyuv::YuvConstants* yuv_constants = yuvConstantsForColorSpace(frame.color_space());
                auto convert_nv12 =
                    [&](const uint8_t* y, int y_stride, const uint8_t* uv, int uv_stride, int w, int h) {
                        if (w <= 0 || h <= 0 || !y || !uv || y_stride < w || uv_stride < (w + 1) / 2 * 2)
                            return;
                        decoded_base_bgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                        if (libyuv::NV12ToARGBMatrix(y,
                                                     y_stride,
                                                     uv,
                                                     uv_stride,
                                                     decoded_base_bgra.data(),
                                                     w * 4,
                                                     yuv_constants,
                                                     w,
                                                     h) != 0)
                            return;
                        decoded_base_w = static_cast<uint32_t>(w);
                        decoded_base_h = static_cast<uint32_t>(h);
                    };
                if (const auto* gpu = driscord::media::detail::GpuFrameBuffer::from(*buf)) {
                    if (!gpu->frame())
                        return;
                    const auto pixels = driscord::media::read_back(
                        {.frame = gpu->frame(), .width = gpu->width(), .height = gpu->height()});
                    // Hardware textures can include alignment padding outside the visible frame.
                    if (pixels && pixels->format == driscord::media::DecodedVideoFormat::Nv12 &&
                        pixels->width >= gpu->width() && pixels->height >= gpu->height())
                        convert_nv12(pixels->y,
                                     pixels->y_stride,
                                     pixels->u,
                                     pixels->u_stride,
                                     gpu->width(),
                                     gpu->height());
                    return;
                }
                if (buf->type() == VideoFrameBuffer::Type::kNV12) {
                    if (const auto* nv12 = buf->GetNV12())
                        convert_nv12(nv12->DataY(),
                                     nv12->StrideY(),
                                     nv12->DataUV(),
                                     nv12->StrideUV(),
                                     nv12->width(),
                                     nv12->height());
                    return;
                }
                auto i420 = buf->ToI420();
                if (!i420 || i420->width() != static_cast<int>(expected_base_w) ||
                    i420->height() != static_cast<int>(expected_base_h))
                    return;
                const int w = i420->width();
                const int h = i420->height();
                if (!i420->DataY() || !i420->DataU() || !i420->DataV() || i420->StrideY() < w ||
                    i420->StrideU() < (w + 1) / 2 || i420->StrideV() < (w + 1) / 2)
                    return;
                decoded_base_bgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                if (libyuv::I420ToARGBMatrix(i420->DataY(),
                                             i420->StrideY(),
                                             i420->DataU(),
                                             i420->StrideU(),
                                             i420->DataV(),
                                             i420->StrideV(),
                                             decoded_base_bgra.data(),
                                             w * 4,
                                             yuv_constants,
                                             w,
                                             h) != 0)
                    return;
                decoded_base_w = static_cast<uint32_t>(w);
                decoded_base_h = static_cast<uint32_t>(h);
            }

            bool ensureTileDecoder(uint32_t w, uint32_t h) {
                if (tc_dec && cur_w == w && cur_h == h)
                    return true;
                tc_decoder_destroy(tc_dec);
                tc_dec = tc_decoder_create(w, h);
                if (!tc_dec)
                    return false;
                cur_w = w;
                cur_h = h;
                return true;
            }

        public:
            explicit HybridRtpDecoder(std::unique_ptr<VideoDecoder> h264)
                : base_dec(std::move(h264)) {}

            ~HybridRtpDecoder() override { Release(); }

            bool Configure(const Settings& settings) override {
                if (!base_dec)
                    return false;
                Settings h264_s = settings;
                h264_s.set_codec_type(kVideoCodecH264);
                base_configured = base_dec->Configure(h264_s);
                if (!base_configured)
                    return false;
                base_dec->RegisterDecodeCompleteCallback(this);
                clearDecodedBase();
                cur_epoch = 0;
                last_fid = 0;
                tc_reset_pending = true;
                return true;
            }

            int32_t RegisterDecodeCompleteCallback(DecodedImageCallback* callback) override {
                sink = callback;
                return WEBRTC_VIDEO_CODEC_OK;
            }

            int32_t Release() override {
                if (base_dec && base_configured) {
                    base_dec->RegisterDecodeCompleteCallback(nullptr);
                    base_dec->Release();
                    base_configured = false;
                }
                tc_decoder_destroy(tc_dec);
                tc_dec = nullptr;
                cur_w = cur_h = 0;
                tc_reset_pending = false;
                expecting_base_decode = false;
                capture_base_zerocopy = false;
                expected_base_rtp_ts = 0;
                expected_base_w = 0;
                expected_base_h = 0;
                matched_base_callbacks = 0;
                clearDecodedBase();
                std::vector<uint8_t>().swap(decoded_base_bgra);
                bgra_pool->clear();
                return WEBRTC_VIDEO_CODEC_OK;
            }

            int32_t Decode(const EncodedImage& image, int64_t render_time_ms) override {
                if (!sink || image.size() < kHtcHeaderSize || image.size() > kMaxRtpAccessUnitBytes)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;

                const uint8_t* p = image.data();
                if (get_u32(p + 0) != kHtcMagic || p[4] != kHtcVersion)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;

                const uint8_t flags = p[5];
                const uint8_t base_codec = p[6];
                const uint8_t tile_log2 = p[7];
                const uint32_t w = get_u16(p + 8);
                const uint32_t h = get_u16(p + 10);
                const uint32_t ep = get_u32(p + 12);
                const uint32_t fid = get_u32(p + 16);
                const uint32_t ref_id = get_u32(p + 20);
                const uint32_t base_bytes = get_u32(p + 24);
                const uint32_t tile_bytes = get_u32(p + 28);
                const uint32_t rec_count = get_u32(p + 32);

                /* Strict HTC2 header validation (P1) */
                if ((flags & ~kHtcValidFlags) != 0 || tile_log2 != 6u)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (w == 0 || h == 0 || w > 8192 || h > 8192)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (kHtcHeaderSize + static_cast<size_t>(base_bytes) + static_cast<size_t>(tile_bytes) != image.size())
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                const bool has_base_flag = (flags & kHtcFlagBase) != 0;
                if (has_base_flag != (base_bytes > 0))
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (has_base_flag && base_codec != kHtcBaseH264)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (!has_base_flag && ((flags & kHtcFlagBaseKey) != 0 || base_codec != kHtcBaseNone))
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                const uint32_t total_tiles = tc_tile_cols(w) * tc_tile_rows(h);
                if (rec_count > total_tiles)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                /* P1-3: Validate record_count against TC44 tile payload header */
                if (tile_bytes == 0) {
                    if (rec_count != 0)
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                } else {
                    if (tile_bytes < 24u)
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                    const uint8_t* tc_hdr = p + kHtcHeaderSize + base_bytes;
                    if (get_u32(tc_hdr + 0) != TC_MAGIC)
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                    if (get_u32(tc_hdr + 12) != rec_count)
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                }

                const bool is_reset = (flags & kHtcFlagReset) != 0;
                /* P1-3: RESET with H.264 base MUST carry BASE_KEY; fid MUST be strictly monotonic (+1) */
                if (is_reset && has_base_flag && (flags & kHtcFlagBaseKey) == 0)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (fid == 0)
                    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                if (is_reset) {
                    if (ref_id != 0 || fid != 1u)
                        return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
                } else if (ep != cur_epoch || ref_id != last_fid || fid != last_fid + 1u) {
                    /* Delta chain or monotonic frame_id broken -> trigger standard WebRTC RTCP PLI! */
                    return WEBRTC_VIDEO_CODEC_ERROR;
                }

                // Pure video/bypass AU (tile_bytes == 0): zero-copy fast path.
                if (tile_bytes == 0) {
                    if (!has_base_flag || !base_dec || !base_configured)
                        return WEBRTC_VIDEO_CODEC_ERROR;

                    struct BaseCleanup {
                        HybridRtpDecoder& self;
                        ~BaseCleanup() {
                            self.expecting_base_decode = false;
                            self.capture_base_zerocopy = false;
                            self.expected_base_rtp_ts = 0;
                            self.expected_base_w = 0;
                            self.expected_base_h = 0;
                            self.matched_base_callbacks = 0;
                            self.clearDecodedBase();
                        }
                    } cleanup{*this};

                    clearDecodedBase();
                    expecting_base_decode = true;
                    capture_base_zerocopy = true;
                    expected_base_rtp_ts = image.RtpTimestamp();
                    expected_base_w = w;
                    expected_base_h = h;
                    matched_base_callbacks = 0;
                    const int32_t base_rc = decodeBaseFrame(image,
                                                            p + kHtcHeaderSize,
                                                            base_bytes,
                                                            w,
                                                            h,
                                                            (flags & kHtcFlagBaseKey) != 0,
                                                            render_time_ms);
                    auto base_buf = std::move(decoded_base_buffer);
                    const auto base_color = decoded_base_color_space;
                    const auto base_decode_ms = decoded_base_decode_ms;
                    const auto base_qp = decoded_base_qp;
                    const uint32_t base_w = decoded_base_w;
                    const uint32_t base_h = decoded_base_h;
                    const uint32_t matched = matched_base_callbacks;

                    if (base_rc != WEBRTC_VIDEO_CODEC_OK || matched != 1u || !base_buf || base_w != w || base_h != h)
                        return WEBRTC_VIDEO_CODEC_ERROR;

                    // Release obsolete tile/BGRA/pool memory when transitioning to or resizing video-only frames.
                    const size_t expected_bgra_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
                    if (tc_dec && (cur_w != w || cur_h != h)) {
                        tc_decoder_destroy(tc_dec);
                        tc_dec = nullptr;
                        cur_w = cur_h = 0;
                    }
                    if (!decoded_base_bgra.empty())
                        std::vector<uint8_t>().swap(decoded_base_bgra);
                    bgra_pool->clear_if_size_mismatch(expected_bgra_bytes);

                    // Tile state is now behind the displayed video frame; reset lazily on next tile_bytes > 0.
                    tc_reset_pending = true;
                    cur_epoch = ep;
                    last_fid = fid;

                    auto builder = VideoFrame::Builder()
                                       .set_video_frame_buffer(std::move(base_buf))
                                       .set_rtp_timestamp(image.RtpTimestamp())
                                       .set_ntp_time_ms(image.ntp_time_ms_);
                    if (base_color)
                        builder.set_color_space(*base_color);
                    auto frame = builder.build();
                    sink->Decoded(frame, base_decode_ms, base_qp);
                    return WEBRTC_VIDEO_CODEC_OK;
                }

                bool have_base = false;
                if (has_base_flag) {
                    if (!base_dec || !base_configured)
                        return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
                    struct BaseCleanup {
                        HybridRtpDecoder& self;
                        ~BaseCleanup() {
                            self.expecting_base_decode = false;
                            self.capture_base_zerocopy = false;
                            self.expected_base_rtp_ts = 0;
                            self.expected_base_w = 0;
                            self.expected_base_h = 0;
                            self.matched_base_callbacks = 0;
                            self.clearDecodedBase();
                        }
                    } cleanup{*this};

                    clearDecodedBase();
                    expecting_base_decode = true;
                    capture_base_zerocopy = false;
                    expected_base_rtp_ts = image.RtpTimestamp();
                    expected_base_w = w;
                    expected_base_h = h;
                    matched_base_callbacks = 0;
                    if (decodeBaseFrame(image,
                                        p + kHtcHeaderSize,
                                        base_bytes,
                                        w,
                                        h,
                                        (flags & kHtcFlagBaseKey) != 0,
                                        render_time_ms) != WEBRTC_VIDEO_CODEC_OK ||
                        matched_base_callbacks != 1u || decoded_base_w != w || decoded_base_h != h) {
                        return WEBRTC_VIDEO_CODEC_ERROR;
                    }
                    have_base = true;
                }

                const bool created_tc = (!tc_dec || cur_w != w || cur_h != h);
                if (!ensureTileDecoder(w, h))
                    return WEBRTC_VIDEO_CODEC_MEMORY;
                if (created_tc) {
                    tc_reset_pending = false;
                } else if (is_reset || tc_reset_pending) {
                    tc_decoder_reset(tc_dec);
                    tc_reset_pending = false;
                }

                auto out_pixels = bgra_pool->acquire(static_cast<size_t>(w) * h * 4u);
                const uint8_t* tc_ptr = p + kHtcHeaderSize + base_bytes;
                const int rc = have_base
                                   ? tc_composite_over_base(tc_dec,
                                                            tc_ptr,
                                                            tile_bytes,
                                                            decoded_base_bgra.data(),
                                                            w * 4u,
                                                            out_pixels->data(),
                                                            w * 4u,
                                                            nullptr)
                                   : tc_decode_frame(tc_dec, tc_ptr, tile_bytes, out_pixels->data(), w * 4u, nullptr);
                if (rc != TC_OK)
                    return WEBRTC_VIDEO_CODEC_ERROR; /* Triggers PLI */

                cur_epoch = ep;
                last_fid = fid;

                auto frame = VideoFrame::Builder()
                                 .set_video_frame_buffer(makeBgraFrameBuffer(std::move(out_pixels), w, h, w * 4u))
                                 .set_rtp_timestamp(image.RtpTimestamp())
                                 .set_ntp_time_ms(image.ntp_time_ms_)
                                 .build();
                sink->Decoded(frame, std::nullopt, std::nullopt);
                return WEBRTC_VIDEO_CODEC_OK;
            }

            DecoderInfo GetDecoderInfo() const override {
                return {"HybridTile444", base_dec ? base_dec->GetDecoderInfo().is_hardware_accelerated : false};
            }
            const char* ImplementationName() const override { return "HybridTile444"; }
        };

    } // namespace

    webrtc::scoped_refptr<webrtc::VideoFrameBuffer>
    makeBgraFrameBuffer(std::shared_ptr<const std::vector<uint8_t>> pixels,
                        uint32_t width,
                        uint32_t height,
                        uint32_t stride) {
        if (!pixels || width == 0 || height == 0 || width > 16384 || height > 16384 || stride < width * 4u)
            return nullptr;
        if (pixels->size() < static_cast<size_t>(stride) * height)
            return nullptr;
        return webrtc::make_ref_counted<BgraBuffer>(std::move(pixels), width, height, stride);
    }

    bool getBgraFrameView(const webrtc::VideoFrameBuffer& buffer, BgraFrameView& out) {
        if (buffer.type() != webrtc::VideoFrameBuffer::Type::kNative ||
            buffer.storage_representation() != "screen-bgra") {
            return false;
        }
        const auto& b = static_cast<const BgraBuffer&>(buffer);
        out.data = b.pixels->data();
        out.stride = b.stride;
        out.width = b.w;
        out.height = b.h;
        return true;
    }

    std::unique_ptr<webrtc::VideoEncoder>
    createHybridRtpEncoder(std::unique_ptr<webrtc::VideoEncoder> baseH264Encoder) {
        return std::make_unique<HybridRtpEncoder>(std::move(baseH264Encoder));
    }

    std::unique_ptr<webrtc::VideoDecoder>
    createHybridRtpDecoder(std::unique_ptr<webrtc::VideoDecoder> baseH264Decoder) {
        return std::make_unique<HybridRtpDecoder>(std::move(baseH264Decoder));
    }

    namespace detail {
        std::unique_ptr<webrtc::VideoEncoder>
        createHybridRtpEncoderForTest(std::unique_ptr<webrtc::VideoEncoder> baseH264Encoder,
                                      std::function<void(uint32_t)> on_rates_queued) {
            return std::make_unique<HybridRtpEncoder>(std::move(baseH264Encoder), std::move(on_rates_queued));
        }
    } // namespace detail

} // namespace rdp
