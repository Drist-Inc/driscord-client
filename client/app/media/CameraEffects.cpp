#include "media/CameraEffects.h"
#include "media/media_config.hpp"
#include "media/sandboxed_image_decoder.hpp"
#include "storage/DocumentFiles.h"

#include "third_party/libyuv/include/libyuv/convert_argb.h"
#include "third_party/libyuv/include/libyuv/convert_from_argb.h"

#include <dseg/compositor.hpp>
#include <dseg/segmenter.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMetaObject>
#include <QPointer>
#include <QScopeGuard>
#include <QThreadPool>
#include <QTransform>
#include <QVideoFrameFormat>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <expected>
#include <limits>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

#if defined(Q_OS_ANDROID)
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace {
    enum class Mode
    {
        Off,
        Blur,
        Image
    };
    enum class Status
    {
        Off,
        Loading,
        Ready,
        Failed
    };
    enum class Failure
    {
        None,
        Model,
        Image,
        ImagePath,
        MissingImage,
        Frame
    };

    struct BlurMotion {
        static constexpr int kWidth = 128;
        static constexpr int kHeight = 72;
        std::array<std::array<uint8_t, 3>, kWidth * kHeight> samples{};

        bool hasMotion(dseg::RgbaView frame) {
            // Check both local motion (a moving hand) and changes spread across the frame.
            constexpr int kNoiseThreshold = 14;
            std::array<int, kWidth / 8> tileChanges{};
            int changed = 0;
            int peak = 0;
            for (int y = 0; y < kHeight; ++y) {
                if (y % 8 == 0)
                    tileChanges.fill(0);
                const int sy = (2 * y + 1) * frame.height / (2 * kHeight);
                const auto* row = frame.pixels.data() + static_cast<size_t>(sy) * frame.stride;
                for (int x = 0; x < kWidth; ++x) {
                    const int sx = (2 * x + 1) * frame.width / (2 * kWidth);
                    const auto* rgb = row + sx * 4;
                    auto& old = samples[y * kWidth + x];
                    if (std::abs(rgb[0] - old[0]) > kNoiseThreshold || std::abs(rgb[1] - old[1]) > kNoiseThreshold ||
                        std::abs(rgb[2] - old[2]) > kNoiseThreshold) {
                        ++changed;
                        peak = std::max(peak, ++tileChanges[x / 8]);
                    }
                    old = {rgb[0], rgb[1], rgb[2]};
                }
            }
            return peak > 4 || changed > 64;
        }
    };

    struct Processor {
        std::mutex process_mutex;
        std::unique_ptr<dseg::Segmenter> segmenter;
        dseg::Compositor compositor;
        QImage background;
        QImage scaled_background;
        uint64_t background_serial = 1;
        uint64_t blur_bg_serial = 1;
        std::vector<uint8_t> rgba_input;
        std::array<QImage, 3> output_slots;
        std::array<QImage, 3> fg_rgba_slots;
        std::array<QImage, 3> blur_bg_slots;
        std::array<std::shared_ptr<std::vector<uint16_t>>, 3> coeffs_a_slots;
        std::array<std::shared_ptr<std::vector<uint16_t>>, 3> coeffs_b_slots;
        uint64_t temporal_generation = 0;
        QtVideo::Rotation last_rotation = QtVideo::Rotation::None;
        QElapsedTimer since_last_frame;
        BlurMotion motion;
        std::span<const float> reusable_mask;
        QSize mask_size;
        QVideoFrameFormat::PixelFormat mask_format = QVideoFrameFormat::Format_Invalid;
        qint64 last_timestamp = -1;
#if defined(QT_TESTLIB_LIB)
        std::atomic<int> inference_count{0};
#endif

        std::expected<std::span<const float>, std::string>
        segment(dseg::RgbaView fg, const QVideoFrame& frame, uint64_t generation, bool cpuBlur) {
            constexpr qint64 kTemporalGapResetUs = 500000;
            const auto timestamp = cpuBlur ? frame.startTime() : -1;
            const auto previousTimestamp = std::exchange(last_timestamp, timestamp);
            // Use capture time when available so processing delays do not affect mask reuse.
            const auto gapUs = previousTimestamp >= 0 && timestamp > previousTimestamp
                                   ? timestamp - previousTimestamp
                                   : (since_last_frame.isValid() ? since_last_frame.nsecsElapsed() / 1000 : 0);
            since_last_frame.start();
            if (generation != temporal_generation || frame.rotation() != last_rotation || gapUs > kTemporalGapResetUs) {
                compositor.reset();
                temporal_generation = generation;
                last_rotation = frame.rotation();
                reusable_mask = {};
            }

            // dseg owns the mask until the next process() call, including calls from GPU preview.
            const auto previous = std::exchange(reusable_mask, {});
            if (cpuBlur) {
                constexpr qint64 kMaxReuseUs = 50000;
                const bool adjacent =
                    timestamp < 0 ? previousTimestamp < 0 : previousTimestamp >= 0 && timestamp >= previousTimestamp;
                const QSize size(fg.width, fg.height);
                // Only skip inference once. Refinement, blur and blending always use the current frame.
                if (!motion.hasMotion(fg) && !previous.empty() && size == mask_size &&
                    frame.pixelFormat() == mask_format && gapUs <= kMaxReuseUs && adjacent)
                    return previous;
                mask_size = size;
                mask_format = frame.pixelFormat();
            }

#if defined(QT_TESTLIB_LIB)
            inference_count.fetch_add(1, std::memory_order_relaxed);
#endif
            auto mask = segmenter->process(fg.pixels, fg.width, fg.height, fg.stride);
            if (mask && cpuBlur)
                reusable_mask = *mask;
            return mask;
        }
    };

    struct DirectInputScope {
        QVideoFrame* mappedFrame = nullptr;

        ~DirectInputScope() {
            if (mappedFrame)
                mappedFrame->unmap();
        }
        DirectInputScope() = default;
        DirectInputScope(const DirectInputScope&) = delete;
        DirectInputScope& operator=(const DirectInputScope&) = delete;
    };

    enum class DirectConvert
    {
        Converted,
        Fallback,
        Invalid,
    };

    bool isSupportedSdrTransfer(QVideoFrameFormat::ColorTransfer transfer) noexcept {
        switch (transfer) {
            case QVideoFrameFormat::ColorTransfer_Unknown:
            case QVideoFrameFormat::ColorTransfer_BT709:
            case QVideoFrameFormat::ColorTransfer_BT601:
            case QVideoFrameFormat::ColorTransfer_Linear:
            case QVideoFrameFormat::ColorTransfer_Gamma22:
            case QVideoFrameFormat::ColorTransfer_Gamma28:
                return true;
            case QVideoFrameFormat::ColorTransfer_ST2084:
            case QVideoFrameFormat::ColorTransfer_STD_B67:
                return false;
        }
        return false;
    }

    // Adopts Qt's metadata-aware shader convention for SDR YUV (height > 576 selects BT.709 when undefined;
    // AdobeRgb is always full-range JPEG YUV per Qt; unknown range otherwise defaults to limited/video range).
    const libyuv::YuvConstants*
    selectYuvMatrix(QVideoFrameFormat::ColorSpace space, QVideoFrameFormat::ColorRange range, int height, bool swapRb) {
        const bool full = range == QVideoFrameFormat::ColorRange_Full;
        QVideoFrameFormat::ColorSpace effective = space;
        if (effective == QVideoFrameFormat::ColorSpace_Undefined)
            effective = height > 576 ? QVideoFrameFormat::ColorSpace_BT709 : QVideoFrameFormat::ColorSpace_BT601;

        switch (effective) {
            case QVideoFrameFormat::ColorSpace_BT709:
                if (swapRb)
                    return full ? &libyuv::kYvuF709Constants : &libyuv::kYvuH709Constants;
                return full ? &libyuv::kYuvF709Constants : &libyuv::kYuvH709Constants;
            case QVideoFrameFormat::ColorSpace_BT601:
                if (swapRb)
                    return full ? &libyuv::kYvuJPEGConstants : &libyuv::kYvuI601Constants;
                return full ? &libyuv::kYuvJPEGConstants : &libyuv::kYuvI601Constants;
            case QVideoFrameFormat::ColorSpace_AdobeRgb:
                return swapRb ? &libyuv::kYvuJPEGConstants : &libyuv::kYuvJPEGConstants;
            case QVideoFrameFormat::ColorSpace_BT2020:
                if (swapRb)
                    return full ? &libyuv::kYvuV2020Constants : &libyuv::kYvu2020Constants;
                return full ? &libyuv::kYuvV2020Constants : &libyuv::kYuv2020Constants;
            case QVideoFrameFormat::ColorSpace_Undefined:
                break;
        }
        return nullptr;
    }

    bool validateMappedPlane(const QVideoFrame& frame, int plane, int minRowBytes, int rows) noexcept {
        if (plane < 0 || plane >= frame.planeCount() || minRowBytes <= 0 || rows <= 0)
            return false;
        const uchar* data = frame.bits(plane);
        const int stride = frame.bytesPerLine(plane);
        const int mapped = frame.mappedBytes(plane);
        if (!data || stride < minRowBytes || mapped <= 0)
            return false;
        const size_t rowsBeforeLast = static_cast<size_t>(rows - 1);
        const size_t strideBytes = static_cast<size_t>(stride);
        if (rowsBeforeLast > 0 &&
            strideBytes > (std::numeric_limits<size_t>::max() - static_cast<size_t>(minRowBytes)) / rowsBeforeLast)
            return false;
        const size_t required = rowsBeforeLast * strideBytes + static_cast<size_t>(minRowBytes);
        return static_cast<size_t>(mapped) >= required;
    }

    QImage* acquireImageSlot(std::array<QImage, 3>& imageSlots, const QSize& targetSize, QImage& temporary);

    DirectConvert convertFrameDirectlyToRgba(QVideoFrame& frame,
                                             std::vector<uint8_t>& scratch,
                                             dseg::RgbaView& outView,
                                             DirectInputScope& mappedScope,
                                             std::array<QImage, 3>* dstImageSlots = nullptr,
                                             QImage* dstTemporary = nullptr,
                                             QImage** outImageSlot = nullptr) {
        const auto pixelFmt = frame.pixelFormat();
        const int width = frame.width();
        const int height = frame.height();
        if (width <= 0 || height <= 0 || width > driscord::media::kLargestCameraSide ||
            height > driscord::media::kLargestCameraSide) {
            return DirectConvert::Invalid;
        }

        // Qt's QVideoFrame::map() divides by (height / 2) for single-plane YUV420P/YV12 storage
        // (including via QVideoFrame::toImage() on fallback paths); reject 1-row planar frames up front.
        if ((pixelFmt == QVideoFrameFormat::Format_YUV420P || pixelFmt == QVideoFrameFormat::Format_YV12) &&
            height < 2) {
            return DirectConvert::Invalid;
        }

        if (frame.handleType() != QVideoFrame::NoHandle || frame.rotation() != QtVideo::Rotation::None)
            return DirectConvert::Fallback;

        const QVideoFrameFormat fmt = frame.surfaceFormat();
        if (fmt.rotation() != QtVideo::Rotation::None || fmt.isMirrored() ||
            fmt.scanLineDirection() != QVideoFrameFormat::TopToBottom || !isSupportedSdrTransfer(fmt.colorTransfer())) {
            return DirectConvert::Fallback;
        }

        bool isYuv = false;
        switch (pixelFmt) {
            case QVideoFrameFormat::Format_NV12:
            case QVideoFrameFormat::Format_NV21:
            case QVideoFrameFormat::Format_YUV420P:
            case QVideoFrameFormat::Format_YV12:
            case QVideoFrameFormat::Format_YUYV:
            case QVideoFrameFormat::Format_UYVY:
                isYuv = true;
                break;
            case QVideoFrameFormat::Format_RGBA8888:
            case QVideoFrameFormat::Format_RGBX8888:
            case QVideoFrameFormat::Format_BGRA8888:
            case QVideoFrameFormat::Format_BGRX8888:
            case QVideoFrameFormat::Format_ARGB8888:
            case QVideoFrameFormat::Format_XRGB8888:
            case QVideoFrameFormat::Format_ABGR8888:
            case QVideoFrameFormat::Format_XBGR8888:
                break;
            default:
                return DirectConvert::Fallback;
        }

        // Packed 4:2:2 with odd width is rare; defer conservatively to Qt.
        if ((pixelFmt == QVideoFrameFormat::Format_YUYV || pixelFmt == QVideoFrameFormat::Format_UYVY) &&
            (width & 1) != 0) {
            return DirectConvert::Fallback;
        }

        const libyuv::YuvConstants* yvuMatrix = nullptr;
        const libyuv::YuvConstants* yuvMatrix = nullptr;
        if (isYuv) {
            yvuMatrix = selectYuvMatrix(fmt.colorSpace(), fmt.colorRange(), height, true);
            yuvMatrix = selectYuvMatrix(fmt.colorSpace(), fmt.colorRange(), height, false);
            if (!yvuMatrix || !yuvMatrix)
                return DirectConvert::Fallback;
        }

        if (!frame.map(QVideoFrame::ReadOnly))
            return DirectConvert::Fallback;
        bool keepMapped = false;
        const auto unmapGuard = qScopeGuard([&frame, &keepMapped] {
            if (!keepMapped)
                frame.unmap();
        });

        const int chromaW = (width + 1) / 2;
        const int chromaH = (height + 1) / 2;
        switch (pixelFmt) {
            case QVideoFrameFormat::Format_NV12:
            case QVideoFrameFormat::Format_NV21:
                if (!validateMappedPlane(frame, 0, width, height) ||
                    !validateMappedPlane(frame, 1, chromaW * 2, chromaH))
                    return DirectConvert::Invalid;
                break;
            case QVideoFrameFormat::Format_YUV420P:
            case QVideoFrameFormat::Format_YV12:
                if (!validateMappedPlane(frame, 0, width, height) || !validateMappedPlane(frame, 1, chromaW, chromaH) ||
                    !validateMappedPlane(frame, 2, chromaW, chromaH))
                    return DirectConvert::Invalid;
                break;
            case QVideoFrameFormat::Format_YUYV:
            case QVideoFrameFormat::Format_UYVY:
                if (!validateMappedPlane(frame, 0, chromaW * 4, height))
                    return DirectConvert::Invalid;
                break;
            case QVideoFrameFormat::Format_RGBA8888:
            case QVideoFrameFormat::Format_RGBX8888:
            case QVideoFrameFormat::Format_BGRA8888:
            case QVideoFrameFormat::Format_BGRX8888:
            case QVideoFrameFormat::Format_ARGB8888:
            case QVideoFrameFormat::Format_XRGB8888:
            case QVideoFrameFormat::Format_ABGR8888:
            case QVideoFrameFormat::Format_XBGR8888:
                if (!validateMappedPlane(frame, 0, width * 4, height))
                    return DirectConvert::Invalid;
                break;
            default:
                return DirectConvert::Fallback;
        }

        if (pixelFmt == QVideoFrameFormat::Format_RGBA8888 || pixelFmt == QVideoFrameFormat::Format_RGBX8888) {
            const uchar* src = frame.bits(0);
            const int srcStride = frame.bytesPerLine(0);
            const size_t mappedSize = static_cast<size_t>(frame.mappedBytes(0));
            outView = dseg::RgbaView{std::span<const uint8_t>(src, mappedSize), width, height, srcStride};
            keepMapped = true;
            mappedScope.mappedFrame = &frame;
            return DirectConvert::Converted;
        }

        uint8_t* dst = nullptr;
        size_t dstStride = static_cast<size_t>(width) * 4;
        size_t dstBytes = dstStride * static_cast<size_t>(height);
        if (dstImageSlots != nullptr && dstTemporary != nullptr && outImageSlot != nullptr) {
            QImage* slot = acquireImageSlot(*dstImageSlots, QSize(width, height), *dstTemporary);
            if (!slot)
                return DirectConvert::Invalid;
            dst = slot->bits();
            dstStride = static_cast<size_t>(slot->bytesPerLine());
            dstBytes = static_cast<size_t>(slot->sizeInBytes());
            *outImageSlot = slot;
        } else {
            if (scratch.size() != dstBytes)
                scratch.resize(dstBytes);
            dst = scratch.data();
        }
        const int ds = static_cast<int>(dstStride);

        int rc = 0;
        switch (pixelFmt) {
            case QVideoFrameFormat::Format_NV12:
                rc = libyuv::NV21ToARGBMatrix(frame.bits(0),
                                              frame.bytesPerLine(0),
                                              frame.bits(1),
                                              frame.bytesPerLine(1),
                                              dst,
                                              ds,
                                              yvuMatrix,
                                              width,
                                              height);
                break;
            case QVideoFrameFormat::Format_NV21:
                rc = libyuv::NV12ToARGBMatrix(frame.bits(0),
                                              frame.bytesPerLine(0),
                                              frame.bits(1),
                                              frame.bytesPerLine(1),
                                              dst,
                                              ds,
                                              yvuMatrix,
                                              width,
                                              height);
                break;
            case QVideoFrameFormat::Format_YUV420P:
                rc = libyuv::I420ToARGBMatrix(frame.bits(0),
                                              frame.bytesPerLine(0),
                                              frame.bits(2),
                                              frame.bytesPerLine(2),
                                              frame.bits(1),
                                              frame.bytesPerLine(1),
                                              dst,
                                              ds,
                                              yvuMatrix,
                                              width,
                                              height);
                break;
            case QVideoFrameFormat::Format_YV12:
                rc = libyuv::I420ToARGBMatrix(frame.bits(0),
                                              frame.bytesPerLine(0),
                                              frame.bits(1),
                                              frame.bytesPerLine(1),
                                              frame.bits(2),
                                              frame.bytesPerLine(2),
                                              dst,
                                              ds,
                                              yvuMatrix,
                                              width,
                                              height);
                break;
            case QVideoFrameFormat::Format_YUYV:
                rc = libyuv::YUY2ToARGBMatrix(frame.bits(0), frame.bytesPerLine(0), dst, ds, yuvMatrix, width, height);
                if (rc == 0)
                    rc = libyuv::ARGBToABGR(dst, ds, dst, ds, width, height);
                break;
            case QVideoFrameFormat::Format_UYVY:
                rc = libyuv::UYVYToARGBMatrix(frame.bits(0), frame.bytesPerLine(0), dst, ds, yuvMatrix, width, height);
                if (rc == 0)
                    rc = libyuv::ARGBToABGR(dst, ds, dst, ds, width, height);
                break;
            case QVideoFrameFormat::Format_BGRA8888:
            case QVideoFrameFormat::Format_BGRX8888:
                rc = libyuv::ARGBToABGR(frame.bits(0), frame.bytesPerLine(0), dst, ds, width, height);
                break;
            case QVideoFrameFormat::Format_ARGB8888:
            case QVideoFrameFormat::Format_XRGB8888:
                // Memory [A, R, G, B] -> [R, G, B, A] (left-rotate by 1 byte, same permutation as libyuv RGBAToARGB).
                rc = libyuv::RGBAToARGB(frame.bits(0), frame.bytesPerLine(0), dst, ds, width, height);
                break;
            case QVideoFrameFormat::Format_ABGR8888:
            case QVideoFrameFormat::Format_XBGR8888:
                // Memory [A, B, G, R] -> [R, G, B, A] (byte-reverse, same permutation as libyuv BGRAToARGB).
                rc = libyuv::BGRAToARGB(frame.bits(0), frame.bytesPerLine(0), dst, ds, width, height);
                break;
            default:
                return DirectConvert::Fallback;
        }

        if (rc != 0)
            return DirectConvert::Invalid;

        outView = dseg::RgbaView{std::span<const uint8_t>(dst, dstBytes), width, height, ds};
        return DirectConvert::Converted;
    }

    QImage* acquireImageSlot(std::array<QImage, 3>& imageSlots, const QSize& targetSize, QImage& temporary) {
        QImage* selected = nullptr;
        for (auto& slot : imageSlots) {
            if (!slot.isNull() && slot.isDetached() && slot.size() != targetSize)
                slot = {};
            if (!selected && !slot.isNull() && slot.size() == targetSize && slot.format() == QImage::Format_RGBA8888 &&
                slot.isDetached()) {
                selected = &slot;
            }
        }
        if (!selected) {
            for (auto& slot : imageSlots) {
                if (slot.isNull() || slot.isDetached()) {
                    slot = QImage(targetSize, QImage::Format_RGBA8888);
                    selected = &slot;
                    break;
                }
            }
        }
        if (selected)
            return selected->isNull() ? nullptr : selected;
        temporary = QImage(targetSize, QImage::Format_RGBA8888);
        return temporary.isNull() ? nullptr : &temporary;
    }

    std::shared_ptr<std::vector<uint16_t>>
    acquireCoeffPlaneSlot(std::array<std::shared_ptr<std::vector<uint16_t>>, 3>& planeSlots) {
        for (auto& slot : planeSlots) {
            if (slot && slot.use_count() == 1 && slot->size() == dseg::Compositor::kGuidedCoeffPlaneElements)
                return slot;
        }
        for (auto& slot : planeSlots) {
            if (!slot || slot.use_count() == 1) {
                slot = std::make_shared<std::vector<uint16_t>>(dseg::Compositor::kGuidedCoeffPlaneElements);
                return slot;
            }
        }
        return std::make_shared<std::vector<uint16_t>>(dseg::Compositor::kGuidedCoeffPlaneElements);
    }

    // Pre-crops and scales the background image once per output resolution so dseg::Compositor
    // takes its identity-replace fast path (full-res guided filter + cached compositing).
    const QImage& preparedBackground(Processor& processor, int width, int height) {
        const QImage& src = processor.background;
        if (src.width() == width && src.height() == height)
            return src;
        if (processor.scaled_background.width() == width && processor.scaled_background.height() == height)
            return processor.scaled_background;

        const double scale =
            std::max(static_cast<double>(width) / src.width(), static_cast<double>(height) / src.height());
        const int cropW = std::clamp(static_cast<int>(std::lround(width / scale)), 1, src.width());
        const int cropH = std::clamp(static_cast<int>(std::lround(height / scale)), 1, src.height());
        const int cropX = std::clamp((src.width() - cropW) / 2, 0, src.width() - cropW);
        const int cropY = std::clamp((src.height() - cropH) / 2, 0, src.height() - cropH);

        QImage fitted = src.copy(cropX, cropY, cropW, cropH)
                            .scaled(QSize(width, height), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (fitted.format() != QImage::Format_RGBA8888)
            fitted = fitted.convertToFormat(QImage::Format_RGBA8888);
        if (!fitted.isNull()) {
            processor.scaled_background = std::move(fitted);
            ++processor.background_serial;
            return processor.scaled_background;
        }
        return src;
    }

    bool localImage(const QUrl& url) {
#if defined(Q_OS_ANDROID)
        if (url.isValid() && url.scheme() == QStringLiteral("content") && !url.host().isEmpty())
            return true;
#endif
        const auto path = url.toLocalFile();
        return url.isLocalFile() && (url.host().isEmpty() || url.host() == QStringLiteral("localhost")) &&
               QDir::isAbsolutePath(path) && !path.startsWith(QStringLiteral("//")) &&
               !path.startsWith(QStringLiteral("\\\\"));
    }

#if defined(Q_OS_ANDROID)
    void retainImagePermission(const QUrl& image) {
        if (image.scheme() != QStringLiteral("content"))
            return;
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const auto resolver = context.callObjectMethod("getContentResolver", "()Landroid/content/ContentResolver;");
        const auto uri =
            QJniObject::callStaticObjectMethod("android/net/Uri",
                                               "parse",
                                               "(Ljava/lang/String;)Landroid/net/Uri;",
                                               QJniObject::fromString(image.toString(QUrl::FullyEncoded)).object());
        // ACTION_OPEN_DOCUMENT grants can survive restarts when the provider supports it.
        resolver.callMethod<void>("takePersistableUriPermission", "(Landroid/net/Uri;I)V", uri.object(), jint{1});
        QJniEnvironment environment;
        if (environment.checkAndClearExceptions())
            qWarning() << "[camera effects] Android provider did not retain background image access";
    }
#endif

    std::span<const uint8_t> pixels(const QImage& image) {
        return {image.constBits(), static_cast<size_t>(image.sizeInBytes())};
    }

    dseg::RgbaView view(const QImage& image) {
        return {pixels(image), image.width(), image.height(), static_cast<int>(image.bytesPerLine())};
    }

    void releaseLater(std::shared_ptr<Processor> processor) {
        if (processor)
            QThreadPool::globalInstance()->start([processor = std::move(processor)] { (void) processor; });
    }
} // namespace

struct CameraEffects::State {
    mutable std::mutex mutex;
    uint64_t revision = 0;
    std::atomic<uint64_t> temporal_generation{0};
    bool alive = true;
    Mode mode = Mode::Off;
    Status status = Status::Off;
    Failure failure = Failure::None;
    std::shared_ptr<Processor> processor;
    std::function<void(uint64_t)> notify;

    void fail(uint64_t expected, Failure reason);
};

void CameraEffects::State::fail(uint64_t expected, Failure reason) {
    {
        std::scoped_lock lock(mutex);
        if (!alive || revision != expected || mode == Mode::Off)
            return;
        status = Status::Failed;
        failure = reason;
        processor.reset();
    }
    notify(expected);
}

CameraEffects::CameraEffects(QObject* parent)
    : QObject(parent)
    , m_state(std::make_shared<State>()) {
    m_state->notify = [guard = QPointer<CameraEffects>(this)](uint64_t revision) {
        if (auto* application = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                application,
                [guard, revision] {
                    if (!guard)
                        return;
                    {
                        std::scoped_lock lock(guard->m_state->mutex);
                        if (!guard->m_state->alive || guard->m_state->revision != revision)
                            return;
                    }
                    emit guard->changed();
                },
                Qt::QueuedConnection);
        }
    };
}

