#include "activities/cef/CefActivityProcess.h"
#include "activities/cef/CefActivityPump.h"

#include "include/cef_command_line.h"

#include <QtTest>

class CefProcessTest : public QObject {
    Q_OBJECT

private slots:
    void init() {
        for (const auto* name : {"DISPLAY", "WAYLAND_DISPLAY", "DRISCORD_CEF_TEST_NO_GPU"}) {
            environment.insert(name, qgetenv(name));
            qunsetenv(name);
        }
    }
    void cleanup() {
        for (auto it = environment.cbegin(); it != environment.cend(); ++it) {
            if (it.value().isNull())
                qunsetenv(it.key().constData());
            else
                qputenv(it.key().constData(), it.value());
        }
        environment.clear();
    }
    void overdueWorkRunsWithoutAnotherDelay() {
        int calls = 0;
        CefActivityPump pump([&] { ++calls; });
        pump.start();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);

        const auto queued = CefActivityPump::deadline(10);
        QTest::qSleep(15);
        pump.schedule(queued);
        QCOMPARE(calls, 2);
        pump.stop();
    }

    void nestedWorkIsRetainedWithoutRecursion() {
        int calls = 0;
        CefActivityPump pump([&] {
            if (++calls == 2) {
                pump.schedule(CefActivityPump::deadline(0));
                pump.schedule(CefActivityPump::deadline(-1));
                QCOMPARE(calls, 2);
            }
        });
        pump.start();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);

        pump.schedule(CefActivityPump::deadline(0));
        QCoreApplication::processEvents();
        QCOMPARE(calls, 3);
        pump.stop();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 3);
    }

    void stopDuringWorkCancelsNestedAndQueuedRequests() {
        int calls = 0;
        CefActivityPump pump([&] {
            if (++calls == 2) {
                pump.schedule(CefActivityPump::deadline(0));
                pump.stop();
            }
        });
        pump.start();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);

        pump.schedule(CefActivityPump::deadline(0));
        QCoreApplication::processEvents();
        pump.schedule(CefActivityPump::deadline(0));
        pump.schedule(CefActivityPump::deadline(20));
        QTest::qWait(40);
        QCOMPARE(calls, 2);
    }

    void pumpIgnoresImmediateAndDelayedRequestsBeforeStartAndAfterStop() {
        int calls = 0;
        CefActivityPump pump([&] { ++calls; });

        pump.schedule(CefActivityPump::deadline(0));
        pump.schedule(CefActivityPump::deadline(15));
        pump.setQuiescent(true);
        QVERIFY(!pump.quiescent());
        pump.setQuiescent(false);
        QTest::qWait(40);
        QCOMPARE(calls, 0);

        pump.start();
        QTRY_COMPARE(calls, 1);

        pump.stop();
        pump.schedule(CefActivityPump::deadline(0));
        pump.schedule(CefActivityPump::deadline(15));
        pump.setQuiescent(true);
        pump.setQuiescent(false);
        QTest::qWait(40);
        QCOMPARE(calls, 1);
    }

    void quiescentPumpReplacesDeadlinesAndPreservesActivationAndWatchdogBounds() {
        // 1. Quiescent: 30ms request replaced by 200ms request must fire around 200ms, not 30ms.
        {
            QElapsedTimer clock;
            QList<qint64> times;
            CefActivityPump pump([&] {
                if (clock.isValid())
                    times.push_back(clock.elapsed());
            });
            pump.start();
            QCoreApplication::processEvents();
            pump.setQuiescent(true);

            clock.start();
            pump.schedule(CefActivityPump::deadline(30));
            pump.schedule(CefActivityPump::deadline(200));
            QTest::qWait(100);
            QVERIFY2(times.isEmpty(), "Replaced 30ms deadline should not have fired");
            QTRY_VERIFY_WITH_TIMEOUT(!times.isEmpty(), 400);
            QVERIFY2(times.first() >= 170, "Replacement 200ms deadline fired too early");
            pump.stop();
        }

        // 2. Quiescent with pending 30ms request: activation must wake immediately.
        {
            QElapsedTimer clock;
            QList<qint64> times;
            CefActivityPump pump([&] {
                if (clock.isValid())
                    times.push_back(clock.elapsed());
            });
            pump.start();
            QCoreApplication::processEvents();
            pump.setQuiescent(true);

            pump.schedule(CefActivityPump::deadline(30));
            clock.start();
            pump.setQuiescent(false);
            QTRY_VERIFY_WITH_TIMEOUT(!times.isEmpty(), 100);
            QVERIFY2(times.first() < 20, "Activation waited for 30ms explicit deadline");
            pump.stop();
        }

        // 3. Activation followed by 500ms request before dispatch must still wake immediately.
        {
            QElapsedTimer clock;
            QList<qint64> times;
            CefActivityPump pump([&] {
                if (clock.isValid())
                    times.push_back(clock.elapsed());
            });
            pump.start();
            QCoreApplication::processEvents();
            pump.setQuiescent(true);

            clock.start();
            pump.setQuiescent(false);
            pump.schedule(CefActivityPump::deadline(500));
            QTRY_VERIFY_WITH_TIMEOUT(!times.isEmpty(), 100);
            QVERIFY2(times.first() < 20, "500ms request postponed immediate activation");
            pump.stop();
        }

        // 4. Active: receiving a 500ms request 20ms into the 33ms fallback must not extend fallback beyond 33ms.
        {
            QElapsedTimer clock;
            QList<qint64> times;
            CefActivityPump pump([&] {
                if (clock.isValid())
                    times.push_back(clock.elapsed());
            });
            pump.start();
            QCoreApplication::processEvents();
            clock.start();
            QTest::qSleep(20);
            pump.schedule(CefActivityPump::deadline(500));
            QTRY_VERIFY_WITH_TIMEOUT(!times.isEmpty(), 100);
            QVERIFY2(times.first() < 48, "500ms request extended active 33ms watchdog bound");
            pump.stop();
        }
    }

    void watchdogPreservesFutureExplicitDeadline_data() {
        QTest::addColumn<bool>("alreadyQuiescent");
        QTest::newRow("active-to-quiescent") << false;
        QTest::newRow("already-quiescent") << true;
    }

    void watchdogPreservesFutureExplicitDeadline() {
        QFETCH(bool, alreadyQuiescent);
        int calls = 0;
        QDeadlineTimer watchdog;
        QDeadlineTimer nextWake;
        CefActivityPump pump([&] {
            if (++calls == 2) {
                watchdog = QDeadlineTimer::current(Qt::PreciseTimer);
                if (!alreadyQuiescent)
                    pump.setQuiescent(true);
            } else if (calls == 3) {
                nextWake = QDeadlineTimer::current(Qt::PreciseTimer);
            }
        });
        const auto start = QDeadlineTimer::current(Qt::PreciseTimer);
        pump.start();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);
        if (alreadyQuiescent)
            pump.setQuiescent(true);

        // The delay helper clamps at one second. Pass an absolute deadline between the two quiescent ticks.
        const auto due = alreadyQuiescent
                             ? QDeadlineTimer(CefActivityPump::kQuiescentFallbackMs + 400, Qt::PreciseTimer)
                             : CefActivityPump::deadline(400);
        pump.schedule(due);
        QTRY_VERIFY(calls >= 3);
        QVERIFY2(watchdog < due, "Watchdog failed to precede the explicit request");
        if (alreadyQuiescent)
            QVERIFY2(watchdog >= start + 900, "Quiescent pump still used the active watchdog");
        QVERIFY(nextWake >= due);
        QVERIFY2(nextWake < due + 500 && nextWake < watchdog + 900, "Watchdog discarded the explicit request");
        pump.stop();
    }

    void linuxGpuBackend_data() {
        QTest::addColumn<QByteArray>("x11");
        QTest::addColumn<QByteArray>("wayland");
        QTest::addColumn<QByteArray>("ozone");
        QTest::addColumn<QByteArray>("angle");
        QTest::newRow("headless") << QByteArray() << QByteArray() << QByteArray("headless") << QByteArray("vulkan");
        QTest::newRow("x11") << QByteArray(":0") << QByteArray() << QByteArray("x11") << QByteArray("gl-egl");
        QTest::newRow("wayland") << QByteArray() << QByteArray("wayland-0") << QByteArray("wayland")
                                 << QByteArray("gl-egl");
        QTest::newRow("xwayland") << QByteArray(":0") << QByteArray("wayland-0") << QByteArray("x11")
                                  << QByteArray("gl-egl");
    }
    void linuxGpuBackend() {
        QFETCH(QByteArray, x11);
        QFETCH(QByteArray, wayland);
        QFETCH(QByteArray, ozone);
        QFETCH(QByteArray, angle);
        qputenv("DISPLAY", x11);
        qputenv("WAYLAND_DISPLAY", wayland);
        auto command = CefCommandLine::CreateCommandLine();
        createCefActivityProcessApp()->OnBeforeCommandLineProcessing({}, command);
        QCOMPARE(command->GetSwitchValue("ozone-platform").ToString(), ozone.toStdString());
        QCOMPARE(command->GetSwitchValue("use-angle").ToString(), angle.toStdString());
        QVERIFY(!command->HasSwitch("disable-gpu"));
        QVERIFY(!command->HasSwitch("disable-gpu-compositing"));
        QVERIFY(command->HasSwitch("disable-setuid-sandbox"));
    }
    void softwareOverrideIsRestrictedToSmoke() {
        qputenv("DRISCORD_CEF_TEST_NO_GPU", "1");
        auto app = createCefActivityProcessApp();
        auto normal = CefCommandLine::CreateCommandLine();
        app->OnBeforeCommandLineProcessing({}, normal);
        QVERIFY(!normal->HasSwitch("disable-gpu"));
        auto smoke = CefCommandLine::CreateCommandLine();
        smoke->AppendSwitch("smoke-test");
        app->OnBeforeCommandLineProcessing({}, smoke);
        QVERIFY(smoke->HasSwitch("disable-gpu"));
        QVERIFY(smoke->HasSwitch("disable-gpu-compositing"));
        QVERIFY(!smoke->HasSwitch("use-angle"));
    }

    void softwareHostDisablesGpuAndCompositing() {
        auto app = createCefActivityProcessApp(nullptr, true);
        auto command = CefCommandLine::CreateCommandLine();
        app->OnBeforeCommandLineProcessing({}, command);
        QVERIFY(command->HasSwitch("disable-gpu"));
        QVERIFY(command->HasSwitch("disable-gpu-compositing"));
        QVERIFY(!command->HasSwitch("use-angle"));
    }

private:
    QMap<QByteArray, QByteArray> environment;
};

QTEST_GUILESS_MAIN(CefProcessTest)
#include "test_cef_process.moc"
