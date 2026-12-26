#include "media/bench/benchmark.hpp"

#include "media/media_config.hpp"
#include "media/video/codecs/factory.hpp"
#if !defined(__ANDROID__)
#include "media/video/codecs/ffmpeg_decoder.hpp"
#endif
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/nvenc_api.hpp"
#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/screen/capture.hpp"
#include "media/video/screen/video_source.hpp"
#include "media/video/sinks.hpp"
#include "utils/log.hpp"
#include "utils/metrics.hpp"

#include "api/environment/environment.h"
#include "api/environment/environment_factory.h"
#include "api/make_ref_counted.h"
#include "api/video/encoded_image.h"
#include "api/video/video_bitrate_allocation.h"
#include "api/video/video_frame.h"
#include "api/video_codecs/scalability_mode.h"
#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_codec.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_encoder.h"
#include "common_video/libyuv/include/webrtc_libyuv.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"

#if defined(_WIN32)
#include <windows.h>

#include <intrin.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <timeapi.h>
#else
#include <dlfcn.h>
#include <sys/resource.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace driscord::media {
    namespace {
        using Clock = utils::MetricsClock;

        constexpr auto kBaseline = std::chrono::seconds(5);
        constexpr auto kWarmup = std::chrono::seconds(3);
        constexpr auto kMeasure = std::chrono::seconds(10);
        constexpr auto kGpuSampleInterval = std::chrono::milliseconds(250);
        constexpr auto kSourceProbe = std::chrono::seconds(90);
        constexpr auto kQualityInterval = std::chrono::seconds(1);

        struct Preset {
            int width;
            int height;
        };

        constexpr std::array kPresets{Preset{1280, 720}, Preset{1920, 1080}, Preset{2560, 1440}, Preset{3840, 2160}};

#if defined(_WIN32)
        double tsc_per_second() {
            static const double rate = [] {
                LARGE_INTEGER frequency{};
                LARGE_INTEGER start{};
                LARGE_INTEGER end{};
                QueryPerformanceFrequency(&frequency);
                QueryPerformanceCounter(&start);
                const uint64_t tsc = __rdtsc();
                Sleep(50);
                QueryPerformanceCounter(&end);
                return static_cast<double>(__rdtsc() - tsc) * static_cast<double>(frequency.QuadPart) /
                       static_cast<double>(end.QuadPart - start.QuadPart);
            }();
            return rate;
        }
#endif

        std::chrono::nanoseconds process_cpu_time() {
#if defined(_WIN32)
            ULONG64 cycles = 0;
            if (!QueryProcessCycleTime(GetCurrentProcess(), &cycles))
                return {};
            return std::chrono::nanoseconds(static_cast<int64_t>(static_cast<double>(cycles) * 1e9 / tsc_per_second()));
#else
            rusage usage{};
            if (getrusage(RUSAGE_SELF, &usage) != 0)
                return {};
            return std::chrono::seconds(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
                   std::chrono::microseconds(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
#endif
        }

        class Nvml final {
        public:
            struct Sample {
                unsigned gpu = 0;
                unsigned encoder = 0;
                unsigned decoder = 0;
            };

            Nvml() {
#if defined(_WIN32)
                library_ = LoadLibraryExA("nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#elif defined(__linux__) && !defined(__ANDROID__)
                library_ = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
                if (!library_ || !load(init_, "nvmlInit_v2") || !load(shutdown_, "nvmlShutdown") ||
                    !load(count_, "nvmlDeviceGetCount_v2") || !load(handle_, "nvmlDeviceGetHandleByIndex_v2") ||
                    !load(utilization_, "nvmlDeviceGetUtilizationRates") ||
                    !load(encoder_, "nvmlDeviceGetEncoderUtilization") ||
                    !load(decoder_, "nvmlDeviceGetDecoderUtilization") || !load(name_, "nvmlDeviceGetName") ||
                    init_() != 0)
                    return;
                unsigned count = 0;
                if (count_(&count) != 0)
                    return;
                for (unsigned index = 0; index < count; ++index) {
                    void* device = nullptr;
                    if (handle_(index, &device) == 0)
                        devices_.push_back(device);
                }
                ready_ = !devices_.empty();
            }

            ~Nvml() {
                if (ready_)
                    shutdown_();
            }

            Nvml(const Nvml&) = delete;
            Nvml& operator=(const Nvml&) = delete;

            [[nodiscard]] std::optional<Sample> sample() const {
                if (!ready_)
                    return std::nullopt;
                Sample result;
                for (void* device : devices_) {
                    struct {
                        unsigned gpu;
                        unsigned memory;
                    } rates{};
                    unsigned period = 0;
                    unsigned value = 0;
                    if (utilization_(device, &rates) == 0)
                        result.gpu = std::max(result.gpu, rates.gpu);
                    if (encoder_(device, &value, &period) == 0)
                        result.encoder = std::max(result.encoder, value);
                    if (decoder_(device, &value, &period) == 0)
                        result.decoder = std::max(result.decoder, value);
                }
                return result;
            }

            [[nodiscard]] std::string names() const {
                std::string result;
                for (void* device : devices_) {
                    std::array<char, 96> name{};
                    if (name_(device, name.data(), static_cast<unsigned>(name.size())) != 0)
                        continue;
                    result += (result.empty() ? "" : ", ") + std::string(name.data());
                }
                return result;
            }

        private:
            template<class T>
            bool load(T& target, const char* name) {
#if defined(_WIN32)
                target = reinterpret_cast<T>(GetProcAddress(static_cast<HMODULE>(library_), name));
#elif defined(__linux__)
                target = reinterpret_cast<T>(dlsym(library_, name));
#else
                (void) name;
#endif
                return target != nullptr;
            }

            void* library_ = nullptr;
            int (*init_)() = nullptr;
            int (*shutdown_)() = nullptr;
            int (*count_)(unsigned*) = nullptr;
            int (*handle_)(unsigned, void**) = nullptr;
            int (*utilization_)(void*, void*) = nullptr;
            int (*encoder_)(void*, unsigned*, unsigned*) = nullptr;
            int (*decoder_)(void*, unsigned*, unsigned*) = nullptr;
            int (*name_)(void*, char*, unsigned) = nullptr;
            std::vector<void*> devices_;
            bool ready_ = false;
        };

        class GpuEngines final {
        public:
            GpuEngines() {
#if defined(_WIN32)
                if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS)
                    return;
                if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) !=
                        ERROR_SUCCESS ||
                    PdhCollectQueryData(query_) != ERROR_SUCCESS) {
                    PdhCloseQuery(std::exchange(query_, nullptr));
                    return;
                }
                prefix_ = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
#endif
            }

            ~GpuEngines() {
#if defined(_WIN32)
                if (query_)
                    PdhCloseQuery(query_);
#endif
            }

            GpuEngines(const GpuEngines&) = delete;
            GpuEngines& operator=(const GpuEngines&) = delete;

            [[nodiscard]] std::optional<BenchEngines> sample() {
#if defined(_WIN32)
                std::scoped_lock lock(mutex_);
                if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS)
                    return std::nullopt;
                DWORD size = 0;
                DWORD count = 0;
                if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE, &size, &count, nullptr) != PDH_MORE_DATA)
                    return std::nullopt;
                std::vector<std::byte> buffer(size);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
                if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS)
                    return std::nullopt;
                BenchEngines result;
                for (DWORD index = 0; index < count; ++index) {
                    const std::wstring_view name = items[index].szName ? items[index].szName : L"";
                    const auto type = name.rfind(L"engtype_");
                    if (!name.starts_with(prefix_) || type == std::wstring_view::npos ||
                        items[index].FmtValue.CStatus != ERROR_SUCCESS)
                        continue;
                    const auto value = static_cast<int>(items[index].FmtValue.doubleValue + 0.5);
                    const auto engine = name.substr(type + 8);
                    int* target = engine == L"3D"                ? &result.three_d
                                  : engine == L"VideoEncode"     ? &result.encode
                                  : engine == L"VideoDecode"     ? &result.decode
                                  : engine == L"VideoProcessing" ? &result.processing
                                  : engine == L"Copy"            ? &result.copy
                                                                 : nullptr;
                    if (target)
                        *target = std::max(*target, value);
                }
                return result;
