#include "media/CameraEffects.h"
#include "media/CameraFrames.h"
#include "media/FusedVideoOutput.h"
#include "media/VideoSinks.h"

#include "third_party/libyuv/include/libyuv/convert.h"
#include "third_party/libyuv/include/libyuv/convert_from.h"
#include "third_party/libyuv/include/libyuv/convert_from_argb.h"

#include <dseg/compositor.hpp>
#include <dseg/segmenter.hpp>

#include <QAbstractVideoBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <span>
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
        return 12;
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

    double process_cpu_us() noexcept {
        struct timespec ts{};
        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0)
            return 0.0;
        return static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) * 1e-3;
    }

    void require(bool cond, const char* msg) {
        if (!cond) {
            std::fprintf(stderr, "Benchmark assertion failed: %s\n", msg);
            std::abort();
        }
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

        // Dedicated allocation pass with hook enabled.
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
        std::printf("%-54s | wall=%9.2f us | cpu=%9.2f us | min=%8.2f max=%8.2f | allocs=%6.2f | bytes=%10.0f\n",
                    name,
                    r.median_us,
                    r.cpu_median_us,
                    r.min_us,
                    r.max_us,
                    r.allocs_per_iter,
                    r.bytes_per_iter);
        std::fflush(stdout);
    }

    struct RawFrameTemplate {
        int width = 0;
        int height = 0;
        QVideoFrameFormat format;
        std::vector<uint8_t> plane0;
        std::vector<uint8_t> plane1;
        std::vector<uint8_t> plane2;
        int stride0 = 0;
        int stride1 = 0;
        int stride2 = 0;
        int planes = 1;
    };

    class TemplateVideoBuffer final : public QAbstractVideoBuffer {
    public:
        explicit TemplateVideoBuffer(const RawFrameTemplate& tpl)
            : m_tpl(tpl) {}

        MapData map(QVideoFrame::MapMode mode) override {
            if (mode != QVideoFrame::ReadOnly)
                return {};
            MapData d;
            d.planeCount = m_tpl.planes;
            d.data[0] = const_cast<uchar*>(m_tpl.plane0.data());
            d.bytesPerLine[0] = m_tpl.stride0;
            d.dataSize[0] = static_cast<int>(m_tpl.plane0.size());
            if (m_tpl.planes >= 2) {
                d.data[1] = const_cast<uchar*>(m_tpl.plane1.data());
                d.bytesPerLine[1] = m_tpl.stride1;
                d.dataSize[1] = static_cast<int>(m_tpl.plane1.size());
            }
            if (m_tpl.planes >= 3) {
                d.data[2] = const_cast<uchar*>(m_tpl.plane2.data());
                d.bytesPerLine[2] = m_tpl.stride2;
                d.dataSize[2] = static_cast<int>(m_tpl.plane2.size());
            }
            return d;
        }

        QVideoFrameFormat format() const override { return m_tpl.format; }

    private:
        const RawFrameTemplate& m_tpl;
    };

    // Shared portrait BGRA image so NV12, YUYV, I420, and BGRA represent identical scene content.
    std::vector<uint8_t> make_portrait_bgra(int w, int h, int shift) {
        std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            uint8_t* row = bgra.data() + static_cast<size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x) {
                const int cx = x - (w / 2 + shift * 8);
                const int cy = y - h / 2;
                const bool torso = (std::abs(cx) < w / 5 && y > h / 3);
                const bool head = (cx * cx + (cy + h / 6) * (cy + h / 6) < (h / 5) * (h / 5));
                if (torso || head) {
                    row[x * 4 + 0] = static_cast<uint8_t>(110 + ((x + y) & 31));
                    row[x * 4 + 1] = static_cast<uint8_t>(150 + ((x * 2) & 31));
                    row[x * 4 + 2] = static_cast<uint8_t>(200 + ((y * 2) & 31));
                } else {
                    row[x * 4 + 0] = static_cast<uint8_t>(40 + (x & 31));
                    row[x * 4 + 1] = static_cast<uint8_t>(60 + (y & 31));
                    row[x * 4 + 2] = static_cast<uint8_t>(30 + ((x + y) & 31));
                }
                row[x * 4 + 3] = 255;
            }
        }
        return bgra;
    }

    RawFrameTemplate
    make_template_from_bgra(const std::vector<uint8_t>& bgra, int w, int h, QVideoFrameFormat::PixelFormat fmt) {
        RawFrameTemplate tpl;
        tpl.width = w;
        tpl.height = h;
        tpl.format = QVideoFrameFormat(QSize(w, h), fmt);
        tpl.format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        tpl.format.setColorRange(QVideoFrameFormat::ColorRange_Video);

        if (fmt == QVideoFrameFormat::Format_BGRA8888) {
            tpl.planes = 1;
            tpl.stride0 = w * 4;
            tpl.plane0 = bgra;
            return tpl;
        }
        if (fmt == QVideoFrameFormat::Format_RGBA8888) {
            tpl.planes = 1;
            tpl.stride0 = w * 4;
            tpl.plane0.resize(bgra.size());
            require(libyuv::ARGBToABGR(bgra.data(), w * 4, tpl.plane0.data(), w * 4, w, h) == 0, "ARGBToABGR failed");
            return tpl;
        }

        // Convert BGRA -> I420 BT.709 limited first, then derive NV12 / YUYV / I420.
        std::vector<uint8_t> y(static_cast<size_t>(w) * h);
        std::vector<uint8_t> u(static_cast<size_t>(w / 2) * (h / 2));
        std::vector<uint8_t> v(static_cast<size_t>(w / 2) * (h / 2));
        require(libyuv::ARGBToI420Matrix(bgra.data(),
                                         w * 4,
                                         y.data(),
                                         w,
                                         u.data(),
                                         w / 2,
                                         v.data(),
                                         w / 2,
                                         &libyuv::kArgbH709Constants,
                                         w,
                                         h) == 0,
                "ARGBToI420Matrix failed");

        if (fmt == QVideoFrameFormat::Format_YUV420P) {
            tpl.planes = 3;
            tpl.stride0 = w;
            tpl.stride1 = w / 2;
            tpl.stride2 = w / 2;
            tpl.plane0 = std::move(y);
            tpl.plane1 = std::move(u);
            tpl.plane2 = std::move(v);
        } else if (fmt == QVideoFrameFormat::Format_NV12) {
            tpl.planes = 2;
            tpl.stride0 = w;
            tpl.stride1 = w;
            tpl.plane0.resize(static_cast<size_t>(w) * h);
            tpl.plane1.resize(static_cast<size_t>(w) * (h / 2));
            require(libyuv::I420ToNV12(y.data(),
                                       w,
                                       u.data(),
                                       w / 2,
                                       v.data(),
                                       w / 2,
                                       tpl.plane0.data(),
                                       w,
                                       tpl.plane1.data(),
                                       w,
                                       w,
                                       h) == 0,
                    "I420ToNV12 failed");
        } else if (fmt == QVideoFrameFormat::Format_YUYV) {
            tpl.planes = 1;
            tpl.stride0 = w * 2;
            tpl.plane0.resize(static_cast<size_t>(w) * h * 2);
            require(libyuv::I420ToYUY2(y.data(), w, u.data(), w / 2, v.data(), w / 2, tpl.plane0.data(), w * 2, w, h) ==
                        0,
                    "I420ToYUY2 failed");
        }
        return tpl;
    }

    QVideoFrame fresh_video_frame(const RawFrameTemplate& tpl) {
        return QVideoFrame(std::make_unique<TemplateVideoBuffer>(tpl));
    }

    QImage make_background_image(int w, int h) {
        QImage img(w, h, QImage::Format_RGBA8888);
        for (int y = 0; y < h; ++y) {
            uchar* row = img.scanLine(y);
            for (int x = 0; x < w; ++x) {
                row[x * 4 + 0] = static_cast<uchar>((x * 2) & 0xFF);
                row[x * 4 + 1] = static_cast<uchar>((y * 2) & 0xFF);
                row[x * 4 + 2] = 128;
                row[x * 4 + 3] = 255;
            }
        }
        return img;
    }

    bool wait_ready(CameraEffects& effects) {
        const auto deadline = Clock::now() + std::chrono::seconds(10);
        while (effects.loading() && Clock::now() < deadline) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        return !effects.loading() && effects.error().isEmpty();
    }
} // namespace

