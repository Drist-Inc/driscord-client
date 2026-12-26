#include "window/OverlaySettings.h"
#include "window/OverlayWindow.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <limits>

class TestOverlaySettings : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(m_settingsDirectory.isValid());
        m_previousFormat = QSettings::defaultFormat();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDirectory.path());
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("overlay-settings-test");
        QCOMPARE(QSettings().format(), QSettings::IniFormat);
        QVERIFY(QSettings().fileName().startsWith(m_settingsDirectory.path()));
    }

    void cleanupTestCase() { QSettings::setDefaultFormat(m_previousFormat); }

    void init() { QSettings().remove(QStringLiteral("overlay")); }

    void defaultsAreDisabledAndUseTopLeftWithoutEditMode() {
        const OverlaySettings settings;
        QVERIFY(!settings.enabled());
        QVERIFY(!settings.onlySpeaking());
        QVERIFY(!settings.editing());
        QCOMPARE(settings.corner(), OverlaySettings::Corner::TopLeft);
        QCOMPARE(settings.position(), QPointF(0, 0));
        QVERIFY(!QSettings().contains("overlay/enabled"));
        QVERIFY(!QSettings().contains("overlay/onlySpeaking"));
        QVERIFY(!QSettings().contains("overlay/corner"));
        QVERIFY(!QSettings().contains("overlay/position"));

        QSettings().setValue("overlay/enabled", true);
        QVERIFY(OverlaySettings().enabled());
    }

    void booleanPreferencesPersistAndNotify() {
        OverlaySettings settings;
        settings.setEnabled(true);
        QSignalSpy enabledChanged(&settings, &OverlaySettings::enabledChanged);
        QSignalSpy onlySpeakingChanged(&settings, &OverlaySettings::onlySpeakingChanged);

        settings.setEnabled(false);
        settings.setOnlySpeaking(true);
        QCOMPARE(enabledChanged.count(), 1);
        QCOMPARE(onlySpeakingChanged.count(), 1);
        QCOMPARE(QSettings().value("overlay/enabled").toBool(), false);
        QCOMPARE(QSettings().value("overlay/onlySpeaking").toBool(), true);

        const OverlaySettings reloaded;
        QVERIFY(!reloaded.enabled());
        QVERIFY(reloaded.onlySpeaking());
    }

    void cornersPersistAndNotify() {
        QSettings().setValue("overlay/corner", QStringLiteral("TopRight"));
        OverlaySettings settings;
        QCOMPARE(settings.corner(), OverlaySettings::Corner::TopRight);
        QSignalSpy cornerChanged(&settings, &OverlaySettings::cornerChanged);
        const QList<OverlaySettings::Corner> corners{
            OverlaySettings::Corner::TopLeft,
            OverlaySettings::Corner::TopRight,
            OverlaySettings::Corner::BottomLeft,
            OverlaySettings::Corner::BottomRight,
        };
        const QStringList names{
            QStringLiteral("TopLeft"),
            QStringLiteral("TopRight"),
            QStringLiteral("BottomLeft"),
            QStringLiteral("BottomRight"),
        };

        for (qsizetype i = 0; i < corners.size(); ++i) {
            settings.setCorner(corners.at(i));
            QCOMPARE(settings.corner(), corners.at(i));
            QCOMPARE(QSettings().value("overlay/corner").toString(), names.at(i));
            QCOMPARE(OverlaySettings().corner(), corners.at(i));
        }
        QCOMPARE(cornerChanged.count(), 4);
    }

    void editModeIsTransientAndDoesNotChangeEnabledState() {
        OverlaySettings settings;
        QSignalSpy editingChanged(&settings, &OverlaySettings::editingChanged);
        QVERIFY(!settings.enabled());

        settings.setEditing(true);
        QVERIFY(settings.editing());
        QVERIFY(!settings.enabled());
        QVERIFY(!QSettings().contains("overlay/editing"));
        settings.setEditing(true);
        settings.setEditing(false);
        QCOMPARE(editingChanged.count(), 2);
        QVERIFY(!OverlaySettings().editing());
        QVERIFY(!OverlaySettings().enabled());
    }

    void positionIsNormalizedClampedPersistedAndNotified() {
        OverlaySettings settings;
        QSignalSpy positionChanged(&settings, &OverlaySettings::positionChanged);
        const QRect bounds(100, 200, 500, 400);
        const QSize overlaySize(100, 100);

        settings.setPosition(QPointF(300, 350), bounds, overlaySize);
        QCOMPARE(settings.position(), QPointF(0.5, 0.5));
        QCOMPARE(QSettings().value("overlay/position").toPointF(), QPointF(0.5, 0.5));
        QCOMPARE(positionChanged.count(), 1);

        const OverlaySettings reloaded;
        QCOMPARE(reloaded.position(), QPointF(0.5, 0.5));

        settings.setPosition(QPointF(1000, -100), bounds, overlaySize);
        QCOMPARE(settings.position(), QPointF(1, 0));
        QCOMPARE(positionChanged.count(), 2);
    }

    void invalidPositionIsIgnoredAndCornerSelectionResetsCustomPosition() {
        OverlaySettings settings;
        QSignalSpy positionChanged(&settings, &OverlaySettings::positionChanged);
        settings.setPosition(QPointF(150, 250), QRect(100, 200, 500, 400), QSize(100, 100));
        QCOMPARE(settings.position(), QPointF(0.125, 1.0 / 6.0));
        QCOMPARE(positionChanged.count(), 1);

        const auto customPosition = settings.position();
        settings.setPosition(QPointF(std::numeric_limits<qreal>::quiet_NaN(), 250),
                             QRect(100, 200, 500, 400),
                             QSize(100, 100));
        settings.setPosition(QPointF(150, std::numeric_limits<qreal>::infinity()),
                             QRect(100, 200, 500, 400),
                             QSize(100, 100));
        QCOMPARE(settings.position(), customPosition);
        QCOMPARE(positionChanged.count(), 1);

        settings.setCorner(OverlaySettings::Corner::TopLeft);
        QCOMPARE(settings.position(), QPointF(0, 0));
        QVERIFY(!QSettings().contains("overlay/position"));
        QCOMPARE(positionChanged.count(), 2);

        settings.setPosition(QPointF(300, 350), QRect(100, 200, 500, 400), QSize(100, 100));
        settings.setCorner(OverlaySettings::Corner::BottomRight);
        QCOMPARE(settings.position(), QPointF(1, 1));
        QVERIFY(!QSettings().contains("overlay/position"));
    }

    void resetPositionClearsTheSavedOverride() {
        OverlaySettings settings;
        settings.setPosition(QPointF(300, 350), QRect(100, 200, 500, 400), QSize(100, 100));
        QSignalSpy positionChanged(&settings, &OverlaySettings::positionChanged);

        settings.resetPosition();
        QCOMPARE(settings.position(), QPointF(0, 0));
        QVERIFY(!QSettings().contains("overlay/position"));
        QCOMPARE(positionChanged.count(), 1);
        settings.resetPosition();
        QCOMPARE(positionChanged.count(), 1);
    }

    void viewportSizePersistsRejectsInvalidDimensionsAndCanBeReset() {
        OverlaySettings settings;
        QVERIFY(!settings.viewportSize().isValid());
        QSignalSpy changed(&settings, &OverlaySettings::viewportSizeChanged);
        settings.setViewportSize(QSize(360, 180));
        QCOMPARE(OverlaySettings().viewportSize(), QSize(360, 180));
        QCOMPARE(changed.count(), 1);
        settings.setViewportSize(QSize(0, 180));
        settings.setViewportSize(QSize(360, -5));
        QCOMPARE(settings.viewportSize(), QSize(360, 180));
        QCOMPARE(changed.count(), 1);
        settings.setViewportSize(QSize());
        QVERIFY(!settings.viewportSize().isValid());
        QVERIFY(!QSettings().contains("overlay/viewportSize"));
        QVERIFY(!OverlaySettings().viewportSize().isValid());
        QCOMPARE(changed.count(), 2);
    }

    void pointerMoveUsesTheEventScreenPositionWithoutLocalFeedback() {
        OverlaySettings settings;
        QWindow window;
        const auto area = OverlaySettings::workArea(&window);
        const QPoint origin(area.x() + 60, area.y() + 60);
        window.setGeometry(QRect(origin, QSize(240, 120)));
        QVERIFY(!settings.startMove(&window, origin + QPoint(10, 10)));
        settings.setEditing(true);
        QSignalSpy finished(&settings, &OverlaySettings::interactionFinished);
        QVERIFY(settings.startMove(&window, origin + QPoint(10, 10)));

        const QPointF screenPosition = origin + QPoint(50, 40);
        QMouseEvent move(QEvent::MouseMove,
                         QPointF(50, 40),
                         screenPosition,
                         Qt::NoButton,
                         Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &move);
        QCOMPARE(window.position(), origin + QPoint(40, 30));

        QMouseEvent sameScreenPosition(QEvent::MouseMove,
                                       QPointF(10, 10),
                                       screenPosition,
                                       Qt::NoButton,
                                       Qt::LeftButton,
                                       Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &sameScreenPosition);
        QCOMPARE(window.position(), origin + QPoint(40, 30));
        QMouseEvent release(QEvent::MouseButtonRelease,
                            QPointF(10, 10),
                            screenPosition,
                            Qt::LeftButton,
                            Qt::NoButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &release);
        QCOMPARE(finished.count(), 1);
        QCoreApplication::sendEvent(&window, &move);
        QCOMPARE(window.position(), origin + QPoint(40, 30));
    }

    void overlayRemainsAToolWindowWhileItsEditorTogglesInput() {
        OverlayWindow window;
        const QRect geometry(60, 70, 240, 120);
        window.setOverlayGeometry(geometry);
        QCOMPARE(window.flags() & Qt::WindowType_Mask, Qt::WindowFlags(Qt::Tool));
        QVERIFY(window.flags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(window.flags().testFlag(Qt::WindowStaysOnTopHint));
        QVERIFY(window.flags().testFlag(Qt::NoDropShadowWindowHint));
        QVERIFY(window.flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(window.flags().testFlag(Qt::WindowDoesNotAcceptFocus));

        window.setInteractive(true);
        QCOMPARE(window.flags() & Qt::WindowType_Mask, Qt::WindowFlags(Qt::Tool));
        QVERIFY(!window.flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(!window.flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QCOMPARE(window.overlayGeometry(), geometry);

        window.setInteractive(false);
        QVERIFY(window.flags().testFlag(Qt::WindowTransparentForInput));
        QCOMPARE(window.overlayGeometry(), geometry);
    }

    void deferredDeleteDestroysOverlayWindowCleanly() {
        QPointer<OverlayWindow> window = new OverlayWindow();
        window->deleteLater();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(window.isNull());
    }

    void pointerResizeHonorsLimitsAndEditorExitEndsTheGesture() {
        OverlaySettings settings;
        settings.setEditing(true);
        QWindow window;
        const auto area = OverlaySettings::workArea(&window);
        const QPoint origin(area.x() + 40, area.y() + 40);
        window.setGeometry(QRect(origin, QSize(240, 120)));
        window.setMinimumSize(QSize(160, 80));
        window.setMaximumSize(QSize(320, 200));
        QSignalSpy finished(&settings, &OverlaySettings::interactionFinished);
        QVERIFY(!settings.startResize(&window, Qt::LeftEdge | Qt::RightEdge, origin));
        const QPointF pointer = origin + QPoint(240, 120);
        QVERIFY(settings.startResize(&window, Qt::RightEdge | Qt::BottomEdge, pointer));
        QMouseEvent move(QEvent::MouseMove,
                         QPointF(400, 400),
                         pointer + QPointF(500, 500),
                         Qt::NoButton,
                         Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &move);
        QCOMPARE(window.size(), QSize(320, 200));
        QCOMPARE(window.position(), origin);
        settings.setEditing(false);
        QCOMPARE(finished.count(), 1);
        QCoreApplication::sendEvent(&window, &move);
        QCOMPARE(window.size(), QSize(320, 200));

        settings.setEditing(true);
        QVERIFY(settings.startResize(&window, Qt::RightEdge | Qt::BottomEdge, pointer));
        QMouseEvent shrink(QEvent::MouseMove,
                           QPointF(),
                           pointer - QPointF(500, 500),
                           Qt::NoButton,
                           Qt::LeftButton,
                           Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &shrink);
        QCOMPARE(window.size(), QSize(160, 80));
    }

    void invalidStoredCornerFallsBackAndInvalidInputIsIgnored() {
        QSettings().setValue("overlay/corner", QStringLiteral("Nowhere"));
        OverlaySettings settings;
        QCOMPARE(settings.corner(), OverlaySettings::Corner::TopLeft);

        QSignalSpy cornerChanged(&settings, &OverlaySettings::cornerChanged);
        settings.setCorner(static_cast<OverlaySettings::Corner>(999));
        QCOMPARE(settings.corner(), OverlaySettings::Corner::TopLeft);
        QCOMPARE(QSettings().value("overlay/corner").toString(), QStringLiteral("Nowhere"));
        QCOMPARE(cornerChanged.count(), 0);
    }

    void workAreaUsesTheWindowScreenOrPrimaryScreen() {
        auto* primaryScreen = QGuiApplication::primaryScreen();
        if (!primaryScreen)
            QSKIP("A primary screen is required");

        QWindow window;
        window.setScreen(primaryScreen);
        QCOMPARE(OverlaySettings::workArea(&window), primaryScreen->availableGeometry());
        QCOMPARE(OverlaySettings::workArea(nullptr), primaryScreen->availableGeometry());
    }

private:
    QTemporaryDir m_settingsDirectory;
    QSettings::Format m_previousFormat = QSettings::NativeFormat;
};

QTEST_MAIN(TestOverlaySettings)
#include "test_overlay_settings.moc"
