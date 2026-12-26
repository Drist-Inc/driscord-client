#include "activities/cef/CefActivityGpuFrames.h"
#include "activities/cef/CefActivityGpuPool.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGTexture>

#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>

#include <atomic>
#include <utility>

#if !__has_feature(objc_arc)
#error CefActivityGpuFrames_mac.mm requires Objective-C ARC
#endif

namespace {
    QString metalFailure(const char* operation, NSError* error) {
        const auto detail = error ? QString::fromUtf8(error.localizedDescription.UTF8String)
                                  : QStringLiteral("Metal returned no error description");
        return QStringLiteral("%1 failed: %2").arg(QString::fromLatin1(operation), detail);
    }

    MTLTextureDescriptor*
    textureDescription(id<MTLDevice> device, MTLPixelFormat format, const QSize& size, MTLTextureUsage usage) {
        auto* description =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                               width:static_cast<NSUInteger>(size.width())
                                                              height:static_cast<NSUInteger>(size.height())
                                                           mipmapped:NO];
        description.usage = usage;
        description.storageMode =
            [device supportsFamily:MTLGPUFamilyApple1] ? MTLStorageModeShared : MTLStorageModeManaged;
        return description;
    }

    std::expected<MTLPixelFormat, QString> sourceFormat(IOSurfaceRef surface) {
        const auto format = IOSurfaceGetPixelFormat(surface);
        switch (format) {
            case kCVPixelFormatType_32BGRA:
                return MTLPixelFormatBGRA8Unorm;
            case kCVPixelFormatType_32RGBA:
                return MTLPixelFormatRGBA8Unorm;
        }
        return std::unexpected(QStringLiteral("CEF supplied an unsupported IOSurface pixel format (%1)")
                                   .arg(static_cast<quint32>(format)));
    }

    constexpr char shaderSource[] = R"(
#include <metal_stdlib>
using namespace metal;

vertex float4 vertexMain(uint vertexId [[vertex_id]]) {
    float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
}

fragment float4 fragmentMain(float4 position [[position]],
                             texture2d<float, access::read> source [[texture(0)]],
                             constant uint2& origin [[buffer(0)]]) {
    return source.read(uint2(position.xy) + origin);
}
)";

    struct SurfaceStorage {
        ~SurfaceStorage();
        bool ready() const { return true; }
        IOSurfaceRef surface = nullptr;
        id<MTLTexture> texture = nil;
        QSize size;
        std::atomic<bool> reusable{true};
    };

    struct MetalStorage {
        ~MetalStorage();
        std::shared_ptr<SurfaceStorage> backing;
        id<MTLTexture> texture = nil;
        bool missingCommandReported = false;
    };

    SurfaceStorage::~SurfaceStorage() {
        texture = nil;
        if (surface)
            CFRelease(surface);
    }
    MetalStorage::~MetalStorage() { texture = nil; }
} // namespace

struct CefActivityGpuFrame::Impl {
    std::shared_ptr<SurfaceStorage> storage;
    QSize size;
};

struct CefActivityGpuTexture::Impl {
    // Command-buffer completion handlers retain storage independently of the
    // scene graph wrapper, including while an older frame is still in flight.
    std::shared_ptr<MetalStorage> native;
    std::unique_ptr<QSGTexture> texture;
};

struct CefActivityGpuFrames::Impl {
    std::expected<void, QString> initialize();
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    CefActivityGpuPool<SurfaceStorage> pool;
};

std::expected<void, QString> CefActivityGpuFrames::Impl::initialize() {
    if (pipeline)
        return {};
    device = MTLCreateSystemDefaultDevice();
    if (!device)
        return std::unexpected(QStringLiteral("No Metal GPU is available for CEF activity composition"));
    queue = [device newCommandQueue];
    if (!queue)
        return std::unexpected(QStringLiteral("Metal could not create the CEF frame command queue"));
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:shaderSource]
                                                  options:nil
                                                    error:&error];
    if (!library)
        return std::unexpected(metalFailure("Compile the CEF GPU conversion shaders", error));
    id<MTLFunction> vertex = [library newFunctionWithName:@"vertexMain"];
    id<MTLFunction> fragment = [library newFunctionWithName:@"fragmentMain"];
    if (!vertex || !fragment)
        return std::unexpected(QStringLiteral("Metal could not find the CEF GPU conversion shader functions"));
    auto* description = [[MTLRenderPipelineDescriptor alloc] init];
    description.vertexFunction = vertex;
    description.fragmentFunction = fragment;
    description.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    pipeline = [device newRenderPipelineStateWithDescriptor:description error:&error];
    if (!pipeline)
        return std::unexpected(metalFailure("Create the CEF GPU conversion pipeline", error));
    return {};
}

