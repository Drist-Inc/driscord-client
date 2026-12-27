#include "media/media_config.hpp"
#include "media/video/camera/video_source.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"
#include "media/video/codecs/hybrid_rtp.hpp"
#include "media/video/screen/capture_preview.hpp"
#include "media/video/screen/dcapture_bridge.hpp"
#include "media/video/screen/video_source.hpp"
#include "media/video/sinks.hpp"

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "api/video_codecs/h264_profile_level_id.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <hwvideo/encoder.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#if defined(__GLIBC__)
extern "C" {
void* __libc_malloc(size_t size);
void* __libc_calloc(size_t nmemb, size_t size);
void* __libc_realloc(void* ptr, size_t size);
void* __libc_memalign(size_t alignment, size_t size);
void __libc_free(void* ptr);
}

namespace {
    std::atomic<bool> g_track_allocs{false};
    std::atomic<uint64_t> g_alloc_count{0};
    std::atomic<uint64_t> g_alloc_bytes{0};

    inline void record_alloc(size_t bytes) noexcept {
        if (g_track_allocs.load(std::memory_order_relaxed)) {
            g_alloc_count.fetch_add(1, std::memory_order_relaxed);
            g_alloc_bytes.fetch_add(bytes, std::memory_order_relaxed);
        }
    }
} // namespace

extern "C" {
__attribute__((visibility("default"))) void* malloc(size_t size) {
    record_alloc(size);
    return __libc_malloc(size);
}

__attribute__((visibility("default"))) void* calloc(size_t nmemb, size_t size) {
    record_alloc(nmemb * size);
    return __libc_calloc(nmemb, size);
}

__attribute__((visibility("default"))) void* realloc(void* ptr, size_t size) {
    record_alloc(size);
    return __libc_realloc(ptr, size);
}

__attribute__((visibility("default"))) int posix_memalign(void** memptr, size_t alignment, size_t size) {
    record_alloc(size);
    void* p = __libc_memalign(alignment, size);
    if (!p)
        return 12; // ENOMEM
    *memptr = p;
    return 0;
}

__attribute__((visibility("default"))) void* aligned_alloc(size_t alignment, size_t size) {
    record_alloc(size);
    return __libc_memalign(alignment, size);
}

__attribute__((visibility("default"))) void* memalign(size_t alignment, size_t size) {
    record_alloc(size);
    return __libc_memalign(alignment, size);
}

__attribute__((visibility("default"))) void free(void* ptr) { __libc_free(ptr); }
}
#else
namespace {
    std::atomic<bool> g_track_allocs{false};
    std::atomic<uint64_t> g_alloc_count{0};
    std::atomic<uint64_t> g_alloc_bytes{0};
} // namespace
#endif

