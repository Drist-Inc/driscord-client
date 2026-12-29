#include "activities/ActivityBrowserPolicy.h"
#include "activities/authorization/ActivityAuthorization.h"
#include "app/LanguageSettings.h"
#include "app/QmlEnums.h"
#include "calls/BroadcastTiles.h"
#include "calls/OverlayParticipants.h"
#include "calls/Participants.h"
#include "calls/StreamStats.h"
#include "calls/TileControls.h"
#include "calls/TileTint.h"
#include "calls/Tiles.h"
#include "calls/VoiceMode.h"
#include "data/ChatFeedModel.h"
#include "data/Emoji.h"
#include "data/GifSearch.h"
#include "data/VoiceChannels.h"
#include "media/AttachmentMediaPlayer.h"
#include "media/CaptureTargets.h"
#include "media/FusedVideoOutput.h"
#include "media/ThumbnailProvider.h"
#include "mocks/MockApplication.h"
#include "mocks/MockAudio.h"
#include "mocks/MockAuthManager.h"
#include "mocks/MockAvatarTint.h"
#include "mocks/MockCefActivityBrowser.h"
#include "mocks/MockLogExporter.h"
#include "mocks/MockMedia.h"
#include "mocks/MockMessages.h"
#include "mocks/MockNotices.h"
#include "mocks/MockSession.h"
#include "mocks/MockSleepBlocker.h"
#include "mocks/MockSoundboard.h"
#include "mocks/MockTray.h"
#include "mocks/MockUpdateManager.h"
#include "mocks/MockVideoSinks.h"
#include "settings/SettingsSearchEntry.h"
#include "settings/SettingsSearchModel.h"
#include "settings/SettingsSearchViewport.h"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "storage/BrowserAvatarPicker.h"
#include "support/network_canary_fixture.h"
#include "ui/Keybinds.h"
#include "window/NativeResizePump.h"
#include "window/OverlaySettings.h"
#include "window/OverlayWindow.h"
#include "window/StreamWindow.h"

#include "api/messages/text.hpp"
#include "call/enums.hpp"
#include "media/enums.hpp"
#include "update/enums.hpp"

#include <QAbstractEventDispatcher>
#include <QByteArray>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QKeyEvent>
#include <QMetaEnum>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickPaintedItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSGRendererInterface>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QtQuickTest/quicktest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
#include <mach/mach.h>
#include <mach/thread_info.h>
#else
#include <ctime>
#endif

namespace {

    std::uint64_t currentThreadCpuTimeNs() {
#if defined(Q_OS_WIN)
        FILETIME creation{};
        FILETIME exit{};
        FILETIME kernel{};
        FILETIME user{};
        if (!GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user))
            return 0;
        const auto toUint64 = [](const FILETIME& ft) -> std::uint64_t {
            return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | static_cast<std::uint64_t>(ft.dwLowDateTime);
        };
        return (toUint64(kernel) + toUint64(user)) * 100ULL;
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
        thread_basic_info_data_t info{};
        mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
        const mach_port_t self = mach_thread_self();
        const kern_return_t rc = thread_info(self, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count);
        mach_port_deallocate(mach_task_self(), self);
        if (rc != KERN_SUCCESS)
            return 0;
        const auto us = static_cast<std::uint64_t>(info.user_time.seconds) * 1'000'000ULL +
                        static_cast<std::uint64_t>(info.user_time.microseconds) +
                        static_cast<std::uint64_t>(info.system_time.seconds) * 1'000'000ULL +
                        static_cast<std::uint64_t>(info.system_time.microseconds);
        return us * 1'000ULL;
#else
        struct timespec ts{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
            return 0;
        return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
#endif
    }

    QString eventTypeName(int eventType) {
        const QMetaEnum meta = QMetaEnum::fromType<QEvent::Type>();
        if (const char* key = meta.valueToKey(eventType))
            return QString::fromLatin1(key);
        return QStringLiteral("Event(%1)").arg(eventType);
    }

    class EventCpuWatcher final : public QObject {
    public:
        ~EventCpuWatcher() override { stop(); }

        void start() {
            stop();
            maxEventCpuNs_ = 0;
            totalEventCpuNs_ = 0;
            eventCount_ = 0;
            worstObjectName_.clear();
            worstEventType_.clear();
            inFlight_ = false;
            active_ = true;

            if (auto* app = QCoreApplication::instance())
                app->installEventFilter(this);
            if (auto* dispatcher = QAbstractEventDispatcher::instance()) {
                aboutToBlockConn_ =
                    connect(dispatcher, &QAbstractEventDispatcher::aboutToBlock, this, [this] { flushCurrent(); });
            }
        }