CefActivityGpuFrames::CefActivityGpuFrames()
    : m_impl(std::make_unique<Impl>()) {}
CefActivityGpuFrames::~CefActivityGpuFrames() = default;
bool CefActivityGpuFrames::trim() { return m_impl->pool.trim(0); }

std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString>
CefActivityGpuFrames::copy(void* sharedHandle, const QRect& visibleRect, std::size_t maxFrames) {
    @autoreleasepool {
        if (!sharedHandle)
            return std::unexpected(QStringLiteral("CEF supplied an empty IOSurface"));
        auto initialized = m_impl->initialize();
        if (!initialized)
            return std::unexpected(initialized.error());
        // The IOSurface is borrowed from CEF for this callback only. Neither it
        // nor a Metal texture wrapping it is retained in the returned frame.
        auto surface = static_cast<IOSurfaceRef>(sharedHandle);
        auto format = sourceFormat(surface);
        if (!format)
            return std::unexpected(format.error());
        if (IOSurfaceGetPlaneCount(surface) > 1 || IOSurfaceGetBytesPerElement(surface) != 4)
            return std::unexpected(QStringLiteral("CEF supplied an unsupported IOSurface plane layout"));
        const QSize sourceSize(static_cast<int>(IOSurfaceGetWidth(surface)),
                               static_cast<int>(IOSurfaceGetHeight(surface)));
        if (visibleRect.isEmpty() || !QRect(QPoint(), sourceSize).contains(visibleRect))
            return std::unexpected(QStringLiteral("CEF supplied an invalid IOSurface visible rectangle"));
        auto* slot = m_impl->pool.available(visibleRect.size(), maxFrames);
        if (!slot)
            return std::shared_ptr<const CefActivityGpuFrame>{};
        id<MTLTexture> source = [m_impl->device
            newTextureWithDescriptor:textureDescription(m_impl->device, *format, sourceSize, MTLTextureUsageShaderRead)
                           iosurface:surface
                               plane:0];
        if (!source)
            return std::unexpected(QStringLiteral("Metal could not import the borrowed CEF IOSurface"));

        auto frame = std::make_unique<CefActivityGpuFrame::Impl>();
        frame->size = visibleRect.size();
        const auto bytesPerRow =
            IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, static_cast<size_t>(frame->size.width()) * 4);
        const auto allocationSize =
            IOSurfaceAlignProperty(kIOSurfaceAllocSize, bytesPerRow * static_cast<size_t>(frame->size.height()));
        NSDictionary* properties = @{
            (__bridge NSString*) kIOSurfaceWidth: @(frame->size.width()),
            (__bridge NSString*) kIOSurfaceHeight: @(frame->size.height()),
            (__bridge NSString*) kIOSurfaceBytesPerElement: @4,
            (__bridge NSString*) kIOSurfaceBytesPerRow: @(bytesPerRow),
            (__bridge NSString*) kIOSurfaceAllocSize: @(allocationSize),
            (__bridge NSString*) kIOSurfacePixelFormat: @(kCVPixelFormatType_32RGBA)
        };
        if (!*slot || !(*slot)->reusable || (*slot)->size != frame->size) {
            auto storage = std::make_shared<SurfaceStorage>();
            storage->size = frame->size;
            storage->surface = IOSurfaceCreate((__bridge CFDictionaryRef) properties);
            if (!storage->surface)
                return std::unexpected(QStringLiteral("IOSurface could not allocate an owned CEF GPU frame"));
            storage->texture = [m_impl->device
                newTextureWithDescriptor:textureDescription(m_impl->device,
                                                            MTLPixelFormatRGBA8Unorm,
                                                            frame->size,
                                                            MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead)
                               iosurface:storage->surface
                                   plane:0];
            if (!storage->texture)
                return std::unexpected(QStringLiteral("Metal could not import the owned CEF RGBA IOSurface"));
            *slot = std::move(storage);
        }
        frame->storage = *slot;
        id<MTLTexture> destination = frame->storage->texture;
        id<MTLCommandBuffer> command = [m_impl->queue commandBuffer];
        if (!command)
            return std::unexpected(QStringLiteral("Metal could not create the CEF GPU frame command buffer"));
        auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = destination;
        pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
        if (!encoder)
            return std::unexpected(QStringLiteral("Metal could not create the CEF GPU frame encoder"));
        [encoder setRenderPipelineState:m_impl->pipeline];
        [encoder setFragmentTexture:source atIndex:0];
        const uint32_t origin[]{static_cast<uint32_t>(visibleRect.x()), static_cast<uint32_t>(visibleRect.y())};
        [encoder setFragmentBytes:origin length:sizeof(origin) atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [encoder endEncoding];
        if (destination.storageMode == MTLStorageModeManaged) {
            id<MTLBlitCommandEncoder> synchronize = [command blitCommandEncoder];
            if (!synchronize)
                return std::unexpected(QStringLiteral("Metal could not synchronize the owned CEF IOSurface"));
            // Intel/discrete GPUs keep a managed GPU copy. Publish its writes
            // into the IOSurface backing before another device imports it.
            [synchronize synchronizeResource:destination];
            [synchronize endEncoding];
        }
        QElapsedTimer elapsed;
        elapsed.start();
        [command commit];
        // CEF may recycle the borrowed IOSurface after the callback returns.
        // Wait for the GPU read/conversion, retaining only our owned IOSurface.
        [command waitUntilCompleted];
        if (command.status != MTLCommandBufferStatusCompleted)
            return std::unexpected(metalFailure("Complete the CEF Metal GPU frame copy", command.error));
        if (elapsed.elapsed() >= 16)
            qWarning() << "[cef-activities] Metal GPU frame copy waited" << elapsed.elapsed() << "ms";
        return std::shared_ptr<const CefActivityGpuFrame>(new CefActivityGpuFrame(std::move(frame)));
    }
}