namespace {
    using Clock = std::chrono::steady_clock;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    double process_cpu_us() noexcept {
        struct timespec ts{};
        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0)
            return 0.0;
        return static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) * 1e-3;
    }

    struct BenchResult {
        double median_us = 0.0;
        double cpu_median_us = 0.0;
        double min_us = 0.0;
        double max_us = 0.0;
        double allocs_per_iter = 0.0;
        double bytes_per_iter = 0.0;
    };

    template<typename Fn>
    BenchResult run_bench(int warmup, int iters, int rounds, Fn&& fn) {
        g_track_allocs.store(false, std::memory_order_release);
        for (int i = 0; i < warmup; ++i) fn(i);

        std::vector<double> round_us;
        std::vector<double> round_cpu_us;
        round_us.reserve(static_cast<size_t>(rounds));
        round_cpu_us.reserve(static_cast<size_t>(rounds));

        // Pure timing rounds without allocation-hook atomic updates.
        int step = warmup;
        for (int r = 0; r < rounds; ++r) {
            const double cpu0 = process_cpu_us();
            const auto t0 = Clock::now();
            for (int i = 0; i < iters; ++i) fn(step++);
            const auto t1 = Clock::now();
            const double cpu1 = process_cpu_us();

            const double elapsed_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            round_us.push_back(elapsed_us / static_cast<double>(iters));
            round_cpu_us.push_back((cpu1 - cpu0) / static_cast<double>(iters));
        }

        // Separate allocation accounting pass.
        g_alloc_count.store(0, std::memory_order_relaxed);
        g_alloc_bytes.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_release);
        for (int i = 0; i < iters; ++i) fn(step++);
        g_track_allocs.store(false, std::memory_order_release);

        std::sort(round_us.begin(), round_us.end());
        std::sort(round_cpu_us.begin(), round_cpu_us.end());
        return BenchResult{
            .median_us = round_us[round_us.size() / 2],
            .cpu_median_us = round_cpu_us[round_cpu_us.size() / 2],
            .min_us = round_us.front(),
            .max_us = round_us.back(),
            .allocs_per_iter =
                static_cast<double>(g_alloc_count.load(std::memory_order_relaxed)) / static_cast<double>(iters),
            .bytes_per_iter =
                static_cast<double>(g_alloc_bytes.load(std::memory_order_relaxed)) / static_cast<double>(iters),
        };
    }

    void print_row(const char* name, const BenchResult& r) {
        std::printf("%-52s | wall=%8.2f us | cpu=%8.2f us | min=%8.2f max=%8.2f | allocs=%5.2f | bytes=%10.0f\n",
                    name,
                    r.median_us,
                    r.cpu_median_us,
                    r.min_us,
                    r.max_us,
                    r.allocs_per_iter,
                    r.bytes_per_iter);
        std::fflush(stdout);
    }

    class NullVideoSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    public:
        void OnFrame(const webrtc::VideoFrame& frame) override {
            ++frames;
            last_width = frame.width();
            last_height = frame.height();
        }
        uint64_t frames = 0;
        int last_width = 0;
        int last_height = 0;
    };

    class NullEncodedCallback final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
            ++encoded;
            total_bytes += image.size();
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override {}
        uint64_t encoded = 0;
        uint64_t total_bytes = 0;
    };

    class FastFakeHwBackend final : public ::hwvideo::EncoderBackend {
    public:
        explicit FastFakeHwBackend(bool async_mode, size_t packet_bytes = 16384)
            : async_(async_mode)
            , payload_(packet_bytes, 0x42) {
            if (payload_.size() >= 6) {
                payload_[0] = 0;
                payload_[1] = 0;
                payload_[2] = 0;
                payload_[3] = 1;
                payload_[4] = 0x41;
                payload_[5] = 0x9A;
            }
        }

        bool native_input(const ::hwvideo::FrameInput&) const override { return false; }

        bool deliver_later(::hwvideo::EncodedOutput output) override {
            if (!async_)
                return false;
            output_ = std::move(output);
            return true;
        }

        std::expected<void, ::hwvideo::EncoderFault> open(const ::hwvideo::EncoderSettings&) override { return {}; }

        std::expected<::hwvideo::EncodedPacket, ::hwvideo::EncoderFault>
        encode(const ::hwvideo::FrameInput& input, uint32_t timestamp, bool force_key) override {
            if (input.i420)
                checksum += input.i420->y[0];
            ::hwvideo::EncodedPacket pkt;
            pkt.data = payload_;
            if (force_key && pkt.data.size() >= 5)
                pkt.data[4] = 0x65;
            pkt.key = force_key;
            if (async_ && output_) {
                output_(timestamp, std::move(pkt));
                return ::hwvideo::EncodedPacket{};
            }
            return pkt;
        }

        std::expected<::hwvideo::RateChange, ::hwvideo::EncoderFault> set_rates(uint32_t, double) override {
            return ::hwvideo::RateChange::Applied;
        }

        void close() override {}
        std::string name() const override { return "FakeHwVideo / H.264"; }
        bool trusted_rate_control() const override { return true; }

        uint64_t checksum = 0;

    private:
        bool async_;
        std::vector<uint8_t> payload_;
        ::hwvideo::EncodedOutput output_;
    };

    std::vector<uint8_t> make_bgra(int w, int h, uint8_t seed) {
        std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        for (int y = 0; y < h; ++y) {
            uint8_t* row = buf.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            for (int x = 0; x < w; ++x) {
                row[x * 4 + 0] = static_cast<uint8_t>((x + y + seed) & 0xFF);
                row[x * 4 + 1] = static_cast<uint8_t>((x * 3 + y + seed) & 0xFF);
                row[x * 4 + 2] = static_cast<uint8_t>((x + y * 5 + seed) & 0xFF);
                row[x * 4 + 3] = 255;
            }
        }
        return buf;
    }

    webrtc::scoped_refptr<webrtc::I420Buffer> make_i420(int w, int h, uint8_t seed) {
        auto buf = webrtc::I420Buffer::Create(w, h);
        std::memset(buf->MutableDataY(), static_cast<int>(100 + (seed & 31)), static_cast<size_t>(buf->StrideY()) * h);
        std::memset(buf->MutableDataU(), 110, static_cast<size_t>(buf->StrideU()) * ((h + 1) / 2));
        std::memset(buf->MutableDataV(), 140, static_cast<size_t>(buf->StrideV()) * ((h + 1) / 2));
        return buf;
    }

    webrtc::scoped_refptr<webrtc::NV12Buffer> make_nv12(int w, int h, uint8_t seed) {
        auto buf = webrtc::NV12Buffer::Create(w, h);
        std::memset(buf->MutableDataY(), static_cast<int>(100 + (seed & 31)), static_cast<size_t>(buf->StrideY()) * h);
        std::memset(buf->MutableDataUV(), 128, static_cast<size_t>(buf->StrideUV()) * ((h + 1) / 2));
        return buf;
    }

    void require(bool cond, const char* msg) {
        if (!cond) {
            std::fprintf(stderr, "Benchmark assertion failed: %s\n", msg);
            std::abort();
        }
    }
} // namespace