CameraEffects::~CameraEffects() {
    std::shared_ptr<Processor> previous;
    {
        std::scoped_lock lock(m_state->mutex);
        m_state->alive = false;
        ++m_state->revision;
        previous = std::exchange(m_state->processor, {});
    }
    releaseLater(std::move(previous));
}

QString CameraEffects::mode() const { return m_mode; }
QUrl CameraEffects::image() const { return m_image; }

void CameraEffects::setMode(const QString& mode) {
    if (mode != QStringLiteral("off") && mode != QStringLiteral("blur") && mode != QStringLiteral("image"))
        return;
    if (m_mode == mode && error().isEmpty())
        return;
    m_mode = mode;
    prepare();
}

void CameraEffects::setImage(const QUrl& image) {
    if (m_image == image && error().isEmpty())
        return;
    m_image = image;
    prepare();
}

bool CameraEffects::loading() const {
    std::scoped_lock lock(m_state->mutex);
    return m_state->status == Status::Loading;
}

QString CameraEffects::error() const {
    std::scoped_lock lock(m_state->mutex);
    switch (m_state->failure) {
        case Failure::None:
            return {};
        case Failure::Model:
            return tr("Background effects are unavailable. Turn the effect off or try again.");
        case Failure::Image:
            return tr("Could not load this background image. Choose another image.");
        case Failure::ImagePath:
            return tr("Choose an image stored on this device.");
        case Failure::MissingImage:
            return tr("Choose a background image.");
        case Failure::Frame:
            return tr("Background processing failed. Change the effect to try again.");
    }
    return {};
}

