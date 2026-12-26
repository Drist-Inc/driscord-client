#include "activities/cef/CefActivityGpuFrames.h"

#include <QColor>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QTest>
#include <QtCore/qt_windows.h>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <expected>
#include <iterator>
#include <memory>
#include <numeric>
#include <vector>

namespace {
    using Microsoft::WRL::ComPtr;

    QString failure(const char* operation, HRESULT result) {
        return QStringLiteral("%1 failed (0x%2)")
            .arg(QString::fromLatin1(operation), QString::number(static_cast<quint32>(result), 16));
    }

    struct CloseSharedHandle {
        void operator()(void* value) const { CloseHandle(static_cast<HANDLE>(value)); }
    };
    using SharedHandle = std::unique_ptr<void, CloseSharedHandle>;

    struct SharedTexture {
        ComPtr<ID3D11Texture2D> texture;
        SharedHandle handle;
    };

    std::expected<SharedTexture, QString>
    sourceTexture(ID3D11Device* device, const QSize& size, DXGI_FORMAT format, const std::vector<quint32>& pixels) {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(size.width());
        description.Height = static_cast<UINT>(size.height());
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        description.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        const D3D11_SUBRESOURCE_DATA initial{pixels.data(), static_cast<UINT>(size.width() * 4), 0};
        SharedTexture source;
        auto result = device->CreateTexture2D(&description, &initial, &source.texture);
        if (FAILED(result))
            return std::unexpected(failure("Create the shared test source", result));
        ComPtr<IDXGIResource1> resource;
        result = source.texture.As(&resource);
        if (FAILED(result))
            return std::unexpected(failure("Query the shared test source", result));
        HANDLE handle = nullptr;
        result = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &handle);
        if (FAILED(result))
            return std::unexpected(failure("Create the test source handle", result));
        source.handle.reset(handle);
        return source;
    }

    std::expected<std::vector<std::array<quint8, 4>>, QString>
    readPixels(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture) {
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        description.Usage = D3D11_USAGE_STAGING;
        description.BindFlags = 0;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        description.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        auto result = device->CreateTexture2D(&description, nullptr, &staging);
        if (FAILED(result))
            return std::unexpected(failure("Create the test readback texture", result));
        // Test readback follows Qt's submitted commands on the same context.
        // Map waits for those GPU writes and this copy before exposing pixels.
        context->CopyResource(staging.Get(), texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        result = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(result))
            return std::unexpected(failure("Read the Qt Quick test target", result));
        std::vector<std::array<quint8, 4>> pixels(description.Width * description.Height);
        for (UINT y = 0; y < description.Height; ++y) {
            const auto* row = static_cast<const quint8*>(mapped.pData) + y * mapped.RowPitch;
            for (UINT x = 0; x < description.Width; ++x)
                std::copy_n(row + x * 4, 4, pixels[y * description.Width + x].begin());
        }
        context->Unmap(staging.Get(), 0);
        return pixels;
    }

    class FrameNode final : public QSGSimpleTextureNode {
    public:
        std::unique_ptr<CefActivityGpuTexture> lease;
    };

    class GpuFrameItem final : public QQuickItem {
    public:
        GpuFrameItem(std::shared_ptr<const CefActivityGpuFrame> frame, QQuickItem* parent);
        QString error;
        int imports = 0;
        ComPtr<ID3D11Texture2D> nativeTexture;

    protected:
        QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;

    private:
        std::shared_ptr<const CefActivityGpuFrame> m_frame;
    };

    GpuFrameItem::GpuFrameItem(std::shared_ptr<const CefActivityGpuFrame> frame, QQuickItem* parent)
        : QQuickItem(parent)
        , m_frame(std::move(frame)) {
        setFlag(ItemHasContents);
        setSize(m_frame->size());
        update();
    }

    QSGNode* GpuFrameItem::updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) {
        auto* node = static_cast<FrameNode*>(previous);
        if (!node) {
            auto imported = m_frame->import(window());
            if (!imported) {
                error = imported.error();
                return nullptr;
            }
            node = new FrameNode;
            node->lease = std::move(*imported);
            node->setTexture(node->lease->texture());
            node->setOwnsTexture(false);
            node->setFiltering(QSGTexture::Nearest);
            auto* native = node->lease->texture()->nativeInterface<QNativeInterface::QSGD3D11Texture>();
            if (native)
                nativeTexture = static_cast<ID3D11Texture2D*>(native->nativeTexture());
            ++imports;
        }
        node->setRect(boundingRect());
        return node;
    }
} // namespace

