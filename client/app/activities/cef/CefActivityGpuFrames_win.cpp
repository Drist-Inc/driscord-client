#include "activities/cef/CefActivityGpuFrames.h"
#include "activities/cef/CefActivityGpuPool.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <QtCore/qt_windows.h>

#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace {
    using Microsoft::WRL::ComPtr;

    QString failure(const char* operation, HRESULT result) {
        return QStringLiteral("%1 failed (0x%2)")
            .arg(QString::fromLatin1(operation), QString::number(static_cast<quint32>(result), 16));
    }

    std::expected<ComPtr<ID3DBlob>, QString> compile(const char* source, const char* target) {
        ComPtr<ID3DBlob> shader;
        ComPtr<ID3DBlob> errors;
        const auto result = D3DCompile(source,
                                       std::strlen(source),
                                       nullptr,
                                       nullptr,
                                       nullptr,
                                       "main",
                                       target,
                                       D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
                                       0,
                                       &shader,
                                       &errors);
        if (FAILED(result)) {
            auto message = failure("D3DCompile", result);
            if (errors)
                message +=
                    QStringLiteral(": ") + QString::fromUtf8(static_cast<const char*>(errors->GetBufferPointer()),
                                                             static_cast<qsizetype>(errors->GetBufferSize()));
            return std::unexpected(message);
        }
        return shader;
    }

    constexpr char vertexSource[] = R"(
float4 main(uint vertex : SV_VertexID) : SV_POSITION {
    float2 corner = float2((vertex << 1) & 2, vertex & 2);
    return float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
}
)";
    constexpr char pixelSource[] = R"(
Texture2D<float4> source : register(t0);
float4 main(float4 position : SV_POSITION) : SV_TARGET {
    return source.Load(int3(int2(position.xy), 0));
}
)";
} // namespace

namespace {
    struct ConsumerFence {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext4> context;
        ComPtr<ID3D11Fence> fence;
        UINT64 value = 0;
    };

    struct FrameStorage {
        ~FrameStorage();
        bool ready();
        std::expected<std::shared_ptr<ConsumerFence>, QString> reader(ID3D11Device* device);
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> targetView;
        HANDLE sharedHandle = nullptr;
        QSize size;
        std::mutex mutex;
        bool reusable = true;
        std::vector<std::shared_ptr<ConsumerFence>> readers;
    };

    FrameStorage::~FrameStorage() {
        if (sharedHandle)
            CloseHandle(sharedHandle);
    }

    bool FrameStorage::ready() {
        std::scoped_lock lock(mutex);
        if (!reusable)
            return true;
        for (const auto& reader : readers) {
            const auto completed = reader->fence->GetCompletedValue();
            if (completed == UINT64_MAX) {
                reusable = false;
                return true;
            }
            if (completed < reader->value)
                return false;
        }
        return true;
    }

    std::expected<std::shared_ptr<ConsumerFence>, QString> FrameStorage::reader(ID3D11Device* device) {
        std::scoped_lock lock(mutex);
        for (const auto& reader : readers) {
            if (reader->device.Get() == device)
                return reader;
        }
        std::erase_if(readers, [](const auto& reader) {
            const auto completed = reader->fence->GetCompletedValue();
            return reader.use_count() == 1 && completed != UINT64_MAX && completed >= reader->value;
        });
        if (readers.size() >= kCefGpuFrameSlotsPerBrowser)
            return std::unexpected(QStringLiteral("Too many concurrent Qt GPU readers for a CEF frame"));
        auto reader = std::make_shared<ConsumerFence>();
        reader->device = device;
        ComPtr<ID3D11Device5> device5;
        auto result = device->QueryInterface(IID_PPV_ARGS(&device5));
        if (FAILED(result)) {
            // shortcut: legacy devices keep immutable allocations until D3D11 fences are available.
            reusable = false;
            return std::shared_ptr<ConsumerFence>{};
        }
        result = device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&reader->fence));
        if (FAILED(result)) {
            reusable = false;
            return std::shared_ptr<ConsumerFence>{};
        }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        result = context.As(&reader->context);
        if (FAILED(result)) {
            reusable = false;
            return std::shared_ptr<ConsumerFence>{};
        }
        readers.push_back(reader);
        return reader;
    }
} // namespace

