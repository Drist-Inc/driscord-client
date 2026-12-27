#include "media/PreviewImages.h"
#include "media/media_config.hpp"
#include "media/sandboxed_image_decoder.hpp"
#include <QBuffer>
#include <QImage>
#include <limits>
#include <memory>
#include <span>

namespace preview_images {
    namespace {
        using driscord::media::kRemotePreviewJpegMaxBytes;
        using driscord::media::kRemotePreviewMaxHeight;
        using driscord::media::kRemotePreviewMaxWidth;

        bool validSize(const QSize& size) {
            return size.width() > 0 && size.height() > 0 && size.width() <= kRemotePreviewMaxWidth &&
                   size.height() <= kRemotePreviewMaxHeight;
        }
        std::string encodeJpeg(const driscord::media::BgraVideoFrameView& frame, QSize bounds, int quality) {
            if (!frame.data || frame.width <= 0 || frame.height <= 0 ||
                frame.width > std::numeric_limits<int>::max() / 4 || frame.stride < frame.width * 4)
                return {};

            const QImage source(frame.data, frame.width, frame.height, frame.stride, QImage::Format_RGB32);
            if (source.isNull())
                return {};
            const QImage image = source.width() <= bounds.width() && source.height() <= bounds.height()
                                     ? source
                                     : source.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QByteArray bytes;
            QBuffer buffer(&bytes);
            if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG", quality) ||
                static_cast<size_t>(bytes.size()) > kRemotePreviewJpegMaxBytes)
                return {};
            return {bytes.constData(), static_cast<size_t>(bytes.size())};
        }
    } // namespace

    std::string encode(const driscord::media::BgraVideoFrameView& frame) {
        return encodeJpeg(frame,
                          {kRemotePreviewMaxWidth, kRemotePreviewMaxHeight},
                          driscord::media::kRemotePreviewJpegQuality);
    }

    std::string encodeSnapshot(const driscord::media::BgraVideoFrameView& frame) {
        // Fit the hover card and keep the reliable data channel free for control messages.
        return encodeJpeg(frame, {384, 216}, 75);
    }

    std::optional<driscord::media::BgraVideoFrameView> decode(std::string_view jpeg) {
        if (jpeg.size() < 2 || jpeg.size() > kRemotePreviewJpegMaxBytes ||
            static_cast<unsigned char>(jpeg[0]) != 0xff || static_cast<unsigned char>(jpeg[1]) != 0xd8)
            return std::nullopt;

        const driscord::media::DecodeLimits limits{
            .max_input_bytes = kRemotePreviewJpegMaxBytes,
            .max_width = static_cast<uint32_t>(kRemotePreviewMaxWidth),
            .max_height = static_cast<uint32_t>(kRemotePreviewMaxHeight),
            .max_pixels =
                static_cast<uint32_t>(kRemotePreviewMaxWidth) * static_cast<uint32_t>(kRemotePreviewMaxHeight),
            .max_memory_bytes = 16u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Jpeg,
            .apply_exif_orientation = false,
        };
        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(jpeg.data()), jpeg.size()),
            limits);
        if (!decoded || !validSize(QSize(decoded->width, decoded->height)))
            return std::nullopt;

        const QImage rgba(decoded->rgba.data(),
                          decoded->width,
                          decoded->height,
                          decoded->width * 4,
                          QImage::Format_RGBA8888);
        auto image = std::make_shared<QImage>(rgba.convertToFormat(QImage::Format_RGB32));
        if (image->isNull())
            return std::nullopt;
        return driscord::media::BgraVideoFrameView{.data = image->constBits(),
                                                   .stride = static_cast<int>(image->bytesPerLine()),
                                                   .width = image->width(),
                                                   .height = image->height(),
                                                   .keep_alive = image};
    }
} // namespace preview_images