        QVariantMap stop() {
            if (active_) {
                flushCurrent();
                active_ = false;
                if (auto* app = QCoreApplication::instance())
                    app->removeEventFilter(this);
                QObject::disconnect(aboutToBlockConn_);
                aboutToBlockConn_ = {};
            }

            QVariantMap result;
            result.insert(QStringLiteral("maxEventCpuMs"), static_cast<double>(maxEventCpuNs_) / 1'000'000.0);
            result.insert(QStringLiteral("totalEventCpuMs"), static_cast<double>(totalEventCpuNs_) / 1'000'000.0);
            result.insert(QStringLiteral("eventCount"), eventCount_);
            result.insert(QStringLiteral("worstObjectName"), worstObjectName_);
            result.insert(QStringLiteral("worstEventType"), worstEventType_);
            return result;
        }

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override {
            if (!active_ || !event)
                return false;

            const std::uint64_t nowNs = currentThreadCpuTimeNs();
            if (inFlight_)
                recordFinished(nowNs);

            inFlight_ = true;
            currentStartCpuNs_ = nowNs;
            currentEventType_ = static_cast<int>(event->type());
            if (watched) {
                const QString name = watched->objectName();
                currentObjectName_ = name.isEmpty() ? QString::fromLatin1(watched->metaObject()->className()) : name;
            } else {
                currentObjectName_.clear();
            }
            return false;
        }

    private:
        void flushCurrent() {
            if (!inFlight_)
                return;
            recordFinished(currentThreadCpuTimeNs());
            inFlight_ = false;
        }

        void recordFinished(std::uint64_t endCpuNs) {
            const std::uint64_t deltaNs = endCpuNs >= currentStartCpuNs_ ? (endCpuNs - currentStartCpuNs_) : 0;
            ++eventCount_;
            totalEventCpuNs_ += deltaNs;
            if (deltaNs >= maxEventCpuNs_) {
                maxEventCpuNs_ = deltaNs;
                worstObjectName_ = currentObjectName_;
                worstEventType_ = eventTypeName(currentEventType_);
            }
        }

        bool active_ = false;
        bool inFlight_ = false;
        std::uint64_t currentStartCpuNs_ = 0;
        int currentEventType_ = 0;
        QString currentObjectName_;

        std::uint64_t maxEventCpuNs_ = 0;
        std::uint64_t totalEventCpuNs_ = 0;
        int eventCount_ = 0;
        QString worstObjectName_;
        QString worstEventType_;
        QMetaObject::Connection aboutToBlockConn_;
    };

    // Qt Quick's software renderer skips painting and frameSwapped() when no
    // item has a dirty region, stalling TestCase.waitForRendering() until its
    // 5s timeout or an unrelated timer. A 1x1 transparent painted item behind
    // the scene marks a dirty rect without changing any rendered pixel.
    class SoftwareRenderNudgeItem final : public QQuickPaintedItem {
    public:
        explicit SoftwareRenderNudgeItem(QQuickItem* parent)
            : QQuickPaintedItem(parent) {
            setWidth(1);
            setHeight(1);
            setZ(-1e9);
            setEnabled(false);
            setAcceptedMouseButtons(Qt::NoButton);
            setFillColor(Qt::transparent);
        }

        void paint(QPainter*) override {}
    };

    bool listShardFunctions(const char* executable, const QString& inputFile, QList<QByteArray>& out) {
        QProcess probe;
        probe.setProcessChannelMode(QProcess::MergedChannels);
        auto env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("DRISCORD_QML_SHARD_COUNT"));
        env.remove(QStringLiteral("DRISCORD_QML_SHARD_INDEX"));
        probe.setProcessEnvironment(env);
        probe.start(QString::fromLocal8Bit(executable),
                    {QStringLiteral("-input"), inputFile, QStringLiteral("-functions")});
        if (!probe.waitForFinished(30'000) || probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0)
            return false;
        const QRegularExpression pattern(QStringLiteral("^([A-Za-z0-9_]+::test_[A-Za-z0-9_]+)\\(\\)$"));
        const auto lines = QString::fromUtf8(probe.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const auto& rawLine : lines) {
            const auto match = pattern.match(rawLine.trimmed());
            if (match.hasMatch())
                out.append(match.captured(1).toUtf8());
        }
        return !out.isEmpty();
    }

} // namespace

class UiTestHarness final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* tray READ tray CONSTANT)
    Q_PROPERTY(QObject* sleepBlocker READ sleepBlocker CONSTANT)
    Q_PROPERTY(QObject* application READ application CONSTANT)
    Q_PROPERTY(QObject* notices READ notices CONSTANT)
    Q_PROPERTY(QObject* auth READ auth CONSTANT)
    Q_PROPERTY(QObject* audio READ audio CONSTANT)
    Q_PROPERTY(QObject* media READ media CONSTANT)
    Q_PROPERTY(QObject* videoSinks READ videoSinks CONSTANT)
    Q_PROPERTY(QObject* updateManager READ updateManager CONSTANT)
    Q_PROPERTY(QObject* logExporter READ logExporter CONSTANT)
    Q_PROPERTY(QObject* avatarTint READ avatarTint CONSTANT)
    Q_PROPERTY(QObject* keybinds READ keybinds CONSTANT)
    Q_PROPERTY(QObject* overlaySettings READ overlaySettings CONSTANT)
    Q_PROPERTY(QObject* languageSettings READ languageSettings CONSTANT)
    Q_PROPERTY(QObject* session READ session CONSTANT)
    Q_PROPERTY(QObject* profile READ profile CONSTANT)
    Q_PROPERTY(QObject* directory READ directory CONSTANT)