struct CefActivityGpuFrame::Impl {
    std::shared_ptr<FrameStorage> storage;
    QSize size;
};

struct CefActivityGpuTexture::Impl {
    ~Impl();
    std::shared_ptr<FrameStorage> storage;
    std::shared_ptr<ConsumerFence> reader;
    ComPtr<ID3D11Texture2D> nativeTexture;
    std::unique_ptr<QSGTexture> texture;
};

CefActivityGpuTexture::Impl::~Impl() {
    texture.reset();
    if (!reader)
        return;
    std::scoped_lock lock(storage->mutex);
    if (FAILED(reader->context->Signal(reader->fence.Get(), ++reader->value)))
        storage->reusable = false;
    reader->context->Flush();
}

struct Producer {
    ~Producer();
    std::expected<void, QString> initialize(IDXGIFactory2* factory, const LUID& sourceLuid);
    std::expected<void, QString> complete();
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext4> context4;
    ComPtr<ID3D11Fence> fence;
    HANDLE fenceEvent = nullptr;
    UINT64 fenceValue = 0;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShader;
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11Query> completion;
    CefActivityGpuPool<FrameStorage> pool;
    ComPtr<ID3D11Texture2D> sampleTexture;
    ComPtr<ID3D11ShaderResourceView> sourceView;
    QSize sampleSize;
};

Producer::~Producer() {
    if (fenceEvent)
        CloseHandle(fenceEvent);
}

std::expected<void, QString> Producer::initialize(IDXGIFactory2* factory, const LUID& sourceLuid) {
    if (device && SUCCEEDED(device->GetDeviceRemovedReason()))
        return {};
    HRESULT result = S_OK;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> candidate;
        result = factory->EnumAdapters1(index, &candidate);
        if (FAILED(result))
            return std::unexpected(failure("EnumAdapters1 for the CEF GPU", result));
        DXGI_ADAPTER_DESC1 description{};
        result = candidate->GetDesc1(&description);
        if (FAILED(result))
            return std::unexpected(failure("IDXGIAdapter1::GetDesc1", result));
        if (description.AdapterLuid.HighPart == sourceLuid.HighPart &&
            description.AdapterLuid.LowPart == sourceLuid.LowPart) {
            adapter = std::move(candidate);
            break;
        }
    }

    ComPtr<ID3D11Device> baseDevice;
    ComPtr<ID3D11DeviceContext> newContext;
    constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    result = D3D11CreateDevice(adapter.Get(),
                               D3D_DRIVER_TYPE_UNKNOWN,
                               nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               levels,
                               static_cast<UINT>(std::size(levels)),
                               D3D11_SDK_VERSION,
                               &baseDevice,
                               nullptr,
                               &newContext);
    if (FAILED(result))
        return std::unexpected(failure("D3D11CreateDevice for CEF frames", result));
    ComPtr<ID3D11Device1> newDevice;
    result = baseDevice.As(&newDevice);
    if (FAILED(result))
        return std::unexpected(failure("Query ID3D11Device1", result));

    auto vertex = compile(vertexSource, "vs_4_0");
    if (!vertex)
        return std::unexpected(vertex.error());
    auto pixel = compile(pixelSource, "ps_4_0");
    if (!pixel)
        return std::unexpected(pixel.error());
    ComPtr<ID3D11VertexShader> newVertexShader;
    result = newDevice->CreateVertexShader((*vertex)->GetBufferPointer(),
                                           (*vertex)->GetBufferSize(),
                                           nullptr,
                                           &newVertexShader);
    if (FAILED(result))
        return std::unexpected(failure("CreateVertexShader for CEF frames", result));
    ComPtr<ID3D11PixelShader> newPixelShader;
    result =
        newDevice->CreatePixelShader((*pixel)->GetBufferPointer(), (*pixel)->GetBufferSize(), nullptr, &newPixelShader);
    if (FAILED(result))
        return std::unexpected(failure("CreatePixelShader for CEF frames", result));
    D3D11_RASTERIZER_DESC rasterizerDescription{};
    rasterizerDescription.FillMode = D3D11_FILL_SOLID;
    rasterizerDescription.CullMode = D3D11_CULL_NONE;
    rasterizerDescription.DepthClipEnable = TRUE;
    ComPtr<ID3D11RasterizerState> newRasterizer;
    result = newDevice->CreateRasterizerState(&rasterizerDescription, &newRasterizer);
    if (FAILED(result))
        return std::unexpected(failure("CreateRasterizerState for CEF frames", result));
    D3D11_QUERY_DESC queryDescription{};
    queryDescription.Query = D3D11_QUERY_EVENT;
    ComPtr<ID3D11Query> newCompletion;
    result = newDevice->CreateQuery(&queryDescription, &newCompletion);
    if (FAILED(result))
        return std::unexpected(failure("CreateQuery for CEF frames", result));

    ComPtr<ID3D11DeviceContext4> newContext4;
    ComPtr<ID3D11Fence> newFence;
    HANDLE newFenceEvent = nullptr;
    ComPtr<ID3D11Device5> device5;
    if (SUCCEEDED(newDevice.As(&device5)) && SUCCEEDED(newContext.As(&newContext4)) &&
        SUCCEEDED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&newFence)))) {
        newFenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!newFenceEvent) {
            newFence.Reset();
            newContext4.Reset();
        }
    }

    if (fenceEvent)
        CloseHandle(fenceEvent);
    pool = {};
    sampleTexture.Reset();
    sourceView.Reset();
    sampleSize = {};
    device = std::move(newDevice);
    context = std::move(newContext);
    context4 = std::move(newContext4);
    fence = std::move(newFence);
    fenceEvent = newFenceEvent;
    fenceValue = 0;
    vertexShader = std::move(newVertexShader);
    pixelShader = std::move(newPixelShader);
    rasterizer = std::move(newRasterizer);
    completion = std::move(newCompletion);
    return {};
}

