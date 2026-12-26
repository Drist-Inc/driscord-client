#include "window/StreamWindow.h"

#include <QGuiApplication>
#include <QMetaMethod>
#include <QResizeEvent>
#include <QSGRendererInterface>
#include <QScreen>
#include <QSignalSpy>
#include <QTest>
#include <QtMath>
#include <limits>

#ifdef Q_OS_WIN
#include <windows.h>

#endif

class TestStreamWindow : public QObject {
    Q_OBJECT

private slots:
    void noFocusWindowFlagProtectsBothMouseAndPointerActivation() {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Native Windows activation policy required");
        StreamWindow window;
        const auto normal = Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint;
        window.setFlags(normal | Qt::WindowDoesNotAcceptFocus);
        window.setActivateOnPointer(false);
        window.create();
        const auto handle = reinterpret_cast<HWND>(window.winId());
        QVERIFY(GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
        QCOMPARE(SendMessageW(handle,
                              WM_MOUSEACTIVATE,
                              reinterpret_cast<WPARAM>(handle),
                              MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN)),
                 LRESULT(MA_NOACTIVATE));
        QCOMPARE(SendMessageW(handle, WM_POINTERACTIVATE, 0, reinterpret_cast<LPARAM>(handle)), LRESULT(PA_NOACTIVATE));
        window.setFlags(normal);
        window.setActivateOnPointer(true);
        QVERIFY(!(GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_NOACTIVATE));
        QCOMPARE(window.visibility(), QWindow::Hidden);
#else
        QSKIP("Native Windows activation policy required");
#endif
    }

    void pointerActivationIsOptionalWithoutDisablingExplicitFocus() {
        StreamWindow window;
        QVERIFY(window.activateOnPointer());
        QSignalSpy changed(&window, &StreamWindow::activateOnPointerChanged);
        window.setActivateOnPointer(false);
        QVERIFY(!window.activateOnPointer());
        QCOMPARE(changed.count(), 1);
        window.setActivateOnPointer(false);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!window.flags().testFlag(Qt::WindowDoesNotAcceptFocus));
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() == QStringLiteral("windows")) {
            window.setFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
            window.create();
            const auto handle = reinterpret_cast<HWND>(window.winId());
            // A hidden/retired PiP must not post SC_MOVE/SC_SIZE or start polling.
            QVERIFY(!window.startSystemMove());
            QVERIFY(!window.startSystemResize(Qt::RightEdge | Qt::BottomEdge));
            const auto press = MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN);
            QCOMPARE(SendMessageW(handle, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(handle), press),
                     LRESULT(MA_NOACTIVATE));
            window.setActivateOnPointer(true);
            QCOMPARE(SendMessageW(handle, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(handle), press),
                     LRESULT(MA_ACTIVATE));
        }
#endif
        window.setActivateOnPointer(true);
        QCOMPARE(changed.count(), 2);
    }

    void cornerRadiusIsOptionalAndNativeRegionTracksTheWindow() {
        StreamWindow window;
        QCOMPARE(window.cornerRadius(), 0);
        window.resize(480, 270);
        window.setCornerRadius(12);
        QCOMPARE(window.cornerRadius(), 12);
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() == QStringLiteral("windows")) {
            window.show();
            QCoreApplication::processEvents();
            const auto verifyRegion = [&window] {
                const auto region = window.mask();
                QVERIFY(!region.isEmpty());
                QVERIFY(!region.contains(QPoint(0, 0)));
                QVERIFY(!region.contains(QPoint(window.width() - 1, 0)));
                QVERIFY(!region.contains(QPoint(0, window.height() - 1)));
                QVERIFY(!region.contains(QPoint(window.width() - 1, window.height() - 1)));
                QVERIFY(region.contains(QPoint(window.width() / 2, window.height() / 2)));
            };
            verifyRegion();
            window.resize(640, 360);
            QCoreApplication::processEvents();
            verifyRegion();
        }