void CameraEffects::prepare() {
    const auto mode = m_mode == QStringLiteral("blur")    ? Mode::Blur
                      : m_mode == QStringLiteral("image") ? Mode::Image
                                                          : Mode::Off;
    const auto state = m_state;
    uint64_t revision;
    std::shared_ptr<Processor> previous;
    {
        std::scoped_lock lock(state->mutex);
        revision = ++state->revision;
        state->mode = mode;
        state->status = mode == Mode::Off ? Status::Off : Status::Loading;
        state->failure = Failure::None;
        previous = std::exchange(state->processor, {});
    }
    emit changed();
    if (mode == Mode::Off) {
        releaseLater(std::move(previous));
        return;
    }
    const auto image = m_image;
    QThreadPool::globalInstance()->start([state, revision, mode, image, previous = std::move(previous)]() mutable {
        previous.reset();
        try {
            {
                std::scoped_lock lock(state->mutex);
                if (!state->alive || state->revision != revision)
                    return;
            }
            auto processor = std::make_shared<Processor>();
            if (mode == Mode::Image) {
                if (image.isEmpty()) {
                    state->fail(revision, Failure::MissingImage);
                    return;
                }
                if (!localImage(image)) {
                    state->fail(revision, Failure::ImagePath);
                    return;
                }
#if defined(Q_OS_ANDROID)
                retainImagePermission(image);
#endif
                constexpr qint64 kImageBytes = 32 * 1024 * 1024;
                constexpr uint32_t kMaxImageSide = 8192;
                constexpr uint32_t kMaxImagePixels = 24u * 1024u * 1024u;
                constexpr uint32_t kMaxDecoderMemoryBytes = 256u * 1024u * 1024u;
                constexpr int kMaxBackgroundSide = 2048;

                const auto file = document_files::info(image);
                if (file && file->size > kImageBytes) {
                    qWarning() << "[camera effects] background image is inaccessible or exceeds 32 MiB";
                    state->fail(revision, Failure::Image);
                    return;
                }
                const auto selected = document_files::path(image);
                if (!selected) {
                    state->fail(revision, Failure::ImagePath);
                    return;
                }
                // Some Android providers omit size metadata; the bounded read below remains authoritative.
                auto opened = document_files::openRead(file ? file->path : *selected);
                if (!opened) {
                    qWarning().noquote() << "[camera effects] background image:" << opened.error();
                    state->fail(revision, Failure::Image);
                    return;
                }
                auto encoded = (*opened)->read(kImageBytes + 1);
                if (encoded.size() > kImageBytes || (*opened)->error() != QFileDevice::NoError) {
                    qWarning() << "[camera effects] background image read failed or exceeds 32 MiB";
                    state->fail(revision, Failure::Image);
                    return;
                }

                const driscord::media::DecodeLimits limits{
                    .max_input_bytes = static_cast<size_t>(kImageBytes),
                    .max_width = kMaxImageSide,
                    .max_height = kMaxImageSide,
                    .max_pixels = kMaxImagePixels,
                    .max_memory_bytes = kMaxDecoderMemoryBytes,
                    .required_format = driscord::media::ImageFormat::Any,
                    .apply_exif_orientation = true,
                };
                const auto decoded = driscord::media::decode_image_sandboxed(
                    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(encoded.constData()),
                                             static_cast<size_t>(encoded.size())),
                    limits);
                if (!decoded) {
                    qWarning() << "[camera effects] background image decode failed:"
                               << static_cast<int>(decoded.error());
                    state->fail(revision, Failure::Image);
                    return;
                }

                const QImage background(decoded->rgba.data(),
                                        decoded->width,
                                        decoded->height,
                                        decoded->width * 4,
                                        QImage::Format_RGBA8888);
                if (background.width() > kMaxBackgroundSide || background.height() > kMaxBackgroundSide) {
                    processor->background = background.scaled(QSize(kMaxBackgroundSide, kMaxBackgroundSide),
                                                              Qt::KeepAspectRatio,
                                                              Qt::SmoothTransformation);
                    if (processor->background.format() != QImage::Format_RGBA8888)
                        processor->background = processor->background.convertToFormat(QImage::Format_RGBA8888);
                } else {
                    processor->background = background.copy();
                }
                if (processor->background.isNull()) {
                    qWarning() << "[camera effects] background image could not be prepared";
                    state->fail(revision, Failure::Image);
                    return;
                }
            }
            QFile model(QStringLiteral(":/camera/portrait_pp_humansegv2_lite.dseg"));
            if (!model.open(QIODevice::ReadOnly) || model.size() > 64 * 1024 * 1024) {
                qWarning().noquote() << "[camera effects] model resource:" << model.errorString();
                state->fail(revision, Failure::Model);
                return;
            }
            const auto bytes = model.readAll();
            dseg::Segmenter::Options segOptions{};
#if defined(__x86_64__) && !defined(_MSC_VER) && (defined(__GNUC__) || defined(__clang__))
            // dseg compiles AVX-512-VNNI and AVX2+FMA INT8 kernels in non-MSVC x86_64 builds.
            segOptions.quantize_int8 = __builtin_cpu_supports("avx512vnni") ||
                                       (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma"));
#endif
            auto created = dseg::Segmenter::create(std::as_bytes(std::span(bytes)), segOptions);
            if (!created) {
                qWarning().noquote() << "[camera effects]" << QString::fromStdString(created.error());
                state->fail(revision, Failure::Model);
                return;
            }
            processor->segmenter = std::move(*created);
            processor->temporal_generation = state->temporal_generation.load(std::memory_order_acquire);
            {
                std::scoped_lock lock(state->mutex);
                if (!state->alive || state->revision != revision)
                    return;
                state->processor = std::move(processor);
                state->status = Status::Ready;
            }
            state->notify(revision);
        } catch (const std::exception& error) {
            qWarning().noquote() << "[camera effects] preparation:" << error.what();
            state->fail(revision, Failure::Model);
        }
    });
}

