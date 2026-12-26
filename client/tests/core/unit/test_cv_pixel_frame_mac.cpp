#include "media/video/gpu/macos/cv_pixel_frame.hpp"

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreVideo/CoreVideo.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

#include <gtest/gtest.h>

namespace driscord::media::detail { namespace {

    constexpr int kWidth = 64;
    constexpr int kHeight = 36;
    constexpr uint8_t kLeft = 50;
    constexpr uint8_t kRight = 200;
    constexpr uint8_t kU = 90;
    constexpr uint8_t kV = 170;

    CVPixelBufferRef create_nv12(int width, int height) {
        CFDictionaryRef surface = CFDictionaryCreate(kCFAllocatorDefault,
                                                     nullptr,
                                                     nullptr,
                                                     0,
                                                     &kCFTypeDictionaryKeyCallBacks,
                                                     &kCFTypeDictionaryValueCallBacks);
        const void* keys[] = {kCVPixelBufferIOSurfacePropertiesKey};
        const void* values[] = {surface};
        CFDictionaryRef attributes = CFDictionaryCreate(kCFAllocatorDefault,
                                                        keys,
                                                        values,
                                                        1,
                                                        &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
        CVPixelBufferRef buffer = nullptr;
        CVPixelBufferCreate(kCFAllocatorDefault,
                            width,
                            height,
                            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                            attributes,
                            &buffer);
        CFRelease(attributes);
        CFRelease(surface);
        if (!buffer || CVPixelBufferLockBaseAddress(buffer, 0) != kCVReturnSuccess)
            return buffer;
        auto* y = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 0));
        const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
        for (int row = 0; row < height; ++row) {
            std::memset(y + row * y_stride, kLeft, static_cast<size_t>(width / 2));
            std::memset(y + row * y_stride + width / 2, kRight, static_cast<size_t>(width - width / 2));
        }
        auto* uv = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 1));
        const size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 1);
        for (int row = 0; row < (height + 1) / 2; ++row) {
            for (int column = 0; column < (width + 1) / 2; ++column) {
                uv[row * uv_stride + column * 2] = kU;
                uv[row * uv_stride + column * 2 + 1] = kV;
            }
        }
        CVPixelBufferUnlockBaseAddress(buffer, 0);
        return buffer;
    }

    class CvPixelFrame : public testing::Test {
    protected:
        void SetUp() override {
            pixels = create_nv12(kWidth, kHeight);
            ASSERT_TRUE(pixels);
            ASSERT_TRUE(CVPixelBufferGetIOSurface(pixels));
            frame = webrtc::make_ref_counted<CvPixelFrameBuffer>(CVPixelBufferRetain(pixels),
                                                                 TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight});
        }

        void TearDown() override {
            frame = nullptr;
            if (pixels)
                CVPixelBufferRelease(pixels);
        }

        const webrtc::NV12BufferInterface* map(webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& mapped,
                                               webrtc::VideoFrameBuffer& buffer) {
            std::array types{webrtc::VideoFrameBuffer::Type::kNV12};
            mapped = buffer.GetMappedFrameBuffer(types);
            return mapped ? mapped->GetNV12() : nullptr;
        }

        CVPixelBufferRef pixels = nullptr;
        webrtc::scoped_refptr<CvPixelFrameBuffer> frame;
    };

    TEST_F(CvPixelFrame, TransfersScaledBgraDirectlyIntoTheProvidedStorage) {
        constexpr FrameSize size{32, 18};
        std::array<uint8_t, size.width * size.height * 4> pixels{};
        CvPreviewTransfer transfer;
        EXPECT_FALSE(transfer.read(*frame, size, std::span(pixels).first(16)));
        ASSERT_TRUE(transfer.read(*frame, size, pixels));
        EXPECT_LT(pixels[1], pixels[(size.width - 1) * 4 + 1]);
        EXPECT_GT(pixels[2], pixels[0]);
        EXPECT_EQ(pixels[3], 255);
    }

    TEST_F(CvPixelFrame, IdentifiesItsOwnNativeBuffers) {
        EXPECT_EQ(frame->type(), webrtc::VideoFrameBuffer::Type::kNative);
        EXPECT_EQ(frame->storage_representation(), "Driscord CVPixelBuffer");
        EXPECT_EQ(CvPixelFrameBuffer::from(*frame), frame.get());
        EXPECT_EQ(CvPixelFrameBuffer::from(*webrtc::I420Buffer::Create(2, 2)), nullptr);
        EXPECT_EQ(frame->pixel_buffer(), pixels);
        EXPECT_EQ(frame->width(), kWidth);
        EXPECT_EQ(frame->height(), kHeight);
        EXPECT_TRUE(frame->whole());
        EXPECT_FALSE(
            CvPixelFrameBuffer::from(*frame->CropAndScale(0, 0, kWidth, kHeight, kWidth / 2, kHeight / 2))->whole());
    }

    TEST_F(CvPixelFrame, WholeNv12MapIsZeroCopyAndReleasesThePixelBuffer) {
        const CFIndex retained = CFGetRetainCount(pixels);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> mapped;
        const auto* nv12 = map(mapped, *frame);
        ASSERT_TRUE(nv12);
        EXPECT_EQ(nv12->width(), kWidth);
        EXPECT_EQ(nv12->height(), kHeight);
        EXPECT_EQ(nv12->DataY(), CVPixelBufferGetBaseAddressOfPlane(pixels, 0));
        EXPECT_EQ(nv12->DataUV(), CVPixelBufferGetBaseAddressOfPlane(pixels, 1));
        EXPECT_EQ(nv12->StrideY(), static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixels, 0)));
        EXPECT_EQ(nv12->StrideUV(), static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixels, 1)));
        EXPECT_EQ(nv12->DataY()[0], kLeft);
        EXPECT_EQ(nv12->DataY()[kWidth - 1], kRight);
        EXPECT_GT(CFGetRetainCount(pixels), retained);
        mapped = nullptr;
        frame = nullptr;
        EXPECT_EQ(CFGetRetainCount(pixels), retained - 1);
    }

    TEST_F(CvPixelFrame, ConvertsToI420) {
        const auto i420 = frame->ToI420();
        ASSERT_TRUE(i420);
        EXPECT_EQ(i420->width(), kWidth);
        EXPECT_EQ(i420->height(), kHeight);
        for (const int row : {0, kHeight / 2, kHeight - 1}) {
            EXPECT_EQ(i420->DataY()[row * i420->StrideY()], kLeft);
            EXPECT_EQ(i420->DataY()[row * i420->StrideY() + kWidth - 1], kRight);
        }
        EXPECT_EQ(i420->DataU()[i420->StrideU() + 3], kU);
        EXPECT_EQ(i420->DataV()[i420->StrideV() + 3], kV);
    }

    TEST_F(CvPixelFrame, CropAndScaleMakesViewsThatCopyOnlyWhenRead) {
        const auto right = frame->CropAndScale(kWidth / 2, 0, kWidth / 2, kHeight, kWidth / 4, kHeight / 2);
        ASSERT_TRUE(right);
        const auto* view = CvPixelFrameBuffer::from(*right);
        ASSERT_TRUE(view);
        EXPECT_EQ(view->pixel_buffer(), pixels);
        EXPECT_EQ(view->view(), (TextureView{{kWidth / 2, 0, kWidth / 2, kHeight}, kWidth / 4, kHeight / 2}));
        EXPECT_EQ(right->width(), kWidth / 4);
        EXPECT_EQ(right->height(), kHeight / 2);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> mapped;
        const auto* nv12 = map(mapped, *right);
        ASSERT_TRUE(nv12);
        EXPECT_EQ(nv12->width(), kWidth / 4);
        EXPECT_EQ(nv12->height(), kHeight / 2);
        EXPECT_NE(nv12->DataY(), CVPixelBufferGetBaseAddressOfPlane(pixels, 0));
        for (int row = 0; row < nv12->height(); ++row) {
            for (int column = 0; column < nv12->width(); ++column)
                ASSERT_EQ(nv12->DataY()[row * nv12->StrideY() + column], kRight) << column << "," << row;
        }
        EXPECT_EQ(nv12->DataUV()[0], kU);
        EXPECT_EQ(nv12->DataUV()[1], kV);

        const auto half = frame->Scale(kWidth / 2, kHeight / 2);
        ASSERT_TRUE(half);
        const auto i420 = half->ToI420();
        ASSERT_TRUE(i420);
        EXPECT_EQ(i420->width(), kWidth / 2);
        EXPECT_EQ(i420->height(), kHeight / 2);
        EXPECT_EQ(i420->DataY()[i420->StrideY() * 4 + 2], kLeft);
        EXPECT_EQ(i420->DataY()[i420->StrideY() * 4 + kWidth / 2 - 3], kRight);
        EXPECT_EQ(i420->DataU()[0], kU);
        EXPECT_EQ(i420->DataV()[0], kV);
    }

    TEST_F(CvPixelFrame, RejectsCropsOutsideTheView) {
        EXPECT_FALSE(frame->CropAndScale(kWidth / 2, 0, kWidth, kHeight, kWidth, kHeight));
    }

    TEST_F(CvPixelFrame, GpuViewWrapsThePixelBufferAtItsSize) {
        const auto view = frame->CropAndScale(0, 0, kWidth / 2, kHeight / 2, kWidth / 2, kHeight / 2);
        ASSERT_TRUE(view);
        const auto gpu = CvPixelFrameBuffer::from(*view)->gpu_view(1234);
        ASSERT_TRUE(gpu.frame);
        EXPECT_EQ(gpu.frame->backend(), GpuFrameBackend::VideoToolbox);
        EXPECT_EQ(gpu.width, kWidth);
        EXPECT_EQ(gpu.height, kHeight);
        EXPECT_EQ(gpu.encoded_width, kWidth);
        EXPECT_EQ(gpu.encoded_height, kHeight);
        EXPECT_EQ(gpu.timestamp_us, 1234);
        EXPECT_EQ(gpu.color, VideoColor::Bt709Limited);
        const auto read = read_back(gpu);
        ASSERT_TRUE(read);
        EXPECT_EQ(read->format, DecodedVideoFormat::Nv12);
        EXPECT_EQ(read->y[0], kLeft);
        EXPECT_EQ(read->y[kWidth - 1], kRight);
        EXPECT_EQ(read->u[0], kU);
        EXPECT_EQ(read->u[1], kV);
    }

    TEST_F(CvPixelFrame, KeepAliveStaysAliveAcrossCropMapAndGpuView) {
        auto lease = std::make_shared<int>(7);
        std::weak_ptr<int> weak_lease = lease;
        auto leased_frame =
            webrtc::make_ref_counted<CvPixelFrameBuffer>(CVPixelBufferRetain(pixels),
                                                         TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight},
                                                         std::move(lease));

        auto cropped = leased_frame->CropAndScale(0, 0, kWidth / 2, kHeight / 2, kWidth / 2, kHeight / 2);
        ASSERT_TRUE(cropped);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> mapped;
        ASSERT_TRUE(map(mapped, *leased_frame));
        auto gpu = CvPixelFrameBuffer::from(*cropped)->gpu_view(5678);
        ASSERT_TRUE(gpu.frame);

        leased_frame = nullptr;
        EXPECT_FALSE(weak_lease.expired());

        cropped = nullptr;
        EXPECT_FALSE(weak_lease.expired());

        mapped = nullptr;
        EXPECT_FALSE(weak_lease.expired());

        gpu.frame.reset();
        EXPECT_TRUE(weak_lease.expired());
    }

}} // namespace driscord::media::detail