public:
    ~UiTestHarness() override {
        stopFrameCounter();
        eventCpuWatcher_.stop();
    }

    QObject* auth() { return &auth_; }
    QObject* audio() { return &audio_; }
    QObject* media() { return &media_; }
    QObject* videoSinks() { return &videoSinks_; }
    QObject* updateManager() { return &updateManager_; }
    QObject* logExporter() { return &logExporter_; }
    QObject* avatarTint() { return &avatarTint_; }
    QObject* keybinds() {
        // Built on first use, once the QApplication and the test settings exist.
        if (!keybinds_) {
            keybinds_ = std::make_unique<Keybinds>();
            keybinds_->setActive(true);
        }
        return keybinds_.get();
    }
    QObject* overlaySettings() {
        if (!overlaySettings_)
            overlaySettings_ = std::make_unique<OverlaySettings>();
        return overlaySettings_.get();
    }
    LanguageSettings* languageSettings() {
        if (!languageSettings_) {
            languageSettings_ = std::make_unique<LanguageSettings>();
            languageSettings_->setLanguage(QStringLiteral("en"));
        }
        return languageSettings_.get();
    }
    QObject* tray() { return &tray_; }
    QObject* sleepBlocker() { return &sleepBlocker_; }
    QObject* application() { return &application_; }
    QObject* notices() { return &notices_; }
    QObject* session() { return &session_; }
    std::shared_ptr<const ThumbnailStore> thumbnails() { return media_.captureTargets()->thumbnails(); }
    QObject* profile() { return session_.profile(); }
    QObject* directory() { return session_.directory(); }
    test_support::NetworkCanaryFixture* networkCanary() {
        // Built once QApplication exists so QTcpServer binds its socket notifier
        // to the active Qt event dispatcher.
        if (!networkCanary_)
            networkCanary_ = std::make_unique<test_support::NetworkCanaryFixture>();
        return networkCanary_.get();
    }

    Q_INVOKABLE QString formatMessageHtml(const QString& text) const {
        const QByteArray utf8 = text.toUtf8();
        const std::string html =
            driscord::messages::to_html(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())),
                                        {},
                                        {});
        return QString::fromUtf8(html.data(), static_cast<qsizetype>(html.size()));
    }

    Q_INVOKABLE void flushDeferredDeletes() {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }

    Q_INVOKABLE void reset() {
        stopFrameCounter();
        eventCpuWatcher_.stop();
        flushDeferredDeletes();
        languageSettings()->setLanguage(QStringLiteral("en"));
        application_.reset();
        notices_.reset();
        session_.reset();
        auth_.reset();
        audio_.reset();
        media_.reset();
        videoSinks_.reset();
        updateManager_.reset();
        logExporter_.reset();
        avatarTint_.reset();
        sleepBlocker_.reset();
        tray_.reset();
        static_cast<Keybinds*>(keybinds())->resetAll();
        auto* overlay = static_cast<OverlaySettings*>(overlaySettings());
        overlay->setEnabled(false);
        overlay->setOnlySpeaking(false);
        overlay->setEditing(false);
        overlay->setViewportSize({});
        overlay->resetPosition();
        overlay->setCorner(OverlaySettings::Corner::TopLeft);
        if (networkCanary_)
            networkCanary_->reset();
    }

    Q_INVOKABLE QUrl makeImage(int width, int height, const QColor& color) {
        QImage image(width, height, QImage::Format_RGB32);
        image.fill(color);
        const QString path = images_.filePath(QStringLiteral("image-%1.png").arg(++imageCount_));
        if (!image.save(path))
            return {};
        return QUrl::fromLocalFile(path);
    }

    Q_INVOKABLE QString captureDirectory() const { return qEnvironmentVariable("DRISCORD_QML_CAPTURE_DIR"); }

    Q_INVOKABLE QString uiCaptureDirectory() const {
        const QString dir = qEnvironmentVariable("DRISCORD_UI_CAPTURE_DIR");
        if (!dir.isEmpty())
            QDir().mkpath(dir);
        return dir;
    }

    Q_INVOKABLE bool writeUiCaptureFile(const QString& fileName, const QString& content, bool append = false) const {
        const QString dir = uiCaptureDirectory();
        if (dir.isEmpty() || fileName.isEmpty() || fileName.contains(QLatin1Char('/')) ||
            fileName.contains(QLatin1Char('\\')) || fileName.contains(QStringLiteral("..")))
            return false;
        QFile file(QDir(dir).filePath(fileName));
        const QIODevice::OpenMode mode =
            QIODevice::WriteOnly | QIODevice::Text | (append ? QIODevice::Append : QIODevice::Truncate);
        if (!file.open(mode))
            return false;
        const QByteArray bytes = content.toUtf8();
        return file.write(bytes) == bytes.size();
    }

    Q_INVOKABLE QString itemClassName(QObject* object) const {
        return object ? QString::fromLatin1(object->metaObject()->className()) : QString();
    }

    Q_INVOKABLE bool inheritsType(QObject* object, const QString& className) const {
        return object && object->inherits(className.toLatin1().constData());
    }

    Q_INVOKABLE QVariantMap auditSceneGraph(QObject* rootObject) const {
        int totalItems = 0;
        int visibleItems = 0;
        int activeLayerFbos = 0;
        int activeClipItems = 0;
        int activeCanvasItems = 0;
        int activeMultiEffects = 0;
        int runningTimers = 0;

        QObject* start = rootObject;
        if (auto* window = qobject_cast<QQuickWindow*>(rootObject))
            start = window->contentItem();

        QSet<const QObject*> visited;
        const auto visit = [&](auto&& self, QObject* obj, bool ancestorVisible) -> void {
            if (!obj || visited.contains(obj))
                return;
            visited.insert(obj);

            const char* rawClass = obj->metaObject()->className();
            const QByteArrayView className(rawClass ? rawClass : "");
            if (className.contains("Timer") && obj->property("running").toBool())
                ++runningTimers;

            bool effectiveVisible = ancestorVisible;
            if (auto* item = qobject_cast<QQuickItem*>(obj)) {
                ++totalItems;
                effectiveVisible = ancestorVisible && item->isVisible() && item->opacity() > 0.0;
                if (effectiveVisible) {
                    ++visibleItems;
                    if (item->clip())
                        ++activeClipItems;
                    if (item->isTextureProvider()) {
                        if (auto* layerObj = item->property("layer").value<QObject*>();
                            layerObj && layerObj->property("enabled").toBool()) {
                            ++activeLayerFbos;
                        }
                    }
                    if (item->inherits("QQuickCanvasItem") || className.contains("Canvas"))
                        ++activeCanvasItems;
                    if (className.contains("MultiEffect"))
                        ++activeMultiEffects;
                }
                for (QQuickItem* childItem : item->childItems()) self(self, childItem, effectiveVisible);
            }

            for (QObject* childObj : obj->children()) self(self, childObj, effectiveVisible);
        };

        if (start)
            visit(visit, start, true);

        QVariantMap result;
        result.insert(QStringLiteral("totalItems"), totalItems);
        result.insert(QStringLiteral("visibleItems"), visibleItems);
        result.insert(QStringLiteral("activeLayerFbos"), activeLayerFbos);
        result.insert(QStringLiteral("activeClipItems"), activeClipItems);
        result.insert(QStringLiteral("activeCanvasItems"), activeCanvasItems);
        result.insert(QStringLiteral("activeMultiEffects"), activeMultiEffects);
        result.insert(QStringLiteral("runningTimers"), runningTimers);
        return result;
    }

    Q_INVOKABLE void startFrameCounter(QQuickWindow* window) {
        stopFrameCounter();
        frameSwapCount_.store(0, std::memory_order_relaxed);
        syncCount_.store(0, std::memory_order_relaxed);
        if (!window)
            return;
        frameSwapConn_ = connect(
            window,
            &QQuickWindow::frameSwapped,
            this,
            [this] { frameSwapCount_.fetch_add(1, std::memory_order_relaxed); },
            Qt::DirectConnection);
        syncConn_ = connect(
            window,
            &QQuickWindow::beforeSynchronizing,
            this,
            [this] { syncCount_.fetch_add(1, std::memory_order_relaxed); },
            Qt::DirectConnection);
    }

    Q_INVOKABLE int frameSwapCount() const { return frameSwapCount_.load(std::memory_order_relaxed); }

    Q_INVOKABLE int syncCount() const { return syncCount_.load(std::memory_order_relaxed); }

    Q_INVOKABLE void startEventCpuWatch() { eventCpuWatcher_.start(); }

    Q_INVOKABLE QVariantMap stopEventCpuWatch() { return eventCpuWatcher_.stop(); }

    Q_INVOKABLE bool waitForRendering(QQuickItem* item, int timeout = 5000) {
        if (!item)
            return false;
        QPointer<QQuickItem> guardedItem(item);
        QPointer<QQuickWindow> window(item->window());
        if (!window)
            return false;

        // Flush deferred destroys (e.g. dialog.destroy()) and pending QML
        // layout events before rendering, matching QQuickTest's event loop turn.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
        if (!guardedItem || !window || guardedItem->window() != window)
            return false;

        const bool software = QQuickWindow::graphicsApi() == QSGRendererInterface::Software ||
                              (window->rendererInterface() &&
                               window->rendererInterface()->graphicsApi() == QSGRendererInterface::Software);
        if (software && window->contentItem()) {
            auto& nudge = softwareNudges_[window];
            if (!nudge) {
                nudge = new SoftwareRenderNudgeItem(window->contentItem());
                QQuickWindow* rawWindow = window.data();
                connect(rawWindow, &QObject::destroyed, this, [this, rawWindow] { softwareNudges_.remove(rawWindow); });
            }
            nudge->update();
        }

        QSignalSpy spy(window, &QQuickWindow::frameSwapped);
        window->update();
        return spy.wait(timeout);
    }

    Q_INVOKABLE void pasteFromNativeMenu() {
        // Android's edit popup sends shortcuts directly to the focus object.
        const QKeyCombination keys = QKeySequence(QKeySequence::Paste)[0];
        QKeyEvent press(QEvent::KeyPress, keys.key(), keys.keyboardModifiers());
        QKeyEvent release(QEvent::KeyRelease, keys.key(), keys.keyboardModifiers());
        QGuiApplication::sendEvent(QGuiApplication::focusObject(), &press);
        QGuiApplication::sendEvent(QGuiApplication::focusObject(), &release);
    }

    Q_INVOKABLE bool hasPlatformWindow(QQuickWindow* window) const { return window && window->handle() != nullptr; }

    Q_INVOKABLE void pressEscape(QQuickWindow* window) {
        window->requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), window);
        QTest::keyClick(window, Qt::Key_Escape);
    }
    Q_INVOKABLE void pressTab(QQuickWindow* window) {
        window->requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), window);
        QTest::keyClick(window, Qt::Key_Tab);
    }

    Q_INVOKABLE bool beginActivityAuthorization(const QVariantMap& descriptor) {
        return session_.activities()->currentSession()->authorization()->begin(QJsonObject::fromVariantMap(descriptor));
    }

    Q_INVOKABLE int activityBridgeCalls() { return session_.activities()->currentSession()->bridge()->calls(); }
    Q_INVOKABLE QString lastActivityRequest() {
        return session_.activities()->currentSession()->bridge()->lastMessage();
    }
    Q_INVOKABLE void publishActivityEvent(const QString& event) {
        session_.activities()->currentSession()->bridge()->message(event);
    }
    Q_INVOKABLE void watchActivityBrowser(QObject* browser, QObject* profile) {
        watchedBrowser_ = browser;
        watchedProfile_ = profile;
    }
    Q_INVOKABLE bool activityBrowserAlive() const { return !watchedBrowser_.isNull(); }
    Q_INVOKABLE bool activityProfileAlive() const { return !watchedProfile_.isNull(); }
    Q_INVOKABLE void watchActivityWindow(QObject* window) { watchedActivityWindow_ = window; }
    Q_INVOKABLE bool activityWindowAlive() const { return !watchedActivityWindow_.isNull(); }

