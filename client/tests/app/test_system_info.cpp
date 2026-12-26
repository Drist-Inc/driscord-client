#include "app/SystemInfo.h"

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QScreen>
#include <QSysInfo>
#include <QTest>
#include <QThread>

class TestSystemInfo final : public QObject {
    Q_OBJECT

private slots:
    void reportsSystemAndScreens() {
        const auto info = systemInfo();
        QCOMPARE(info.value(QStringLiteral("os")).toString(), QSysInfo::prettyProductName());
        QCOMPARE(info.value(QStringLiteral("kernel_version")).toString(), QSysInfo::kernelVersion());
        QCOMPARE(info.value(QStringLiteral("cpu_threads")).toInt(), QThread::idealThreadCount());
        QVERIFY2(!processorName().isEmpty(), "CPU model probe failed on this test host");
        QCOMPARE(info.value(QStringLiteral("cpu_model")).toString(), processorName());
        QVERIFY(info.value(QStringLiteral("ram_bytes")).toInteger() > 0);
        QCOMPARE(info.value(QStringLiteral("platform")).toString(), QGuiApplication::platformName());

        const auto screens = info.value(QStringLiteral("screens")).toArray();
        QCOMPARE(screens.size(), QGuiApplication::screens().size());
        QVERIFY(!screens.isEmpty());
        for (const auto& value : screens) {
            const auto screen = value.toObject();
            QVERIFY(screen.value(QStringLiteral("width")).toInt() > 0);
            QVERIFY(screen.value(QStringLiteral("height")).toInt() > 0);
            QVERIFY(screen.value(QStringLiteral("scale")).toDouble() > 0);
        }

        const auto json = QJsonDocument(info).toJson(QJsonDocument::Compact);
        QVERIFY(!json.contains('\n'));
        QCOMPARE(QJsonDocument::fromJson(json).object(), info);
    }

    void escapesEnvironmentValuesWithoutCollectingUnrelatedVariables() {
        const auto previous = qgetenv("QT_MEDIA_BACKEND");
        const bool wasSet = qEnvironmentVariableIsSet("QT_MEDIA_BACKEND");
        const QByteArray backend("test\"backend\nvalue");
        qputenv("QT_MEDIA_BACKEND", backend);
        qputenv("DRISCORD_DIAGNOSTIC_TEST_SECRET", "must-not-be-logged");
        const auto info = systemInfo();
        if (wasSet)
            qputenv("QT_MEDIA_BACKEND", previous);
        else
            qunsetenv("QT_MEDIA_BACKEND");
        qunsetenv("DRISCORD_DIAGNOSTIC_TEST_SECRET");

        const auto json = QJsonDocument(info).toJson(QJsonDocument::Compact);
        QVERIFY(!json.contains('\n'));
        QVERIFY(!json.contains("must-not-be-logged"));
        QCOMPARE(QJsonDocument::fromJson(json)
                     .object()
                     .value(QStringLiteral("environment"))
                     .toObject()
                     .value(QStringLiteral("QT_MEDIA_BACKEND"))
                     .toString(),
                 QString::fromUtf8(backend));
    }

    void detectsSoftwareRendererNames() {
        QVERIFY(isSoftwareRendererName(QStringLiteral("llvmpipe (LLVM 15.0.6, 256 bits)")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("softpipe")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("Mesa swrast")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("Google SwiftShader")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("Microsoft Basic Render Driver")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("Microsoft Basic Display Adapter")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("GDI Generic")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("software")));
        QVERIFY(isSoftwareRendererName(QStringLiteral("softwarecontext")));

        QVERIFY(!isSoftwareRendererName(QStringLiteral("")));
        QVERIFY(!isSoftwareRendererName(QStringLiteral("NVIDIA GeForce RTX 4090/PCIe/SSE2")));
        QVERIFY(!isSoftwareRendererName(QStringLiteral("AMD Radeon RX 7900 XTX")));
        QVERIFY(!isSoftwareRendererName(QStringLiteral("Mesa Intel(R) UHD Graphics 770")));
        QVERIFY(!isSoftwareRendererName(QStringLiteral("Apple M3 Max")));
    }

    void detectsSoftwareQuickBackendRequest() {
        const auto names = {"QT_QUICK_BACKEND", "QMLSCENE_DEVICE", "QSG_RHI_BACKEND", "LIBGL_ALWAYS_SOFTWARE"};
        QMap<QByteArray, QByteArray> saved;
        for (const auto* name : names) {
            saved.insert(name, qgetenv(name));
            qunsetenv(name);
        }
        const auto restore = qScopeGuard([&] {
            for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
                if (it.value().isNull())
                    qunsetenv(it.key().constData());
                else
                    qputenv(it.key().constData(), it.value());
            }
        });
        QVERIFY(!softwareQuickBackendRequested());

        qputenv("QT_QUICK_BACKEND", "software");
        QVERIFY(softwareQuickBackendRequested());

        qputenv("QT_QUICK_BACKEND", "SOFTWARE");
        QVERIFY(softwareQuickBackendRequested());

        qputenv("QT_QUICK_BACKEND", "rhi");
        QVERIFY(!softwareQuickBackendRequested());

        qunsetenv("QT_QUICK_BACKEND");
        qputenv("QMLSCENE_DEVICE", "softwarecontext");
        QVERIFY(softwareQuickBackendRequested());

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        qunsetenv("QMLSCENE_DEVICE");
        qputenv("LIBGL_ALWAYS_SOFTWARE", "1");
        QVERIFY(softwareQuickBackendRequested());
        qputenv("QSG_RHI_BACKEND", "opengl");
        QVERIFY(!softwareQuickBackendRequested());
        qunsetenv("QSG_RHI_BACKEND");
        qputenv("QT_QUICK_BACKEND", "rhi");
        QVERIFY(!softwareQuickBackendRequested());
#endif
    }
};

QTEST_MAIN(TestSystemInfo)
#include "test_system_info.moc"
