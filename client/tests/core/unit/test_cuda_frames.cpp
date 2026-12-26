#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"

#include "api/make_ref_counted.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using Type = webrtc::VideoFrameBuffer::Type;

    struct FakeCuda {
        std::vector<std::vector<uint8_t>> memory;
        int downloads = 0;
        int pushes = 0;
        int pops = 0;
        int frees = 0;
        int releases = 0;
        int flags = 0;
    };

    FakeCuda* fake = nullptr;

    std::shared_ptr<const CudaDriver> fake_driver() {
        auto driver = std::make_shared<CudaDriver>();
        driver->cu = static_cast<CudaFunctions*>(std::calloc(1, sizeof(CudaFunctions)));
        auto& cu = *driver->cu;
        cu.cuDeviceGet = [](CUdevice* device, int ordinal) {
            *device = ordinal;
            return CUDA_SUCCESS;
        };
        cu.cuDevicePrimaryCtxSetFlags = [](CUdevice, unsigned flags) {
            fake->flags = static_cast<int>(flags);
            return CUDA_SUCCESS;
        };
        cu.cuDevicePrimaryCtxRetain = [](CUcontext* context, CUdevice) {
            *context = reinterpret_cast<CUcontext>(0x1234);
            return CUDA_SUCCESS;
        };
        cu.cuDevicePrimaryCtxRelease = [](CUdevice) {
            ++fake->releases;
            return CUDA_SUCCESS;
        };
        cu.cuCtxPushCurrent = [](CUcontext) {
            ++fake->pushes;
            return CUDA_SUCCESS;
        };
        cu.cuCtxPopCurrent = [](CUcontext*) {
            ++fake->pops;
            return CUDA_SUCCESS;
        };
        cu.cuMemAllocPitch = [](CUdeviceptr* pointer, size_t* pitch, size_t width, size_t height, unsigned) {
            *pitch = (width + 63) & ~size_t{63};
            auto& memory = fake->memory.emplace_back(*pitch * height);
            *pointer = reinterpret_cast<CUdeviceptr>(memory.data());
            return CUDA_SUCCESS;
        };
        cu.cuMemFree = [](CUdeviceptr) {
            ++fake->frees;
            return CUDA_SUCCESS;
        };
        cu.cuMemcpy2D = [](const CUDA_MEMCPY2D* copy) {
            ++fake->downloads;
            for (size_t row = 0; row < copy->Height; ++row)
                std::memcpy(static_cast<uint8_t*>(copy->dstHost) + row * copy->dstPitch,
                            reinterpret_cast<const uint8_t*>(copy->srcDevice) + row * copy->srcPitch,
                            copy->WidthInBytes);
            return CUDA_SUCCESS;
        };
        return driver;
    }

    uint8_t luma_at(int x, int y) { return static_cast<uint8_t>((x + 3 * y) & 0xff); }
    uint8_t cb_at(int x, int y) { return static_cast<uint8_t>(40 + x + y); }
    uint8_t cr_at(int x, int y) { return static_cast<uint8_t>(200 - x - y); }

    void paint(const CudaNv12Slot& slot, int width, int height) {
        auto* base = reinterpret_cast<uint8_t*>(slot.nv12);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) base[static_cast<size_t>(y) * slot.pitch + x] = luma_at(x, y);
        }
        auto* chroma = base + slot.pitch * static_cast<size_t>(height);
        for (int y = 0; y < height / 2; ++y) {
            for (int x = 0; x < width / 2; ++x) {
                chroma[static_cast<size_t>(y) * slot.pitch + 2 * x] = cb_at(x, y);
                chroma[static_cast<size_t>(y) * slot.pitch + 2 * x + 1] = cr_at(x, y);
            }
        }
    }

    class CudaFramesFake : public testing::Test {
    protected:
        void SetUp() override { fake = &state; }
        void TearDown() override { fake = nullptr; }

        FakeCuda state;
    };

    TEST_F(CudaFramesFake, PoolHandsOutEachSlotOnceAndFreesOnLastRelease) {
        {
            auto created = CudaNv12Pool::create(fake_driver(), 0, 64, 32, kCaptureTextureSlots);
            ASSERT_TRUE(created);
            const auto pool = *created;
            EXPECT_EQ(state.flags, CU_CTX_SCHED_BLOCKING_SYNC);
            std::vector<std::shared_ptr<const CudaNv12Slot>> slots;
            for (size_t index = 0; index < kCaptureTextureSlots; ++index) {
                slots.push_back(pool->acquire());
                ASSERT_TRUE(slots.back());
                EXPECT_EQ(slots.back()->index, index);
                EXPECT_EQ(slots.back()->pitch, 64U);
            }
            EXPECT_FALSE(pool->acquire());
            const auto full = pool->metrics();
            EXPECT_EQ(full.allocations, kCaptureTextureSlots);
            EXPECT_EQ(full.live_buffers, kCaptureTextureSlots);
            EXPECT_EQ(full.live_bytes_estimate, kCaptureTextureSlots * 64U * 32U * 3U / 2U);
            EXPECT_EQ(full.occupied_slots, kCaptureTextureSlots);
            EXPECT_EQ(full.peak_occupied_slots, kCaptureTextureSlots);
            EXPECT_EQ(full.no_free_slot, 1U);
            auto shared_slot = slots[2];
            slots[2].reset();
            EXPECT_EQ(pool->metrics().occupied_slots, kCaptureTextureSlots);
            shared_slot.reset();
            EXPECT_EQ(pool->metrics().occupied_slots, kCaptureTextureSlots - 1);
            const auto again = pool->acquire();
            ASSERT_TRUE(again);
            EXPECT_EQ(again->index, 2U);
            slots.clear();
            EXPECT_EQ(pool->metrics().occupied_slots, 1U);
            EXPECT_EQ(pool->metrics().live_buffers, kCaptureTextureSlots);
            EXPECT_EQ(state.frees, 0);
        }
        EXPECT_EQ(state.frees, static_cast<int>(kCaptureTextureSlots));
        EXPECT_EQ(state.releases, 1);
        EXPECT_EQ(state.pushes, state.pops);
        EXPECT_FALSE(CudaNv12Pool::create(fake_driver(), 0, 63, 32, 2));
    }

    TEST_F(CudaFramesFake, ReadBackMapsNv12I420AndCrops) {
        constexpr int kWidth = 64;
        constexpr int kHeight = 32;
        const auto pool = *CudaNv12Pool::create(fake_driver(), 0, kWidth, kHeight, 2);
        auto slot = pool->acquire();
        paint(*slot, kWidth, kHeight);
        auto buffer = webrtc::make_ref_counted<CudaFrameBuffer>(pool,
                                                                slot,
                                                                TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight});
        ASSERT_TRUE(CudaFrameBuffer::from(*buffer));
        EXPECT_TRUE(buffer->whole());
        EXPECT_EQ(buffer->type(), Type::kNative);
        auto types = std::array{Type::kNV12};
        const auto mapped = buffer->GetMappedFrameBuffer(types);
        ASSERT_TRUE(mapped);
        ASSERT_EQ(mapped->type(), Type::kNV12);
        const auto* nv12 = mapped->GetNV12();
        EXPECT_EQ(nv12->width(), kWidth);
        EXPECT_EQ(nv12->DataY()[5 * nv12->StrideY() + 7], luma_at(7, 5));
        EXPECT_EQ(nv12->DataUV()[3 * nv12->StrideUV() + 2 * 9], cb_at(9, 3));
        EXPECT_EQ(nv12->DataUV()[3 * nv12->StrideUV() + 2 * 9 + 1], cr_at(9, 3));
        const auto i420 = buffer->ToI420();
        ASSERT_TRUE(i420);
        EXPECT_EQ(i420->DataY()[31 * i420->StrideY() + 63], luma_at(63, 31));
        EXPECT_EQ(i420->DataU()[15 * i420->StrideU() + 31], cb_at(31, 15));
        EXPECT_EQ(i420->DataV()[15 * i420->StrideV() + 31], cr_at(31, 15));

        EXPECT_EQ(state.downloads, 1);
        const auto cropped = buffer->CropAndScale(8, 4, 32, 16, 32, 16);
        ASSERT_TRUE(cropped);
        EXPECT_FALSE(CudaFrameBuffer::from(*cropped)->whole());
        const auto crop = cropped->GetMappedFrameBuffer(types);
        ASSERT_TRUE(crop);
        EXPECT_EQ(state.downloads, 3);
        const auto* crop_nv12 = crop->GetNV12();
        EXPECT_EQ(crop_nv12->width(), 32);
        EXPECT_EQ(crop_nv12->height(), 16);
        EXPECT_EQ(crop_nv12->DataY()[0], luma_at(8, 4));
        EXPECT_EQ(crop_nv12->DataY()[15 * crop_nv12->StrideY() + 31], luma_at(39, 19));
        EXPECT_EQ(crop_nv12->DataUV()[0], cb_at(4, 2));
        EXPECT_EQ(crop_nv12->DataUV()[1], cr_at(4, 2));

        for (const int width : {32, 33}) {
            const auto view = buffer->CropAndScale(8, 0, width, kHeight, width, kHeight);
            ASSERT_TRUE(view);
            const auto before = state.downloads;
            const auto full_height = view->GetMappedFrameBuffer(types);
            ASSERT_TRUE(full_height);
            EXPECT_EQ(state.downloads - before, width == 32 ? 1 : 2);
            const auto* pixels = full_height->GetNV12();
            ASSERT_NE(pixels, nullptr);
            EXPECT_EQ(pixels->DataY()[31 * pixels->StrideY() + width - 1], luma_at(8 + width - 1, 31));
            EXPECT_EQ(pixels->DataUV()[15 * pixels->StrideUV() + (width - 1) / 2 * 2 + 1],
                      cr_at(4 + (width - 1) / 2, 15));
        }

        const auto scaled = buffer->Scale(32, 16);
        ASSERT_TRUE(scaled);
        const auto half = scaled->GetMappedFrameBuffer(types);
        ASSERT_TRUE(half);
        EXPECT_EQ(half->width(), 32);
        EXPECT_EQ(half->height(), 16);
        EXPECT_EQ(state.pushes, state.pops);
    }

    TEST_F(CudaFramesFake, GpuViewReadsTheSlotAndKeepsItBusy) {
        constexpr int kWidth = 64;
        constexpr int kHeight = 32;
        const auto pool = *CudaNv12Pool::create(fake_driver(), 0, kWidth, kHeight, 1);
        auto slot = pool->acquire();
        paint(*slot, kWidth, kHeight);
        auto buffer = webrtc::make_ref_counted<CudaFrameBuffer>(pool,
                                                                std::move(slot),
                                                                TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight});
        auto whole = buffer->gpu_view(1234);
        auto cropped = CudaFrameBuffer::from(*buffer->CropAndScale(10, 6, 20, 10, 20, 10))->gpu_view(5678);
        buffer = nullptr;
        EXPECT_FALSE(pool->acquire());

        ASSERT_TRUE(whole.frame);
        EXPECT_EQ(whole.frame->backend(), GpuFrameBackend::Cuda);
        EXPECT_EQ(static_cast<const CudaFrame&>(*whole.frame).context(), reinterpret_cast<CUcontext>(0x1234));
        EXPECT_EQ(whole.width, kWidth);
        EXPECT_EQ(whole.height, kHeight);
        EXPECT_EQ(whole.timestamp_us, 1234);
        EXPECT_EQ(whole.color, VideoColor::Bt709Limited);
        const auto pixels = read_back(whole);
        ASSERT_TRUE(pixels);
        EXPECT_EQ(pixels->format, DecodedVideoFormat::Nv12);
        EXPECT_EQ(pixels->y[31 * pixels->y_stride + 63], luma_at(63, 31));
        EXPECT_EQ(pixels->u[15 * pixels->u_stride + 2 * 31 + 1], cr_at(31, 15));

        EXPECT_EQ(cropped.width, 20);
        EXPECT_EQ(cropped.height, 10);
        const auto crop = read_back(cropped);
        ASSERT_TRUE(crop);
        EXPECT_EQ(crop->y[0], luma_at(10, 6));
        EXPECT_EQ(crop->y[9 * crop->y_stride + 19], luma_at(29, 15));
        EXPECT_EQ(crop->u[0], cb_at(5, 3));
        EXPECT_EQ(crop->u[4 * crop->u_stride + 2 * 9 + 1], cr_at(14, 7));

        whole = {};
        EXPECT_FALSE(pool->acquire());
        cropped = {};
        EXPECT_TRUE(pool->acquire());
        EXPECT_EQ(state.pushes, state.pops);
    }

} // namespace