private:
    void stopFrameCounter() {
        QObject::disconnect(frameSwapConn_);
        QObject::disconnect(syncConn_);
        frameSwapConn_ = {};
        syncConn_ = {};
    }

    QTemporaryDir images_;
    int imageCount_ = 0;
    std::atomic<int> frameSwapCount_{0};
    std::atomic<int> syncCount_{0};
    QMetaObject::Connection frameSwapConn_;
    QMetaObject::Connection syncConn_;
    EventCpuWatcher eventCpuWatcher_;
    MockAuthManager auth_;
    MockAudio audio_;
    MockMedia media_;
    MockVideoSinks videoSinks_;
    MockUpdateManager updateManager_;
    MockLogExporter logExporter_;
    MockAvatarTint avatarTint_;
    std::unique_ptr<Keybinds> keybinds_;
    std::unique_ptr<OverlaySettings> overlaySettings_;
    std::unique_ptr<LanguageSettings> languageSettings_;
    MockTray tray_;
    MockSleepBlocker sleepBlocker_;
    MockSession session_;
    MockApplication application_{&session_};
    MockNotices notices_;
    std::unique_ptr<test_support::NetworkCanaryFixture> networkCanary_;
    QPointer<QObject> watchedBrowser_;
    QPointer<QObject> watchedProfile_;
    QPointer<QObject> watchedActivityWindow_;
    QHash<QQuickWindow*, QPointer<SoftwareRenderNudgeItem>> softwareNudges_;
};