#else
                return std::nullopt;
#endif
            }

        private:
#if defined(_WIN32)
            std::mutex mutex_;
            PDH_HQUERY query_ = nullptr;
            PDH_HCOUNTER counter_ = nullptr;
            std::wstring prefix_;
#endif
        };

        class Measurement final {
        public:
            Measurement(const Nvml& nvml, GpuEngines& engines)
                : nvml_(nvml)
                , engines_(engines)
                , started_(Clock::now())
                , cpu_(process_cpu_time())
                , sampler_([this] { sample(); }) {}

            ~Measurement() { finish(); }

            Measurement(const Measurement&) = delete;
            Measurement& operator=(const Measurement&) = delete;

            void finish() {
                if (finished_)
                    return;
                finished_ = true;
                {
                    std::scoped_lock lock(mutex_);
                    stopping_ = true;
                }
                wake_.notify_all();
                sampler_.join();
                seconds_ = std::chrono::duration<double>(Clock::now() - started_).count();
                cpu_percent_ = seconds_ > 0
                                   ? 100.0 * std::chrono::duration<double>(process_cpu_time() - cpu_).count() / seconds_
                                   : 0.0;
            }

            [[nodiscard]] double seconds() const { return seconds_; }
            [[nodiscard]] double cpu_percent() const { return cpu_percent_; }

            [[nodiscard]] std::optional<int> gpu() const { return average(gpu_); }
            [[nodiscard]] std::optional<int> encoder() const { return average(encoder_); }
            [[nodiscard]] std::optional<int> decoder() const { return average(decoder_); }

            [[nodiscard]] std::optional<BenchEngines> engines() const {
                if (engine_samples_.empty())
                    return std::nullopt;
                BenchEngines sum;
                for (const auto& value : engine_samples_) {
                    sum.three_d += value.three_d;
                    sum.encode += value.encode;
                    sum.decode += value.decode;
                    sum.processing += value.processing;
                    sum.copy += value.copy;
                }
                const auto count = static_cast<int>(engine_samples_.size());
                return BenchEngines{sum.three_d / count,
                                    sum.encode / count,
                                    sum.decode / count,
                                    sum.processing / count,
                                    sum.copy / count};
            }

        private:
            void sample() {
                std::unique_lock lock(mutex_);
                while (!wake_.wait_for(lock, kGpuSampleInterval, [this] { return stopping_; })) {
                    if (const auto value = nvml_.sample()) {
                        gpu_.push_back(value->gpu);
                        encoder_.push_back(value->encoder);
                        decoder_.push_back(value->decoder);
                    }
                    if (const auto value = engines_.sample())
                        engine_samples_.push_back(*value);
                }
            }

            [[nodiscard]] static std::optional<int> average(const std::vector<unsigned>& values) {
                if (values.empty())
                    return std::nullopt;
                uint64_t sum = 0;
                for (const auto value : values) sum += value;
                return static_cast<int>(sum / values.size());
            }

            const Nvml& nvml_;
            GpuEngines& engines_;
            const Clock::time_point started_;
            const std::chrono::nanoseconds cpu_;
            std::mutex mutex_;
            std::condition_variable wake_;
            bool stopping_ = false;
            std::vector<unsigned> gpu_;
            std::vector<unsigned> encoder_;
            std::vector<unsigned> decoder_;
            std::vector<BenchEngines> engine_samples_;
            std::thread sampler_;
            bool finished_ = false;
            double seconds_ = 0;
            double cpu_percent_ = 0;
        };

        webrtc::VideoSourceInterface<webrtc::VideoFrame>& video_source(detail::DesktopVideoSource& source) {
            return source;
        }

        int fastest_rate(int refresh_rate) {
            for (const int rate : stream_defaults::kScreenFrameRates) {
                if (rate <= refresh_rate + 1)
                    return rate;
            }
            return kDefaultScreenFps;
        }

        std::string codec_name(VideoCodec codec) {
            switch (codec) {
                case VideoCodec::Av1:
                    return "AV1";
                case VideoCodec::H264:
                    return "H264";
                case VideoCodec::HybridTile:
                    return "HYBRIDTILE1";
            }
            LOG_ERROR() << "Benchmark: no codec " << static_cast<int>(codec);
            return "AV1";
        }

        std::optional<webrtc::SdpVideoFormat> pick_format(webrtc::VideoEncoderFactory& factory,
                                                          const std::string& name) {
            for (const auto& format : factory.GetSupportedFormats()) {
                if (format.name != name)
                    continue;
                const auto mode = format.parameters.find("packetization-mode");
                if (name == "H264" && (mode == format.parameters.end() || mode->second != "1"))
                    continue;
                return format;
            }
            return std::nullopt;
        }

        using References = std::map<uint32_t, webrtc::scoped_refptr<webrtc::I420BufferInterface>>;

        struct Streamed {
            std::vector<webrtc::EncodedImage> recording;
            References references;
        };

        class EncodeStage final
            : public webrtc::VideoSinkInterface<webrtc::VideoFrame>
            , public webrtc::EncodedImageCallback {
        public:
            struct Stats {
                int captured = 0;
                int encoded = 0;
                int dropped = 0;
                size_t bytes = 0;
                bool native = false;
                TimingStats encode;
                TimingStats queue;
                TimingStats intervals;
                TimingStats delivered_to_encoded;
                int queue_dropped = 0;
                int codec_dropped = 0;
                int quality_samples = 0;
                int changed_samples = 0;
                std::string implementation;
                std::string error;
            };

            EncodeStage(webrtc::VideoEncoderFactory& factory,
                        const webrtc::Environment& environment,
                        webrtc::SdpVideoFormat format,
                        VideoCodec codec,
                        int fps)
                : factory_(factory)
                , environment_(environment)
                , format_(std::move(format))
                , codec_(codec)
                , fps_(fps)
                , worker_([this] { run(); }) {}

            ~EncodeStage() override {
                {
                    std::scoped_lock lock(mutex_);
                    stopping_ = true;
                }
                wake_.notify_all();
                worker_.join();
                if (encoder_)
                    encoder_->Release();
            }

            EncodeStage(const EncodeStage&) = delete;
            EncodeStage& operator=(const EncodeStage&) = delete;

            void OnFrame(const webrtc::VideoFrame& frame) override {
                std::scoped_lock lock(mutex_);
                if (pending_) {
                    ++stats_.dropped;
                    ++stats_.queue_dropped;
                }
                const auto now = Clock::now();
                if (last_delivery_)
                    stats_.intervals.add(now - *last_delivery_);
                last_delivery_ = now;
                pending_since_ = now;
                ++stats_.captured;
                pending_ = frame;
                wake_.notify_all();
            }

            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                webrtc::EncodedImage copy = image;
                copy.SetEncodedData(webrtc::EncodedImageBuffer::Create(image.data(), image.size()));
                std::scoped_lock lock(mutex_);
                finish(image.RtpTimestamp(), true);
                ++stats_.encoded;
                stats_.bytes += image.size();
                recording_.push_back(std::move(copy));
                return Result(Result::OK);
            }

            void OnFrameDropped(uint32_t rtp_timestamp, int, bool) override {
                std::scoped_lock lock(mutex_);
                finish(rtp_timestamp, false);
                ++stats_.dropped;
                ++stats_.codec_dropped;
            }

            void reset_stats() {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return !reference_in_flight_; });
                measuring_ = true;
                started_.clear();
                last_delivery_.reset();
                const auto quality_samples = stats_.quality_samples;
                const auto changed_samples = stats_.changed_samples;
                auto implementation = std::move(stats_.implementation);
                auto error = std::move(stats_.error);
                stats_ = {};
                stats_.implementation = std::move(implementation);
                stats_.error = std::move(error);
                stats_.quality_samples = quality_samples;
                stats_.changed_samples = changed_samples;
            }

            [[nodiscard]] Stats stats() {
                std::scoped_lock lock(mutex_);
                return stats_;
            }

            [[nodiscard]] std::vector<webrtc::EncodedImage> take_recording() {
                std::scoped_lock lock(mutex_);
                return std::move(recording_);
            }

            [[nodiscard]] References take_references() {
                std::scoped_lock lock(mutex_);
                return std::move(references_);
            }

            [[nodiscard]] std::pair<int, int> size() {
                std::scoped_lock lock(mutex_);
                return {width_, height_};
            }

        private:
            void finish(uint32_t rtp_timestamp, bool encoded) {
                const auto found = std::ranges::find(started_, rtp_timestamp, &Started::rtp);
                if (found == started_.end())
                    return;
                if (encoded) {
                    stats_.encode.add(Clock::now() - found->encode);
                    stats_.delivered_to_encoded.add(Clock::now() - found->delivered);
                }
                started_.erase(found);
            }

            void run() {
                bool key = true;
                while (true) {
                    std::optional<webrtc::VideoFrame> frame;
                    Clock::time_point delivered;
                    {
                        std::unique_lock lock(mutex_);
                        wake_.wait(lock, [this] { return stopping_ || pending_; });
                        if (stopping_)
                            return;
                        frame = std::move(pending_);
                        pending_.reset();
                        delivered = pending_since_;
                        stats_.queue.add(Clock::now() - delivered);
                    }
                    if (!encoder_ && !open(frame->width(), frame->height()))
                        return;
                    const auto input = webrtc::VideoFrame::Builder()
                                           .set_video_frame_buffer(frame->video_frame_buffer())
                                           .set_timestamp_us(frame->timestamp_us())
                                           .set_rtp_timestamp(static_cast<uint32_t>(frame->timestamp_us() * 90 / 1000))
                                           .set_color_space(frame->color_space())
                                           .build();
                    const std::vector<webrtc::VideoFrameType> types{key ? webrtc::VideoFrameType::kVideoFrameKey
                                                                        : webrtc::VideoFrameType::kVideoFrameDelta};
                    bool reference = false;
                    {
                        std::scoped_lock lock(mutex_);
                        reference = !measuring_ && Clock::now() >= next_reference_;
                        if (reference) {
                            next_reference_ = Clock::now() + kQualityInterval;
                            reference_in_flight_ = true;
                        }
                    }
                    if (reference) {
                        if (auto source = frame->video_frame_buffer()->ToI420()) {
                            std::scoped_lock lock(mutex_);
                            if (!references_.empty() && webrtc::I420SSE(*references_.rbegin()->second, *source) > 0)
                                ++stats_.changed_samples;
                            ++stats_.quality_samples;
                            references_.emplace(input.rtp_timestamp(), std::move(source));
                        }
                        {
                            std::scoped_lock lock(mutex_);
                            reference_in_flight_ = false;
                        }
                        wake_.notify_all();
                    }
                    {
                        std::scoped_lock lock(mutex_);
                        started_.push_back({input.rtp_timestamp(), Clock::now(), delivered});
                    }
                    const int result = encoder_->Encode(input, &types);
                    std::scoped_lock lock(mutex_);
                    if (result == WEBRTC_VIDEO_CODEC_OK) {
                        key = false;
                    } else {
                        finish(input.rtp_timestamp(), false);
                        ++stats_.dropped;
                        ++stats_.codec_dropped;
                        stats_.error = "Encode returned " + std::to_string(result);
                    }
                    stats_.native =
                        stats_.native || frame->video_frame_buffer()->type() == webrtc::VideoFrameBuffer::Type::kNative;
                    stats_.implementation = encoder_->GetEncoderInfo().implementation_name;
                }
            }

            bool open(int width, int height) {
                encoder_ = factory_.Create(environment_, format_);
                const auto fail = [this](std::string error) {
                    std::scoped_lock lock(mutex_);
                    stats_.error = std::move(error);
                    encoder_.reset();
                    return false;
                };
                if (!encoder_)
                    return fail("encoder factory returned no encoder");
                const int max_kbps = max_screen_bitrate_bps(width, height, fps_, codec_) / 1000;
                webrtc::VideoCodec settings;
                settings.codecType = codec_ == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264;
                settings.width = static_cast<uint16_t>(width);
                settings.height = static_cast<uint16_t>(height);
                settings.maxFramerate = static_cast<uint32_t>(fps_);
                settings.startBitrate = static_cast<unsigned>(max_kbps);
                settings.maxBitrate = static_cast<unsigned>(max_kbps);
                settings.minBitrate = 30;
                settings.qpMax = codec_ == VideoCodec::Av1 ? 56 : 51;
                settings.mode = webrtc::VideoCodecMode::kScreensharing;
                settings.numberOfSimulcastStreams = 1;
                auto& stream = settings.simulcastStream[0];
                stream.width = settings.width;
                stream.height = settings.height;
                stream.maxFramerate = static_cast<uint32_t>(fps_);
                stream.numberOfTemporalLayers = 1;
                stream.maxBitrate = settings.maxBitrate;
                stream.targetBitrate = settings.maxBitrate;
                stream.minBitrate = settings.minBitrate;
                stream.qpMax = settings.qpMax;
                stream.active = true;
                settings.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
                if (codec_ == VideoCodec::H264)
                    *settings.H264() = webrtc::VideoEncoder::GetDefaultH264Settings();
                const webrtc::VideoEncoder::Settings encoder_settings(
                    webrtc::VideoEncoder::Capabilities(false),
                    static_cast<int>(std::max(1u, std::thread::hardware_concurrency())),
                    1200);
                if (encoder_->InitEncode(&settings, encoder_settings) != WEBRTC_VIDEO_CODEC_OK)
                    return fail("InitEncode failed");
                encoder_->RegisterEncodeCompleteCallback(this);
                webrtc::VideoBitrateAllocation allocation;
                allocation.SetBitrate(0, 0, static_cast<uint32_t>(max_kbps) * 1000);
                encoder_->SetRates(webrtc::VideoEncoder::RateControlParameters(allocation, fps_));
                std::scoped_lock lock(mutex_);
                width_ = width;
                height_ = height;
                return true;
            }

            webrtc::VideoEncoderFactory& factory_;
            const webrtc::Environment& environment_;
            const webrtc::SdpVideoFormat format_;
            const VideoCodec codec_;
            const int fps_;
            std::unique_ptr<webrtc::VideoEncoder> encoder_;
            std::mutex mutex_;
            std::condition_variable wake_;
            bool stopping_ = false;
            std::optional<webrtc::VideoFrame> pending_;
            Stats stats_;
            std::vector<webrtc::EncodedImage> recording_;
            struct Started {
                uint32_t rtp;
                Clock::time_point encode;
                Clock::time_point delivered;
            };
            std::vector<Started> started_;
            Clock::time_point pending_since_;
            std::optional<Clock::time_point> last_delivery_;
            bool measuring_ = false;
            bool reference_in_flight_ = false;
            Clock::time_point next_reference_{};
            References references_;
            int width_ = 0;
            int height_ = 0;
            std::thread worker_;
        };

        class DecodeStage final : public webrtc::DecodedImageCallback {
        public:
            DecodeStage(std::function<void(VideoFrameView)> on_frame, References references)
                : sink_(std::move(on_frame))
                , references_(std::move(references)) {}

            void submit(uint32_t rtp, bool measured) {
                std::scoped_lock lock(mutex_);
                starts_[rtp] = {Clock::now(), measured};
            }

            bool drain() {
                std::unique_lock lock(mutex_);
                return wake_.wait_for(lock, kWarmup, [this] { return starts_.empty(); });
            }

            void failed(uint32_t rtp) {
                std::scoped_lock lock(mutex_);
                starts_.erase(rtp);
                wake_.notify_all();
            }

            struct Stats {
                TimingStats callback;
                TimingStats intervals;
                TimingStats handoff;
                int compared = 0;
            };

            [[nodiscard]] Stats stats() const {
                std::scoped_lock lock(mutex_);
                return stats_;
            }

            int32_t Decoded(webrtc::VideoFrame& frame) override {
                const auto now = Clock::now();
                std::unique_lock lock(mutex_);
                bool measured = false;
                if (const auto found = starts_.find(frame.rtp_timestamp()); found != starts_.end()) {
                    measured = found->second.second;
                    if (measured) {
                        stats_.callback.add(now - found->second.first);
                        if (last_decoded_)
                            stats_.intervals.add(now - *last_decoded_);
                        last_decoded_ = now;
                    }
                }
                gpu_ = gpu_ || detail::GpuFrameBuffer::from(*frame.video_frame_buffer()) != nullptr;
                if (const auto found = references_.find(frame.rtp_timestamp()); found != references_.end()) {
                    const auto decoded = frame.video_frame_buffer()->ToI420();
                    if (decoded && decoded->width() == found->second->width() &&
                        decoded->height() == found->second->height()) {
                        psnr_ += webrtc::I420PSNR(*found->second, *decoded);
                        ssim_ += webrtc::I420SSIM(*found->second, *decoded);
                        ++compared_;
                        ++stats_.compared;
                    }
                }
                lock.unlock();
                const auto handoff = Clock::now();
                sink_.OnFrame(frame);
                lock.lock();
                if (measured)
                    stats_.handoff.add(Clock::now() - handoff);
                starts_.erase(frame.rtp_timestamp());
                wake_.notify_all();
                return WEBRTC_VIDEO_CODEC_OK;
            }

            [[nodiscard]] std::optional<double> psnr() const {
                std::scoped_lock lock(mutex_);
                return compared_ ? std::optional(psnr_ / compared_) : std::nullopt;
            }
            [[nodiscard]] std::optional<double> ssim() const {
                std::scoped_lock lock(mutex_);
                return compared_ ? std::optional(ssim_ / compared_) : std::nullopt;
            }

            [[nodiscard]] bool gpu() const { return gpu_; }

        private:
            mutable std::mutex mutex_;
            std::condition_variable wake_;
            Stats stats_;
            std::map<uint32_t, std::pair<Clock::time_point, bool>> starts_;
            std::optional<Clock::time_point> last_decoded_;
            detail::DecodedVideoSink sink_;
            const References references_;
            double psnr_ = 0;
            double ssim_ = 0;
            int compared_ = 0;
            std::atomic<bool> gpu_{false};
        };
    } // namespace

    struct MediaBenchmark::Impl {
        Impl(BenchCallbacks callbacks_value, int64_t render_adapter_value, int refresh_rate_value)
            : callbacks(std::move(callbacks_value))
            , render_adapter(render_adapter_value)
            , refresh_rate(refresh_rate_value)
            , environment(webrtc::CreateEnvironment()) {}

        void run();
        [[nodiscard]] bool wait(Clock::duration duration);
        [[nodiscard]] std::optional<detail::FrameSize> probe();
        void phase(BenchPhase value, std::string status) const;
        void row(BenchRow value) const;
        Streamed stream(const std::shared_ptr<detail::HardwareEncoding>& hardware,
                        webrtc::VideoEncoderFactory& factory,
                        const std::string& mode,
                        const Preset& preset,
                        int fps,
                        double baseline,
                        bool h264_backup);
        void view(webrtc::VideoDecoderFactory& factory,
                  const std::string& mode,
                  VideoCodec codec,
                  const webrtc::SdpVideoFormat& format,
                  Streamed streamed,
                  int width,
                  int height,
                  int fps);

        const BenchCallbacks callbacks;
        const int64_t render_adapter;
        const int refresh_rate;
        const webrtc::Environment environment;
        Nvml nvml;
        GpuEngines engines;
        DesktopCaptureKind kind = DesktopCaptureKind::Screen;
        int64_t source = 0;
        std::mutex mutex;
        std::condition_variable wake;
        bool stopping = false;
        std::thread worker;
    };

    bool MediaBenchmark::Impl::wait(Clock::duration duration) {
        std::unique_lock lock(mutex);
        return !wake.wait_for(lock, duration, [this] { return stopping; });
    }

    std::optional<detail::FrameSize> MediaBenchmark::Impl::probe() {
        struct Sink final : webrtc::VideoSinkInterface<webrtc::VideoFrame> {
            void OnFrame(const webrtc::VideoFrame& frame) override {
                std::scoped_lock lock(mutex);
                if (!size)
                    size = detail::FrameSize{frame.width(), frame.height()};
            }
            std::mutex mutex;
            std::optional<detail::FrameSize> size;
        } sink;
        auto capture = webrtc::make_ref_counted<detail::DesktopVideoSource>([](std::string) {}, [] {});
        video_source(*capture).AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        std::optional<detail::FrameSize> size;
        if (capture->start_capture(kind, source, kDefaultScreenFps, 0, 0, WindowCaptureMethod::Wgc)) {
            for (const auto deadline = Clock::now() + kSourceProbe; !size && Clock::now() < deadline;) {
                if (!wait(std::chrono::milliseconds(100)))
                    break;
                std::scoped_lock lock(sink.mutex);
                size = sink.size;
            }
        }
        capture->stop_capture();
        video_source(*capture).RemoveSink(&sink);
        return size;
    }

    void MediaBenchmark::Impl::phase(BenchPhase value, std::string status) const {
        LOG_INFO() << "Benchmark: " << status;
        if (callbacks.on_phase)
            callbacks.on_phase(value, std::move(status));
    }

    void MediaBenchmark::Impl::row(BenchRow value) const {
        if (callbacks.on_row)
            callbacks.on_row(std::move(value));
    }

    Streamed MediaBenchmark::Impl::stream(const std::shared_ptr<detail::HardwareEncoding>& hardware,
                                          webrtc::VideoEncoderFactory& factory,
                                          const std::string& mode,
                                          const Preset& preset,
                                          int fps,
                                          double baseline,
                                          bool h264_backup) {
        const auto codec = hardware->screen_codec();
        const auto row_for = [&](VideoCodec value) {
            BenchRow result;
            result.encoder = h264_backup ? mode + "+h264" : mode;
            result.side = BenchSide::Streamer;
            result.target_fps = fps;
            result.width = preset.width;
            result.height = preset.height;
            result.codec = codec_name(value);
            return result;
        };
        auto result = row_for(codec);
        const auto format = pick_format(factory, result.codec);
        const auto backup_format = h264_backup ? pick_format(factory, "H264") : std::nullopt;
        if (!format || (h264_backup && !backup_format)) {
            result.error = "no " + (format ? std::string("H264") : result.codec) + " encoder";
            row(std::move(result));
            return {};
        }
        std::string capture_error;
        std::mutex capture_error_mutex;
        auto capture = webrtc::make_ref_counted<detail::DesktopVideoSource>(
            [&](std::string message) {
                std::scoped_lock lock(capture_error_mutex);
                capture_error = std::move(message);
            },
            [] {},
            detail::DesktopVideoSource::PausedCallback{},
            detail::DesktopVideoSource::PreviewCallback{},
            [hardware](detail::DesktopVideoSource::GpuDeviceRequest request) -> std::optional<detail::HardwareDevice> {
                if (request == detail::DesktopVideoSource::GpuDeviceRequest::Probe)
                    return hardware->device();
                return hardware->device_snapshot();
            },
            [this] { return render_adapter; },
            fps);
        EncodeStage encode(factory, environment, *format, codec, fps);
        auto backup = h264_backup
                          ? std::make_unique<EncodeStage>(factory, environment, *backup_format, VideoCodec::H264, fps)
                          : nullptr;
        video_source(*capture).AddOrUpdateSink(&encode, webrtc::VideoSinkWants{});
        if (backup)
            video_source(*capture).AddOrUpdateSink(backup.get(), webrtc::VideoSinkWants{});
        const auto detach = [&] {
            video_source(*capture).RemoveSink(&encode);
            if (backup)
                video_source(*capture).RemoveSink(backup.get());
        };
        if (!capture->start_capture(kind, source, fps, preset.width, preset.height, WindowCaptureMethod::Wgc)) {
            detach();
            {
                std::scoped_lock lock(capture_error_mutex);
                result.error = capture_error.empty() ? "screen capture did not start" : capture_error;
            }
            row(std::move(result));
            return {};
        }
        const auto ready_deadline = Clock::now() + kSourceProbe;
        while (encode.stats().encoded == 0 && Clock::now() < ready_deadline && !capture->capture_failed()) {
            if (!encode.stats().error.empty() || !wait(std::chrono::milliseconds(50)))
                break;
        }
        if (encode.stats().encoded == 0) {
            capture->stop_capture();
            detach();
            result.error = "no encoded frame before readiness timeout";
            {
                std::scoped_lock lock(capture_error_mutex);
                if (!capture_error.empty())
                    result.error = capture_error;
            }
            row(std::move(result));
            return {};
        }
        std::optional<BenchRow> second;
        if (wait(kWarmup)) {
            encode.reset_stats();
            if (backup)
                backup->reset_stats();
            if (callbacks.window_intervals)
                (void) callbacks.window_intervals(true);
            const auto swaps_before = callbacks.rendered_frames ? callbacks.rendered_frames() : 0;
            const auto updates_before = callbacks.pattern_updates ? callbacks.pattern_updates() : 0;
            Measurement measured(nvml, engines);
            capture->begin_capture_metrics();
            (void) wait(kMeasure);
            const auto capture_metrics = capture->finish_capture_metrics();
            measured.finish();
            const auto fill = [&](BenchRow& target, EncodeStage& stage) {
                const auto stats = stage.stats();
                const auto [width, height] = stage.size();
                target.width = width;
                target.height = height;
                target.implementation = stats.implementation;
                target.gpu_frames = stats.native;
                target.frames = stats.encoded;
                target.dropped = stats.dropped;
                target.seconds = measured.seconds();
                target.cpu_raw_percent = measured.cpu_percent();
                target.cpu_baseline_percent = baseline;
                target.cpu_percent = std::max(0.0, measured.cpu_percent() - baseline);
                target.window_swaps = (callbacks.rendered_frames ? callbacks.rendered_frames() : 0) - swaps_before;
                target.pattern_updates = (callbacks.pattern_updates ? callbacks.pattern_updates() : 0) - updates_before;
                target.captured = stats.captured;
                target.queue_dropped = stats.queue_dropped;
                target.codec_dropped = stats.codec_dropped;
                target.quality_samples = stats.quality_samples;
                target.changed_samples = stats.changed_samples;
                target.stage = stats.encode;
                target.queue = stats.queue;
                target.delivery_intervals = stats.intervals;
                target.delivered_to_encoded = stats.delivered_to_encoded;
                target.capture = capture_metrics;
                if (callbacks.window_intervals)
                    target.window_intervals = callbacks.window_intervals(false);
                target.stage_ms_avg = stats.encode.average();
                target.stage_ms_p95 = stats.encode.percentile(95);
                target.bitrate_kbps =
                    measured.seconds() > 0 ? static_cast<double>(stats.bytes) * 8 / 1000 / measured.seconds() : 0;
                target.gpu_percent = measured.gpu();
                target.engine_percent = measured.encoder();
                target.engines = measured.engines();
                target.error = stats.error;
                if (target.error.empty() && stats.encoded == 0)
                    target.error = "no encoded frames during measurement";
                if (target.error.empty() && (stats.quality_samples < 2 || stats.changed_samples == 0))
                    target.error = "moving captured content was not verified";
            };
            fill(result, encode);
            if (backup) {
                second = row_for(VideoCodec::H264);
                fill(*second, *backup);
            }
        }
        capture->stop_capture();
        detach();
        Streamed streamed{encode.take_recording(), encode.take_references()};
        row(std::move(result));
        if (second)
            row(std::move(*second));
        return streamed;
    }

    void MediaBenchmark::Impl::view(webrtc::VideoDecoderFactory& factory,
                                    const std::string& mode,
                                    VideoCodec codec,
                                    const webrtc::SdpVideoFormat& format,
                                    Streamed streamed,
                                    int width,
                                    int height,
                                    int fps) {
        auto& recording = streamed.recording;
        BenchRow result;
        result.encoder = mode;
        result.side = BenchSide::Viewer;
        result.target_fps = fps;
        result.width = width;
        result.height = height;
        result.codec = codec_name(codec);
        auto decoder = factory.Create(environment, format);
        if (!decoder) {
            result.error = "decoder factory returned no decoder";
            row(std::move(result));
            return;
        }
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264);
        settings.set_max_render_resolution({width, height});
        settings.set_number_of_cores(static_cast<int>(std::max(1u, std::thread::hardware_concurrency())));
        if (!decoder->Configure(settings)) {
            result.error = "decoder Configure failed";
            row(std::move(result));
            return;
        }
        const auto first_rtp = recording.front().RtpTimestamp();
        auto warmup_rtp =
            static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(kWarmup).count() * 90);
        for (const auto& image : recording) {
            if (streamed.references.contains(image.RtpTimestamp()))
                warmup_rtp = std::max(warmup_rtp, image.RtpTimestamp() - first_rtp + 1);
        }
        DecodeStage decoded(callbacks.on_frame, std::move(streamed.references));
        decoder->RegisterDecodeCompleteCallback(&decoded);
        const auto started = Clock::now();
        std::optional<Measurement> measured;
        uint64_t rendered_before = 0;
        BenchVideoCounts video_before;
        TimingStats durations;
        for (const auto& image : recording) {
            const uint32_t offset = image.RtpTimestamp() - first_rtp;
            if (!measured && offset >= warmup_rtp) {
                rendered_before = callbacks.rendered_frames ? callbacks.rendered_frames() : 0;
                if (callbacks.video_counts)
                    video_before = callbacks.video_counts();
                if (callbacks.window_intervals)
                    (void) callbacks.window_intervals(true);
                measured.emplace(nvml, engines);
            }
            if (!wait(started + std::chrono::microseconds(uint64_t{offset} * 1000 / 90) - Clock::now()))
                break;
            const auto begin = Clock::now();
            decoded.submit(image.RtpTimestamp(), measured.has_value());
            const int status = decoder->Decode(image, false, image.capture_time_ms_);
            const auto elapsed = Clock::now() - begin;
            if (measured)
                durations.add(elapsed);
            if (status < 0) {
                decoded.failed(image.RtpTimestamp());
                if (result.error.empty())
                    result.error = "Decode returned " + std::to_string(status);
            }
        }
        if (!decoded.drain() && result.error.empty())
            result.error = "decoder callbacks did not finish before timeout";
        result.implementation = decoder->GetDecoderInfo().implementation_name;
        if (measured) {
            measured->finish();
            result.rendered =
                static_cast<int>((callbacks.rendered_frames ? callbacks.rendered_frames() : 0) - rendered_before);
            result.seconds = measured->seconds();
            result.cpu_percent = measured->cpu_percent();
            result.cpu_raw_percent = measured->cpu_percent();
            result.window_swaps = result.rendered;
            if (callbacks.video_counts) {
                const auto end = callbacks.video_counts();
                result.video.delivered = end.delivered - video_before.delivered;
                result.video.changed_swaps = end.changed_swaps - video_before.changed_swaps;
            }
            result.gpu_percent = measured->gpu();
            result.engine_percent = measured->decoder();
            result.engines = measured->engines();
        }
        const auto decode_stats = decoded.stats();
        result.captured = static_cast<int>(durations.count);
        result.frames = static_cast<int>(decode_stats.callback.count);
        result.codec_dropped = std::max(0, result.captured - result.frames);
        result.dropped = result.codec_dropped;
        result.decode_callback = decode_stats.callback;
        result.delivery_intervals = decode_stats.intervals;
        result.sink_handoff = decode_stats.handoff;
        result.quality_samples = decode_stats.compared;
        if (callbacks.window_intervals)
            result.window_intervals = callbacks.window_intervals(false);
        if (result.error.empty() && result.frames == 0)
            result.error = "no decoded frames during measurement";
        if (result.error.empty() && result.rendered == 0)
            result.error = "no viewer window swaps during measurement";
        result.gpu_frames = decoded.gpu();
        result.stage = durations;
        result.stage_ms_avg = durations.average();
        result.stage_ms_p95 = durations.percentile(95);
        result.psnr = decoded.psnr();
        result.ssim = decoded.ssim();
        decoder->Release();
        row(std::move(result));
    }

    void MediaBenchmark::Impl::run() {
        if (ScreenCapture::portal_available()) {
            kind = DesktopCaptureKind::Portal;
        }
        const auto sources = ScreenCapture::sources(kind);
        if (sources.empty()) {
            phase(BenchPhase::Finished, "no screen to capture");
            if (callbacks.on_finished)
                callbacks.on_finished({});
            return;
        }
        source = sources.front().id;
        phase(BenchPhase::Pattern, "probing the screen size");
        const auto screen = probe();
        if (!screen) {
            phase(BenchPhase::Finished, "the screen capture delivered no frame");
            if (callbacks.on_finished)
                callbacks.on_finished({});
            return;
        }
#if defined(__ANDROID__)
        auto hardware =
            std::make_shared<detail::HardwareEncoding>(detail::NvencLoader{}, detail::builtin_offers_h264());
#else
        auto hardware = std::make_shared<detail::HardwareEncoding>([] { return detail::load_nvenc_api(); },
                                                                   detail::builtin_offers_h264(),
                                                                   detail::hardware_decode_support);
#endif
        hardware->set_render_adapter(render_adapter);

        phase(BenchPhase::Pattern, "baseline: test pattern without capture");
        double baseline = 0;
        if (wait(std::chrono::seconds(1))) {
            const auto swaps = callbacks.rendered_frames ? callbacks.rendered_frames() : 0;
            const auto updates = callbacks.pattern_updates ? callbacks.pattern_updates() : 0;
            Measurement measured(nvml, engines);
            (void) wait(kBaseline);
            measured.finish();
            baseline = measured.cpu_percent();
            BenchRow result;
            result.encoder = "-";
            result.side = BenchSide::Baseline;
            result.seconds = measured.seconds();
            result.cpu_percent = baseline;
            result.cpu_raw_percent = baseline;
            result.window_swaps = (callbacks.rendered_frames ? callbacks.rendered_frames() : 0) - swaps;
            result.pattern_updates = (callbacks.pattern_updates ? callbacks.pattern_updates() : 0) - updates;
            result.gpu_percent = measured.gpu();
            result.engines = measured.engines();
            row(std::move(result));
        }

        std::vector<int> rates{30, kDefaultScreenFps};
        if (const int fastest = fastest_rate(refresh_rate); fastest > kDefaultScreenFps)
            rates.push_back(fastest);
        std::string devices;
        for (const std::string mode : {"software", "auto"}) {
            hardware->set_encoder(mode);
            if (const auto device = hardware->device())
                devices += (devices.empty() ? "" : "; ") + device->name;
            auto encoders = detail::create_video_encoder_factory(hardware);
            auto decoders = detail::create_video_decoder_factory(hardware);
            for (const int fps : rates) {
                detail::FrameSize previous{};
                for (const auto& preset : kPresets) {
                    if (!wait(Clock::duration::zero()))
                        break;
                    const auto fitted = detail::fit_within(screen->width, screen->height, preset.width, preset.height);
                    if (fitted.width == previous.width && fitted.height == previous.height)
                        continue;
                    previous = fitted;
                    const auto label = " " + mode + " " + std::to_string(preset.width) + "x" +
                                       std::to_string(preset.height) + " @" + std::to_string(fps);
                    phase(BenchPhase::Pattern, "streamer" + label);
                    const auto codec = hardware->screen_codec();
                    const auto format = pick_format(*encoders, codec_name(codec));
                    auto streamed = stream(hardware, *encoders, mode, preset, fps, baseline, false);
                    if (streamed.recording.empty() || !format)
                        continue;
                    const std::pair<int, int> size{static_cast<int>(streamed.recording.front()._encodedWidth),
                                                   static_cast<int>(streamed.recording.front()._encodedHeight)};
                    phase(BenchPhase::Video, "viewer" + label);
                    view(*decoders, mode, codec, *format, std::move(streamed), size.first, size.second, fps);
                    if (mode != "software" && codec == VideoCodec::Av1 && wait(Clock::duration::zero())) {
                        phase(BenchPhase::Pattern, "streamer" + label + " with an H.264 backup");
                        (void) stream(hardware, *encoders, mode, preset, fps, baseline, true);
                    }
                }
            }
        }
        std::string machine = "NVENC/encoder devices: " + (devices.empty() ? std::string("none") : devices);
        if (const auto names = nvml.names(); !names.empty())
            machine += "; NVML GPUs: " + names;
        phase(BenchPhase::Finished, "finished");
        if (callbacks.on_finished)
            callbacks.on_finished(std::move(machine));
    }

    MediaBenchmark::MediaBenchmark(BenchCallbacks callbacks, int64_t render_adapter, int refresh_rate)
        : impl_(std::make_unique<Impl>(std::move(callbacks), render_adapter, refresh_rate)) {}

    MediaBenchmark::~MediaBenchmark() { stop(); }

    void MediaBenchmark::start() {
        if (impl_->worker.joinable())
            return;
        impl_->worker = std::thread([impl = impl_.get()] {
#if defined(_WIN32)
            timeBeginPeriod(1);
#endif
            impl->run();
#if defined(_WIN32)
            timeEndPeriod(1);
#endif
        });
    }

    void MediaBenchmark::stop() {
        {
            std::scoped_lock lock(impl_->mutex);
            impl_->stopping = true;
        }
        impl_->wake.notify_all();
        if (impl_->worker.joinable())
            impl_->worker.join();
    }

} // namespace driscord::media
