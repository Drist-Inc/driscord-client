#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/nvenc_api.hpp"
#include "media/video/codecs/nvenc_encoder.hpp"

#if defined(__linux__)
#include "media/media_config.hpp"
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"

#include "api/make_ref_counted.h"
#endif

#include "api/environment/environment_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/builtin_video_encoder_factory.h"
#include "api/video_codecs/h264_profile_level_id.h"
#include "api/video_codecs/video_encoder_factory.h"
#include "common_video/h264/h264_bitstream_parser.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/codecs/interface/common_constants.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "wait_helpers.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <set>
#include <thread>

namespace {
    using namespace driscord::media::detail;

    const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};

    thread_local int pushed_contexts = 0;

    webrtc::VideoCodec codec(int width = 640, int height = 360) {
        webrtc::VideoCodec value;
        value.codecType = webrtc::kVideoCodecAV1;
        value.width = width;
        value.height = height;
        value.startBitrate = 8000;
        value.maxBitrate = 50000;
        value.maxFramerate = 60;
        value.qpMax = 63;
        value.active = true;
        value.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        return value;
    }

    webrtc::VideoCodec h264_codec(int width = 640, int height = 360) {
        auto value = codec(width, height);
        value.codecType = webrtc::kVideoCodecH264;
        value.qpMax = 51;
        return value;
    }

    webrtc::SdpVideoFormat h264_format(webrtc::H264Profile profile, const char* mode = "1") {
        return webrtc::CreateH264Format(profile, webrtc::H264Level::kLevel3_1, mode);
    }

    const webrtc::SdpVideoFormat av1_format("AV1");

    webrtc::VideoEncoder::RateControlParameters rates(uint32_t bitrate, double fps = 60) {
        webrtc::VideoBitrateAllocation allocation;
        allocation.SetBitrate(0, 0, bitrate);
        return {allocation, fps};
    }

    webrtc::VideoFrame frame(int width = 640,
                             int height = 360,
                             uint32_t timestamp = 1234,
                             std::optional<webrtc::ColorSpace> colour = std::nullopt) {
        auto buffer = webrtc::I420Buffer::Create(width, height);
        std::memset(buffer->MutableDataY(), 41, buffer->StrideY() * height);
        std::memset(buffer->MutableDataU(), 90, buffer->StrideU() * buffer->ChromaHeight());
        std::memset(buffer->MutableDataV(), 170, buffer->StrideV() * buffer->ChromaHeight());
        auto builder = webrtc::VideoFrame::Builder().set_video_frame_buffer(buffer).set_rtp_timestamp(timestamp);
        if (colour)
            builder.set_color_space(*colour);
        return builder.build();
    }

    struct Gate {
        void wait() {
            std::unique_lock lock(mutex);
            ++inside;
            ready.wait(lock, [this] { return open; });
            --inside;
        }
        bool entered(int count) {
            for (int i = 0; i < 500 && inside.load() < count; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return inside.load() >= count;
        }
        void release() {
            {
                std::scoped_lock lock(mutex);
                open = true;
            }
            ready.notify_all();
        }
        std::mutex mutex;
        std::condition_variable ready;
        bool open{};
        std::atomic<int> inside{};
    };

    const std::array<uint8_t, 48> h264_idr{0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x80, 0x20, 0xda, 0x01, 0x40, 0x16,
                                           0xe8, 0x06, 0xd0, 0xa1, 0x35, 0x00, 0x00, 0x00, 0x01, 0x68, 0xce, 0x06,
                                           0xe2, 0x00, 0x00, 0x00, 0x01, 0x65, 0xb8, 0x40, 0xf0, 0x8c, 0x03, 0xf2,
                                           0x75, 0x67, 0xad, 0x41, 0x64, 0x24, 0x0e, 0xa0, 0xb2, 0x12, 0x1e, 0xf8};
    const std::array<uint8_t, 12> h264_slice{0x00, 0x00, 0x00, 0x01, 0x41, 0xe2, 0x01, 0x16, 0x0e, 0x3e, 0x2b, 0x86};

    class Frames final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override;
        void OnFrameDropped(uint32_t timestamp, int spatial_id, bool end) override;
        std::vector<webrtc::EncodedImage> images;
        std::vector<webrtc::CodecSpecificInfo> infos;
    };

    webrtc::EncodedImageCallback::Result Frames::OnEncodedImage(const webrtc::EncodedImage& image,
                                                                const webrtc::CodecSpecificInfo* info) {
        images.push_back(image);
        infos.push_back(*info);
        return Result(Result::OK);
    }

    void Frames::OnFrameDropped(uint32_t, int, bool) { ADD_FAILURE() << "Unexpected dropped frame"; }

    class NvencTest : public testing::Test {
    public:
        struct Session {
            int device{};
            NV_ENC_INITIALIZE_PARAMS params{};
            NV_ENC_CONFIG config{};
            NV_ENC_PIC_PARAMS picture{};
            GUID preset{};
            std::set<NV_ENC_REGISTERED_PTR> registered;
        };
        struct Input {
            unsigned pitch;
            std::vector<uint8_t> bytes;
        };
        enum class Failure
        {
            None,
            Preset,
            Initialize,
            Input,
            Output,
            Encode,
            Lock,
            Reconfigure
        };
        enum class Hang
        {
            None,
            Initialize,
            Lock
        };
        void SetUp() override;
        void TearDown() override;
        std::shared_ptr<HardwareEncoding> make_hardware(bool software_h264 = false);
        void enable_dispatch_refresh(NVENCSTATUS stale_status = NV_ENC_ERR_INVALID_VERSION);
        static NvencTest* current;
        std::shared_ptr<NvencApi> api;
        std::shared_ptr<Gate> gate{std::make_shared<Gate>()};
        std::shared_ptr<std::atomic<int>> loads{std::make_shared<std::atomic<int>>()};
        std::shared_ptr<HardwareEncoding> hardware;
        std::atomic<Hang> hang{Hang::None};
        int devices{1};
        int av1_device{0};
        int h264_device{-1};
        int session_limit{8};
        NVENCSTATUS session_limit_status{NV_ENC_ERR_OUT_OF_MEMORY};
        int opened{};
        std::array<int, 8> ordinals{0, 1, 2, 3, 4, 5, 6, 7};
        int contexts{};
        int inputs{};
        int outputs{};
        int reconfigured{};
        bool nv12{true};
        Failure failure{Failure::None};
        std::set<Session*> sessions;
        std::vector<uint32_t> flags;
        std::vector<uint8_t> copied;
        std::vector<NV_ENC_REGISTER_RESOURCE> registrations;
        uintptr_t next_resource{0x1000};
        int unregistered{};
        int maps{};
        int unmaps{};
        NV_ENC_INPUT_PTR mapped{};
        struct DispatchRefresh {
            NV_ENCODE_API_FUNCTION_LIST valid{};
            NV_ENCODE_API_FUNCTION_LIST replacement{};
            NVENCSTATUS stale_status{NV_ENC_ERR_INVALID_VERSION};
            NVENCSTATUS refresh_status{NV_ENC_SUCCESS};
            int stale_opens{};
            int refreshes{};
            int fresh_opens{};
            int fresh_encodes{};
            int fresh_queries{};
            int fresh_closes{};
            int stale_calls{};
        } dispatch;
        const std::array<uint8_t, 6> obu{0x12, 0, 0x32, 2, 0x11, 0x22};
    };

    NvencTest* NvencTest::current{};

    std::shared_ptr<HardwareEncoding> NvencTest::make_hardware(bool software_h264) {
        auto result = std::make_shared<HardwareEncoding>(
            [api = api, loads = loads]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++*loads;
                return api;
            },
            software_h264);
        result->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        return result;
    }

    void NvencTest::SetUp() {
        current = this;
        api = std::make_shared<NvencApi>();
        hardware = make_hardware();
        api->init = [](unsigned) { return CUDA_SUCCESS; };
        api->device_count = [](int* count) {
            *count = current->devices;
            return CUDA_SUCCESS;
        };
        api->device_get = [](CUdevice* device, int ordinal) {
            *device = ordinal;
            return CUDA_SUCCESS;
        };
        api->primary_set_flags = [](CUdevice, unsigned flags) {
            EXPECT_EQ(flags, static_cast<unsigned>(CU_CTX_SCHED_BLOCKING_SYNC));
            return CUDA_SUCCESS;
        };
        api->primary_retain = [](CUcontext* context, CUdevice device) {
            *context = reinterpret_cast<CUcontext>(&current->ordinals.at(static_cast<size_t>(device)));
            ++current->contexts;
            return CUDA_SUCCESS;
        };
        api->primary_release = [](CUdevice) {
            --current->contexts;
            return CUDA_SUCCESS;
        };
        api->context_push = [](CUcontext context) {
            EXPECT_NE(context, nullptr);
            ++pushed_contexts;
            return CUDA_SUCCESS;
        };
        api->context_pop = [](CUcontext* context) {
            EXPECT_GT(pushed_contexts, 0);
            --pushed_contexts;
            *context = nullptr;
            return CUDA_SUCCESS;
        };
        auto& f = api->functions;
        f.nvEncOpenEncodeSessionEx = [](NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS* params, void** encoder) {
            EXPECT_EQ(params->apiVersion, NVENCAPI_VERSION);
            EXPECT_EQ(params->deviceType, NV_ENC_DEVICE_TYPE_CUDA);
            if (static_cast<int>(current->sessions.size()) >= current->session_limit)
                return current->session_limit_status;
            auto* session = new Session;
            session->device = *static_cast<int*>(params->device);
            *encoder = session;
            current->sessions.insert(session);
            ++current->opened;
            return NV_ENC_SUCCESS;
        };
        f.nvEncDestroyEncoder = [](void* encoder) {
            auto* session = static_cast<Session*>(encoder);
            EXPECT_TRUE(session->registered.empty());
            current->sessions.erase(session);
            delete session;
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetEncodeGUIDCount = [](void* encoder, uint32_t* count) {
            const int device = static_cast<Session*>(encoder)->device;
            *count = (device == current->av1_device) + (device == current->h264_device);
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetEncodeGUIDs = [](void* encoder, GUID* guids, uint32_t, uint32_t* count) {
            const int device = static_cast<Session*>(encoder)->device;
            *count = 0;
            if (device == current->av1_device)
                guids[(*count)++] = NV_ENC_CODEC_AV1_GUID;
            if (device == current->h264_device)
                guids[(*count)++] = NV_ENC_CODEC_H264_GUID;
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetInputFormatCount = [](void*, GUID, uint32_t* count) {
            *count = 1;
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetInputFormats = [](void*, GUID, NV_ENC_BUFFER_FORMAT* formats, uint32_t, uint32_t* count) {
            formats[0] = current->nv12 ? NV_ENC_BUFFER_FORMAT_NV12 : NV_ENC_BUFFER_FORMAT_ARGB;
            *count = 1;
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetEncodeCaps = [](void*, GUID, NV_ENC_CAPS_PARAM*, int* value) {
            *value = 8192;
            return NV_ENC_SUCCESS;
        };
        f.nvEncGetEncodePresetConfigEx =
            [](void* encoder, GUID guid, GUID preset, NV_ENC_TUNING_INFO tuning, NV_ENC_PRESET_CONFIG* config) {
                static_cast<Session*>(encoder)->preset = guid;
                EXPECT_EQ(std::memcmp(&preset, &NV_ENC_PRESET_P3_GUID, sizeof(GUID)), 0);
                EXPECT_EQ(tuning, NV_ENC_TUNING_INFO_LOW_LATENCY);
                EXPECT_EQ(config->version, NV_ENC_PRESET_CONFIG_VER);
                return current->failure == Failure::Preset ? NV_ENC_ERR_GENERIC : NV_ENC_SUCCESS;
            };
        f.nvEncInitializeEncoder = [](void* encoder, NV_ENC_INITIALIZE_PARAMS* params) {
            auto& session = *static_cast<Session*>(encoder);
            session.params = *params;
            session.config = *params->encodeConfig;
            if (current->hang == Hang::Initialize) {
                const auto gate = current->gate;
                gate->wait();
                return NV_ENC_ERR_GENERIC;
            }
            return current->failure == Failure::Initialize ? NV_ENC_ERR_GENERIC : NV_ENC_SUCCESS;
        };
        f.nvEncCreateInputBuffer = [](void*, NV_ENC_CREATE_INPUT_BUFFER* params) {
            if (current->failure == Failure::Input)
                return NV_ENC_ERR_OUT_OF_MEMORY;
            EXPECT_EQ(params->bufferFmt, NV_ENC_BUFFER_FORMAT_NV12);
            auto* input = new Input{params->width + 16, {}};
            input->bytes.resize(input->pitch * params->height * 3 / 2);
            params->inputBuffer = input;
            ++current->inputs;
            return NV_ENC_SUCCESS;
        };
        f.nvEncDestroyInputBuffer = [](void*, NV_ENC_INPUT_PTR input) {
            delete static_cast<Input*>(input);
            --current->inputs;
            return NV_ENC_SUCCESS;
        };
        f.nvEncLockInputBuffer = [](void*, NV_ENC_LOCK_INPUT_BUFFER* params) {
            auto* input = static_cast<Input*>(params->inputBuffer);
            params->pitch = input->pitch;
            params->bufferDataPtr = input->bytes.data();
            return NV_ENC_SUCCESS;
        };
        f.nvEncUnlockInputBuffer = [](void*, NV_ENC_INPUT_PTR input) {
            current->copied = static_cast<Input*>(input)->bytes;
            return NV_ENC_SUCCESS;
        };
        f.nvEncCreateBitstreamBuffer = [](void*, NV_ENC_CREATE_BITSTREAM_BUFFER* params) {
            if (current->failure == Failure::Output)
                return NV_ENC_ERR_OUT_OF_MEMORY;
            params->bitstreamBuffer = new int;
            ++current->outputs;
            return NV_ENC_SUCCESS;
        };
        f.nvEncDestroyBitstreamBuffer = [](void*, NV_ENC_OUTPUT_PTR output) {
            delete static_cast<int*>(output);
            --current->outputs;
            return NV_ENC_SUCCESS;
        };
        f.nvEncRegisterResource = [](void* encoder, NV_ENC_REGISTER_RESOURCE* params) {
            EXPECT_GT(pushed_contexts, 0);
            params->registeredResource = reinterpret_cast<NV_ENC_REGISTERED_PTR>(current->next_resource++);
            static_cast<Session*>(encoder)->registered.insert(params->registeredResource);
            current->registrations.push_back(*params);
            return NV_ENC_SUCCESS;
        };
        f.nvEncUnregisterResource = [](void* encoder, NV_ENC_REGISTERED_PTR resource) {
            EXPECT_GT(pushed_contexts, 0);
            EXPECT_EQ(static_cast<Session*>(encoder)->registered.erase(resource), 1U);
            ++current->unregistered;
            return NV_ENC_SUCCESS;
        };
        f.nvEncMapInputResource = [](void* encoder, NV_ENC_MAP_INPUT_RESOURCE* params) {
            EXPECT_GT(pushed_contexts, 0);
            EXPECT_TRUE(static_cast<Session*>(encoder)->registered.contains(params->registeredResource));
            params->mappedResource =
                reinterpret_cast<NV_ENC_INPUT_PTR>(reinterpret_cast<uintptr_t>(params->registeredResource) + 0x100000);
            params->mappedBufferFmt = NV_ENC_BUFFER_FORMAT_NV12;
            current->mapped = params->mappedResource;
            ++current->maps;
            return NV_ENC_SUCCESS;
        };
        f.nvEncUnmapInputResource = [](void*, NV_ENC_INPUT_PTR input) {
            EXPECT_GT(pushed_contexts, 0);
            EXPECT_EQ(input, current->mapped);
            ++current->unmaps;
            return NV_ENC_SUCCESS;
        };
        f.nvEncEncodePicture = [](void* encoder, NV_ENC_PIC_PARAMS* picture) {
            EXPECT_GT(pushed_contexts, 0);
            static_cast<Session*>(encoder)->picture = *picture;
            current->flags.push_back(picture->encodePicFlags);
            return current->failure == Failure::Encode ? NV_ENC_ERR_DEVICE_NOT_EXIST : NV_ENC_SUCCESS;
        };
        f.nvEncLockBitstream = [](void* encoder, NV_ENC_LOCK_BITSTREAM* params) {
            if (current->hang == Hang::Lock) {
                const auto gate = current->gate;
                gate->wait();
                return NV_ENC_ERR_GENERIC;
            }
            if (current->failure == Failure::Lock)
                return NV_ENC_ERR_DEVICE_NOT_EXIST;
            const auto& session = *static_cast<Session*>(encoder);
            const auto& picture = session.picture;
            const bool idr = picture.encodePicFlags & NV_ENC_PIC_FLAG_FORCEIDR;
            if (std::memcmp(&session.params.encodeGUID, &NV_ENC_CODEC_H264_GUID, sizeof(GUID)) == 0) {
                params->bitstreamBufferPtr = const_cast<uint8_t*>(idr ? h264_idr.data() : h264_slice.data());
                params->bitstreamSizeInBytes = idr ? h264_idr.size() : h264_slice.size();
            } else {
                params->bitstreamBufferPtr = const_cast<uint8_t*>(current->obu.data());
                params->bitstreamSizeInBytes = current->obu.size();
            }
            params->outputTimeStamp = picture.inputTimeStamp;
            params->pictureType = idr ? NV_ENC_PIC_TYPE_IDR : NV_ENC_PIC_TYPE_P;
            params->hwEncodeStatus = 2;
            return NV_ENC_SUCCESS;
        };
        f.nvEncUnlockBitstream = [](void*, NV_ENC_OUTPUT_PTR) { return NV_ENC_SUCCESS; };
        f.nvEncReconfigureEncoder = [](void* encoder, NV_ENC_RECONFIGURE_PARAMS* params) {
            ++current->reconfigured;
            auto& session = *static_cast<Session*>(encoder);
            EXPECT_EQ(session.params.encodeConfig, params->reInitEncodeParams.encodeConfig);
            session.params = params->reInitEncodeParams;
            session.config = *session.params.encodeConfig;
            return current->failure == Failure::Reconfigure ? NV_ENC_ERR_DEVICE_NOT_EXIST : NV_ENC_SUCCESS;
        };
    }

    void NvencTest::TearDown() {
        gate->release();
        ASSERT_TRUE(test_util::wait_until([&] {
            hardware->new_call();
            return !hardware->broken();
        }));
        for (int i = 0; i < 500 && gate->inside.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        EXPECT_EQ(gate->inside.load(), 0);
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(contexts, 0);
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(outputs, 0);
        current = nullptr;
    }

    bool same(const GUID& a, const GUID& b) { return std::memcmp(&a, &b, sizeof(GUID)) == 0; }

    void NvencTest::enable_dispatch_refresh(NVENCSTATUS stale_status) {
        dispatch.valid = api->functions;
        dispatch.replacement = dispatch.valid;
        dispatch.replacement.version = NV_ENCODE_API_FUNCTION_LIST_VER;
        dispatch.stale_status = stale_status;
        dispatch.replacement.nvEncOpenEncodeSessionEx = [](NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS* params,
                                                           void** encoder) {
            ++current->dispatch.fresh_opens;
            return current->dispatch.valid.nvEncOpenEncodeSessionEx(params, encoder);
        };
        dispatch.replacement.nvEncDestroyEncoder = [](void* encoder) {
            ++current->dispatch.fresh_closes;
            return current->dispatch.valid.nvEncDestroyEncoder(encoder);
        };
        dispatch.replacement.nvEncEncodePicture = [](void* encoder, NV_ENC_PIC_PARAMS* picture) {
            ++current->dispatch.fresh_encodes;
            return current->dispatch.valid.nvEncEncodePicture(encoder, picture);
        };
        dispatch.replacement.nvEncGetEncodeGUIDCount = [](void* encoder, uint32_t* count) {
            ++current->dispatch.fresh_queries;
            return current->dispatch.valid.nvEncGetEncodeGUIDCount(encoder, count);
        };
        api->functions.nvEncOpenEncodeSessionEx = [](NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS*, void**) {
            ++current->dispatch.stale_opens;
            return current->dispatch.stale_status;
        };
        api->functions.nvEncDestroyEncoder = [](void*) {
            ++current->dispatch.stale_calls;
            return NV_ENC_ERR_INVALID_VERSION;
        };
        api->functions.nvEncEncodePicture = [](void*, NV_ENC_PIC_PARAMS*) {
            ++current->dispatch.stale_calls;
            return NV_ENC_ERR_INVALID_VERSION;
        };
        api->functions.nvEncGetEncodeGUIDCount = [](void*, uint32_t*) {
            ++current->dispatch.stale_calls;
            return NV_ENC_ERR_INVALID_VERSION;
        };
        api->create_instance = [](NV_ENCODE_API_FUNCTION_LIST* functions) {
            EXPECT_EQ(functions->version, NV_ENCODE_API_FUNCTION_LIST_VER);
            ++current->dispatch.refreshes;
            if (current->dispatch.refresh_status == NV_ENC_SUCCESS)
                *functions = current->dispatch.replacement;
            return current->dispatch.refresh_status;
        };
    }

    TEST_F(NvencTest, InvalidVersionRefreshesOnlyTheNewSessionAndUsesItsDispatchForEncodingAndRelease) {
        NvencSession live(api);
        ASSERT_TRUE(live.open(0));
        const auto live_open = live.functions().nvEncOpenEncodeSessionEx;
        const auto live_close = live.functions().nvEncDestroyEncoder;
        enable_dispatch_refresh();
        const auto shared_open = api->functions.nvEncOpenEncodeSessionEx;
        const auto shared_close = api->functions.nvEncDestroyEncoder;
        const auto shared_encode = api->functions.nvEncEncodePicture;
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames encoded;
        ASSERT_EQ(encoder->RegisterEncodeCompleteCallback(&encoded), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 1);
        EXPECT_EQ(dispatch.fresh_opens, 1);
        EXPECT_EQ(dispatch.fresh_encodes, 1);
        EXPECT_EQ(dispatch.stale_calls, 0);
        EXPECT_EQ(encoded.images.size(), 1U);
        EXPECT_EQ(contexts, 2);
        EXPECT_EQ(sessions.size(), 2U);
        EXPECT_EQ(api->functions.nvEncOpenEncodeSessionEx, shared_open);
        EXPECT_EQ(api->functions.nvEncDestroyEncoder, shared_close);
        EXPECT_EQ(api->functions.nvEncEncodePicture, shared_encode);
        EXPECT_EQ(live.functions().nvEncOpenEncodeSessionEx, live_open);
        EXPECT_EQ(live.functions().nvEncDestroyEncoder, live_close);
        ASSERT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(dispatch.fresh_closes, 1);
        EXPECT_EQ(dispatch.stale_calls, 0);
        EXPECT_EQ(contexts, 1);
        EXPECT_EQ(sessions.size(), 1U);
        live.close();
        EXPECT_EQ(dispatch.fresh_closes, 1);
        EXPECT_EQ(dispatch.stale_calls, 0);
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(contexts, 0);
    }

    TEST_F(NvencTest, CapabilityQueriesUseTheRefreshedOwningSessionDispatch) {
        enable_dispatch_refresh();
        const auto device = find_nvenc_device(api);
        ASSERT_TRUE(device);
        EXPECT_TRUE(device->av1.supported);
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 1);
        EXPECT_EQ(dispatch.fresh_opens, 1);
        EXPECT_EQ(dispatch.fresh_queries, 1);
        EXPECT_EQ(dispatch.fresh_closes, 1);
        EXPECT_EQ(dispatch.stale_calls, 0);
        EXPECT_NE(api->functions.nvEncGetEncodeGUIDCount, dispatch.replacement.nvEncGetEncodeGUIDCount);
    }

    TEST_F(NvencTest, SessionResourceErrorsDoNotRefreshOrRetryTheApi) {
        enable_dispatch_refresh(NV_ENC_ERR_OUT_OF_MEMORY);
        NvencSession session(api);
        const auto result = session.open(0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().status, NV_ENC_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 0);
        EXPECT_EQ(dispatch.fresh_opens, 0);
        EXPECT_EQ(contexts, 0);
    }

    TEST_F(NvencTest, ASecondVersionErrorStopsAfterOneRefreshAndReleasesTheCudaContext) {
        enable_dispatch_refresh();
        dispatch.replacement.nvEncOpenEncodeSessionEx = [](NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS*, void**) {
            ++current->dispatch.fresh_opens;
            return NV_ENC_ERR_INVALID_VERSION;
        };
        NvencSession session(api);
        const auto result = session.open(0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().status, NV_ENC_ERR_INVALID_VERSION);
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 1);
        EXPECT_EQ(dispatch.fresh_opens, 1);
        EXPECT_FALSE(session.handle());
        EXPECT_EQ(contexts, 0);
    }

    TEST_F(NvencTest, FailedRefreshStopsWithoutRetryingOrReplacingTheSessionDispatch) {
        enable_dispatch_refresh();
        dispatch.refresh_status = NV_ENC_ERR_GENERIC;
        NvencSession session(api);
        const auto initial_open = session.functions().nvEncOpenEncodeSessionEx;
        const auto result = session.open(0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().status, NV_ENC_ERR_GENERIC);
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 1);
        EXPECT_EQ(dispatch.fresh_opens, 0);
        EXPECT_EQ(session.functions().nvEncOpenEncodeSessionEx, initial_open);
        EXPECT_EQ(contexts, 0);
    }

    TEST_F(NvencTest, AnIncompleteRefreshedTableStopsBeforeRetryingTheSessionOpen) {
        enable_dispatch_refresh();
        dispatch.replacement.nvEncEncodePicture = nullptr;
        NvencSession session(api);
        const auto initial_open = session.functions().nvEncOpenEncodeSessionEx;
        const auto result = session.open(0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().status, NV_ENC_ERR_INVALID_VERSION);
        EXPECT_EQ(result.error().message, "NVENC function table incomplete");
        EXPECT_EQ(dispatch.stale_opens, 1);
        EXPECT_EQ(dispatch.refreshes, 1);
        EXPECT_EQ(dispatch.fresh_opens, 0);
        EXPECT_EQ(session.functions().nvEncOpenEncodeSessionEx, initial_open);
        EXPECT_EQ(contexts, 0);
    }

    TEST_F(NvencTest, MissingLibraryAndUnsupportedDeviceKeepBuiltinFormatsAndSoftwareAv1) {
        const auto missing = load_nvenc_api("driscord-nvenc-library-does-not-exist");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error(), "NVENC library unavailable");
        const auto env = webrtc::CreateEnvironment();
        auto builtin = webrtc::CreateBuiltinVideoEncoderFactory();
        auto expected_formats = builtin->GetSupportedFormats();
        if (std::ranges::any_of(expected_formats, [](const auto& f) { return f.name == "H264"; }))
            expected_formats.emplace_back("HYBRIDTILE1");
        av1_device = -1;
        for (const auto& driver : {std::shared_ptr<NvencApi>{}, api}) {
            auto factory = create_video_encoder_factory(driver);
            EXPECT_EQ(factory->GetSupportedFormats(), expected_formats);
            auto encoder = factory->Create(env, av1_format);
            ASSERT_NE(encoder, nullptr);
            const auto config = codec();
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_FALSE(encoder->GetEncoderInfo().is_hardware_accelerated);
        }
        nv12 = false;
        av1_device = 0;
        EXPECT_FALSE(find_nvenc_device(api));
    }

    TEST_F(NvencTest, HardwareSwitchKeepsTheDriverUntouchedUntilEnabled) {
        hardware->set_mode(driscord::media::VideoEncodingMode::Software);
        auto factory = create_video_encoder_factory(hardware);
        const auto env = webrtc::CreateEnvironment();
        EXPECT_FALSE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        EXPECT_FALSE(factory->GetSupportedFormats().empty());
        EXPECT_EQ(hardware->screen_codec(), driscord::media::VideoCodec::Av1);
        auto software = factory->Create(env, av1_format);
        ASSERT_NE(software, nullptr);
        auto config = codec();
        ASSERT_EQ(software->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_FALSE(software->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(*loads, 0);
        software.reset();

        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        auto builtin = webrtc::CreateBuiltinVideoEncoderFactory();
        auto expected_formats = builtin->GetSupportedFormats();
        if (std::ranges::any_of(expected_formats, [](const auto& f) { return f.name == "H264"; }))
            expected_formats.emplace_back("HYBRIDTILE1");
        EXPECT_EQ(factory->GetSupportedFormats(), expected_formats);
        EXPECT_EQ(*loads, 0);
        EXPECT_TRUE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        auto hardware_encoder = factory->Create(env, av1_format);
        ASSERT_NE(hardware_encoder, nullptr);
        ASSERT_EQ(hardware_encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(sessions.empty());
        Frames frames;
        hardware_encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(hardware_encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(sessions.size(), 1U);
        hardware_encoder.reset();
        EXPECT_EQ(*loads, 1);

        hardware->set_mode(driscord::media::VideoEncodingMode::Software);
        EXPECT_FALSE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        EXPECT_EQ(*loads, 1);
    }

    TEST_F(NvencTest, EnumeratesAllSupportedNvidiaDevicesAndSelectsTheRequestedOne) {
        devices = 3;
        av1_device = 1;
        h264_device = 0;
        const auto options = hardware->available_encoders();
        ASSERT_EQ(options.size(), 4U);
        EXPECT_EQ(options[0].id, "auto");
        EXPECT_EQ(options[1].id, "software");
        EXPECT_EQ(options[2].id, "nvenc:0");
        EXPECT_EQ(options[3].id, "nvenc:1");
        hardware->set_encoder("nvenc:0");
        ASSERT_TRUE(hardware->device());
        EXPECT_EQ(hardware->device()->device.ordinal, 0);
        hardware->set_encoder("nvenc:1");
        ASSERT_TRUE(hardware->device());
        EXPECT_EQ(hardware->device()->device.ordinal, 1);
        hardware->set_encoder("nvenc:100");
        EXPECT_FALSE(hardware->device());
        EXPECT_FALSE(hardware->broken());
        hardware->set_encoder("nvenc:invalid");
        EXPECT_FALSE(hardware->device());
        EXPECT_FALSE(hardware->broken());
        hardware->set_encoder("software");
        EXPECT_FALSE(hardware->device());
        hardware->set_encoder("unknown");
        EXPECT_EQ(hardware->encoder(), "software");
    }

    TEST_F(NvencTest, AutoResolvesToTheFirstNvencDeviceAndKeepsItsCodec) {
        devices = 2;
        av1_device = 1;
        hardware->set_encoder("auto");
        EXPECT_EQ(hardware->screen_codec(), driscord::media::VideoCodec::Av1);
        EXPECT_EQ(hardware->mode(), driscord::media::VideoEncodingMode::Nvenc);
        ASSERT_TRUE(hardware->device());
        EXPECT_EQ(hardware->device()->device.ordinal, 1);
        EXPECT_EQ(hardware->encoder(), "auto");
    }

    TEST_F(NvencTest, AutoFallsBackToSoftwareWhenNoHardwareEncoderIsFound) {
        auto missing = std::make_shared<HardwareEncoding>(
            []() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                return std::unexpected("NVENC library unavailable");
            },
            false);
        missing->set_encoder("auto");
        EXPECT_FALSE(missing->device());
        EXPECT_EQ(missing->mode(), driscord::media::VideoEncodingMode::Software);
        EXPECT_EQ(missing->screen_codec(), driscord::media::VideoCodec::Av1);
        EXPECT_FALSE(missing->broken());
    }

    TEST_F(NvencTest, HardwareSwitchFallsBackToSoftwareWhenTheLibraryIsMissing) {
        auto loads_missing = std::make_shared<std::atomic<int>>();
        auto missing = std::make_shared<HardwareEncoding>(
            [loads_missing]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++*loads_missing;
                return std::unexpected("NVENC library unavailable");
            },
            false);
        missing->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        auto factory = create_video_encoder_factory(missing);
        auto encoder = factory->Create(webrtc::CreateEnvironment(), av1_format);
        ASSERT_NE(encoder, nullptr);
        EXPECT_FALSE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        EXPECT_EQ(missing->screen_codec(), driscord::media::VideoCodec::Av1);
        EXPECT_FALSE(missing->broken());
        EXPECT_EQ(*loads_missing, 1);
    }

    TEST_F(NvencTest, PicksAv1DeviceAndLeavesVp8AndOtherScalabilityModesInSoftware) {
        devices = 2;
        av1_device = 1;
        const auto device = find_nvenc_device(api);
        ASSERT_TRUE(device);
        EXPECT_EQ(device->ordinal, 1);
        EXPECT_TRUE(device->av1.supported);
        EXPECT_FALSE(device->h264.supported);
        auto factory = create_video_encoder_factory(api);
        auto builtin = webrtc::CreateBuiltinVideoEncoderFactory();
        auto expected_formats = builtin->GetSupportedFormats();
        if (std::ranges::any_of(expected_formats, [](const auto& f) { return f.name == "H264"; }))
            expected_formats.emplace_back("HYBRIDTILE1");
        EXPECT_EQ(factory->GetSupportedFormats(), expected_formats);
        EXPECT_TRUE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        EXPECT_FALSE(factory->QueryCodecSupport(av1_format, "L1T2", std::nullopt).is_power_efficient);
        EXPECT_FALSE(
            factory->QueryCodecSupport(av1_format, "L1T1", webrtc::Resolution{16384, 16384}).is_power_efficient);
        const auto env = webrtc::CreateEnvironment();
        auto vp8 = factory->Create(env, webrtc::SdpVideoFormat("VP8"));
        auto camera = codec();
        camera.codecType = webrtc::kVideoCodecVP8;
        *camera.VP8() = webrtc::VideoEncoder::GetDefaultVp8Settings();
        ASSERT_EQ(vp8->InitEncode(&camera, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_FALSE(vp8->GetEncoderInfo().is_hardware_accelerated);
        auto av1 = factory->Create(env, av1_format);
        auto config = codec();
        config.SetScalabilityMode(webrtc::ScalabilityMode::kL1T2);
        ASSERT_EQ(av1->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_FALSE(av1->GetEncoderInfo().is_hardware_accelerated);
    }

    TEST_F(NvencTest, PrefersADeviceWithAv1OverAnEarlierH264OnlyDevice) {
        devices = 2;
        h264_device = 0;
        av1_device = 1;
        const auto device = find_nvenc_device(api);
        ASSERT_TRUE(device);
        EXPECT_EQ(device->ordinal, 1);
        EXPECT_TRUE(device->av1.supported);
        EXPECT_EQ(device->av1.max_width, 8192);
        EXPECT_FALSE(device->h264.supported);
        h264_device = 1;
        const auto both = find_nvenc_device(api);
        ASSERT_TRUE(both);
        EXPECT_TRUE(both->av1.supported);
        EXPECT_TRUE(both->h264.supported);
    }

    TEST_F(NvencTest, H264OnlyDeviceOffersConstrainedBaselineAndMainAtPacketizationModeOne) {
        av1_device = -1;
        h264_device = 0;
        const auto device = find_nvenc_device(api);
        ASSERT_TRUE(device);
        EXPECT_FALSE(device->av1.supported);
        EXPECT_TRUE(device->h264.supported);
        EXPECT_TRUE(nvenc_encodes(*device, h264_format(webrtc::H264Profile::kProfileConstrainedBaseline)));
        EXPECT_TRUE(nvenc_encodes(*device, h264_format(webrtc::H264Profile::kProfileMain)));
        EXPECT_FALSE(nvenc_encodes(*device, h264_format(webrtc::H264Profile::kProfileMain, "0")));
        EXPECT_FALSE(nvenc_encodes(*device, h264_format(webrtc::H264Profile::kProfileConstrainedBaseline, "0")));
        EXPECT_FALSE(nvenc_encodes(*device, h264_format(webrtc::H264Profile::kProfileHigh)));
        EXPECT_FALSE(nvenc_encodes(*device, av1_format));
        EXPECT_FALSE(nvenc_encodes(*device, webrtc::SdpVideoFormat("VP8")));
        av1_device = 0;
        h264_device = -1;
        const auto av1_only = find_nvenc_device(api);
        ASSERT_TRUE(av1_only);
        EXPECT_TRUE(nvenc_encodes(*av1_only, av1_format));
        EXPECT_FALSE(nvenc_encodes(*av1_only, h264_format(webrtc::H264Profile::kProfileMain)));
    }

    TEST_F(NvencTest, ScreenCodecFollowsTheSwitchTheDeviceAndTheSoftwareH264Fallback) {
        using driscord::media::VideoCodec;
        hardware->set_mode(driscord::media::VideoEncodingMode::Software);
        EXPECT_EQ(hardware->screen_codec(), VideoCodec::Av1);
        EXPECT_EQ(*loads, 0);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        EXPECT_EQ(hardware->screen_codec(), VideoCodec::Av1);
        av1_device = -1;
        h264_device = 0;
        EXPECT_EQ(make_hardware(true)->screen_codec(), VideoCodec::H264);
        EXPECT_EQ(make_hardware(false)->screen_codec(), VideoCodec::Av1);
        h264_device = 0;
        av1_device = 0;
        EXPECT_EQ(make_hardware(true)->screen_codec(), VideoCodec::Av1);
        av1_device = -1;
        h264_device = -1;
        EXPECT_EQ(make_hardware(true)->screen_codec(), VideoCodec::Av1);
    }

    TEST_F(NvencTest, ConfiguresLowLatencyL1T1AndReconfiguresOnlyRates) {
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec(2560, 1440);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(sessions.empty());
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->Encode(frame(2560, 1440), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(sessions.size(), 1U);
        const auto& session = **sessions.begin();
        EXPECT_TRUE(same(session.preset, NV_ENC_CODEC_AV1_GUID));
        EXPECT_EQ(session.params.enableEncodeAsync, 0U);
        EXPECT_EQ(session.params.enablePTD, 1U);
        EXPECT_EQ(session.params.encodeWidth, 2560U);
        EXPECT_EQ(session.config.gopLength, NVENC_INFINITE_GOPLENGTH);
        EXPECT_EQ(session.config.frameIntervalP, 1);
        EXPECT_EQ(session.config.rcParams.rateControlMode, NV_ENC_PARAMS_RC_CBR);
        EXPECT_EQ(session.config.rcParams.averageBitRate, 8000000U);
        EXPECT_EQ(session.config.rcParams.vbvBufferSize, 800000U);
        EXPECT_EQ(session.config.rcParams.vbvInitialDelay, 400000U);
        EXPECT_EQ(session.config.rcParams.enableLookahead, 0U);
        EXPECT_EQ(session.config.encodeCodecConfig.av1Config.outputAnnexBFormat, 0U);
        EXPECT_EQ(session.config.encodeCodecConfig.av1Config.repeatSeqHdr, 1U);
        EXPECT_EQ(session.config.encodeCodecConfig.av1Config.maxNumRefFramesInDPB, 2U);
        EXPECT_EQ(session.config.encodeCodecConfig.av1Config.numFwdRefs, NV_ENC_NUM_REF_FRAMES_2);
        EXPECT_EQ(session.config.encodeCodecConfig.av1Config.maxTemporalLayersMinus1, 0U);
        EXPECT_EQ(inputs, 4);
        EXPECT_EQ(outputs, 4);
        encoder->SetRates(rates(50000000, 59.94));
        EXPECT_EQ(opened, 1);
        EXPECT_EQ(reconfigured, 1);
        EXPECT_EQ(session.config.rcParams.averageBitRate, 50000000U);
        EXPECT_EQ(session.config.rcParams.maxBitRate, 50000000U);
        EXPECT_EQ(session.params.frameRateNum, config.maxFramerate * 1000U);
        EXPECT_EQ(session.params.frameRateDen, 1000U);
        encoder->SetRates(rates(90000000, 59.94));
        EXPECT_EQ(reconfigured, 1);
        encoder->SetRates(rates(2000000, 30));
        EXPECT_EQ(session.config.rcParams.maxBitRate, 2000000U);
        encoder->SetRates(rates(1000000, std::numeric_limits<double>::quiet_NaN()));
        EXPECT_EQ(reconfigured, 2);
        const auto info = encoder->GetEncoderInfo();
        EXPECT_EQ(info.implementation_name, "NVENC");
        EXPECT_TRUE(info.is_hardware_accelerated);
        EXPECT_FALSE(info.supports_simulcast);
        EXPECT_TRUE(info.resolution_bitrate_limits.empty());
    }

    TEST_F(NvencTest, OpensOnlyForRequestedFramesAndReleasesPausedAv1AndH264Sessions) {
        for (const auto& format : {av1_format, h264_format(webrtc::H264Profile::kProfileMain)}) {
            SCOPED_TRACE(format.name);
            auto encoder = create_nvenc_encoder(api, 0, format, hardware);
            auto config = format.name == "AV1" ? codec() : h264_codec();
            config.startBitrate = 0;
            config.maxFramerate = 120;
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            const int before = opened;
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(sessions.empty());
            EXPECT_EQ(contexts, 0);
            EXPECT_EQ(inputs, 0);
            EXPECT_EQ(outputs, 0);
            EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
            encoder->SetRates(rates(4000000, 119.88));
            encoder->SetRates(rates(6000000, 120));
            EXPECT_EQ(opened, before);
            EXPECT_TRUE(sessions.empty());
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sessions.size(), 1U);
            EXPECT_EQ(opened, before + 1);
            EXPECT_EQ((**sessions.begin()).params.frameRateNum, 120000U);
            EXPECT_EQ((**sessions.begin()).config.rcParams.averageBitRate, 6000000U);
            ASSERT_EQ(encoder->Encode(frame(640, 360, 2), nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_EQ(opened, before + 1);
            EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
            encoder->SetRates(rates(0));
            EXPECT_TRUE(sessions.empty());
            EXPECT_EQ(contexts, 0);
            EXPECT_EQ(inputs, 0);
            EXPECT_EQ(outputs, 0);
            EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
            encoder->SetRates(rates(8000000, 4));
            EXPECT_TRUE(sessions.empty());
            const auto full_range = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                       webrtc::ColorSpace::TransferID::kBT709,
                                                       webrtc::ColorSpace::MatrixID::kBT709,
                                                       webrtc::ColorSpace::RangeID::kFull);
            ASSERT_EQ(encoder->Encode(frame(1280, 720, 3, full_range), nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sessions.size(), 1U);
            EXPECT_EQ(opened, before + 2);
            EXPECT_EQ((**sessions.begin()).params.encodeWidth, 1280U);
            EXPECT_EQ((**sessions.begin()).params.encodeHeight, 720U);
            EXPECT_EQ((**sessions.begin()).params.frameRateNum, 120000U);
            EXPECT_EQ((**sessions.begin()).config.rcParams.averageBitRate, 8000000U);
            EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
            EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_FORCEIDR, 0U);
            EXPECT_EQ(frames.images.back().RtpTimestamp(), 3U);
            if (format.name == "AV1") {
                EXPECT_TRUE(frames.infos.back().template_structure);
                EXPECT_EQ((**sessions.begin()).config.encodeCodecConfig.av1Config.colorRange, 1U);
            } else {
                EXPECT_TRUE(frames.infos.back().codecSpecific.H264.idr_frame);
                EXPECT_EQ((**sessions.begin()).config.encodeCodecConfig.h264Config.h264VUIParameters.videoFullRangeFlag,
                          1U);
            }
            EXPECT_FALSE(hardware->broken());
            ASSERT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(sessions.empty());
        }
    }

    TEST_F(NvencTest, SixConfiguredCodecLayersUseSessionsOnlyForTheTwoRequestedLayers) {
        session_limit = 2;
        std::array<std::unique_ptr<webrtc::VideoEncoder>, 6> encoders;
        Frames frames;
        for (size_t i = 0; i < encoders.size(); ++i) {
            const bool av1 = i < 3;
            const auto format = av1 ? av1_format : h264_format(webrtc::H264Profile::kProfileMain);
            encoders[i] = create_nvenc_encoder(api, 0, format, hardware);
            const auto config = av1 ? codec() : h264_codec();
            encoders[i]->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoders[i]->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            encoders[i]->SetRates(rates(0));
        }
        EXPECT_EQ(opened, 0);
        EXPECT_TRUE(sessions.empty());
        for (const size_t active : {0U, 3U}) {
            encoders[active]->SetRates(rates(4000000, 120));
            ASSERT_EQ(encoders[active]->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        }
        EXPECT_EQ(opened, 2);
        EXPECT_EQ(sessions.size(), 2U);
        ASSERT_EQ(frames.images.size(), 2U);
        encoders[0]->SetRates(rates(0));
        EXPECT_EQ(sessions.size(), 1U);
        encoders[1]->SetRates(rates(4000000, 120));
        EXPECT_EQ(sessions.size(), 1U);
        ASSERT_EQ(encoders[1]->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(opened, 3);
        EXPECT_EQ(sessions.size(), 2U);
        EXPECT_TRUE(encoders[1]->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(NvencTest, ADriverFailureBeforeTheFirstFrameDoesNotOpenADeferredSession) {
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        hardware->mark_broken("another encoder failed");
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(opened, 0);
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(contexts, 0);
        EXPECT_TRUE(frames.images.empty());
    }

    TEST_F(NvencTest, ConfiguresH264ProfileEntropyGopReferencesAndSignalling) {
        av1_device = -1;
        h264_device = 0;
        for (const bool main : {true, false}) {
            auto encoder = create_nvenc_encoder(api,
                                                0,
                                                h264_format(main ? webrtc::H264Profile::kProfileMain
                                                                 : webrtc::H264Profile::kProfileConstrainedBaseline),
                                                hardware);
            const auto config = h264_codec(1920, 1080);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(sessions.empty());
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->Encode(frame(1920, 1080), nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sessions.size(), 1U);
            const auto& session = **sessions.begin();
            EXPECT_TRUE(same(session.preset, NV_ENC_CODEC_H264_GUID));
            EXPECT_TRUE(same(session.params.encodeGUID, NV_ENC_CODEC_H264_GUID));
            EXPECT_TRUE(same(session.config.profileGUID,
                             main ? NV_ENC_H264_PROFILE_MAIN_GUID : NV_ENC_H264_PROFILE_BASELINE_GUID));
            EXPECT_EQ(session.params.enablePTD, 1U);
            EXPECT_EQ(session.config.gopLength, NVENC_INFINITE_GOPLENGTH);
            EXPECT_EQ(session.config.frameIntervalP, 1);
            EXPECT_EQ(session.config.rcParams.rateControlMode, NV_ENC_PARAMS_RC_CBR);
            EXPECT_EQ(session.config.rcParams.averageBitRate, 8000000U);
            const auto& h264 = session.config.encodeCodecConfig.h264Config;
            EXPECT_EQ(h264.level, static_cast<uint32_t>(NV_ENC_LEVEL_AUTOSELECT));
            EXPECT_EQ(h264.idrPeriod, NVENC_INFINITE_GOPLENGTH);
            EXPECT_EQ(h264.repeatSPSPPS, 1U);
            EXPECT_EQ(h264.maxNumRefFrames, 2U);
            EXPECT_EQ(h264.numRefL0, NV_ENC_NUM_REF_FRAMES_2);
            EXPECT_EQ(h264.chromaFormatIDC, 1U);
            EXPECT_EQ(h264.sliceMode, 0U);
            EXPECT_EQ(h264.entropyCodingMode,
                      main ? NV_ENC_H264_ENTROPY_CODING_MODE_CABAC : NV_ENC_H264_ENTROPY_CODING_MODE_CAVLC);
            EXPECT_EQ(h264.h264VUIParameters.videoSignalTypePresentFlag, 1U);
            EXPECT_EQ(h264.h264VUIParameters.colourDescriptionPresentFlag, 1U);
            EXPECT_EQ(h264.h264VUIParameters.colourPrimaries, NV_ENC_VUI_COLOR_PRIMARIES_BT709);
            EXPECT_EQ(h264.h264VUIParameters.transferCharacteristics, NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709);
            EXPECT_EQ(h264.h264VUIParameters.colourMatrix, NV_ENC_VUI_MATRIX_COEFFS_BT709);
            EXPECT_EQ(h264.h264VUIParameters.videoFullRangeFlag, 0U);
            encoder.reset();
            EXPECT_TRUE(sessions.empty());
        }
    }

    TEST_F(NvencTest, H264FramesCarryPacketizationModeIdrFlagQpAndForcedKeyframes) {
        av1_device = -1;
        h264_device = 0;
        auto encoder =
            create_nvenc_encoder(api, 0, h264_format(webrtc::H264Profile::kProfileConstrainedBaseline), hardware);
        const auto config = h264_codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_FORCEIDR, 0U);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_OUTPUT_SPSPPS, 0U);
        ASSERT_EQ(frames.images.size(), 1U);
        EXPECT_EQ(frames.images[0]._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_EQ(frames.images[0].qp_, 35);
        EXPECT_EQ(frames.infos[0].codecType, webrtc::kVideoCodecH264);
        EXPECT_EQ(frames.infos[0].codecSpecific.H264.packetization_mode, webrtc::H264PacketizationMode::NonInterleaved);
        EXPECT_EQ(frames.infos[0].codecSpecific.H264.temporal_idx, webrtc::kNoTemporalIdx);
        EXPECT_TRUE(frames.infos[0].codecSpecific.H264.idr_frame);
        EXPECT_FALSE(frames.infos[0].generic_frame_info);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(flags.back(), 0U);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
        EXPECT_EQ(frames.images.back().qp_, 37);
        EXPECT_FALSE(frames.infos.back().codecSpecific.H264.idr_frame);
        const std::vector<webrtc::VideoFrameType> key{webrtc::VideoFrameType::kVideoFrameKey};
        ASSERT_EQ(encoder->Encode(frame(), &key), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_FORCEIDR, 0U);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_OUTPUT_SPSPPS, 0U);
        EXPECT_TRUE(frames.infos.back().codecSpecific.H264.idr_frame);
        encoder->SetRates(rates(0));
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
        encoder->SetRates(rates(4000000));
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(NvencTest, CompletedBitstreamStatusKeepsAv1AndH264OnHardware) {
        for (const auto& format : {av1_format, h264_format(webrtc::H264Profile::kProfileMain)}) {
            SCOPED_TRACE(format.name);
            auto encoder = create_nvenc_encoder(api, 0, format, hardware);
            const auto config = format.name == "AV1" ? codec() : h264_codec();
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(encoder->Encode(frame(640, 360, 5678), nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(frames.images.size(), 2U);
            EXPECT_EQ(frames.images[0]._frameType, webrtc::VideoFrameType::kVideoFrameKey);
            EXPECT_EQ(frames.images[1]._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
            EXPECT_EQ(frames.images[1].RtpTimestamp(), 5678U);
            EXPECT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
            EXPECT_FALSE(hardware->broken());
        }
    }

    TEST_F(NvencTest, PacketizationModeZeroNeverUsesTheHardware) {
        av1_device = -1;
        h264_device = 0;
        auto encoder =
            create_nvenc_encoder(api, 0, h264_format(webrtc::H264Profile::kProfileConstrainedBaseline, "0"), hardware);
        const auto config = h264_codec();
        EXPECT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(opened, 0);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(NvencTest, SignalsBt709LimitedRangeAndFollowsTheFrameColourSpace) {
        const auto full_range = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                   webrtc::ColorSpace::TransferID::kBT709,
                                                   webrtc::ColorSpace::MatrixID::kBT709,
                                                   webrtc::ColorSpace::RangeID::kFull);
        auto av1 = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        av1->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(av1->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(av1->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        {
            const auto& c = (**sessions.begin()).config.encodeCodecConfig.av1Config;
            EXPECT_EQ(c.colorPrimaries, NV_ENC_VUI_COLOR_PRIMARIES_BT709);
            EXPECT_EQ(c.transferCharacteristics, NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709);
            EXPECT_EQ(c.matrixCoefficients, NV_ENC_VUI_MATRIX_COEFFS_BT709);
            EXPECT_EQ(c.colorRange, 0U);
        }
        ASSERT_EQ(av1->Encode(frame(640,
                                    360,
                                    1,
                                    webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                       webrtc::ColorSpace::TransferID::kBT709,
                                                       webrtc::ColorSpace::MatrixID::kBT709,
                                                       webrtc::ColorSpace::RangeID::kLimited)),
                              nullptr),
                  WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(opened, 1);
        ASSERT_EQ(av1->Encode(frame(640, 360, 2, full_range), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(opened, 2);
        EXPECT_EQ((**sessions.begin()).config.encodeCodecConfig.av1Config.colorRange, 1U);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        av1.reset();

        av1_device = -1;
        h264_device = 0;
        auto h264 = create_nvenc_encoder(api, 0, h264_format(webrtc::H264Profile::kProfileMain), hardware);
        const auto h264_config = h264_codec();
        h264->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(h264->InitEncode(&h264_config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(h264->Encode(frame(640, 360, 3, full_range), nullptr), WEBRTC_VIDEO_CODEC_OK);
        const auto& vui = (**sessions.begin()).config.encodeCodecConfig.h264Config.h264VUIParameters;
        EXPECT_EQ(vui.videoFullRangeFlag, 1U);
        EXPECT_EQ(vui.colourPrimaries, NV_ENC_VUI_COLOR_PRIMARIES_BT709);
        EXPECT_EQ(vui.colourDescriptionPresentFlag, 1U);
    }

    TEST_F(NvencTest, CopiesPitchedNv12AndReportsKeyframesDependenciesPauseAndResize) {
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(copied[0], 41);
        EXPECT_EQ(copied[(640 + 16) * 360], 90);
        EXPECT_EQ(copied[(640 + 16) * 360 + 1], 170);
        ASSERT_EQ(frames.images.size(), 1U);
        EXPECT_EQ(frames.images[0].RtpTimestamp(), 1234U);
        EXPECT_EQ(frames.images[0]._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_TRUE(frames.infos[0].template_structure);
        ASSERT_TRUE(frames.infos[0].generic_frame_info);
        EXPECT_FALSE(frames.infos[0].generic_frame_info->encoder_buffers[0].referenced);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(flags.back(), 0U);
        EXPECT_FALSE(frames.infos.back().template_structure);
        EXPECT_TRUE(frames.infos.back().generic_frame_info->encoder_buffers[0].referenced);
        const std::vector<webrtc::VideoFrameType> key{webrtc::VideoFrameType::kVideoFrameKey};
        ASSERT_EQ(encoder->Encode(frame(), &key), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_FORCEIDR, 0U);
        EXPECT_NE(flags.back() & NV_ENC_PIC_FLAG_OUTPUT_SPSPPS, 0U);
        encoder->SetRates(rates(0));
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(outputs, 0);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
        EXPECT_EQ(frames.images.size(), 3U);
        encoder->SetRates(rates(4000000));
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        ASSERT_EQ(encoder->Encode(frame(1280, 720), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(opened, 3);
        EXPECT_EQ(sessions.size(), 1U);
        EXPECT_EQ(frames.images.back()._encodedWidth, 1280U);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_EQ((**sessions.begin()).config.rcParams.averageBitRate, 4000000U);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(NvencTest, ReleasesPartialInitializationAndDefersSetRatesFailureToEncode) {
        for (const auto point : {Failure::Preset, Failure::Initialize, Failure::Input, Failure::Output}) {
            failure = point;
            hardware->new_call();
            auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
            const auto config = codec();
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(sessions.empty());
            EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
            EXPECT_TRUE(sessions.empty());
            EXPECT_EQ(contexts, 0);
            EXPECT_EQ(inputs, 0);
            EXPECT_EQ(outputs, 0);
        }
        failure = Failure::None;
        hardware->new_call();
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        failure = Failure::Reconfigure;
        encoder->SetRates(rates(1000000));
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(sessions.empty());
    }

    TEST_F(NvencTest, DeferredSessionInitializationFailureFallsBackWithTheFirstFrame) {
        for (const auto point : {Failure::Preset, Failure::Initialize, Failure::Input, Failure::Output}) {
            failure = Failure::None;
            auto selected = make_hardware();
            auto factory = create_video_encoder_factory(selected);
            auto encoder = factory->Create(webrtc::CreateEnvironment(), av1_format);
            const auto config = codec();
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
            EXPECT_TRUE(sessions.empty());
            encoder->SetRates(rates(4000000));
            failure = point;
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_FALSE(encoder->GetEncoderInfo().is_hardware_accelerated);
            EXPECT_TRUE(sessions.empty());
            EXPECT_EQ(contexts, 0);
            EXPECT_EQ(inputs, 0);
            EXPECT_EQ(outputs, 0);
            ASSERT_EQ(frames.images.size(), 1U);
            EXPECT_EQ(frames.images.front().RtpTimestamp(), 1234U);
            EXPECT_EQ(frames.images.front()._encodedWidth, 640U);
            EXPECT_EQ(frames.images.front()._encodedHeight, 360U);
            EXPECT_EQ(frames.images.front()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        }
    }

    TEST_F(NvencTest, RejectsInvalidConfigWithoutOpeningASession) {
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        EXPECT_EQ(encoder->InitEncode(nullptr, settings), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        auto config = codec(641, 360);
        EXPECT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        config = codec();
        config.numberOfSimulcastStreams = 2;
        EXPECT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_ERR_SIMULCAST_PARAMETERS_NOT_SUPPORTED);
        config = h264_codec();
        EXPECT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        EXPECT_EQ(opened, 0);
    }

    TEST_F(NvencTest, SimulcastOpensTwoSessionsAndFallsBackOnlyForTheExhaustedLayer) {
        for (const int limit : {2, 1}) {
            session_limit = limit;
            auto limited = make_hardware();
            auto factory = create_video_encoder_factory(limited);
            auto encoder = factory->Create(webrtc::CreateEnvironment(), av1_format);
            auto config = codec();
            config.numberOfSimulcastStreams = 2;
            for (int i = 0; i < 2; ++i) {
                auto& stream = config.simulcastStream[i];
                stream.width = config.width / (2 - i);
                stream.height = config.height / (2 - i);
                stream.maxFramerate = 60;
                stream.numberOfTemporalLayers = 1;
                stream.minBitrate = 30;
                stream.targetBitrate = 500;
                stream.maxBitrate = i ? 50000 : 1000;
                stream.qpMax = 63;
                stream.active = true;
            }
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(sessions.empty());
            EXPECT_FALSE(limited->broken());
            auto rate = rates(500000);
            rate.bitrate.SetBitrate(1, 0, 4000000);
            encoder->SetRates(rate);
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_EQ(sessions.size(), static_cast<size_t>(limit));
            ASSERT_EQ(frames.images.size(), 2U);
            EXPECT_EQ(frames.images[0].SimulcastIndex(), 0);
            EXPECT_EQ(frames.images[1].SimulcastIndex(), 1);
            EXPECT_EQ(frames.images[0]._encodedWidth, 320U);
            EXPECT_EQ(frames.images[1]._encodedWidth, 640U);
            rate.bitrate.SetBitrate(1, 0, 0);
            encoder->SetRates(rate);
            EXPECT_EQ(sessions.size(), 1U);
            encoder->SetRates(rates(0));
            EXPECT_TRUE(sessions.empty());
            encoder.reset();
            EXPECT_TRUE(sessions.empty());
        }
    }

    TEST_F(NvencTest, ASessionLimitSendsOnlyThatEncoderToSoftwareAndLeavesTheHardwareUsable) {
        session_limit = 1;
        auto first = create_nvenc_encoder(api, 0, av1_format, hardware);
        auto second = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        first->RegisterEncodeCompleteCallback(&frames);
        second->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(first->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(second->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(sessions.empty());
        EXPECT_FALSE(hardware->broken());
        EXPECT_EQ(first->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(second->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(NvencTest, AClientKeyErrorOnH264KeepsTheAv1DeviceAndOtherSessionsUsable) {
        h264_device = 0;
        ASSERT_TRUE(hardware->device());
        session_limit = 1;
        session_limit_status = NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY;
        auto primary = create_nvenc_encoder(api, 0, av1_format, hardware);
        auto backup = create_nvenc_encoder(api, 0, h264_format(webrtc::H264Profile::kProfileMain), hardware);
        const auto primary_config = codec();
        const auto backup_config = h264_codec();
        Frames primary_frames;
        Frames backup_frames;
        primary->RegisterEncodeCompleteCallback(&primary_frames);
        backup->RegisterEncodeCompleteCallback(&backup_frames);
        ASSERT_EQ(primary->InitEncode(&primary_config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(backup->InitEncode(&backup_config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(primary->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(backup->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_FALSE(hardware->broken());
        ASSERT_TRUE(hardware->device());
        EXPECT_EQ(sessions.size(), 1U);
        EXPECT_EQ(contexts, 1);
        EXPECT_EQ(inputs, 4);
        EXPECT_EQ(outputs, 4);
        EXPECT_TRUE(backup_frames.images.empty());
        ASSERT_EQ(primary->Encode(frame(1280, 720, 2), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(primary->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(primary_frames.images.back()._encodedWidth, 1280U);
        EXPECT_EQ(primary_frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        session_limit = 2;
        auto factory = create_video_encoder_factory(hardware);
        auto additional = factory->Create(webrtc::CreateEnvironment(), av1_format);
        Frames additional_frames;
        additional->RegisterEncodeCompleteCallback(&additional_frames);
        ASSERT_EQ(additional->InitEncode(&primary_config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(additional->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(additional->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(sessions.size(), 2U);
        EXPECT_FALSE(hardware->broken());
        ASSERT_EQ(primary->Release(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(backup->Release(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(additional->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(contexts, 0);
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(outputs, 0);
    }

    TEST_F(NvencTest, DriverDisappearingTriggersWebRtcSoftwareFallback) {
        for (const auto point : {Failure::Encode, Failure::Lock, Failure::Reconfigure}) {
            failure = Failure::None;
            auto failing = make_hardware();
            auto factory = create_video_encoder_factory(failing);
            auto encoder = factory->Create(webrtc::CreateEnvironment(), av1_format);
            auto config = codec();
            Frames frames;
            encoder->RegisterEncodeCompleteCallback(&frames);
            ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
            if (point == Failure::Reconfigure)
                ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            failure = point;
            encoder->SetRates(rates(4000000));
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_FALSE(encoder->GetEncoderInfo().is_hardware_accelerated);
            EXPECT_TRUE(sessions.empty());
            EXPECT_TRUE(failing->broken());
            ASSERT_EQ(frames.images.size(), point == Failure::Reconfigure ? 2U : 1U);
            EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        }
    }

    TEST_F(NvencTest, AHungEncodeFallsBackWithinTheDeadlineAndReleasesTheDriverAfterItReturns) {
        auto factory = create_video_encoder_factory(hardware);
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(sessions.size(), 1U);
        hang = Hang::Lock;
        const auto started = std::chrono::steady_clock::now();
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        const auto elapsed = std::chrono::steady_clock::now() - started;
        ASSERT_TRUE(gate->entered(1));
        EXPECT_GE(elapsed, std::chrono::milliseconds(150));
        EXPECT_LT(elapsed, std::chrono::seconds(2));
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);

        hang = Hang::None;
        EXPECT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        auto replacement = create_nvenc_encoder(api, 0, av1_format, hardware);
        EXPECT_EQ(replacement->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        auto software = factory->Create(webrtc::CreateEnvironment(), av1_format);
        ASSERT_NE(software, nullptr);
        ASSERT_EQ(software->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_FALSE(software->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_FALSE(factory->QueryCodecSupport(av1_format, "L1T1", std::nullopt).is_power_efficient);
        EXPECT_EQ(hardware->screen_codec(), driscord::media::VideoCodec::Av1);
        encoder.reset();
        replacement.reset();
        software.reset();
        EXPECT_EQ(opened, 1);
        EXPECT_EQ(*loads, 0);
        EXPECT_EQ(sessions.size(), 1U);
        EXPECT_EQ(contexts, 1);

        hardware->new_call();
        EXPECT_TRUE(hardware->broken());
        gate->release();
        ASSERT_TRUE(test_util::wait_until([&] {
            hardware->new_call();
            return !hardware->broken();
        }));
        EXPECT_TRUE(sessions.empty());
        EXPECT_EQ(contexts, 0);
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(outputs, 0);
        auto recovered = factory->Create(webrtc::CreateEnvironment(), av1_format);
        ASSERT_EQ(recovered->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        recovered->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(recovered->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(recovered->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(*loads, 1);
        EXPECT_EQ(opened, 3);
        recovered.reset();
    }

    TEST_F(NvencTest, AHungEncodeInsideTheSimulcastAdapterMovesThatLayerToSoftwareWithAKeyframe) {
        auto factory = create_video_encoder_factory(hardware);
        auto encoder = factory->Create(webrtc::CreateEnvironment(), av1_format);
        auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        encoder->SetRates(rates(4000000));
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        hang = Hang::Lock;
        ASSERT_EQ(encoder->Encode(frame(640, 360, 99), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_TRUE(gate->entered(1));
        EXPECT_FALSE(encoder->GetEncoderInfo().is_hardware_accelerated);
        ASSERT_EQ(frames.images.size(), 2U);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_TRUE(hardware->broken());
        encoder.reset();
    }

    TEST_F(NvencTest, AHungSessionInitFallsBackAfterTheInitDeadline) {
        hang = Hang::Initialize;
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(sessions.empty());
        const auto started = std::chrono::steady_clock::now();
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        const auto elapsed = std::chrono::steady_clock::now() - started;
        ASSERT_TRUE(gate->entered(1));
        EXPECT_GE(elapsed, std::chrono::milliseconds(2900));
        EXPECT_LT(elapsed, std::chrono::seconds(6));
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(sessions.size(), 1U);
        EXPECT_EQ(opened, 1);
        encoder.reset();
        EXPECT_EQ(sessions.size(), 1U);
    }

    TEST_F(NvencTest, AHungProbeBreaksTheHardwareUntilTheNextCall) {
        auto blocked = std::make_shared<HardwareEncoding>(
            [api = api, loads = loads, gate = gate]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                if (++*loads == 1) {
                    gate->wait();
                    return std::unexpected("released");
                }
                return api;
            },
            false);
        blocked->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto started = std::chrono::steady_clock::now();
        EXPECT_EQ(blocked->screen_codec(), driscord::media::VideoCodec::Av1);
        EXPECT_GE(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(2900));
        EXPECT_TRUE(blocked->broken());
        const auto again = std::chrono::steady_clock::now();
        EXPECT_FALSE(blocked->device());
        EXPECT_LT(std::chrono::steady_clock::now() - again, std::chrono::milliseconds(500));
        EXPECT_EQ(*loads, 1);
        blocked->new_call();
        EXPECT_TRUE(blocked->broken());
        gate->release();
        ASSERT_TRUE(test_util::wait_until([&] {
            blocked->new_call();
            return !blocked->broken();
        }));
        EXPECT_TRUE(blocked->device());
        EXPECT_EQ(*loads, 2);
    }
#if defined(__linux__)
    using driscord::media::kCaptureTextureSlots;

    std::atomic<int> cuda_slots{};
    std::atomic<CUdeviceptr> cuda_pointer{0x10000000};
    int cuda_context{};

    std::shared_ptr<const CudaDriver> fake_cuda() {
        auto driver = std::make_shared<CudaDriver>();
        driver->cu = static_cast<CudaFunctions*>(std::calloc(1, sizeof(CudaFunctions)));
        auto& cu = *driver->cu;
        cu.cuDeviceGet = [](CUdevice* device, int ordinal) {
            *device = ordinal;
            return CUDA_SUCCESS;
        };
        cu.cuDevicePrimaryCtxRetain = [](CUcontext* context, CUdevice) {
            *context = reinterpret_cast<CUcontext>(&cuda_context);
            return CUDA_SUCCESS;
        };
        cu.cuDevicePrimaryCtxRelease = [](CUdevice) { return CUDA_SUCCESS; };
        cu.cuCtxPushCurrent = [](CUcontext) { return CUDA_SUCCESS; };
        cu.cuCtxPopCurrent = [](CUcontext* context) {
            *context = nullptr;
            return CUDA_SUCCESS;
        };
        cu.cuMemAllocPitch = [](CUdeviceptr* pointer, size_t* pitch, size_t width, size_t, unsigned) {
            *pointer = cuda_pointer.fetch_add(0x1000000);
            *pitch = (width + 511) / 512 * 512;
            ++cuda_slots;
            return CUDA_SUCCESS;
        };
        cu.cuMemFree = [](CUdeviceptr) {
            --cuda_slots;
            return CUDA_SUCCESS;
        };
        cu.cuMemcpy2D = [](const CUDA_MEMCPY2D* copy) {
            for (size_t row = 0; row < copy->Height; ++row)
                std::memset(static_cast<uint8_t*>(copy->dstHost) + row * copy->dstPitch, 77, copy->WidthInBytes);
            return CUDA_SUCCESS;
        };
        return driver;
    }

    std::shared_ptr<CudaNv12Pool> cuda_pool(int ordinal, int width, int height) {
        auto pool = CudaNv12Pool::create(fake_cuda(), ordinal, width, height, kCaptureTextureSlots);
        EXPECT_TRUE(pool) << pool.error();
        return pool ? *pool : nullptr;
    }

    webrtc::VideoFrame cuda_frame(const std::shared_ptr<CudaNv12Pool>& pool, uint32_t timestamp) {
        auto slot = pool->acquire();
        EXPECT_TRUE(slot);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer = webrtc::make_ref_counted<CudaFrameBuffer>(
            pool,
            std::move(slot),
            TextureView{{0, 0, pool->width(), pool->height()}, pool->width(), pool->height()});
        return webrtc::VideoFrame::Builder().set_video_frame_buffer(buffer).set_rtp_timestamp(timestamp).build();
    }

    TEST_F(NvencTest, NativeCudaSlotsRegisterOncePerPoolRevisionAndSlotAndMapEveryFrame) {
        auto pool = cuda_pool(0, 640, 360);
        ASSERT_TRUE(pool);
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        std::set<void*> slots;
        const uint32_t count = kCaptureTextureSlots + 3;
        for (uint32_t i = 0; i < count; ++i) {
            const auto frame = cuda_frame(pool, 1000 + i);
            const auto& slot = CudaFrameBuffer::from(*frame.video_frame_buffer())->slot();
            slots.insert(reinterpret_cast<void*>(slot.nv12));
            ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sessions.size(), 1U);
            const auto& picture = (**sessions.begin()).picture;
            EXPECT_EQ(picture.inputBuffer, mapped);
            EXPECT_EQ(picture.bufferFmt, NV_ENC_BUFFER_FORMAT_NV12);
            EXPECT_EQ(picture.inputPitch, slot.pitch);
            EXPECT_EQ(picture.inputWidth, 640U);
            EXPECT_EQ(picture.inputHeight, 360U);
            EXPECT_EQ(maps, static_cast<int>(i) + 1);
            EXPECT_EQ(unmaps, maps);
        }
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(frames.images.size(), count);
        EXPECT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
        ASSERT_EQ(registrations.size(), kCaptureTextureSlots);
        std::set<void*> registered;
        for (const auto& registration : registrations) {
            EXPECT_EQ(registration.resourceType, NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR);
            EXPECT_EQ(registration.bufferFormat, NV_ENC_BUFFER_FORMAT_NV12);
            EXPECT_EQ(registration.bufferUsage, NV_ENC_INPUT_IMAGE);
            EXPECT_EQ(registration.width, 640U);
            EXPECT_EQ(registration.height, 360U);
            EXPECT_EQ(registration.pitch, 1024U);
            registered.insert(registration.resourceToRegister);
        }
        EXPECT_EQ(registered, slots);
        EXPECT_EQ(unregistered, 0);
        ASSERT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(unregistered, static_cast<int>(kCaptureTextureSlots));
    }

    TEST_F(NvencTest, ANewCudaPoolRevisionReregistersAndARegistrationKeepsItsPoolUntilRelease) {
        const int before = cuda_slots;
        auto first = cuda_pool(0, 640, 360);
        ASSERT_TRUE(first);
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(cuda_frame(first, 1), nullptr), WEBRTC_VIDEO_CODEC_OK);
        const std::weak_ptr<CudaNv12Pool> released = first;
        const auto first_slot = registrations.back().resourceToRegister;
        first = nullptr;
        encoder->SetRates(rates(4000000));
        EXPECT_EQ(reconfigured, 1);
        EXPECT_FALSE(released.expired()) << "The registration keeps the pool's memory";
        EXPECT_EQ(cuda_slots, before + static_cast<int>(kCaptureTextureSlots));
        auto second = cuda_pool(0, 640, 360);
        ASSERT_TRUE(second);
        ASSERT_EQ(encoder->Encode(cuda_frame(second, 2), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(unregistered, 1);
        ASSERT_EQ(registrations.size(), 2U);
        EXPECT_NE(registrations.back().resourceToRegister, first_slot);
        for (int i = 0; i < 500 && !released.expired(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        EXPECT_TRUE(released.expired());
        EXPECT_EQ(cuda_slots, before + static_cast<int>(kCaptureTextureSlots));
        const std::weak_ptr<CudaNv12Pool> kept = second;
        second = nullptr;
        ASSERT_EQ(encoder->Encode(cuda_frame(kept.lock(), 3), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(registrations.size(), 3U);
        EXPECT_EQ(unregistered, 1);
        ASSERT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(unregistered, 3);
        for (int i = 0; i < 500 && !kept.expired(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        EXPECT_TRUE(kept.expired());
        EXPECT_EQ(cuda_slots, before);
    }

    TEST_F(NvencTest, CudaFramesOfAnotherDeviceOrACroppedViewAreEncodedFromAReadback) {
        devices = 2;
        auto other = cuda_pool(1, 640, 360);
        auto own = cuda_pool(0, 1280, 720);
        ASSERT_TRUE(other && own);
        auto encoder = create_nvenc_encoder(api, 0, av1_format, hardware);
        const auto config = codec();
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        ASSERT_EQ(encoder->InitEncode(&config, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(cuda_frame(other, 1), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(registrations.empty());
        EXPECT_EQ(inputs, 4);
        ASSERT_FALSE(copied.empty());
        EXPECT_EQ(copied[0], 77);
        const auto whole = cuda_frame(own, 2);
        const auto cropped = whole.video_frame_buffer()->CropAndScale(0, 0, 640, 360, 640, 360);
        ASSERT_TRUE(cropped);
        ASSERT_TRUE(CudaFrameBuffer::from(*cropped));
        EXPECT_FALSE(CudaFrameBuffer::from(*cropped)->whole());
        copied.clear();
        ASSERT_EQ(
            encoder->Encode(webrtc::VideoFrame::Builder().set_video_frame_buffer(cropped).set_rtp_timestamp(3).build(),
                            nullptr),
            WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(registrations.empty());
        ASSERT_FALSE(copied.empty());
        EXPECT_EQ(copied[0], 77);
        ASSERT_EQ(encoder->Encode(whole, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(registrations.size(), 1U);
        EXPECT_EQ(inputs, 0);
        EXPECT_EQ(frames.images.size(), 3U);
        EXPECT_EQ(frames.images.back()._encodedWidth, 1280U);
        ASSERT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(unregistered, 1);
    }
#endif

    TEST_F(NvencTest, ReleaseIdleDropsDeviceImmediatelyOrOnceActiveHandlesFinish) {
        ASSERT_TRUE(hardware->device().has_value());
        EXPECT_TRUE(hardware->device_snapshot().has_value());
        EXPECT_EQ(*loads, 1);

        // Idle release immediately drops the cached hardware device and resets to Pending.
        hardware->release_idle();
        EXPECT_FALSE(hardware->device_snapshot().has_value());

        // Subsequent device() re-probes cleanly.
        ASSERT_TRUE(hardware->device().has_value());
        EXPECT_EQ(*loads, 2);

        // Deferred release waits for backend, operation, and pending cleanup handles.
        auto backend = hardware->backend_lifetime(1);
        auto op = hardware->operation();
        auto cleanup = hardware->pending_cleanup();
        hardware->release_idle();
        EXPECT_TRUE(hardware->device_snapshot().has_value());

        backend.reset();
        EXPECT_TRUE(hardware->device_snapshot().has_value());
        cleanup.reset();
        EXPECT_TRUE(hardware->device_snapshot().has_value());
        op.reset();
        EXPECT_FALSE(hardware->device_snapshot().has_value());

        // new_call() cancels a pending deferred release before the last handle drops.
        ASSERT_TRUE(hardware->device().has_value());
        EXPECT_EQ(*loads, 3);
        auto active = hardware->backend_lifetime(2);
        hardware->release_idle();
        hardware->new_call();
        active.reset();
        EXPECT_TRUE(hardware->device_snapshot().has_value());
    }
} // namespace