int main(int argc, char** argv) {
    int rounds = 7;
    std::string filter;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--rounds" && i + 1 < argc)
            rounds = std::max(1, std::atoi(argv[++i]));
        else if (std::string_view(argv[i]) == "--filter" && i + 1 < argc)
            filter = argv[++i];
    }

    auto want = [&](const char* name) {
        return filter.empty() || std::string_view(name).find(filter) != std::string_view::npos;
    };

    std::printf("=== Driscord Core Video & Capture Benchmark (rounds=%d) ===\n", rounds);

    // Warm up CPU governor before timed benchmarks.
    {
        volatile uint64_t spin = 0;
        const auto until = Clock::now() + std::chrono::milliseconds(150);
        while (Clock::now() < until) spin = spin * 6364136223846793005ULL + 1;
    }

    // 1. DesktopVideoSource, dcapture_bridge, capture_preview at 1080p60 & 1440p60
    for (const auto [w, h, label] : {std::tuple{1920, 1080, "1080p60"}, std::tuple{2560, 1440, "1440p60"}}) {
        const std::array<std::vector<uint8_t>, 3> bgras{make_bgra(w, h, 1), make_bgra(w, h, 2), make_bgra(w, h, 3)};
        const int stride = w * 4;
        const int64_t step_us = 1'000'000 / 60;

        {
            const std::string name = std::string("DesktopVideoSource.submit_bgra ") + label + " (no preview)";
            if (want(name.c_str())) {
                auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {},
                                                                           [] {},
                                                                           DesktopVideoSource::PausedCallback{},
                                                                           DesktopVideoSource::PreviewCallback{},
                                                                           DesktopVideoSource::GpuDeviceProvider{},
                                                                           DesktopVideoSource::AdapterProvider{},
                                                                           60);
                NullVideoSink sink;
                static_cast<webrtc::VideoTrackSourceInterface*>(source.get())
                    ->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
                uint64_t submitted = 0;
                const auto r = run_bench(10, 60, rounds, [&](int i) {
                    const bool ok = source->submit_bgra(bgras[static_cast<size_t>(i % 3)],
                                                        w,
                                                        h,
                                                        stride,
                                                        1'000'000 + static_cast<int64_t>(i) * step_us);
                    require(ok, "submit_bgra must succeed");
                    ++submitted;
                });
                require(sink.frames == submitted && sink.last_width == w && sink.last_height == h,
                        "sink delivery count mismatch");
                static_cast<webrtc::VideoTrackSourceInterface*>(source.get())->RemoveSink(&sink);
                print_row(name.c_str(), r);
            }
        }

        {
            const std::string name = std::string("DesktopVideoSource.submit_bgra ") + label + " (preview 720p30)";
            if (want(name.c_str())) {
                VideoFrameView held_preview;
                uint64_t previews = 0;
                auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {},
                                                                           [] {},
                                                                           [](bool) {},
                                                                           [&](PreviewMode, VideoFrameView frame) {
                                                                               held_preview = std::move(frame);
                                                                               ++previews;
                                                                           },
                                                                           DesktopVideoSource::GpuDeviceProvider{},
                                                                           DesktopVideoSource::AdapterProvider{},
                                                                           60);
                source->set_preview_enabled(true, false);
                source->set_local_preview_fps(30);
                NullVideoSink sink;
                static_cast<webrtc::VideoTrackSourceInterface*>(source.get())
                    ->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
                uint64_t submitted = 0;
                const auto r = run_bench(10, 60, rounds, [&](int i) {
                    const bool ok = source->submit_bgra(bgras[static_cast<size_t>(i % 3)],
                                                        w,
                                                        h,
                                                        stride,
                                                        1'000'000 + static_cast<int64_t>(i) * step_us);
                    require(ok, "submit_bgra preview must succeed");
                    ++submitted;
                });
                require(sink.frames == submitted && previews >= submitted / 3, "preview delivery count mismatch");
                static_cast<webrtc::VideoTrackSourceInterface*>(source.get())->RemoveSink(&sink);
                print_row(name.c_str(), r);
            }
        }

        {
            const std::string name = std::string("dcapture_bridge.clone_cpu_frame ") + label;
            if (want(name.c_str())) {
                std::array<std::shared_ptr<std::vector<uint8_t>>, 3> owned_pixels{
                    std::make_shared<std::vector<uint8_t>>(bgras[0]),
                    std::make_shared<std::vector<uint8_t>>(bgras[1]),
                    std::make_shared<std::vector<uint8_t>>(bgras[2]),
                };
                const auto r = run_bench(5, 30, rounds, [&](int i) {
                    const auto& buf = owned_pixels[static_cast<size_t>(i % 3)];
                    ::dcapture::CpuBgraSurface surface{
                        .data = buf->data(),
                        .stride = stride,
                        .width = w,
                        .height = h,
                    };
                    ::dcapture::CapturedFrame cap_frame{};
                    cap_frame.surface = surface;
                    cap_frame.keep_alive = buf;
                    auto cloned = clone_dcapture_cpu_frame(surface, cap_frame);
                    require(cloned.has_value(), "clone_dcapture_cpu_frame failed");
                });
                print_row(name.c_str(), r);
            }
        }

        {
            const std::string name = std::string("capture_preview.copy_bgra same-size ") + label;
            if (want(name.c_str())) {
                std::vector<uint8_t> dst(bgras[0].size());
                const auto r = run_bench(5, 30, rounds, [&](int i) {
                    const BgraVideoFrameView src{
                        .data = bgras[static_cast<size_t>(i % 3)].data(),
                        .stride = stride,
                        .width = w,
                        .height = h,
                        .timestamp_us = 0,
                        .keep_alive = {},
                    };
                    require(copy_or_scale_bgra(src, dst.data(), stride, w, h), "copy_or_scale_bgra failed");
                });
                print_row(name.c_str(), r);
            }
        }
    }

    // 2. CameraVideoSource::submit (I420/YV12/NV12/RGBA adapted 1080p->720p)
    {
        constexpr int w = 1920;
        constexpr int h = 1080;
        const auto i420 = make_i420(w, h, 1);
        const auto nv12 = make_nv12(w, h, 1);
        const auto rgba = make_bgra(w, h, 1);

        struct CamCase {
            const char* name;
            CameraFrameView view;
        };
        const std::vector<CamCase> cases{
            {
                "CameraVideoSource.submit I420 1080p->720p adapt",
                CameraFrameView{
                    .format = CameraPixelFormat::I420,
                    .width = w,
                    .height = h,
                    .planes = {i420->DataY(), i420->DataU(), i420->DataV()},
                    .strides = {i420->StrideY(), i420->StrideU(), i420->StrideV()},
                    .plane_sizes = {static_cast<size_t>(i420->StrideY()) * h,
                                    static_cast<size_t>(i420->StrideU()) * (h / 2),
                                    static_cast<size_t>(i420->StrideV()) * (h / 2)},
                },
            },
            {
                "CameraVideoSource.submit YV12 1080p->720p adapt",
                CameraFrameView{
                    .format = CameraPixelFormat::Yv12,
                    .width = w,
                    .height = h,
                    .planes = {i420->DataY(), i420->DataV(), i420->DataU()},
                    .strides = {i420->StrideY(), i420->StrideV(), i420->StrideU()},
                    .plane_sizes = {static_cast<size_t>(i420->StrideY()) * h,
                                    static_cast<size_t>(i420->StrideV()) * (h / 2),
                                    static_cast<size_t>(i420->StrideU()) * (h / 2)},
                },
            },
            {
                "CameraVideoSource.submit NV12 1080p->720p adapt",
                CameraFrameView{
                    .format = CameraPixelFormat::Nv12,
                    .width = w,
                    .height = h,
                    .planes = {nv12->DataY(), nv12->DataUV()},
                    .strides = {nv12->StrideY(), nv12->StrideUV()},
                    .plane_sizes = {static_cast<size_t>(nv12->StrideY()) * h,
                                    static_cast<size_t>(nv12->StrideUV()) * (h / 2)},
                },
            },
            {
                "CameraVideoSource.submit RGBA 1080p->720p adapt",
                CameraFrameView{
                    .format = CameraPixelFormat::Rgba,
                    .width = w,
                    .height = h,
                    .planes = {rgba.data()},
                    .strides = {w * 4},
                    .plane_sizes = {rgba.size()},
                },
            },
        };

        for (const auto& c : cases) {
            if (!want(c.name))
                continue;
            auto source = webrtc::make_ref_counted<CameraVideoSource>(1280 * 720, 1'000'000);
            NullVideoSink sink;
            static_cast<webrtc::VideoTrackSourceInterface*>(source.get())
                ->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
            uint64_t submitted = 0;
            const auto r = run_bench(10, 60, rounds, [&](int) {
                require(source->submit(c.view), "CameraVideoSource::submit failed");
                ++submitted;
            });
            require(sink.frames == submitted && sink.last_width == 1280 && sink.last_height == 720,
                    "CameraVideoSource adapted delivery mismatch");
            static_cast<webrtc::VideoTrackSourceInterface*>(source.get())->RemoveSink(&sink);
            print_row(c.name, r);
        }
    }

    // 3. HardwareEncoder + HwVideoEncoderBridge hotpath (sync & async, I420 & NV12 input at 1080p60 & 1440p60)
    for (const auto [w, h, label] : {std::tuple{1920, 1080, "1080p60"}, std::tuple{2560, 1440, "1440p60"}}) {
        const auto i420 = make_i420(w, h, 1);
        const auto nv12 = make_nv12(w, h, 1);
        const auto format = webrtc::CreateH264Format(webrtc::H264Profile::kProfileConstrainedBaseline,
                                                     webrtc::H264Level::kLevel4_1,
                                                     "1");

        for (const bool async_mode : {false, true}) {
            for (const bool use_nv12 : {false, true}) {
                const std::string name = std::string("HardwareEncoder+Bridge ") + (async_mode ? "async " : "sync  ") +
                                         (use_nv12 ? "NV12 " : "I420 ") + label;
                if (!want(name.c_str()))
                    continue;
                auto hardware = std::make_shared<HardwareEncoding>(
                    []() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return std::unexpected("no GPU"); },
                    true);
                auto encoder = create_hardware_encoder(
                    format,
                    hardware,
                    [async_mode] {
                        return wrap_hwvideo_encoder(std::make_shared<FastFakeHwBackend>(async_mode, 65536));
                    },
                    RateControlFps::Configured);
                NullEncodedCallback cb;
                encoder->RegisterEncodeCompleteCallback(&cb);
                webrtc::VideoCodec codec{};
                codec.codecType = webrtc::kVideoCodecH264;
                codec.width = static_cast<uint16_t>(w);
                codec.height = static_cast<uint16_t>(h);
                codec.maxFramerate = 60;
                codec.startBitrate = 8000;
                codec.maxBitrate = 12000;
                codec.mode = webrtc::VideoCodecMode::kScreensharing;
                const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 2, 1200};
                require(encoder->InitEncode(&codec, settings) == WEBRTC_VIDEO_CODEC_OK, "InitEncode failed");

                webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buf =
                    use_nv12 ? webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(nv12)
                             : webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(i420);

                const int iters = use_nv12 ? 60 : 200;
                uint64_t submitted = 0;
                const auto r = run_bench(10, iters, rounds, [&](int i) {
                    const auto frame = webrtc::VideoFrame::Builder()
                                           .set_video_frame_buffer(buf)
                                           .set_rtp_timestamp(static_cast<uint32_t>((i + 1) * 1500))
                                           .set_timestamp_us(static_cast<int64_t>(i) * 16667)
                                           .build();
                    require(encoder->Encode(frame, nullptr) == WEBRTC_VIDEO_CODEC_OK, "Encode failed");
                    ++submitted;
                });
                require(cb.encoded == submitted, "Encoded delivery count mismatch");
                encoder->Release();
                print_row(name.c_str(), r);
            }
        }
    }

    // 4. HYBRIDTILE1 RTP encode & decode (1080p60 & 1440p60)
    struct NullBaseVideoEncoder final : webrtc::VideoEncoder {
        webrtc::EncodedImageCallback* cb = nullptr;
        int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
        int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* callback) override {
            cb = callback;
            return WEBRTC_VIDEO_CODEC_OK;
        }
        int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
            if (!cb)
                return WEBRTC_VIDEO_CODEC_OK;
            static constexpr uint8_t kMinimalNal[] = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x00};
            auto buf = webrtc::EncodedImageBuffer::Create(kMinimalNal, sizeof(kMinimalNal));
            webrtc::EncodedImage img;
            img.SetEncodedData(buf);
            img.SetRtpTimestamp(frame.rtp_timestamp());
            img._encodedWidth = static_cast<uint32_t>(frame.width());
            img._encodedHeight = static_cast<uint32_t>(frame.height());
            img._frameType = (types && !types->empty() && (*types)[0] == webrtc::VideoFrameType::kVideoFrameKey)
                                 ? webrtc::VideoFrameType::kVideoFrameKey
                                 : webrtc::VideoFrameType::kVideoFrameDelta;
            cb->OnEncodedImage(img, nullptr);
            return WEBRTC_VIDEO_CODEC_OK;
        }
        void SetRates(const RateControlParameters&) override {}
        EncoderInfo GetEncoderInfo() const override {
            EncoderInfo info;
            info.implementation_name = "NullBaseH264";
            return info;
        }
    };

    struct NullBaseVideoDecoder final : webrtc::VideoDecoder {
        webrtc::DecodedImageCallback* cb = nullptr;
        webrtc::scoped_refptr<webrtc::I420Buffer> frame_buf;
        int w = 0;
        int h = 0;
        bool Configure(const Settings&) override { return true; }
        int32_t Decode(const webrtc::EncodedImage& input, int64_t) override {
            if (!cb)
                return WEBRTC_VIDEO_CODEC_OK;
            const int fw = input._encodedWidth > 0 ? static_cast<int>(input._encodedWidth) : std::max(w, 64);
            const int fh = input._encodedHeight > 0 ? static_cast<int>(input._encodedHeight) : std::max(h, 64);
            if (!frame_buf || w != fw || h != fh) {
                w = fw;
                h = fh;
                frame_buf = make_i420(w, h, 3);
            }
            auto vf = webrtc::VideoFrame::Builder()
                          .set_video_frame_buffer(frame_buf)
                          .set_rtp_timestamp(input.RtpTimestamp())
                          .build();
            cb->Decoded(vf);
            return WEBRTC_VIDEO_CODEC_OK;
        }
        int32_t RegisterDecodeCompleteCallback(webrtc::DecodedImageCallback* callback) override {
            cb = callback;
            return WEBRTC_VIDEO_CODEC_OK;
        }
        int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
    };

    struct CaptureEncodedCallback final : webrtc::EncodedImageCallback {
        std::vector<uint8_t> last_payload;
        webrtc::VideoFrameType last_type = webrtc::VideoFrameType::kVideoFrameDelta;
        uint32_t last_w = 0;
        uint32_t last_h = 0;
        uint64_t count = 0;
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
            if (image.size() > 0 && image.data() != nullptr) {
                last_payload.assign(image.data(), image.data() + image.size());
            }
            last_type = image._frameType;
            last_w = image._encodedWidth;
            last_h = image._encodedHeight;
            ++count;
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override {}
    };

    struct NullDecodedCallback final : webrtc::DecodedImageCallback {
        uint64_t frames = 0;
        int32_t Decoded(webrtc::VideoFrame&) override {
            ++frames;
            return 0;
        }
        void Decoded(webrtc::VideoFrame&, std::optional<int32_t>, std::optional<uint8_t>) override { ++frames; }
    };

    for (const auto [w, h, label] : {std::tuple{1920, 1080, "1080p60"}, std::tuple{2560, 1440, "1440p60"}}) {
        const std::string enc_name = std::string("HybridRtp.encode_delta_ui ") + label;
        const std::string dec_name = std::string("HybridRtp.decode_delta_ui ") + label;
        if (!want(enc_name.c_str()) && !want(dec_name.c_str()))
            continue;

        const uint32_t stride = static_cast<uint32_t>(w) * 4;
        auto base_pixels = std::make_shared<std::vector<uint8_t>>(make_bgra(w, h, 10));
        auto alt_pixels = std::make_shared<std::vector<uint8_t>>(*base_pixels);
        // Modify ~15% of the screen (simulated UI/scroll region) between frames.
        const int dirty_h = h / 4;
        for (int y = h / 4; y < h / 4 + dirty_h; ++y) {
            uint8_t* row = alt_pixels->data() + static_cast<size_t>(y) * stride;
            for (int x = w / 6; x < (w * 5) / 6; ++x) {
                row[x * 4 + 0] ^= 0x37;
                row[x * 4 + 1] ^= 0x55;
                row[x * 4 + 2] ^= 0x19;
            }
        }
        auto buf_a = rdp::makeBgraFrameBuffer(base_pixels, static_cast<uint32_t>(w), static_cast<uint32_t>(h), stride);
        auto buf_b = rdp::makeBgraFrameBuffer(alt_pixels, static_cast<uint32_t>(w), static_cast<uint32_t>(h), stride);

        auto encoder = rdp::createHybridRtpEncoder(std::make_unique<NullBaseVideoEncoder>());
        CaptureEncodedCallback enc_cb;
        encoder->RegisterEncodeCompleteCallback(&enc_cb);

        webrtc::VideoCodec codec{};
        codec.codecType = webrtc::kVideoCodecGeneric;
        codec.width = static_cast<uint16_t>(w);
        codec.height = static_cast<uint16_t>(h);
        codec.maxFramerate = 60;
        codec.startBitrate = 12000;
        codec.maxBitrate = 20000;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        const webrtc::VideoEncoder::Settings enc_settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        require(encoder->InitEncode(&codec, enc_settings) == WEBRTC_VIDEO_CODEC_OK, "HybridRtp InitEncode failed");

        auto decoder = rdp::createHybridRtpDecoder(std::make_unique<NullBaseVideoDecoder>());
        NullDecodedCallback dec_cb;
        decoder->RegisterDecodeCompleteCallback(&dec_cb);
        webrtc::VideoDecoder::Settings dec_settings;
        dec_settings.set_codec_type(webrtc::kVideoCodecGeneric);
        require(decoder->Configure(dec_settings), "HybridRtp Configure failed");

        // Prime keyframe so subsequent frames are delta TC44 updates.
        const std::vector<webrtc::VideoFrameType> key_types{webrtc::VideoFrameType::kVideoFrameKey};
        const std::vector<webrtc::VideoFrameType> delta_types{webrtc::VideoFrameType::kVideoFrameDelta};
        auto kf = webrtc::VideoFrame::Builder().set_video_frame_buffer(buf_a).set_rtp_timestamp(1500).build();
        require(encoder->Encode(kf, &key_types) == WEBRTC_VIDEO_CODEC_OK && !enc_cb.last_payload.empty(),
                "HybridRtp keyframe encode failed");
        {
            webrtc::EncodedImage key_img;
            key_img.SetEncodedData(
                webrtc::EncodedImageBuffer::Create(enc_cb.last_payload.data(), enc_cb.last_payload.size()));
            key_img.SetRtpTimestamp(1500);
            key_img._encodedWidth = static_cast<uint32_t>(w);
            key_img._encodedHeight = static_cast<uint32_t>(h);
            key_img._frameType = webrtc::VideoFrameType::kVideoFrameKey;
            require(decoder->Decode(key_img, 0) == WEBRTC_VIDEO_CODEC_OK, "HybridRtp keyframe decode failed");
        }

        // Produce a monotonic sequence of encoded delta AUs for decode benchmarking.
        const int decode_iters = 20;
        const int decode_warmup = 4;
        // run_bench executes warmup + rounds*iters + 1 extra allocation-accounting pass of iters.
        const int total_delta_aus = decode_warmup + decode_iters * (rounds + 1) + 4;
        std::vector<std::vector<uint8_t>> delta_aus;
        delta_aus.reserve(static_cast<size_t>(total_delta_aus));
        for (int k = 0; k < total_delta_aus; ++k) {
            auto df = webrtc::VideoFrame::Builder()
                          .set_video_frame_buffer((k & 1) ? buf_a : buf_b)
                          .set_rtp_timestamp(static_cast<uint32_t>((k + 2) * 1500))
                          .build();
            require(encoder->Encode(df, &delta_types) == WEBRTC_VIDEO_CODEC_OK && !enc_cb.last_payload.empty(),
                    "HybridRtp delta encode failed");
            delta_aus.push_back(enc_cb.last_payload);
        }

        if (want(enc_name.c_str())) {
            const auto r = run_bench(4, 20, rounds, [&](int i) {
                auto df = webrtc::VideoFrame::Builder()
                              .set_video_frame_buffer((i & 1) ? buf_a : buf_b)
                              .set_rtp_timestamp(static_cast<uint32_t>((i + total_delta_aus + 10) * 1500))
                              .build();
                require(encoder->Encode(df, &delta_types) == WEBRTC_VIDEO_CODEC_OK, "HybridRtp delta encode failed");
            });
            print_row(enc_name.c_str(), r);
        }

        if (want(dec_name.c_str())) {
            int decode_idx = 0;
            const auto r = run_bench(decode_warmup, decode_iters, rounds, [&](int) {
                const int idx = decode_idx++;
                const auto& au = delta_aus[static_cast<size_t>(idx)];
                webrtc::EncodedImage img;
                img.SetEncodedData(webrtc::EncodedImageBuffer::Create(au.data(), au.size()));
                img.SetRtpTimestamp(static_cast<uint32_t>((idx + 2) * 1500));
                img._encodedWidth = static_cast<uint32_t>(w);
                img._encodedHeight = static_cast<uint32_t>(h);
                img._frameType = webrtc::VideoFrameType::kVideoFrameDelta;
                require(decoder->Decode(img, 0) == WEBRTC_VIDEO_CODEC_OK, "HybridRtp delta decode failed");
            });
            print_row(dec_name.c_str(), r);
        }

        decoder->Release();
        encoder->Release();
    }

    return 0;
}