std::expected<void, QString> Producer::complete() {
    constexpr DWORD kCompletionTimeoutMs = 100;
    QElapsedTimer elapsed;
    elapsed.start();
    if (context4 && fence && fenceEvent) {
        const UINT64 target = ++fenceValue;
        const auto signaled = context4->Signal(fence.Get(), target);
        if (FAILED(signaled))
            return std::unexpected(failure("Signal CEF GPU frame fence", signaled));
        context->Flush();
        if (fence->GetCompletedValue() < target) {
            if (!ResetEvent(fenceEvent))
                return std::unexpected(failure("Reset CEF GPU frame fence event", HRESULT_FROM_WIN32(GetLastError())));
            const auto armed = fence->SetEventOnCompletion(target, fenceEvent);
            if (FAILED(armed))
                return std::unexpected(failure("Arm CEF GPU frame fence event", armed));
            while (fence->GetCompletedValue() < target) {
                const auto elapsedMs = elapsed.elapsed();
                if (elapsedMs >= kCompletionTimeoutMs)
                    break;
                const auto remainingMs = static_cast<DWORD>(kCompletionTimeoutMs - elapsedMs);
                const DWORD waited = WaitForSingleObject(fenceEvent, remainingMs);
                const auto removed = device->GetDeviceRemovedReason();
                if (FAILED(removed))
                    return std::unexpected(failure("CEF frame GPU device", removed));
                if (waited != WAIT_OBJECT_0 && waited != WAIT_TIMEOUT)
                    return std::unexpected(QStringLiteral("Waiting for CEF GPU frame copy failed"));
                if (waited == WAIT_TIMEOUT)
                    break;
            }
            if (fence->GetCompletedValue() < target)
                return std::unexpected(QStringLiteral("GPU completion of the CEF frame copy timed out"));
        }
        if (fence->GetCompletedValue() == UINT64_MAX) {
            const auto removed = device->GetDeviceRemovedReason();
            return std::unexpected(
                failure("CEF frame GPU device", FAILED(removed) ? removed : DXGI_ERROR_DEVICE_REMOVED));
        }
    } else {
        context->End(completion.Get());
        context->Flush();
        BOOL finished = FALSE;
        for (;;) {
            const auto result = context->GetData(completion.Get(), &finished, sizeof(finished), 0);
            if (result == S_OK && finished)
                break;
            if (FAILED(result))
                return std::unexpected(failure("GPU completion of the CEF frame copy", result));
            const auto removed = device->GetDeviceRemovedReason();
            if (FAILED(removed))
                return std::unexpected(failure("CEF frame GPU device", removed));
            if (elapsed.elapsed() >= kCompletionTimeoutMs)
                return std::unexpected(QStringLiteral("GPU completion of the CEF frame copy timed out"));
            Sleep(1);
        }
    }
    if (elapsed.elapsed() >= 16)
        qWarning() << "[cef-activities] GPU frame copy waited" << elapsed.elapsed() << "ms";
    return {};
}