void CameraEffects::resetTemporalState() { m_state->temporal_generation.fetch_add(1, std::memory_order_release); }

#if defined(QT_TESTLIB_LIB)
int CameraEffects::inferenceCount() const {
    std::scoped_lock lock(m_state->mutex);
    return m_state->processor ? m_state->processor->inference_count.load(std::memory_order_relaxed) : 0;
}
#endif

CameraEffects::FrameJob CameraEffects::frameJob() const {
    const auto state = m_state;
    uint64_t revision;
    {
        std::scoped_lock lock(state->mutex);
        revision = state->revision;
    }
    const uint64_t temporal_gen = state->temporal_generation.load(std::memory_order_acquire);
    return [state, revision, temporal_gen](QVideoFrame frame, const Deliver& deliver) {
        std::shared_ptr<Processor> processor;
        Mode mode;
        {
            std::scoped_lock lock(state->mutex);
            if (!state->alive || state->revision != revision)
                return;
            mode = state->mode;
            if (mode != Mode::Off && state->status != Status::Ready)
                return;
            processor = state->processor;
        }
        if (state->temporal_generation.load(std::memory_order_acquire) != temporal_gen)
            return;
        if (mode == Mode::Off) {
            deliver(frame);
            return;
        }
        try {
            std::scoped_lock processLock(processor->process_mutex);
            QImage fallbackImage;
            dseg::RgbaView fgView{};
            DirectInputScope mappedScope;
            const DirectConvert direct = convertFrameDirectlyToRgba(frame, processor->rgba_input, fgView, mappedScope);
            if (direct == DirectConvert::Invalid) {
                qWarning() << "[camera effects] invalid camera frame layout for direct conversion";
                state->fail(revision, Failure::Frame);
                return;
            }
            if (direct == DirectConvert::Fallback) {
                fallbackImage = frame.toImage();
                if (fallbackImage.isNull()) {
                    qWarning() << "[camera effects] camera frame cannot be converted to an image";
                    state->fail(revision, Failure::Frame);
                    return;
                }
                // toImage keeps rotation separate; infer upright while preserving preview-only mirroring.
                if (frame.rotation() != QtVideo::Rotation::None)
                    fallbackImage = fallbackImage.transformed(QTransform().rotate(static_cast<int>(frame.rotation())));
                if (fallbackImage.format() != QImage::Format_RGBA8888)
                    fallbackImage = fallbackImage.convertToFormat(QImage::Format_RGBA8888);
                if (fallbackImage.isNull()) {
                    state->fail(revision, Failure::Frame);
                    return;
                }
                fgView = view(fallbackImage);
            }
            // Reject stale in-flight frames after closeCamera() before touching temporal EMA state.
            if (state->temporal_generation.load(std::memory_order_acquire) != temporal_gen)
                return;
            auto mask = processor->segment(fgView, frame, temporal_gen, mode == Mode::Blur);
            if (!mask) {
                qWarning().noquote() << "[camera effects]" << QString::fromStdString(mask.error());
                state->fail(revision, Failure::Frame);
                return;
            }

            QImage temporary;
            QImage* target = acquireImageSlot(processor->output_slots, QSize(fgView.width, fgView.height), temporary);
            if (!target) {
                state->fail(revision, Failure::Frame);
                return;
            }
            const dseg::RgbaMutView dstView{
                std::span<uint8_t>(target->bits(), static_cast<size_t>(target->sizeInBytes())),
                fgView.width,
                fgView.height,
                static_cast<int>(target->bytesPerLine()),
            };
            const auto composed = mode == Mode::Blur
                                      ? processor->compositor.blur_into(fgView, *mask, dstView)
                                      : processor->compositor.replace_into(
                                            fgView,
                                            *mask,
                                            view(preparedBackground(*processor, fgView.width, fgView.height)),
                                            dstView);
            if (!composed) {
                qWarning().noquote() << "[camera effects]" << QString::fromStdString(composed.error());
                state->fail(revision, Failure::Frame);
                return;
            }
            QVideoFrame processed(*target);
            if (!processed.isValid()) {
                state->fail(revision, Failure::Frame);
                return;
            }
            processed.setRotation(QtVideo::Rotation::None);
            processed.setMirrored(frame.mirrored());
            processed.setStartTime(frame.startTime());
            processed.setEndTime(frame.endTime());
            bool current;
            {
                std::scoped_lock lock(state->mutex);
                current = state->alive && state->revision == revision && state->status == Status::Ready &&
                          state->temporal_generation.load(std::memory_order_acquire) == temporal_gen;
            }
            if (current)
                deliver(processed);
        } catch (const std::exception& error) {
            qWarning().noquote() << "[camera effects] processing:" << error.what();
            state->fail(revision, Failure::Frame);
        }
    };
}