class QuickTestSetup final : public QObject {
    Q_OBJECT

public slots:
    void applicationAvailable() {
        QStandardPaths::setTestModeEnabled(true);
        if (!settings_.isValid())
            qFatal("Could not create temporary QML test settings");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_.path());
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-test"));
        QCoreApplication::setApplicationName(QStringLiteral("qml-components-test"));
        qmlRegisterUncreatableMetaObject(VoiceMode::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "VoiceMode",
                                         QStringLiteral("VoiceMode is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlTileKind::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "TileKind",
                                         QStringLiteral("TileKind is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlMicrophoneTest::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "MicrophoneTest",
                                         QStringLiteral("MicrophoneTest is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlVideoBitrateMode::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "VideoBitrateMode",
                                         QStringLiteral("VideoBitrateMode is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlScreenEncoder::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "ScreenEncoder",
                                         QStringLiteral("ScreenEncoder is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlCameraState::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "CameraState",
                                         QStringLiteral("CameraState is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlBenchPhase::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "BenchPhase",
                                         QStringLiteral("BenchPhase is an enum namespace"));
        qmlRegisterUncreatableMetaObject(QmlUpdateState::staticMetaObject,
                                         "driscord",
                                         1,
                                         0,
                                         "UpdateState",
                                         QStringLiteral("UpdateState is an enum namespace"));
        qmlRegisterUncreatableType<SpacesScene>("driscord", 1, 0, "SpaceScene", "Owned by a session");
        qmlRegisterUncreatableType<SpaceEditSession>("driscord", 1, 0, "SpaceEditSession", "Owned by a SpaceScene");
        qmlRegisterUncreatableType<SpaceCanvas>("driscord", 1, 0, "SpaceCanvas", "Owned by a SpaceScene");
        qmlRegisterUncreatableType<SpaceAvatars>("driscord", 1, 0, "SpaceAvatars", "Owned by a SpaceScene");
        qmlRegisterUncreatableType<MockSession>("driscord",
                                                1,
                                                0,
                                                "Session",
                                                QStringLiteral("A session comes with a login"));
        qmlRegisterUncreatableType<MockProfile>("driscord",
                                                1,
                                                0,
                                                "Profile",
                                                QStringLiteral("A profile belongs to a session"));
        qmlRegisterUncreatableType<MockDirectory>("driscord",
                                                  1,
                                                  0,
                                                  "Directory",
                                                  QStringLiteral("A directory belongs to a session"));
        qmlRegisterType<ChatFeedModel>("driscord", 1, 0, "ChatFeedModel");
        qmlRegisterType<BrowserAvatarPicker>("driscord", 1, 0, "BrowserAvatarPicker");
        qmlRegisterType<SettingsSearchEntry>("driscord", 1, 0, "SettingsSearchEntry");
        qmlRegisterType<SettingsSearchSection>("driscord", 1, 0, "SettingsSearchSection");
        qmlRegisterType<SettingsSearchModel>("driscord", 1, 0, "SettingsSearchModel");
        qmlRegisterUncreatableType<VoiceChannels>("driscord",
                                                  1,
                                                  0,
                                                  "VoiceChannels",
                                                  QStringLiteral("Voice channels belong to a session"));
        qmlRegisterUncreatableType<MockActivities>("driscord",
                                                   1,
                                                   0,
                                                   "Activities",
                                                   QStringLiteral("Activities belong to a session"));
        qmlRegisterUncreatableType<MockActivitySession>(
            "driscord",
            1,
            0,
            "ActivitySession",
            QStringLiteral("An activity session belongs to its coordinator"));
        qmlRegisterType<MockCefActivityBrowser>("driscord", 1, 0, "CefActivityBrowser");
        qmlRegisterUncreatableType<MockActivityBridge>("driscord",
                                                       1,
                                                       0,
                                                       "ActivityBridge",
                                                       QStringLiteral("The host owns its bridge"));
        qmlRegisterUncreatableType<MockCall>("driscord", 1, 0, "Call", QStringLiteral("A call belongs to a session"));
        qmlRegisterUncreatableType<MockMessages>("driscord",
                                                 1,
                                                 0,
                                                 "Messages",
                                                 QStringLiteral("Messages come with a session"));
        qmlRegisterUncreatableType<Emoji>("driscord", 1, 0, "Emoji", QStringLiteral("Emoji come with the messages"));
        qmlRegisterUncreatableType<GifSearch>("driscord",
                                              1,
                                              0,
                                              "GifSearch",
                                              QStringLiteral("GIF search comes with the messages"));
        qmlRegisterUncreatableType<Participants>("driscord",
                                                 1,
                                                 0,
                                                 "Participants",
                                                 QStringLiteral("Participants belong to a call"));
        qmlRegisterUncreatableType<Tiles>("driscord", 1, 0, "Tiles", QStringLiteral("Tiles belong to a call"));
        qmlRegisterType<TileControls>("driscord", 1, 0, "TileControls");
        qmlRegisterType<BroadcastTiles>("driscord", 1, 0, "BroadcastTiles");
        qmlRegisterType<VisibleTiles>("driscord", 1, 0, "VisibleTiles");
        qmlRegisterType<TileTint>("driscord", 1, 0, "TileTint");
        qmlRegisterType<StreamStats>("driscord", 1, 0, "StreamStats");
        qmlRegisterType<StreamWindow>("driscord", 1, 0, "StreamWindow");
        qmlRegisterType<NativeResizePump>("driscord", 1, 0, "NativeResizePump");
        qmlRegisterType<OverlayWindow>("driscord", 1, 0, "OverlayWindow");
        qmlRegisterUncreatableType<ActivityAuthorization>("driscord",
                                                          1,
                                                          0,
                                                          "ActivityAuthorization",
                                                          "Activities own authorization");
        qmlRegisterType<OverlayParticipants>("driscord", 1, 0, "OverlayParticipants");
        qmlRegisterType<AttachmentMediaPlayer>("driscord", 1, 0, "AttachmentMediaPlayer");
        qmlRegisterType<FusedVideoOutput>("driscord", 1, 0, "FusedVideoOutput");
        qmlRegisterUncreatableType<CaptureTargets>("driscord",
                                                   1,
                                                   0,
                                                   "CaptureTargets",
                                                   QStringLiteral("Capture targets belong to App.Media"));
        qmlRegisterUncreatableType<MockAppearanceSettings>("driscord", 1, 0, "AppearanceSettings", "test application");
        qmlRegisterUncreatableType<MockProxyVersions>("driscord", 1, 0, "ProxyVersions", "test application");
        qmlRegisterUncreatableType<MockCallProxyCheck>("driscord", 1, 0, "CallProxyCheck", "test application");
        qmlRegisterUncreatableType<MockApplication>("driscord",
                                                    1,
                                                    0,
                                                    "Application",
                                                    QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockNotices>("driscord", 1, 0, "Notices", QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockAuthManager>("driscord",
                                                    1,
                                                    0,
                                                    "AuthManager",
                                                    QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockAudio>("driscord", 1, 0, "Audio", QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockSoundboard>("driscord",
                                                   1,
                                                   0,
                                                   "Soundboard",
                                                   QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockMedia>("driscord", 1, 0, "Media", QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockVideoSinks>("driscord",
                                                   1,
                                                   0,
                                                   "VideoSinks",
                                                   QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockUpdateManager>("driscord",
                                                      1,
                                                      0,
                                                      "UpdateManager",
                                                      QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockLogExporter>("driscord",
                                                    1,
                                                    0,
                                                    "LogExporter",
                                                    QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockAvatarTint>("driscord",
                                                   1,
                                                   0,
                                                   "AvatarTint",
                                                   QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockTray>("driscord", 1, 0, "Tray", QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<MockSleepBlocker>("driscord",
                                                     1,
                                                     0,
                                                     "SleepBlocker",
                                                     QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<Keybinds>("driscord", 1, 0, "Keybinds", QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<OverlaySettings>("driscord",
                                                    1,
                                                    0,
                                                    "OverlaySettings",
                                                    QStringLiteral("Owned by test harness"));
        qmlRegisterUncreatableType<LanguageSettings>("driscord", 1, 0, "LanguageSettings", "Owned by test harness");
        qmlRegisterType<SettingsSearchViewport>("driscord", 1, 0, "SettingsSearchViewport");
        registerQmlSources();
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        connect(harness_.languageSettings(),
                &LanguageSettings::languageChanged,
                static_cast<MockDirectory*>(harness_.directory()),
                &MockDirectory::rolesChanged);
        connect(harness_.languageSettings(), &LanguageSettings::languageChanged, engine, &QQmlEngine::retranslate);
        engine->rootContext()->setContextProperty(QStringLiteral("uiTestHarness"), &harness_);
        harness_.networkCanary()->setNetworkAccessManager(engine->networkAccessManager());
        engine->rootContext()->setContextProperty(QStringLiteral("NetworkCanary"), harness_.networkCanary());
        space_view::installImageProvider(*engine);
        engine->addImageProvider(QLatin1StringView(CaptureTargets::kThumbnailProvider),
                                 new ThumbnailProvider(harness_.thumbnails()));
    }

private:
    static void registerQmlSources() {
        static std::deque<QByteArray> names;
        const QString sourceDir =
            qEnvironmentVariable("DRISCORD_QML_SOURCE_DIR", QStringLiteral(DRISCORD_QML_SOURCE_DIR));
        QDirIterator files(sourceDir, {QStringLiteral("*.qml")}, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QFileInfo file(files.next());
            const auto relative = QDir(sourceDir).relativeFilePath(file.absoluteFilePath());
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
            if (relative == QLatin1StringView("activities/ActivityHost.qml"))
                continue;
#else
            if (relative == QLatin1StringView("mobile/ActivityHost.qml"))
                continue;
#endif
            const QUrl url = QUrl::fromLocalFile(file.absoluteFilePath());
            const char* name = names.emplace_back(file.completeBaseName().toUtf8()).constData();
            if (qstrcmp(name, "Theme") == 0 || qstrcmp(name, "Platform") == 0 || qstrcmp(name, "Keyboard") == 0)
                qmlRegisterSingletonType(url, "driscord", 1, 0, name);
            else
                qmlRegisterType(url, "driscord", 1, 0, name);
        }
    }

    QTemporaryDir settings_;
    UiTestHarness harness_;
};

int main(int argc, char* argv[]) {
    QTEST_SET_MAIN_SOURCE_PATH
    // Qt Quick merges touch moves until the next frame. A gesture test would
    // then see as many of its steps as the frames happened to allow.
    qputenv("QML_NO_TOUCH_COMPRESSION", "1");
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    bool listingFunctions = false;
    QString inputFile;
    for (int i = 1; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "-functions")
            listingFunctions = true;
        else if (arg == "-input" && i + 1 < argc)
            inputFile = QString::fromLocal8Bit(argv[++i]);
    }

    std::vector<QByteArray> shardArgsStorage;
    std::vector<char*> effectiveArgv(argv, argv + argc);
    const int shardCount = qEnvironmentVariableIntValue("DRISCORD_QML_SHARD_COUNT");
    if (!listingFunctions && shardCount > 1 && !inputFile.isEmpty()) {
        bool ok = false;
        const int shardIndex = qEnvironmentVariable("DRISCORD_QML_SHARD_INDEX").toInt(&ok);
        if (!ok || shardIndex < 0 || shardIndex >= shardCount) {
            std::fprintf(stderr, "Invalid DRISCORD_QML_SHARD_INDEX for DRISCORD_QML_SHARD_COUNT=%d\n", shardCount);
            return 1;
        }
        QList<QByteArray> functions;
        if (!listShardFunctions(argv[0], inputFile, functions)) {
            std::fprintf(stderr, "Failed to enumerate QML test functions for %s\n", qPrintable(inputFile));
            return 1;
        }
        for (qsizetype i = 0; i < functions.size(); ++i) {
            if (i % shardCount == shardIndex)
                shardArgsStorage.push_back(functions.at(i));
        }
        if (shardArgsStorage.empty()) {
            std::fprintf(stderr,
                         "QML shard %d/%d selected 0 tests for %s\n",
                         shardIndex,
                         shardCount,
                         qPrintable(inputFile));
            return 1;
        }
        for (auto& fn : shardArgsStorage) effectiveArgv.push_back(fn.data());
    }

    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QuickTestSetup setup;
    int effectiveArgc = static_cast<int>(effectiveArgv.size());
    return quick_test_main_with_setup(effectiveArgc,
                                      effectiveArgv.data(),
                                      "qml_components",
                                      QUICK_TEST_SOURCE_DIR,
                                      &setup);
}

#include "tst_qml_components.moc"