struct CefActivityGpuFrames::Impl {
    std::expected<Producer*, QString> producer(HANDLE handle);
    ComPtr<IDXGIFactory2> factory;
    std::map<uint64_t, std::unique_ptr<Producer>> producers;
};

std::expected<Producer*, QString> CefActivityGpuFrames::Impl::producer(HANDLE handle) {
    if (!factory || !factory->IsCurrent()) {
        std::erase_if(producers, [](const auto& entry) {
            return entry.second->device && FAILED(entry.second->device->GetDeviceRemovedReason());
        });
        factory.Reset();
        const auto result = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if (FAILED(result))
            return std::unexpected(failure("CreateDXGIFactory1", result));
    }
    LUID luid{};
    const auto result = factory->GetSharedResourceAdapterLuid(handle, &luid);
    if (FAILED(result))
        return std::unexpected(failure("GetSharedResourceAdapterLuid", result));
    const auto key = (static_cast<uint64_t>(static_cast<uint32_t>(luid.HighPart)) << 32) | luid.LowPart;
    auto& producer = producers[key];
    if (!producer)
        producer = std::make_unique<Producer>();
    auto initialized = producer->initialize(factory.Get(), luid);
    if (!initialized)
        return std::unexpected(initialized.error());
    return producer.get();
}

CefActivityGpuFrames::CefActivityGpuFrames()
    : m_impl(std::make_unique<Impl>()) {}
CefActivityGpuFrames::~CefActivityGpuFrames() = default;
bool CefActivityGpuFrames::trim() {
    bool pending = false;
    for (auto& [key, producer] : m_impl->producers) {
        pending |= producer->pool.trim(0);
        producer->sampleTexture.Reset();
        producer->sourceView.Reset();
        producer->sampleSize = {};
    }
    return pending;
}