CameraEffects::GpuPreviewJob CameraEffects::gpuPreviewJob() const {
    const auto state = m_state;
    uint64_t revision;
    {
        std::scoped_lock lock(state->mutex);
        revision = state->revision;
    }
    const uint64_t temporal_gen = state->temporal_generation.load(std::memory_order_acquire);
    return [state, revision, temporal_gen](QVideoFrame frame, const DeliverGpu& deliver) {
        std::shared_ptr<Processor> processor;
        Mode mode;
        {
            std::scoped_lock lock(state->mutex);
            if (!state->alive || state->revision != revision)
                return;
            mode = state->mode;
            if (mode != Mode::Off && state->status != Status::Ready)
                return;
            processor = state->processor;
        }
        if (state->temporal_generation.load(std::memory_order_acquire) != temporal_gen)
            return;
        if (mode == Mode::Off) {
            GpuCompositeFrame passthrough;
            passthrough.effect = GpuEffect::Off;
            passthrough.foreground = std::move(frame);
            deliver(passthrough);
            return;
        }
        try {
            std::scoped_lock processLock(processor->process_mutex);
            QImage fallbackImage;
            QImage fgTemporary;
            QImage* fgSlot = nullptr;
            dseg::RgbaView fgView{};
            DirectInputScope mappedScope;
            const DirectConvert direct = convertFrameDirectlyToRgba(frame,
                                                                    processor->rgba_input,
                                                                    fgView,
                                                                    mappedScope,
                                                                    &processor->fg_rgba_slots,
                                                                    &fgTemporary,
                                                                    &fgSlot);
            if (direct == DirectConvert::Invalid) {
                qWarning() << "[camera effects] invalid camera frame layout for direct conversion";
                state->fail(revision, Failure::Frame);
                return;
            }
            if (direct == DirectConvert::Fallback) {
                fallbackImage = frame.toImage();
                if (fallbackImage.isNull()) {
                    qWarning() << "[camera effects] camera frame cannot be converted to an image";
                    state->fail(revision, Failure::Frame);
                    return;
                }
                if (frame.rotation() != QtVideo::Rotation::None)
                    fallbackImage = fallbackImage.transformed(QTransform().rotate(static_cast<int>(frame.rotation())));
                if (fallbackImage.format() != QImage::Format_RGBA8888)
                    fallbackImage = fallbackImage.convertToFormat(QImage::Format_RGBA8888);
                if (fallbackImage.isNull()) {
                    state->fail(revision, Failure::Frame);
                    return;
                }
                fgView = view(fallbackImage);
            }
            if (state->temporal_generation.load(std::memory_order_acquire) != temporal_gen)
                return;
            auto mask = processor->segment(fgView, frame, temporal_gen, false);
            if (!mask) {
                qWarning().noquote() << "[camera effects]" << QString::fromStdString(mask.error());
                state->fail(revision, Failure::Frame);
                return;
            }

            GpuCompositeFrame payload;
            payload.effect = mode == Mode::Blur ? GpuEffect::Blur : GpuEffect::Image;
            payload.coeffsSize = QSize(dseg::Segmenter::kMaskWidth, dseg::Segmenter::kMaskHeight);

            auto coeffsA = acquireCoeffPlaneSlot(processor->coeffs_a_slots);
            auto coeffsB = acquireCoeffPlaneSlot(processor->coeffs_b_slots);
            if (mode == Mode::Blur) {
                auto gpuBg = processor->compositor.blur_background_for_gpu(fgView, *mask);
                if (!gpuBg) {
                    qWarning().noquote() << "[camera effects]" << QString::fromStdString(gpuBg.error());
                    state->fail(revision, Failure::Frame);
                    return;
                }
                if (auto packed =
                        dseg::Compositor::pack_guided_coeffs_r16f_planes(processor->compositor.last_guided_coeffs(),
                                                                         *coeffsA,
                                                                         *coeffsB);
                    !packed) {
                    qWarning().noquote() << "[camera effects]" << QString::fromStdString(packed.error());
                    state->fail(revision, Failure::Frame);
                    return;
                }
                QImage tempBg;
                QImage* bgSlot = acquireImageSlot(processor->blur_bg_slots, QSize(gpuBg->width, gpuBg->height), tempBg);
                if (!bgSlot) {
                    state->fail(revision, Failure::Frame);
                    return;
                }
                const size_t rowBytes = static_cast<size_t>(gpuBg->width) * 4;
                const size_t dstStride = static_cast<size_t>(bgSlot->bytesPerLine());
                if (dstStride == rowBytes) {
                    std::memcpy(bgSlot->bits(), gpuBg->pixels.data(), rowBytes * static_cast<size_t>(gpuBg->height));
                } else {
                    for (int row = 0; row < gpuBg->height; ++row) {
                        std::memcpy(bgSlot->bits() + static_cast<size_t>(row) * dstStride,
                                    gpuBg->pixels.data() + static_cast<size_t>(row) * rowBytes,
                                    rowBytes);
                    }
                }
                payload.background = *bgSlot;
                payload.backgroundSerial = ++processor->blur_bg_serial;
            } else {
                auto coeffs = processor->compositor.compute_guided_coeffs(fgView, *mask, true);
                if (!coeffs) {
                    qWarning().noquote() << "[camera effects]" << QString::fromStdString(coeffs.error());
                    state->fail(revision, Failure::Frame);
                    return;
                }
                if (auto packed = dseg::Compositor::pack_guided_coeffs_r16f_planes(*coeffs, *coeffsA, *coeffsB);
                    !packed) {
                    qWarning().noquote() << "[camera effects]" << QString::fromStdString(packed.error());
                    state->fail(revision, Failure::Frame);
                    return;
                }
                payload.background = preparedBackground(*processor, fgView.width, fgView.height);
                payload.backgroundSerial = processor->background_serial;
            }

            // Build an upright RGBA8888/RGBX8888 foreground matching coeffs and background UV space.
            const bool mirrored = frame.mirrored();
            const qint64 startTime = frame.startTime();
            const qint64 endTime = frame.endTime();
            if (mappedScope.mappedFrame) {
                mappedScope.mappedFrame->unmap();
                mappedScope.mappedFrame = nullptr;
                payload.foreground = std::move(frame);
            } else if (fgSlot != nullptr) {
                payload.foreground = QVideoFrame(*fgSlot);
            } else {
                payload.foreground = QVideoFrame(fallbackImage);
            }
            if (!payload.foreground.isValid()) {
                state->fail(revision, Failure::Frame);
                return;
            }
            payload.foreground.setRotation(QtVideo::Rotation::None);
            payload.foreground.setMirrored(mirrored);
            payload.foreground.setStartTime(startTime);
            payload.foreground.setEndTime(endTime);
            payload.coeffsAR16f = std::move(coeffsA);
            payload.coeffsBR16f = std::move(coeffsB);

            bool current;
            {
                std::scoped_lock lock(state->mutex);
                current = state->alive && state->revision == revision && state->status == Status::Ready &&
                          state->temporal_generation.load(std::memory_order_acquire) == temporal_gen;
            }
            if (current)
                deliver(payload);
        } catch (const std::exception& error) {
            qWarning().noquote() << "[camera effects] gpu preview processing:" << error.what();
            state->fail(revision, Failure::Frame);
        }
    };
}