#endif
        window.setCornerRadius(0);
        QVERIFY(window.mask().isEmpty());
        window.setCornerRadius(std::numeric_limits<qreal>::quiet_NaN());
        QCOMPARE(window.cornerRadius(), 0);
    }

    void contentAspectRatioIsOptionalAndExcludesControls() {
        StreamWindow window;
        QCOMPARE(window.contentAspectRatio(), 0);
        window.resize(640, 400);
        window.setContentHeightInset(48);
        QCOMPARE(window.size(), QSize(640, 400));
        QSignalSpy changed(&window, &StreamWindow::contentAspectRatioChanged);
        window.setContentAspectRatio(16.0 / 9.0);
        QCOMPARE(window.size(), QSize(640, 408));
        window.setContentAspectRatio(16.0 / 9.0);
        QCOMPARE(changed.count(), 1);
        window.setContentAspectRatio(4.0 / 3.0);
        QCOMPARE(window.size(), QSize(640, 528));
        window.setContentAspectRatio(0);
        window.resize(640, 200);
        QCOMPARE(window.size(), QSize(640, 200));
        window.setContentAspectRatio(std::numeric_limits<qreal>::quiet_NaN());
        QCOMPARE(window.contentAspectRatio(), 0);
        QCOMPARE(changed.count(), 3);
    }

    void portraitAspectFitsAvailableSpaceAndConflictingBoundsStayStable() {
        StreamWindow window;
        window.setMinimumSize(QSize(280, 200));
        window.setContentHeightInset(48);
        window.create();
        window.resize(480, 310);
        window.setContentAspectRatio(9.0 / 16.0);
        QVERIFY(qAbs(window.width() / window.contentAspectRatio() - (window.height() - 48)) <= 1);
        QVERIFY(window.width() >= window.minimumWidth());
        QVERIFY(window.height() >= window.minimumHeight());
        const auto margins = window.frameMargins();
        const auto available = window.screen()->availableGeometry().size();
        QVERIFY(window.width() + margins.left() + margins.right() <= available.width());
        QVERIFY(window.height() + margins.top() + margins.bottom() <= available.height());
        window.setContentAspectRatio(16.0 / 9.0);
        const auto beforeResize = window.size();
        const int oversizedWidth = available.width() * 2;
        window.resize(oversizedWidth, qRound(oversizedWidth / window.contentAspectRatio()) + 48);
        QResizeEvent resize(window.size(), beforeResize);
        QCoreApplication::sendEvent(&window, &resize);
        QVERIFY(window.width() + margins.left() + margins.right() <= available.width());
        QVERIFY(window.height() + margins.top() + margins.bottom() <= available.height());
        const auto beforeDpiEvent = window.size();
        QEvent dpiEvent(QEvent::DevicePixelRatioChange);
        QCoreApplication::sendEvent(&window, &dpiEvent);
        QCOMPARE(window.size(), beforeDpiEvent);
        window.setMaximumSize(QSize(320, 200));
        window.setContentAspectRatio(16.0 / 9.0);
        const auto constrained = window.size();
        QVERIFY(constrained.width() >= 280 && constrained.width() <= 320);
        QCOMPARE(constrained.height(), 200);
        window.setContentAspectRatio(4.0 / 3.0);
        QCOMPARE(window.size(), constrained);
        QCOMPARE(window.visibility(), QWindow::Hidden);
    }

    void nativeSizingPreservesVideoAspectAndOppositeAnchor_data() {
        QTest::addColumn<int>("edge");
        QTest::addColumn<bool>("heightOnly");
        QTest::addColumn<int>("boundsCase");
#ifdef Q_OS_WIN
        for (const int edge : {WMSZ_LEFT,
                               WMSZ_RIGHT,
                               WMSZ_TOP,
                               WMSZ_BOTTOM,
                               WMSZ_TOPLEFT,
                               WMSZ_TOPRIGHT,
                               WMSZ_BOTTOMLEFT,
                               WMSZ_BOTTOMRIGHT}) {
            QTest::newRow(qPrintable(QStringLiteral("edge-%1").arg(edge))) << edge << false << 0;
            if (edge >= WMSZ_TOPLEFT && edge != WMSZ_BOTTOM)
                QTest::newRow(qPrintable(QStringLiteral("edge-%1-vertical").arg(edge))) << edge << true << 0;
        }
        QTest::newRow("minimum-controls") << WMSZ_BOTTOMRIGHT << false << 1;
        QTest::newRow("maximum-size") << WMSZ_BOTTOMRIGHT << false << 2;
#else
        QTest::newRow("native-windows-required") << 0 << false << 0;
#endif
    }

    void nativeSizingPreservesVideoAspectAndOppositeAnchor() {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Native Windows geometry required");
        QFETCH(int, edge);
        QFETCH(bool, heightOnly);
        QFETCH(int, boundsCase);
        StreamWindow window;
        window.setMinimumSize(QSize(280, 200));
        if (boundsCase == 2)
            window.setMaximumSize(QSize(500, 350));
        window.setContentHeightInset(48);
        window.resize(400, 273);
        window.setContentAspectRatio(16.0 / 9.0);
        window.setPosition(200, 200);
        window.create();
        RECT frame{}, client{};
        const auto handle = reinterpret_cast<HWND>(window.winId());
        QVERIFY(GetWindowRect(handle, &frame));
        QVERIFY(GetClientRect(handle, &client));
        const int frameWidth = frame.right - frame.left - client.right + client.left;
        const int frameHeight = frame.bottom - frame.top - client.bottom + client.top;
        const bool left = edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT;
        const bool right = edge == WMSZ_RIGHT || edge == WMSZ_TOPRIGHT || edge == WMSZ_BOTTOMRIGHT;
        const bool top = edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT;
        const bool bottom = edge == WMSZ_BOTTOM || edge == WMSZ_BOTTOMLEFT || edge == WMSZ_BOTTOMRIGHT;
        RECT bounds = frame;
        if (boundsCase != 0) {
            bounds.right = bounds.left + (boundsCase == 1 ? 80 : 5000);
            bounds.bottom = bounds.top + (boundsCase == 1 ? 80 : 5000);
        } else if ((left || right) && !heightOnly) {
            if (left)
                bounds.left -= 90;
            else
                bounds.right += 90;
        } else {
            if (top)
                bounds.top -= 90;
            else
                bounds.bottom += 90;
        }
        const auto proposed = bounds;
        QCOMPARE(SendMessageW(handle, WM_SIZING, edge, reinterpret_cast<LPARAM>(&bounds)), LRESULT(TRUE));
        const int width = bounds.right - bounds.left - frameWidth;
        const int height = bounds.bottom - bounds.top - frameHeight;
        QVERIFY(qAbs(width / window.contentAspectRatio() - (height - qRound(48 * window.devicePixelRatio()))) <= 0.51);
        QVERIFY(width >= qCeil(window.minimumWidth() * window.devicePixelRatio()));
        QVERIFY(height >= qCeil(window.minimumHeight() * window.devicePixelRatio()));
        if (boundsCase == 2) {
            QVERIFY(width <= qFloor(window.maximumWidth() * window.devicePixelRatio()));
            QVERIFY(height <= qFloor(window.maximumHeight() * window.devicePixelRatio()));
        }
        if (left)
            QCOMPARE(bounds.right, proposed.right);
        if (right)
            QCOMPARE(bounds.left, proposed.left);
        if (top)
            QCOMPARE(bounds.bottom, proposed.bottom);
        if (bottom)
            QCOMPARE(bounds.top, proposed.top);
        if (!left && !right)
            QVERIFY(qAbs(bounds.left + bounds.right - proposed.left - proposed.right) <= 1);
        if (!top && !bottom)
            QVERIFY(qAbs(bounds.top + bounds.bottom - proposed.top - proposed.bottom) <= 1);
        if (heightOnly)
            QVERIFY(bounds.right - bounds.left > frame.right - frame.left);
        QCOMPARE(window.visibility(), QWindow::Hidden);
#else
        QSKIP("Windows sizing message required");
#endif
    }

    void systemMoveIsExposedWithoutTheInheritedQmlRevision() {
        StreamWindow window;
        const int method = window.metaObject()->indexOfMethod("startSystemMove()");
        QVERIFY(method >= window.metaObject()->methodOffset());
        QCOMPARE(window.metaObject()->method(method).revision(), 0);
        bool started = true;
        QVERIFY(QMetaObject::invokeMethod(&window, "startSystemMove", Qt::DirectConnection, qReturnArg(started)));
        QVERIFY(!started); // No platform window exists until the viewer is shown.
    }

    void framelessResizePreservesAspectAndOppositeCorner() {
        StreamWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        window.setMinimumSize(QSize(280, 96));
        window.resize(480, 270);
        window.setContentAspectRatio(16.0 / 9.0);
        window.setPosition(200, 200);
        window.create();
        const QRect proposed(160, 180, 520, 290);
        window.resizeFromEdges(Qt::LeftEdge | Qt::TopEdge, proposed);
        QCOMPARE(window.geometry().bottomRight(), proposed.bottomRight());
        QVERIFY(qAbs(window.width() / window.contentAspectRatio() - window.height()) <= 0.51);
        const auto geometry = window.geometry();
        window.resizeFromEdges({}, QRect(0, 0, 1, 1));
        QCOMPARE(window.geometry(), geometry);
        const int method = window.metaObject()->indexOfMethod("startSystemResize(Qt::Edges)");
        QVERIFY(method >= window.metaObject()->methodOffset());
        QCOMPARE(window.metaObject()->method(method).revision(), 0);
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Native frame bounds require Windows QPA");
        RECT frame{}, client{};
        const auto handle = reinterpret_cast<HWND>(window.winId());
        QVERIFY(GetWindowRect(handle, &frame));
        QVERIFY(GetClientRect(handle, &client));
        QCOMPARE(frame.right - frame.left, client.right - client.left);
        QCOMPARE(frame.bottom - frame.top, client.bottom - client.top);
#endif
    }

    void exclusionFollowsTheSelectedStream() {
        StreamWindow window;
        QSignalSpy changed(&window, &StreamWindow::excludeFromCaptureChanged);
        QVERIFY(!window.excludeFromCapture());
        window.setExcludeFromCapture(true);
        QVERIFY(window.excludeFromCapture());
        QCOMPARE(changed.count(), 1);
        window.setExcludeFromCapture(true);
        QCOMPARE(changed.count(), 1);
        window.setExcludeFromCapture(false);
        QVERIFY(!window.excludeFromCapture());
        QCOMPARE(changed.count(), 2);
    }

    void windowsExcludesOnlyTheViewerAndRestoresCaptureWhenReused() {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Native Windows window required");
        StreamWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(320, 180);
        window.setExcludeFromCapture(true);
        window.show();
        const auto affinity = [&window] {
            DWORD value = 0xffffffff;
            if (!GetWindowDisplayAffinity(reinterpret_cast<HWND>(window.winId()), &value))
                return DWORD{0xffffffff};
            return value;
        };
        QTRY_COMPARE(affinity(), DWORD{WDA_EXCLUDEFROMCAPTURE});
        window.hide();
        window.setExcludeFromCapture(false);
        window.show();
        QTRY_COMPARE(affinity(), DWORD{WDA_NONE});
        window.setExcludeFromCapture(true);
        QTRY_COMPARE(affinity(), DWORD{WDA_EXCLUDEFROMCAPTURE});
        window.destroy();
        window.show();
        QTRY_COMPARE(affinity(), DWORD{WDA_EXCLUDEFROMCAPTURE});
#else
        QSKIP("Windows capture exclusion is platform specific");
#endif
    }

    void fullscreenCanCloseWithoutChangingTheOwner() {
        QQuickWindow owner;
        owner.resize(320, 180);
        owner.show();
        StreamWindow viewer;
        viewer.setTransientParent(&owner);
        QSignalSpy dismissed(&viewer, &StreamWindow::dismissed);
        viewer.setFullscreenVisible(true);
        QCOMPARE(viewer.visibility(), QWindow::FullScreen);
        QCOMPARE(owner.visibility(), QWindow::Windowed);
        QVERIFY(viewer.close());
        QCOMPARE(dismissed.count(), 1);
        QVERIFY(!viewer.isVisible());
        QVERIFY(owner.isVisible());
    }

    void playbackKeepsRenderingAndStopsWhenHiddenOrIdle_data() {
        QTest::addColumn<bool>("fullscreen");
        QTest::newRow("fullscreen") << true;
        QTest::newRow("picture-in-picture") << false;
    }

    void playbackKeepsRenderingAndStopsWhenHiddenOrIdle() {
#ifdef Q_OS_WIN
        QFETCH(bool, fullscreen);
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Native Windows presentation required");
        StreamWindow viewer;
        viewer.setFlags(Qt::Window | Qt::FramelessWindowHint);
        int frameCount = 0;
        QObject frameCounter;
        connect(
            &viewer,
            &QQuickWindow::frameSwapped,
            &frameCounter,
            [&frameCount] { ++frameCount; },
            Qt::QueuedConnection);
        const auto show = [&] {
            if (fullscreen)
                viewer.setFullscreenVisible(true);
            else {
                viewer.resize(480, 270);
                viewer.show();
            }
        };
        show();
        QVERIFY(QTest::qWaitForWindowExposed(&viewer));
        QTRY_VERIFY(frameCount > 0);
        const auto graphicsApi = viewer.rendererInterface()->graphicsApi();
        if (graphicsApi == QSGRendererInterface::Software || graphicsApi == QSGRendererInterface::Unknown ||
            viewer.requestedFormat().swapInterval() <= 0 || qEnvironmentVariableIsSet("QSG_NO_VSYNC"))
            QSKIP("Vsync hardware renderer required");

        QTest::qWait(100);
        const int idleFrames = frameCount;
        QTest::qWait(100);
        QCOMPARE(frameCount, idleFrames);

        viewer.setVideoPlaying(true);
        QTRY_VERIFY(frameCount >= idleFrames + 4);
        viewer.setFullscreenVisible(false);
        QTest::qWait(100);
        const int hiddenFrames = frameCount;
        QTest::qWait(100);
        QCOMPARE(frameCount, hiddenFrames);

        show();
        QTRY_VERIFY(frameCount >= hiddenFrames + 4);
        viewer.setVideoPlaying(false);
        QTest::qWait(100);
        const int stoppedFrames = frameCount;
        QTest::qWait(100);
        QCOMPARE(frameCount, stoppedFrames);
        viewer.setFullscreenVisible(false);
#else
        QSKIP("Windows fullscreen presentation is platform specific");
#endif
    }
};

QTEST_MAIN(TestStreamWindow)
#include "test_stream_window.moc"