class TestCefGpuFrames final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void immutableGpuFrameComposesUnderQtItems_data();
    void immutableGpuFrameComposesUnderQtItems();
    void unsupportedFormatIsRejected();
    void sustainedGpuCopies_data();
    void sustainedGpuCopies();
    void boundedPoolDoesNotOverwriteRetainedFrames();

private:
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
};

void TestCefGpuFrames::initTestCase() {
    constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const auto result = D3D11CreateDevice(nullptr,
                                          D3D_DRIVER_TYPE_HARDWARE,
                                          nullptr,
                                          D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                          levels,
                                          static_cast<UINT>(std::size(levels)),
                                          D3D11_SDK_VERSION,
                                          &m_device,
                                          nullptr,
                                          &m_context);
    if (FAILED(result))
        QSKIP(qPrintable(failure("No supported hardware D3D11 device", result)));
    ComPtr<ID3D11Device1> device1;
    const auto device1Result = m_device.As(&device1);
    QVERIFY2(SUCCEEDED(device1Result), qPrintable(failure("Query ID3D11Device1", device1Result)));
}

void TestCefGpuFrames::immutableGpuFrameComposesUnderQtItems_data() {
    QTest::addColumn<bool>("bgra");
    QTest::newRow("bgra-conversion") << true;
    QTest::newRow("rgba-copy") << false;
}