CefActivityGpuFrame::CefActivityGpuFrame(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuFrame::~CefActivityGpuFrame() = default;
QSize CefActivityGpuFrame::size() const { return m_impl->size; }

std::expected<std::unique_ptr<CefActivityGpuTexture>, QString> CefActivityGpuFrame::import(QQuickWindow* window) const {
    @autoreleasepool {
        if (!window || !window->rendererInterface() ||
            window->rendererInterface()->graphicsApi() != QSGRendererInterface::Metal)
            return std::unexpected(QStringLiteral("CEF GPU composition requires the Qt Quick Metal renderer"));
        const auto nativeDevice =
            window->rendererInterface()->getResource(window, QSGRendererInterface::DeviceResource);
        if (!nativeDevice)
            return std::unexpected(QStringLiteral("The Qt Quick Metal GPU device is not initialized"));
        id<MTLDevice> device = (__bridge id<MTLDevice>) nativeDevice;
        auto imported = std::make_unique<CefActivityGpuTexture::Impl>();
        imported->native = std::make_shared<MetalStorage>();
        imported->native->backing = m_impl->storage;
        imported->native->texture = [device newTextureWithDescriptor:textureDescription(device,
                                                                                        MTLPixelFormatRGBA8Unorm,
                                                                                        m_impl->size,
                                                                                        MTLTextureUsageShaderRead)
                                                           iosurface:imported->native->backing->surface
                                                               plane:0];
        if (!imported->native->texture)
            return std::unexpected(QStringLiteral("The Qt Quick Metal GPU could not import the owned CEF IOSurface"));
        imported->texture.reset(QNativeInterface::QSGMetalTexture::fromNative(imported->native->texture,
                                                                              window,
                                                                              m_impl->size,
                                                                              QQuickWindow::TextureHasAlphaChannel));
        if (!imported->texture)
            return std::unexpected(QStringLiteral("Qt Quick rejected the owned CEF Metal RGBA texture"));
        QObject::connect(
            window,
            &QQuickWindow::beforeRendering,
            imported->texture.get(),
            [window, native = imported->native] {
                window->beginExternalCommands();
                const auto handle =
                    window->rendererInterface()->getResource(window, QSGRendererInterface::CommandListResource);
                id<MTLCommandBuffer> command = (__bridge id<MTLCommandBuffer>) handle;
                if (command) {
                    // Capture a local shared_ptr in the Objective-C block, not
                    // the connection's lambda object. The block can outlive the
                    // wrapper and that connection while this frame is in flight.
                    auto frameStorage = native;
                    [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
                      (void) completed;
                      (void) frameStorage;
                    }];
                } else if (!native->missingCommandReported) {
                    native->backing->reusable = false;
                    native->missingCommandReported = true;
                    qWarning()
                        << "[cef-activities] Qt Quick provided no active Metal command buffer for frame retention";
                }
                window->endExternalCommands();
            },
            Qt::DirectConnection);
        return std::unique_ptr<CefActivityGpuTexture>(new CefActivityGpuTexture(std::move(imported)));
    }
}

CefActivityGpuTexture::CefActivityGpuTexture(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuTexture::~CefActivityGpuTexture() = default;
QSGTexture* CefActivityGpuTexture::texture() const { return m_impl->texture.get(); }
