#include "window/NativeResizePump.h"

#include <QGuiApplication>
#include <QQuickItem>
#include <QTest>
#include <QtCore/qt_windows.h>
#include <atomic>

class TestNativeResizePump : public QObject {
    Q_OBJECT

private slots:
    void liveResizePresentsTheNewSizeBeforeReturningToWindows() {
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Requires the native Windows platform plugin");

        QSize prepared;
        std::atomic<QSize> presented{};
        QQuickWindow window;
        connect(
            &window,
            &QQuickWindow::beforeSynchronizing,
            &window,
            [&] { prepared = window.contentItem()->size().toSize(); },
            Qt::DirectConnection);
        connect(
            &window,
            &QQuickWindow::frameSwapped,
            &window,
            [&] { presented.store(prepared); },
            Qt::DirectConnection);
        window.setGeometry(160, 120, 480, 320);
        window.show();
        NativeResizePump::installMainWindowHandler(window);
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTRY_COMPARE(presented.load(), window.size());

        const auto handle = reinterpret_cast<HWND>(window.winId());
        RECT frame{};
        QVERIFY(GetWindowRect(handle, &frame));
        SendMessageW(handle, WM_ENTERSIZEMOVE, 0, 0);
        // Keep the right edge fixed, as when dragging the bottom-left corner.
        for (const auto offset : {QPoint(-48, 12), QPoint(32, 20), QPoint(0, 0)}) {
            const auto previous = window.size();
            RECT next{frame.left + offset.x(), frame.top, frame.right, frame.bottom + offset.y()};
            SendMessageW(handle, WM_SIZING, WMSZ_BOTTOMLEFT, reinterpret_cast<LPARAM>(&next));
            QVERIFY(SetWindowPos(handle,
                                 nullptr,
                                 next.left,
                                 next.top,
                                 next.right - next.left,
                                 next.bottom - next.top,
                                 SWP_NOZORDER | SWP_NOACTIVATE));
            QVERIFY(window.size() != previous);
            // Pumping events here would hide a stale frame during the drag.
            QCOMPARE(presented.load(), window.size());
        }
        SendMessageW(handle, WM_EXITSIZEMOVE, 0, 0);
    }
};

QTEST_MAIN(TestNativeResizePump)
#include "test_native_resize_pump.moc"