void TestCefGpuFrames::immutableGpuFrameComposesUnderQtItems() {
    QFETCH(bool, bgra);
    const QSize codedSize(8, 8);
    const QRect visibleRect(2, 1, 4, 4);
    const auto pack = [bgra](int red, int green, int blue, int alpha) {
        return bgra ? qRgba(red, green, blue, alpha) : qRgba(blue, green, red, alpha);
    };
    std::vector<quint32> sourcePixels(64, qRgba(255, 0, 255, 255));
    for (int y = 0; y < visibleRect.height(); ++y) {
        for (int x = 0; x < visibleRect.width(); ++x) {
            quint32 pixel = pack(64, 64, 64, 128);
            if (y < 2)
                pixel = x < 2 ? pack(255, 0, 0, 255) : pack(0, 0, 255, 255);
            else if (x < 2)
                pixel = pack(0, 255, 0, 255);
            sourcePixels[(y + visibleRect.y()) * codedSize.width() + x + visibleRect.x()] = pixel;
        }
    }
    auto source = sourceTexture(m_device.Get(),
                                codedSize,
                                bgra ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM,
                                sourcePixels);
    QVERIFY2(source.has_value(), source ? "" : qPrintable(source.error()));
    // Match CEF's callback precondition: the producer has finished the source
    // pixels before a different GPU device opens and reads the shared resource.
    auto sourceReady = readPixels(m_device.Get(), m_context.Get(), source->texture.Get());
    QVERIFY2(sourceReady.has_value(), sourceReady ? "" : qPrintable(sourceReady.error()));
    const auto sourceIndex = [&](int x, int y) {
        return static_cast<size_t>((visibleRect.y() + y) * codedSize.width() + visibleRect.x() + x);
    };
    const std::array<quint8, 4> sourceRed =
        bgra ? std::array<quint8, 4>{0, 0, 255, 255} : std::array<quint8, 4>{255, 0, 0, 255};
    const std::array<quint8, 4> sourceBlue =
        bgra ? std::array<quint8, 4>{255, 0, 0, 255} : std::array<quint8, 4>{0, 0, 255, 255};
    QCOMPARE(sourceReady->at(sourceIndex(0, 0)), sourceRed);
    QCOMPARE(sourceReady->at(sourceIndex(3, 0)), sourceBlue);
    QCOMPARE(sourceReady->at(sourceIndex(0, 3)), (std::array<quint8, 4>{0, 255, 0, 255}));
    QCOMPARE(sourceReady->at(sourceIndex(3, 3)), (std::array<quint8, 4>{64, 64, 64, 128}));
    CefActivityGpuFrames frames;
    auto copied = frames.copy(source->handle.get(), visibleRect);
    QVERIFY2(copied.has_value(), copied ? "" : qPrintable(copied.error()));
    QCOMPARE((*copied)->size(), visibleRect.size());

    // Reuse and release the borrowed source immediately. The rendered frame
    // must keep its original pixels without any CEF resource being retained.
    std::fill(sourcePixels.begin(), sourcePixels.end(), qRgba(0, 0, 0, 255));
    m_context->UpdateSubresource(source->texture.Get(), 0, nullptr, sourcePixels.data(), codedSize.width() * 4, 0);
    m_context->Flush();
    source->handle.reset();
    source->texture.Reset();

    D3D11_TEXTURE2D_DESC targetDescription{};
    targetDescription.Width = static_cast<UINT>(visibleRect.width());
    targetDescription.Height = static_cast<UINT>(visibleRect.height());
    targetDescription.MipLevels = 1;
    targetDescription.ArraySize = 1;
    targetDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    targetDescription.SampleDesc.Count = 1;
    targetDescription.Usage = D3D11_USAGE_DEFAULT;
    targetDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> target;
    const auto targetResult = m_device->CreateTexture2D(&targetDescription, nullptr, &target);
    QVERIFY2(SUCCEEDED(targetResult), qPrintable(failure("Create the Qt Quick test target", targetResult)));

    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGeometry(0, 0, visibleRect.width(), visibleRect.height());
    window.contentItem()->setSize(visibleRect.size());
    window.setColor(Qt::transparent);
    window.setGraphicsDevice(QQuickGraphicsDevice::fromDeviceAndContext(m_device.Get(), m_context.Get()));
    QVERIFY2(control.initialize(), "The hardware D3D11 Qt Quick render control did not initialize");
    window.setRenderTarget(
        QQuickRenderTarget::fromD3D11Texture(target.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, visibleRect.size()));
    QCOMPARE(window.rendererInterface()->graphicsApi(), QSGRendererInterface::Direct3D11);
    QVERIFY(control.rhi() != nullptr);
    QVERIFY(!window.isVisible());
    auto* image = new GpuFrameItem(*copied, window.contentItem());
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nRectangle { width: 2; height: 2; color: \"yellow\"; z: 1; visible: false }",
                      QUrl(QStringLiteral("qrc:/test/cef-gpu-overlay.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QObject> overlayObject(component.create());
    auto* overlay = qobject_cast<QQuickItem*>(overlayObject.get());
    QVERIFY(overlay != nullptr);
    overlay->setParentItem(window.contentItem());

    const auto render = [&] {
        control.polishItems();
        control.beginFrame();
        control.sync();
        control.render();
        control.endFrame();
        return readPixels(m_device.Get(), m_context.Get(), target.Get());
    };
    const std::array<quint8, 4> red{255, 0, 0, 255};
    const std::array<quint8, 4> blue{0, 0, 255, 255};
    const std::array<quint8, 4> green{0, 255, 0, 255};
    const std::array<quint8, 4> translucent{64, 64, 64, 128};
    const std::array<quint8, 4> yellow{255, 255, 0, 255};
    auto uncovered = render();
    QVERIFY2(uncovered.has_value(), uncovered ? "" : qPrintable(uncovered.error()));
    QVERIFY2(image->error.isEmpty(), qPrintable(image->error));
    QCOMPARE(image->imports, 1);
    QVERIFY(image->nativeTexture != nullptr);
    auto nativePixels = readPixels(m_device.Get(), m_context.Get(), image->nativeTexture.Get());
    QVERIFY2(nativePixels.has_value(), nativePixels ? "" : qPrintable(nativePixels.error()));
    QCOMPARE(nativePixels->at(0), red);
    QCOMPARE(nativePixels->at(3), blue);
    QCOMPARE(nativePixels->at(12), green);
    QCOMPARE(nativePixels->at(15), translucent);
    QVERIFY(image->isVisible());
    QVERIFY(window.contentItem()->isVisible());
    QCOMPARE(window.contentItem()->size(), QSizeF(visibleRect.size()));
    qInfo() << "[cef-gpu-scene] window" << window.size() << "target" << visibleRect.size() << "effective DPR"
            << window.effectiveDevicePixelRatio() << "image" << image->size();
    QCOMPARE(uncovered->at(0), red);
    QCOMPARE(uncovered->at(3), blue);
    QCOMPARE(uncovered->at(12), green);
    QCOMPARE(uncovered->at(15), translucent);

    overlay->setVisible(true);
    auto covered = render();
    QVERIFY2(covered.has_value(), covered ? "" : qPrintable(covered.error()));
    QCOMPARE(covered->at(0), yellow);
    QCOMPARE(covered->at(3), blue);
    QCOMPARE(image->imports, 1);
    QVERIFY(image->isVisible());

    overlay->setVisible(false);
    auto restored = render();
    QVERIFY2(restored.has_value(), restored ? "" : qPrintable(restored.error()));
    QCOMPARE(*restored, *uncovered);
    QCOMPARE(image->imports, 1);
    QVERIFY(!window.isVisible());
    overlayObject.reset();
    control.invalidate();
}

void TestCefGpuFrames::unsupportedFormatIsRejected() {
    const QSize size(4, 4);
    const std::vector<quint32> pixels(16, 0);
    auto source = sourceTexture(m_device.Get(), size, DXGI_FORMAT_R10G10B10A2_UNORM, pixels);
    QVERIFY2(source.has_value(), source ? "" : qPrintable(source.error()));
    CefActivityGpuFrames frames;
    auto copied = frames.copy(source->handle.get(), QRect(QPoint(), size));
    QVERIFY(!copied.has_value());
    QVERIFY2(copied.error().contains(QStringLiteral("unsupported GPU texture format")), qPrintable(copied.error()));
}

void TestCefGpuFrames::sustainedGpuCopies_data() {
    QTest::addColumn<QSize>("size");
    QTest::newRow("720p") << QSize(1280, 720);
    QTest::newRow("1080p") << QSize(1920, 1080);
}

void TestCefGpuFrames::boundedPoolDoesNotOverwriteRetainedFrames() {
    const QSize size(8, 8);
    const std::vector<quint32> pixels(64, qRgba(255, 0, 0, 255));
    auto source = sourceTexture(m_device.Get(), size, DXGI_FORMAT_B8G8R8A8_UNORM, pixels);
    QVERIFY(source.has_value());
    QVERIFY(readPixels(m_device.Get(), m_context.Get(), source->texture.Get()).has_value());
    CefActivityGpuFrames frames;
    std::vector<std::shared_ptr<const CefActivityGpuFrame>> retained;
    for (int index = 0; index < 6; ++index) {
        auto copied = frames.copy(source->handle.get(), QRect(QPoint(), size));
        QVERIFY(copied && *copied);
        retained.push_back(*copied);
    }
    auto full = frames.copy(source->handle.get(), QRect(0, 0, 4, 4));
    QVERIFY(full && !*full);
    retained.front().reset();
    const std::vector<quint32> black(64, qRgba(0, 0, 0, 255));
    m_context->UpdateSubresource(source->texture.Get(), 0, nullptr, black.data(), size.width() * 4, 0);
    QVERIFY(readPixels(m_device.Get(), m_context.Get(), source->texture.Get()).has_value());
    auto copied = frames.copy(source->handle.get(), QRect(QPoint(), size));
    QVERIFY(copied && *copied);
    retained.front() = *copied;

    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGraphicsDevice(QQuickGraphicsDevice::fromDeviceAndContext(m_device.Get(), m_context.Get()));
    QVERIFY(control.initialize());
    for (std::size_t index = 0; index < retained.size(); ++index) {
        auto imported = retained[index]->import(&window);
        QVERIFY(imported.has_value());
        auto* native = (*imported)->texture()->nativeInterface<QNativeInterface::QSGD3D11Texture>();
        QVERIFY(native);
        auto actual =
            readPixels(m_device.Get(), m_context.Get(), static_cast<ID3D11Texture2D*>(native->nativeTexture()));
        QVERIFY(actual.has_value());
        QCOMPARE(actual->front(),
                 (index == 0 ? std::array<quint8, 4>{0, 0, 0, 255} : std::array<quint8, 4>{255, 0, 0, 255}));
    }
    control.invalidate();
}

void TestCefGpuFrames::sustainedGpuCopies() {
    QFETCH(QSize, size);
    const std::vector<quint32> pixels(static_cast<size_t>(size.width()) * size.height(), qRgba(220, 50, 10, 255));
    auto source = sourceTexture(m_device.Get(), size, DXGI_FORMAT_B8G8R8A8_UNORM, pixels);
    QVERIFY2(source.has_value(), source ? "" : qPrintable(source.error()));
    CefActivityGpuFrames frames;
    std::vector<double> milliseconds;
    milliseconds.reserve(60);
    for (int index = 0; index < 63; ++index) {
        QElapsedTimer elapsed;
        elapsed.start();
        auto copied = frames.copy(source->handle.get(), QRect(QPoint(), size));
        const auto duration = static_cast<double>(elapsed.nsecsElapsed()) / 1000000;
        QVERIFY2(copied.has_value(), copied ? "" : qPrintable(copied.error()));
        if (index >= 3)
            milliseconds.push_back(duration);
    }
    std::sort(milliseconds.begin(), milliseconds.end());
    const auto mean = std::accumulate(milliseconds.begin(), milliseconds.end(), 0.0) / milliseconds.size();
    const auto slow = std::count_if(milliseconds.begin(), milliseconds.end(), [](double value) { return value > 16; });
    qInfo().nospace() << "[cef-gpu-copy] " << size.width() << "x" << size.height()
                      << " immutable allocations, 60 frames: min=" << milliseconds.front() << " ms, mean=" << mean
                      << " ms, p95=" << milliseconds.at(56) << " ms, >16ms=" << slow;
}

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QSG_RHI_BACKEND", "d3d11");
    QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QGuiApplication application(argc, argv);
    TestCefGpuFrames test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_cef_gpu_frames.moc"