std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString>
CefActivityGpuFrames::copy(void* sharedHandle, const QRect& visibleRect, std::size_t maxFrames) {
    if (!sharedHandle)
        return std::unexpected(QStringLiteral("CEF supplied an empty GPU texture handle"));
    auto initialized = m_impl->producer(static_cast<HANDLE>(sharedHandle));
    if (!initialized)
        return std::unexpected(initialized.error());

    auto* producer = *initialized;

    // This handle belongs to CEF. Reopen it for every callback and never close it.
    ComPtr<ID3D11Texture2D> source;
    auto result = producer->device->OpenSharedResource1(static_cast<HANDLE>(sharedHandle), IID_PPV_ARGS(&source));
    if (FAILED(result))
        return std::unexpected(failure("OpenSharedResource1 for a CEF frame", result));
    D3D11_TEXTURE2D_DESC sourceDescription{};
    source->GetDesc(&sourceDescription);
    if (sourceDescription.ArraySize != 1 || sourceDescription.MipLevels != 1 ||
        sourceDescription.SampleDesc.Count != 1 || sourceDescription.Width == 0 || sourceDescription.Height == 0)
        return std::unexpected(QStringLiteral("CEF supplied an unsupported GPU texture shape"));
    if (sourceDescription.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
        sourceDescription.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
        return std::unexpected(QStringLiteral("CEF supplied an unsupported GPU texture format (%1)")
                                   .arg(static_cast<int>(sourceDescription.Format)));
    const QRect resourceRect(0,
                             0,
                             static_cast<int>(sourceDescription.Width),
                             static_cast<int>(sourceDescription.Height));
    if (visibleRect.isEmpty() || !resourceRect.contains(visibleRect))
        return std::unexpected(QStringLiteral("CEF supplied an invalid GPU texture visible rectangle"));
    const D3D11_BOX sourceBox{static_cast<UINT>(visibleRect.x()),
                              static_cast<UINT>(visibleRect.y()),
                              0,
                              static_cast<UINT>(visibleRect.x() + visibleRect.width()),
                              static_cast<UINT>(visibleRect.y() + visibleRect.height()),
                              1};

    auto frame = std::make_unique<CefActivityGpuFrame::Impl>();
    frame->size = visibleRect.size();
    auto* slot = producer->pool.available(frame->size, maxFrames);
    if (!slot)
        return std::shared_ptr<const CefActivityGpuFrame>{};
    D3D11_TEXTURE2D_DESC ownedDescription{};
    ownedDescription.Width = static_cast<UINT>(visibleRect.width());
    ownedDescription.Height = static_cast<UINT>(visibleRect.height());
    ownedDescription.MipLevels = 1;
    ownedDescription.ArraySize = 1;
    ownedDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    ownedDescription.SampleDesc.Count = 1;
    ownedDescription.Usage = D3D11_USAGE_DEFAULT;
    ownedDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ownedDescription.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    // Fence-less consumers keep the immutable allocation path instead of overwriting queued reads.
    if (!*slot || !(*slot)->reusable || (*slot)->size != frame->size) {
        auto storage = std::make_shared<FrameStorage>();
        storage->size = frame->size;
        result = producer->device->CreateTexture2D(&ownedDescription, nullptr, &storage->texture);
        if (FAILED(result))
            return std::unexpected(failure("CreateTexture2D for an owned CEF frame", result));
        ComPtr<IDXGIResource1> sharedResource;
        result = storage->texture.As(&sharedResource);
        if (FAILED(result))
            return std::unexpected(failure("Query IDXGIResource1 for an owned CEF frame", result));
        result =
            sharedResource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &storage->sharedHandle);
        if (FAILED(result))
            return std::unexpected(failure("CreateSharedHandle for an owned CEF frame", result));
        result = producer->device->CreateRenderTargetView(storage->texture.Get(), nullptr, &storage->targetView);
        if (FAILED(result))
            return std::unexpected(failure("CreateRenderTargetView for CEF BGRA conversion", result));
        *slot = std::move(storage);
    }
    frame->storage = *slot;

    if (sourceDescription.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
        producer->context
            ->CopySubresourceRegion(frame->storage->texture.Get(), 0, 0, 0, 0, source.Get(), 0, &sourceBox);
    } else {
        // The public Qt import expects RGBA. A GPU shader reads BGRA through
        // its native view and writes RGBA without staging pixels through CPU RAM.
        auto sampleDescription = sourceDescription;
        sampleDescription.Width = static_cast<UINT>(std::max(frame->size.width(), producer->sampleSize.width()));
        sampleDescription.Height = static_cast<UINT>(std::max(frame->size.height(), producer->sampleSize.height()));
        sampleDescription.Usage = D3D11_USAGE_DEFAULT;
        sampleDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        sampleDescription.CPUAccessFlags = 0;
        sampleDescription.MiscFlags = 0;
        if (!producer->sampleTexture || frame->size.width() > producer->sampleSize.width() ||
            frame->size.height() > producer->sampleSize.height()) {
            ComPtr<ID3D11Texture2D> sampleTexture;
            ComPtr<ID3D11ShaderResourceView> sourceView;
            result = producer->device->CreateTexture2D(&sampleDescription, nullptr, &sampleTexture);
            if (FAILED(result))
                return std::unexpected(failure("CreateTexture2D for CEF BGRA conversion", result));
            result = producer->device->CreateShaderResourceView(sampleTexture.Get(), nullptr, &sourceView);
            if (FAILED(result))
                return std::unexpected(failure("CreateShaderResourceView for CEF BGRA conversion", result));
            producer->sampleTexture = std::move(sampleTexture);
            producer->sourceView = std::move(sourceView);
            producer->sampleSize =
                QSize(static_cast<int>(sampleDescription.Width), static_cast<int>(sampleDescription.Height));
        }
        producer->context
            ->CopySubresourceRegion(producer->sampleTexture.Get(), 0, 0, 0, 0, source.Get(), 0, &sourceBox);
        producer->context->IASetInputLayout(nullptr);
        producer->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        producer->context->VSSetShader(producer->vertexShader.Get(), nullptr, 0);
        producer->context->PSSetShader(producer->pixelShader.Get(), nullptr, 0);
        auto* input = producer->sourceView.Get();
        producer->context->PSSetShaderResources(0, 1, &input);
        auto* target = frame->storage->targetView.Get();
        producer->context->OMSetRenderTargets(1, &target, nullptr);
        producer->context->RSSetState(producer->rasterizer.Get());
        const D3D11_VIEWPORT viewport{0,
                                      0,
                                      static_cast<FLOAT>(ownedDescription.Width),
                                      static_cast<FLOAT>(ownedDescription.Height),
                                      0,
                                      1};
        producer->context->RSSetViewports(1, &viewport);
        producer->context->Draw(3, 0);
        ID3D11ShaderResourceView* emptyInput = nullptr;
        producer->context->PSSetShaderResources(0, 1, &emptyInput);
        producer->context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    auto completed = producer->complete();
    if (!completed) {
        frame->storage->reusable = false;
        producer->sampleTexture.Reset();
        producer->sourceView.Reset();
        producer->sampleSize = {};
        return std::unexpected(completed.error());
    }
    return std::shared_ptr<const CefActivityGpuFrame>(new CefActivityGpuFrame(std::move(frame)));
}

CefActivityGpuFrame::CefActivityGpuFrame(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuFrame::~CefActivityGpuFrame() = default;
QSize CefActivityGpuFrame::size() const { return m_impl->size; }

std::expected<std::unique_ptr<CefActivityGpuTexture>, QString> CefActivityGpuFrame::import(QQuickWindow* window) const {
    if (!window || !window->rendererInterface() ||
        window->rendererInterface()->graphicsApi() != QSGRendererInterface::Direct3D11)
        return std::unexpected(QStringLiteral("CEF GPU composition requires the Qt Quick D3D11 renderer"));
    auto* baseDevice = static_cast<ID3D11Device*>(
        window->rendererInterface()->getResource(window, QSGRendererInterface::DeviceResource));
    if (!baseDevice)
        return std::unexpected(QStringLiteral("The Qt Quick D3D11 device is not initialized"));
    ComPtr<ID3D11Device1> device;
    auto result = baseDevice->QueryInterface(IID_PPV_ARGS(&device));
    if (FAILED(result))
        return std::unexpected(failure("Query the Qt Quick ID3D11Device1", result));
    auto imported = std::make_unique<CefActivityGpuTexture::Impl>();
    imported->storage = m_impl->storage;
    auto reader = imported->storage->reader(baseDevice);
    if (!reader)
        return std::unexpected(reader.error());
    imported->reader = *reader;
    result = device->OpenSharedResource1(m_impl->storage->sharedHandle, IID_PPV_ARGS(&imported->nativeTexture));
    if (FAILED(result))
        return std::unexpected(failure("Import the owned CEF frame into the Qt Quick GPU", result));
    imported->texture.reset(QNativeInterface::QSGD3D11Texture::fromNative(imported->nativeTexture.Get(),
                                                                          window,
                                                                          m_impl->size,
                                                                          QQuickWindow::TextureHasAlphaChannel));
    if (!imported->texture)
        return std::unexpected(QStringLiteral("Qt Quick rejected the owned CEF RGBA texture"));
    return std::unique_ptr<CefActivityGpuTexture>(new CefActivityGpuTexture(std::move(imported)));
}

CefActivityGpuTexture::CefActivityGpuTexture(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
CefActivityGpuTexture::~CefActivityGpuTexture() = default;
QSGTexture* CefActivityGpuTexture::texture() const { return m_impl->texture.get(); }
