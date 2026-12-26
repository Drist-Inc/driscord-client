#include "media/VideoSinks.h"

#include <QAbstractVideoBuffer>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

#if !defined(Q_OS_WASM)
#include "media/video/gpu/frame_reader.hpp"
#include <QDebug>
#include <QtMultimedia/private/qhwvideobuffer_p.h>
#include <QtMultimedia/private/qrhivaluemapper_p.h>
#include <QtMultimedia/private/qvideotexturehelper_p.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_ANDROID)
#include <QOpenGLContext>
#endif
#endif

namespace {
    using driscord::media::BgraVideoFrameView;
    using driscord::media::DecodedVideoFormat;
    using driscord::media::DecodedVideoFrameView;
    using driscord::media::VideoColor;

    QVideoFrameFormat videoFormat(QSize size, QVideoFrameFormat::PixelFormat pixelFormat, VideoColor color) {
        QVideoFrameFormat format(size, pixelFormat);
        switch (color) {
            case VideoColor::Bt709Limited:
            case VideoColor::Bt709Full:
                format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
                format.setColorTransfer(QVideoFrameFormat::ColorTransfer_BT709);
                break;
            case VideoColor::Bt601Limited:
            case VideoColor::Bt601Full:
                format.setColorSpace(QVideoFrameFormat::ColorSpace_BT601);
                format.setColorTransfer(QVideoFrameFormat::ColorTransfer_BT601);
                break;
            case VideoColor::Bt2020Limited:
            case VideoColor::Bt2020Full:
                format.setColorSpace(QVideoFrameFormat::ColorSpace_BT2020);
                format.setColorTransfer(QVideoFrameFormat::ColorTransfer_BT709);
                break;
        }

        const bool full =
            color == VideoColor::Bt709Full || color == VideoColor::Bt601Full || color == VideoColor::Bt2020Full;
        format.setColorRange(full ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
        return format;
    }

    QAbstractVideoBuffer::MapData mapData(const DecodedVideoFrameView& view) {
        QAbstractVideoBuffer::MapData data;
        data.planeCount = view.format == DecodedVideoFormat::Nv12 ? 2 : 3;
        data.bytesPerLine[0] = view.y_stride;
        data.bytesPerLine[1] = view.u_stride;
        data.data[0] = const_cast<uchar*>(view.y);
        data.data[1] = const_cast<uchar*>(view.u);
        data.dataSize[0] = view.y_stride * view.height;
        data.dataSize[1] = view.u_stride * view.chroma_height();

        if (view.format == DecodedVideoFormat::I420) {
            data.bytesPerLine[2] = view.v_stride;
            data.data[2] = const_cast<uchar*>(view.v);
            data.dataSize[2] = view.v_stride * view.chroma_height();
        }

        return data;
    }

    class DecodedVideoBuffer final : public QAbstractVideoBuffer {
    public:
        explicit DecodedVideoBuffer(DecodedVideoFrameView view)
            : m_view(std::move(view)) {}

        MapData map(QVideoFrame::MapMode mode) override {
            if (mode != QVideoFrame::ReadOnly)
                return {};

            return mapData(m_view);
        }

        QVideoFrameFormat format() const override {
            return videoFormat(QSize(m_view.width, m_view.height),
                               m_view.format == DecodedVideoFormat::Nv12 ? QVideoFrameFormat::Format_NV12
                                                                         : QVideoFrameFormat::Format_YUV420P,
                               m_view.color);
        }

    private:
        DecodedVideoFrameView m_view;
    };

#if !defined(Q_OS_WASM)
    using driscord::media::GpuFrameRead;
    using driscord::media::GpuFrameReader;
    using driscord::media::GpuVideoFrameView;

    void makeCurrent(QRhi* rhi) {
        if (rhi != nullptr && rhi->backend() == QRhi::OpenGLES2)
            rhi->makeThreadLocalNativeContextCurrent();
    }

#if defined(Q_OS_WIN)
    std::unique_ptr<GpuFrameReader> createReader(QRhi& rhi) {
        if (rhi.backend() != QRhi::D3D11 || rhi.driverInfo().deviceType == QRhiDriverInfo::CpuDevice)
            return nullptr;

        const auto* handles = static_cast<const QRhiD3D11NativeHandles*>(rhi.nativeHandles());
        return GpuFrameReader::create(static_cast<ID3D11Device*>(handles->dev),
                                      static_cast<ID3D11DeviceContext*>(handles->context));
    }
#elif defined(Q_OS_MACOS)
    std::unique_ptr<GpuFrameReader> createReader(QRhi& rhi) {
        if (rhi.backend() != QRhi::Metal)
            return nullptr;

        const auto* handles = static_cast<const QRhiMetalNativeHandles*>(rhi.nativeHandles());
        return GpuFrameReader::create(handles->dev, handles->cmdQueue);
    }
#elif defined(Q_OS_ANDROID)
    std::unique_ptr<GpuFrameReader> createReader(QRhi&) { return nullptr; }
#else
    void (*glProc(const char* name))() {
        QOpenGLContext* context = QOpenGLContext::currentContext();
        return context != nullptr ? reinterpret_cast<void (*)()>(context->getProcAddress(name)) : nullptr;
    }

    QOpenGLContext* glContext(QRhi& rhi) {
        if (rhi.backend() != QRhi::OpenGLES2 || !rhi.makeThreadLocalNativeContextCurrent())
            return nullptr;

        return static_cast<const QRhiGles2NativeHandles*>(rhi.nativeHandles())->context;
    }

    void* eglDisplay(QOpenGLContext& context) {
#if QT_CONFIG(egl)
        if (auto* egl = context.nativeInterface<QNativeInterface::QEGLContext>())
            return egl->display();
#else
        Q_UNUSED(context);
#endif
        return nullptr;
    }

    std::unique_ptr<GpuFrameReader> createReader(QRhi& rhi) {
        QOpenGLContext* context = glContext(rhi);
        return context != nullptr ? GpuFrameReader::create(eglDisplay(*context), &glProc) : nullptr;
    }
#endif

    struct RhiReader {
        RhiReader(QRhi& rhi, std::unique_ptr<GpuFrameReader> created)
            : rhi(&rhi)
            , reader(std::move(created)) {}
        RhiReader(RhiReader&&) noexcept = default;
        ~RhiReader() {
            if (reader) {
                makeCurrent(rhi);
                reader.reset();
            }
        }

        QRhi* rhi;
        std::unique_ptr<GpuFrameReader> reader;
        bool warned = false;
    };

    RhiReader& readerFor(QRhi& rhi) {
        static QRhiValueMapper<RhiReader> readers;
        if (RhiReader* found = readers.get(&rhi))
            return *found;

        return *readers.tryMap(rhi, RhiReader(rhi, createReader(rhi))).first;
    }

    class GpuTextures final : public QVideoFrameTexturesHandles {
    public:
        GpuTextures(QRhi& rhi, std::unique_ptr<GpuFrameRead> read)
            : m_rhi(&rhi)
            , m_read(std::move(read)) {}

        ~GpuTextures() override {
            makeCurrent(m_rhi);
            m_read.reset();
        }

        quint64 textureHandle(QRhi&, int plane) override { return plane < 2 ? m_read->textures()[plane] : 0; }

    private:
        QRhi* m_rhi;
        std::unique_ptr<GpuFrameRead> m_read;
    };

    class GpuVideoBuffer final : public QHwVideoBuffer {
    public:
        explicit GpuVideoBuffer(GpuVideoFrameView view)
            : QHwVideoBuffer(QVideoFrame::RhiTextureHandle)
            , m_view(std::move(view)) {}

        MapData map(QVideoFrame::MapMode mode) override {
            if (mode != QVideoFrame::ReadOnly)
                return {};

            if (!m_readBack)
                m_readBack = driscord::media::read_back(m_view);

            return m_readBack ? mapData(*m_readBack) : MapData{};
        }

        void unmap() override { m_readBack.reset(); }

        QVideoFrameFormat format() const override {
            QVideoFrameFormat format = videoFormat(QSize(m_view.texture_width(), m_view.texture_height()),
                                                   QVideoFrameFormat::Format_NV12,
                                                   m_view.color);
            format.setViewport(QRect(0, 0, m_view.width, m_view.height));
            return format;
        }

        QVideoFrameTexturesUPtr mapTextures(QRhi& rhi, QVideoFrameTexturesUPtr&) override {
            RhiReader& entry = readerFor(rhi);
            makeCurrent(&rhi);
            auto read = entry.reader ? entry.reader->read(m_view) : nullptr;
            if (!read) {
                if (!std::exchange(entry.warned, true))
                    qWarning() << "[video] GPU frames are read back to the CPU for the" << rhi.backendName()
                               << "renderer";
                return {};
            }

            return QVideoTextureHelper::createTexturesFromHandles(
                std::make_unique<GpuTextures>(rhi, std::move(read)),
                rhi,
                QVideoFrameFormat::Format_NV12,
                QSize(m_view.texture_width(), m_view.texture_height()));
        }

    private:
        GpuVideoFrameView m_view;
        std::optional<DecodedVideoFrameView> m_readBack;
    };
#endif

    class BgraVideoBuffer final : public QAbstractVideoBuffer {
    public:
        explicit BgraVideoBuffer(BgraVideoFrameView view)
            : m_view(std::move(view)) {}

        MapData map(QVideoFrame::MapMode mode) override {
            if (mode != QVideoFrame::ReadOnly)
                return {};

            MapData data;
            data.planeCount = 1;
            data.bytesPerLine[0] = m_view.stride;
            data.data[0] = const_cast<uchar*>(m_view.data);
            data.dataSize[0] = m_view.stride * m_view.height;

            return data;
        }

        QVideoFrameFormat format() const override {
            // Desktop capture's alpha byte is not defined on every backend.
            return QVideoFrameFormat(QSize(m_view.width, m_view.height), QVideoFrameFormat::Format_BGRX8888);
        }

    private:
        BgraVideoFrameView m_view;
    };
    constexpr int kMaxVideoDimension = 16384;

    bool checkedPlaneIntBytes(int stride, int rows) noexcept {
        if (stride <= 0 || rows <= 0)
            return false;
        return static_cast<int64_t>(stride) <= std::numeric_limits<int>::max() / static_cast<int64_t>(rows);
    }

    bool validDecodedView(const DecodedVideoFrameView& f) noexcept {
        if (f.width <= 0 || f.height <= 0 || f.width > kMaxVideoDimension || f.height > kMaxVideoDimension)
            return false;
        const bool nv12 = f.format == DecodedVideoFormat::Nv12;
        const bool i420 = f.format == DecodedVideoFormat::I420;
        if (!nv12 && !i420)
            return false;
        const int chromaW = (f.width + 1) / 2;
        const int chromaH = (f.height + 1) / 2;
        const int uRowBytes = nv12 ? chromaW * 2 : chromaW;
        if (!f.y || !f.u || f.y_stride < f.width || f.u_stride < uRowBytes)
            return false;
        if (!checkedPlaneIntBytes(f.y_stride, f.height) || !checkedPlaneIntBytes(f.u_stride, chromaH))
            return false;
        if (i420) {
            if (!f.v || f.v_stride < chromaW || !checkedPlaneIntBytes(f.v_stride, chromaH))
                return false;
        }
        return true;
    }

    bool validBgraView(const BgraVideoFrameView& f) noexcept {
        if (!f.data || f.width <= 0 || f.height <= 0 || f.width > kMaxVideoDimension || f.height > kMaxVideoDimension)
            return false;
        const int rowBytes = f.width * 4;
        if (f.stride < rowBytes || !checkedPlaneIntBytes(f.stride, f.height))
            return false;
        return true;
    }

    void copyPlaneTight(uint8_t* dst, const uint8_t* src, int srcStride, int rows, int rowBytes) noexcept {
        if (srcStride == rowBytes) {
            std::memcpy(dst, src, static_cast<size_t>(rows) * static_cast<size_t>(rowBytes));
            return;
        }
        for (int row = 0; row < rows; ++row) {
            std::memcpy(dst + static_cast<size_t>(row) * static_cast<size_t>(rowBytes),
                        src + static_cast<size_t>(row) * static_cast<size_t>(srcStride),
                        static_cast<size_t>(rowBytes));
        }
    }
} // namespace

QVideoFrame VideoSinks::wrap(const driscord::media::DecodedVideoFrameView& f) {
    if (!validDecodedView(f))
        return {};
    auto view = f;
    if (!view.keep_alive) {
        const size_t ySize = static_cast<size_t>(f.width) * static_cast<size_t>(f.height);
        const int chromaW = (f.width + 1) / 2;
        const int chromaH = (f.height + 1) / 2;
        const size_t cSize = static_cast<size_t>(chromaW) * static_cast<size_t>(chromaH);
        const size_t totalBytes = ySize + 2 * cSize;
        auto owned = std::make_shared_for_overwrite<uint8_t[]>(totalBytes);
        const bool nv12 = f.format == DecodedVideoFormat::Nv12;
        const int uRowBytes = chromaW * (nv12 ? 2 : 1);
        uint8_t* yDst = owned.get();
        uint8_t* uDst = yDst + ySize;
        uint8_t* vDst = nv12 ? nullptr : uDst + cSize;

        copyPlaneTight(yDst, f.y, f.y_stride, f.height, f.width);
        copyPlaneTight(uDst, f.u, f.u_stride, chromaH, uRowBytes);
        if (!nv12)
            copyPlaneTight(vDst, f.v, f.v_stride, chromaH, chromaW);

        view.y = yDst;
        view.u = uDst;
        view.v = vDst;
        view.y_stride = f.width;
        view.u_stride = uRowBytes;
        view.v_stride = nv12 ? 0 : chromaW;
        view.keep_alive = std::move(owned);
    }

    return QVideoFrame(std::make_unique<DecodedVideoBuffer>(std::move(view)));
}

QVideoFrame VideoSinks::wrap(const driscord::media::BgraVideoFrameView& f) {
    if (!validBgraView(f))
        return {};
    auto view = f;
    if (!view.keep_alive) {
        const int rowBytes = f.width * 4;
        const size_t totalBytes = static_cast<size_t>(rowBytes) * static_cast<size_t>(f.height);
        auto owned = std::make_shared_for_overwrite<uint8_t[]>(totalBytes);
        copyPlaneTight(owned.get(), f.data, f.stride, f.height, rowBytes);
        view.data = owned.get();
        view.stride = rowBytes;
        view.keep_alive = std::move(owned);
    }

    return QVideoFrame(std::make_unique<BgraVideoBuffer>(std::move(view)));
}

QVideoFrame VideoSinks::wrap(const driscord::media::GpuVideoFrameView& f) {
#if defined(Q_OS_WASM)
    Q_UNUSED(f);
    return {};
#else
    return QVideoFrame(std::make_unique<GpuVideoBuffer>(f));
#endif
}

std::optional<int64_t> VideoSinks::renderAdapter(QRhi& rhi) {
#if defined(Q_OS_WIN)
    if (rhi.backend() != QRhi::D3D11)
        return std::nullopt;

    const auto* handles = static_cast<const QRhiD3D11NativeHandles*>(rhi.nativeHandles());
    return static_cast<int64_t>((static_cast<uint64_t>(static_cast<uint32_t>(handles->adapterLuidHigh)) << 32) |
                                handles->adapterLuidLow);
#elif defined(Q_OS_MACOS) || defined(Q_OS_ANDROID) || defined(Q_OS_WASM)
    Q_UNUSED(rhi);
    return std::nullopt;
#else
    QOpenGLContext* context = glContext(rhi);
    const int64_t adapter = context != nullptr ? driscord::media::gl_render_adapter(eglDisplay(*context), &glProc) : 0;
    return adapter != 0 ? std::optional(adapter) : std::nullopt;
#endif
}