int main(int argc, char** argv) {
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);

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

    std::printf("=== Driscord App Video & CameraEffects Benchmark (rounds=%d) ===\n", rounds);

    // Warm up CPU governor before timed benchmarks.
    {
        volatile uint64_t spin = 0;
        const auto until = Clock::now() + std::chrono::milliseconds(150);
        while (Clock::now() < until) spin = spin * 6364136223846793005ULL + 1;
    }

    QTemporaryDir tempDir;
    const QString bgPath = tempDir.filePath(QStringLiteral("bg.png"));
    make_background_image(2048, 2048).save(bgPath, "PNG");

    // -------------------------------------------------------------------------
    // PART A: CameraEffects end-to-end on 720p30 & 1080p30 with shared scene content
    // -------------------------------------------------------------------------
    for (const auto [w, h, label] : {std::tuple{1280, 720, "720p"}, std::tuple{1920, 1080, "1080p"}}) {
        const std::array<std::vector<uint8_t>, 3> bgras{
            make_portrait_bgra(w, h, 0),
            make_portrait_bgra(w, h, 1),
            make_portrait_bgra(w, h, 2),
        };

        auto make_ring = [&](QVideoFrameFormat::PixelFormat fmt) {
            return std::array<RawFrameTemplate, 3>{
                make_template_from_bgra(bgras[0], w, h, fmt),
                make_template_from_bgra(bgras[1], w, h, fmt),
                make_template_from_bgra(bgras[2], w, h, fmt),
            };
        };

        const auto nv12Ring = make_ring(QVideoFrameFormat::Format_NV12);
        const auto yuyvRing = make_ring(QVideoFrameFormat::Format_YUYV);
        const auto i420Ring = make_ring(QVideoFrameFormat::Format_YUV420P);
        const auto bgraRing = make_ring(QVideoFrameFormat::Format_BGRA8888);
        const auto rgbaRing = make_ring(QVideoFrameFormat::Format_RGBA8888);

        {
            CameraEffects effects;
            effects.setMode(QStringLiteral("blur"));
            require(wait_ready(effects), "CameraEffects blur failed to initialize");
            auto job = effects.frameJob();

            for (const auto& [fmtName, ringPtr] :
                 std::vector<std::pair<const char*, const std::array<RawFrameTemplate, 3>*>>{
                     {"NV12", &nv12Ring},
                     {"YUYV", &yuyvRing},
                     {"I420", &i420Ring},
                     {"BGRA", &bgraRing},
                     {"RGBA", &rgbaRing},
                 }) {
                const std::string name = std::string("CameraEffects.e2e Blur ") + fmtName + " " + label;
                if (want(name.c_str())) {
                    QVideoFrame last;
                    uint64_t delivered = 0;
                    const auto deliver = [&](const QVideoFrame& out) {
                        require(out.isValid() && out.width() == w && out.height() == h, "invalid effects frame");
                        last = out;
                        ++delivered;
                    };
                    uint64_t submitted = 0;
                    const auto r = run_bench(2, 8, rounds, [&](int i) {
                        job(fresh_video_frame((*ringPtr)[static_cast<size_t>(i % 3)]), deliver);
                        ++submitted;
                    });
                    require(delivered == submitted, "CameraEffects Blur delivery mismatch");
                    print_row(name.c_str(), r);
                }
            }

            const std::string gpuName = std::string("CameraEffects.gpuPreview Blur NV12 ") + label;
            if (want(gpuName.c_str())) {
                auto gpuJob = effects.gpuPreviewJob();
                CameraEffects::GpuCompositeFrame last;
                uint64_t delivered = 0;
                const auto deliverGpu = [&](const CameraEffects::GpuCompositeFrame& out) {
                    require(out.foreground.isValid() && out.coeffsAR16f && out.coeffsBR16f &&
                                out.coeffsAR16f->size() == 256 * 144 && out.coeffsBR16f->size() == 256 * 144 &&
                                !out.background.isNull(),
                            "invalid gpu preview blur frame");
                    last = out;
                    ++delivered;
                };
                uint64_t submitted = 0;
                const auto r = run_bench(2, 8, rounds, [&](int i) {
                    gpuJob(fresh_video_frame(nv12Ring[static_cast<size_t>(i % 3)]), deliverGpu);
                    ++submitted;
                });
                require(delivered == submitted, "CameraEffects GPU Preview Blur delivery mismatch");
                print_row(gpuName.c_str(), r);
            }
        }

        {
            CameraEffects effects;
            effects.setImage(QUrl::fromLocalFile(bgPath));
            effects.setMode(QStringLiteral("image"));
            require(wait_ready(effects), "CameraEffects image failed to initialize");
            auto job = effects.frameJob();

            const std::string name = std::string("CameraEffects.e2e Image(2Ksq) NV12 ") + label;
            if (want(name.c_str())) {
                QVideoFrame last;
                uint64_t delivered = 0;
                const auto deliver = [&](const QVideoFrame& out) {
                    require(out.isValid() && out.width() == w && out.height() == h, "invalid image effects frame");
                    last = out;
                    ++delivered;
                };
                uint64_t submitted = 0;
                const auto r = run_bench(2, 8, rounds, [&](int i) {
                    job(fresh_video_frame(nv12Ring[static_cast<size_t>(i % 3)]), deliver);
                    ++submitted;
                });
                require(delivered == submitted, "CameraEffects Image delivery mismatch");
                print_row(name.c_str(), r);
            }

            const std::string gpuName = std::string("CameraEffects.gpuPreview Image(2Ksq) NV12 ") + label;
            if (want(gpuName.c_str())) {
                auto gpuJob = effects.gpuPreviewJob();
                CameraEffects::GpuCompositeFrame last;
                uint64_t delivered = 0;
                const auto deliverGpu = [&](const CameraEffects::GpuCompositeFrame& out) {
                    require(out.foreground.isValid() && out.coeffsAR16f && out.coeffsBR16f &&
                                out.coeffsAR16f->size() == 256 * 144 && out.coeffsBR16f->size() == 256 * 144 &&
                                !out.background.isNull(),
                            "invalid gpu preview image frame");
                    last = out;
                    ++delivered;
                };
                uint64_t submitted = 0;
                const auto r = run_bench(2, 8, rounds, [&](int i) {
                    gpuJob(fresh_video_frame(nv12Ring[static_cast<size_t>(i % 3)]), deliverGpu);
                    ++submitted;
                });
                require(delivered == submitted, "CameraEffects GPU Preview Image delivery mismatch");
                print_row(gpuName.c_str(), r);
            }
        }
    }

    // -------------------------------------------------------------------------
    // PART B: VideoFrames / VideoSinks / FusedVideoOutput (1080p60 & 1440p60)
    // -------------------------------------------------------------------------
    for (const auto [w, h, label] : {std::tuple{1920, 1080, "1080p"}, std::tuple{2560, 1440, "1440p"}}) {
        auto yBuf = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h, 140);
        auto uvBuf = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * (h / 2), 128);
        auto uBuf = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w / 2) * (h / 2), 120);
        auto vBuf = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w / 2) * (h / 2), 136);
        auto bgraBuf = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4, 100);

        const driscord::media::DecodedVideoFrameView nv12Owned{
            .y = yBuf->data(),
            .u = uvBuf->data(),
            .y_stride = w,
            .u_stride = w,
            .width = w,
            .height = h,
            .color = driscord::media::VideoColor::Bt709Limited,
            .format = driscord::media::DecodedVideoFormat::Nv12,
            .keep_alive = yBuf,
        };
        auto nv12Unowned = nv12Owned;
        nv12Unowned.keep_alive = {};

        const driscord::media::DecodedVideoFrameView i420Owned{
            .y = yBuf->data(),
            .u = uBuf->data(),
            .v = vBuf->data(),
            .y_stride = w,
            .u_stride = w / 2,
            .v_stride = w / 2,
            .width = w,
            .height = h,
            .color = driscord::media::VideoColor::Bt709Limited,
            .format = driscord::media::DecodedVideoFormat::I420,
            .keep_alive = yBuf,
        };

        const driscord::media::BgraVideoFrameView bgraUnowned{
            .data = bgraBuf->data(),
            .stride = w * 4,
            .width = w,
            .height = h,
            .keep_alive = {},
        };

        {
            const std::string name = std::string("VideoSinks.wrap NV12 unowned(copy) ") + label;
            if (want(name.c_str())) {
                const auto r = run_bench(5, 30, rounds, [&](int) {
                    QVideoFrame vf = VideoSinks::wrap(nv12Unowned);
                    require(vf.isValid() && vf.width() == w && vf.height() == h, "wrap NV12 failed");
                });
                print_row(name.c_str(), r);
            }
        }

        {
            const std::string name = std::string("VideoSinks.wrap BGRA unowned(copy) ") + label;
            if (want(name.c_str())) {
                const auto r = run_bench(5, 20, rounds, [&](int) {
                    QVideoFrame vf = VideoSinks::wrap(bgraUnowned);
                    require(vf.isValid() && vf.width() == w && vf.height() == h, "wrap BGRA failed");
                });
                print_row(name.c_str(), r);
            }
        }

        for (const auto& [fmtLabel, view] : std::vector<std::pair<const char*, driscord::media::DecodedVideoFrameView>>{
                 {"NV12", nv12Owned},
                 {"I420", i420Owned},
             }) {
            const std::string name = std::string("FusedVideoOutput.swRender ") + fmtLabel + " " + label;
            if (want(name.c_str())) {
                QQuickWindow window;
                window.resize(320, 180);
                FusedVideoOutput output(window.contentItem());
                output.setSize(QSizeF(320.0, 180.0));
                window.show();
                QCoreApplication::processEvents();
                VideoSinks sinks;
                const QString id = QStringLiteral("stream:sw");
                sinks.registerSink(id, &output);

                uint64_t lastSerial = 0;
                const auto r = run_bench(3, 15, rounds, [&](int) {
                    sinks.show(id, view);
                    QImage grabbed = window.grabWindow();
                    require(!grabbed.isNull() && output.preparedSerial() != lastSerial,
                            "swRender serial did not advance");
                    lastSerial = output.preparedSerial();
                });
                sinks.unregisterSink(id, &output);
                print_row(name.c_str(), r);
            }
        }
    }

    return 0;
}
