#include "window/DesktopNotifications.h"
#include "window/SystemTray.h"
#include "window/TrayStyle.h"

#include <QImage>
#include <QList>
#include <QMetaType>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <memory>
#include <optional>
#include <utility>

namespace {

    struct PendingCall {
        quint64 token = 0;
        DesktopNotification notification;
        DesktopNotificationsBackend::NotifyCallback callback;
    };

    class FakeDesktopNotificationsBackend final : public DesktopNotificationsBackend {
    public:
        void notify(quint64 token, const DesktopNotification& notification, NotifyCallback callback) override {
            sent.append(notification);
            if (immediateReply) {
                const auto reply = *immediateReply;
                if (callback)
                    callback(reply);
                return;
            }
            pending.append(PendingCall{token, notification, std::move(callback)});
        }

        bool cancelPending(quint64 token) override {
            cancelledTokens.append(token);
            return false;
        }

        void close(quint32 id) override { closedIds.append(id); }

        void resolveNext(std::optional<quint32> id) {
            QVERIFY(!pending.isEmpty());
            auto call = pending.takeFirst();
            if (call.callback)
                call.callback(id);
        }

        void triggerActivationToken(quint32 id, const QString& token) { emitActivationTokenReceived(id, token); }
        void triggerActionInvoked(quint32 id, const QString& actionKey) { emitActionInvoked(id, actionKey); }
        void triggerClosed(quint32 id, quint32 reason = 2) { emitClosed(id, reason); }
        void triggerServiceReset() { emitServiceReset(); }

        QList<DesktopNotification> sent;
        QList<PendingCall> pending;
        QList<quint64> cancelledTokens;
        QList<quint32> closedIds;
        std::optional<std::optional<quint32>> immediateReply;
    };

} // namespace

class TestSystemTray : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_configDir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_configDir->isValid());
        qputenv("XDG_CONFIG_HOME", m_configDir->path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-test-system-tray"));
        QCoreApplication::setApplicationName(QStringLiteral("driscord-test-system-tray"));
        QSettings().clear();
        QSettings().sync();
        qunsetenv("XDG_ACTIVATION_TOKEN");
    }

    void cleanup() {
        qunsetenv("XDG_ACTIVATION_TOKEN");
        m_configDir.reset();
    }

    void freedesktopPayloadHelpersEscapeMarkupAndEncodeHints() {
        QCOMPARE(desktop_notifications::formatBody(QStringLiteral("<b>Bob</b> & \"hi\""), true),
                 QStringLiteral("&lt;b&gt;Bob&lt;/b&gt; &amp; &quot;hi&quot;"));
        QCOMPARE(desktop_notifications::formatBody(QStringLiteral("<b>Bob</b> & \"hi\""), false),
                 QStringLiteral("<b>Bob</b> & \"hi\""));

        QCOMPARE(desktop_notifications::normalizedDesktopEntry(QStringLiteral("driscord.desktop")),
                 QStringLiteral("driscord"));
        QCOMPARE(desktop_notifications::normalizedDesktopEntry(QStringLiteral("  ")), QStringLiteral("driscord"));

        DesktopNotification message;
        message.category = QStringLiteral("im.received");
        message.actionLabel = QStringLiteral("Open");
        message.urgency = DesktopNotification::Urgency::Normal;
        message.transient = false;
        message.suppressSound = true;

        QCOMPARE(desktop_notifications::buildActions(message, true),
                 (QStringList{QStringLiteral("default"), QStringLiteral("Open")}));
        QCOMPARE(desktop_notifications::buildActions(message, false), QStringList{});

        const auto messageHints = desktop_notifications::buildHints(message, QStringLiteral("driscord.desktop"));
        QCOMPARE(messageHints.value(QStringLiteral("desktop-entry")).toString(), QStringLiteral("driscord"));
        QCOMPARE(messageHints.value(QStringLiteral("suppress-sound")).toBool(), true);
        QCOMPARE(messageHints.value(QStringLiteral("category")).toString(), QStringLiteral("im.received"));
        QCOMPARE(messageHints.value(QStringLiteral("urgency")).metaType().id(), QMetaType::UChar);
        QCOMPARE(messageHints.value(QStringLiteral("urgency")).value<quint8>(), quint8{1});
        QVERIFY(!messageHints.contains(QStringLiteral("transient")));

        DesktopNotification call;
        call.category = QStringLiteral("call.incoming");
        call.urgency = DesktopNotification::Urgency::Critical;
        call.transient = true;
        const auto callHints = desktop_notifications::buildHints(call, QStringLiteral("driscord"));
        QCOMPARE(callHints.value(QStringLiteral("urgency")).metaType().id(), QMetaType::UChar);
        QCOMPARE(callHints.value(QStringLiteral("urgency")).value<quint8>(), quint8{2});
        QCOMPARE(callHints.value(QStringLiteral("transient")).toBool(), true);
    }

    void waylandRoutesAllFiveEventTypesToDesktopBackend() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);
        QVERIFY(tray.prefersInlineNotifications());

        QSignalSpy directs(&tray, &SystemTray::directShown);
        QSignalSpy groups(&tray, &SystemTray::groupShown);
        QSignalSpy channels(&tray, &SystemTray::channelShown);
        QSignalSpy pokes(&tray, &SystemTray::pokeShown);
        QSignalSpy calls(&tray, &SystemTray::callShown);

        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Hello <world>"), QStringLiteral("https://a/1"));
        tray.showGroup(9, QStringLiteral("Friends"), QStringLiteral("Bob: hi"), {});
        tray.showChannel(3, 12, QStringLiteral("#general"), QStringLiteral("Announcement"));
        tray.showPoke(7, QStringLiteral("Bob"), QString(), {});
        tray.showCall(41, QStringLiteral("Riley"), 15000);

        QCOMPARE(backend->sent.size(), 5);
        QCOMPARE(backend->pending.size(), 5);

        QCOMPARE(backend->sent[0].summary, QStringLiteral("Bob"));
        QCOMPARE(backend->sent[0].body, QStringLiteral("Hello <world>"));
        QCOMPARE(backend->sent[0].category, QStringLiteral("im.received"));
        QCOMPARE(backend->sent[0].urgency, DesktopNotification::Urgency::Normal);
        QCOMPARE(backend->sent[0].transient, false);
        QCOMPARE(backend->sent[0].suppressSound, true);
        QCOMPARE(backend->sent[0].timeoutMs, -1);

        QCOMPARE(backend->sent[1].summary, QStringLiteral("Friends"));
        QCOMPARE(backend->sent[2].summary, QStringLiteral("#general"));
        QCOMPARE(backend->sent[3].summary, QStringLiteral("Bob poked you"));
        QCOMPARE(backend->sent[3].body, QStringLiteral("Poke!"));

        QCOMPARE(backend->sent[4].summary, QStringLiteral("Riley"));
        QCOMPARE(backend->sent[4].body, QStringLiteral("Incoming call"));
        QCOMPARE(backend->sent[4].category, QStringLiteral("call.incoming"));
        QCOMPARE(backend->sent[4].urgency, DesktopNotification::Urgency::Critical);
        QCOMPARE(backend->sent[4].transient, true);
        QCOMPARE(backend->sent[4].timeoutMs, 15000);

        for (quint32 id = 101; id <= 105; ++id) backend->resolveNext(id);

        QCOMPARE(directs.count(), 0);
        QCOMPARE(groups.count(), 0);
        QCOMPARE(channels.count(), 0);
        QCOMPARE(pokes.count(), 0);
        QCOMPARE(calls.count(), 0);
    }

    void actionInvokedAppliesActivationTokenAndNavigatesToTarget() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QString observedTokenDuringShow;
        QSignalSpy shown(&tray, &SystemTray::showRequested);
        QSignalSpy directs(&tray, &SystemTray::directRequested);
        QSignalSpy groups(&tray, &SystemTray::groupRequested);
        QSignalSpy channels(&tray, &SystemTray::channelRequested);
        connect(&tray, &SystemTray::showRequested, this, [&observedTokenDuringShow] {
            observedTokenDuringShow = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
        });

        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Hello"), {});
        tray.showGroup(9, QStringLiteral("Friends"), QStringLiteral("Hi"), {});
        tray.showChannel(3, 12, QStringLiteral("#general"), QStringLiteral("News"));
        tray.showPoke(11, QStringLiteral("Cara"), QStringLiteral("Wake up"), {});
        tray.showCall(41, QStringLiteral("Riley"), 10000);
        for (quint32 id = 1; id <= 5; ++id) backend->resolveNext(id);

        // Non-default action keys must be ignored.
        backend->triggerActionInvoked(1, QStringLiteral("dismiss"));
        QCOMPARE(shown.count(), 0);
        QCOMPARE(directs.count(), 0);

        backend->triggerActivationToken(1, QStringLiteral("wayland-token-direct"));
        backend->triggerActionInvoked(1, QStringLiteral("default"));
        QCOMPARE(observedTokenDuringShow, QStringLiteral("wayland-token-direct"));
        QVERIFY(qEnvironmentVariableIsEmpty("XDG_ACTIVATION_TOKEN"));
        QCOMPARE(shown.count(), 1);
        QCOMPARE(directs.count(), 1);
        QCOMPARE(directs.first().first().toInt(), 7);

        // Second click on a resident notification without a new token does not reuse the consumed token.
        observedTokenDuringShow = QStringLiteral("stale");
        backend->triggerActionInvoked(1, QStringLiteral("default"));
        QVERIFY(observedTokenDuringShow.isEmpty());
        QCOMPARE(directs.count(), 2);

        backend->triggerActivationToken(2, QStringLiteral("wayland-token-group"));
        backend->triggerActionInvoked(2, QStringLiteral("default"));
        QCOMPARE(observedTokenDuringShow, QStringLiteral("wayland-token-group"));
        QCOMPARE(groups.count(), 1);
        QCOMPARE(groups.first().first().toInt(), 9);

        backend->triggerActionInvoked(3, QStringLiteral("default"));
        QCOMPARE(channels.count(), 1);
        QCOMPARE(channels.first().at(0).toInt(), 3);
        QCOMPARE(channels.first().at(1).toInt(), 12);

        backend->triggerActionInvoked(4, QStringLiteral("default"));
        QCOMPARE(directs.count(), 3);
        QCOMPARE(directs.last().first().toInt(), 11);

        backend->triggerActionInvoked(5, QStringLiteral("default"));
        QCOMPARE(shown.count(), 6);

        // Once closed by the daemon, later ActionInvoked for that id is ignored.
        backend->triggerClosed(1);
        backend->triggerActionInvoked(1, QStringLiteral("default"));
        QCOMPARE(directs.count(), 3);
    }

    void actionInvokedRestoresPreExistingActivationToken() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        qputenv("XDG_ACTIVATION_TOKEN", "pre-existing-token");
        QString observedToken;
        connect(&tray, &SystemTray::showRequested, this, [&observedToken] {
            observedToken = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
        });

        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Hello"), {});
        backend->resolveNext(1);
        backend->triggerActivationToken(1, QStringLiteral("notification-token"));
        backend->triggerActionInvoked(1, QStringLiteral("default"));

        QCOMPARE(observedToken, QStringLiteral("notification-token"));
        QCOMPARE(qEnvironmentVariable("XDG_ACTIVATION_TOKEN"), QStringLiteral("pre-existing-token"));
    }

    void overlappingCallReplacementsDoNotCloseSharedId() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        tray.showCall(41, QStringLiteral("Riley"), 8000);
        backend->resolveNext(42);

        // Two overlapping updates reusing active notification ID 42.
        tray.showCall(41, QStringLiteral("Riley v2"), 8500);
        tray.showCall(41, QStringLiteral("Riley v3"), 9000);
        QCOMPARE(backend->sent[1].replacesId, quint32{42});
        QCOMPARE(backend->sent[2].replacesId, quint32{42});

        // Superseded v2 returns shared ID 42: must NOT close ID 42.
        backend->resolveNext(42);
        QVERIFY(backend->closedIds.isEmpty());

        // Latest v3 returns ID 42 and stays closable on stopCall.
        backend->resolveNext(42);
        QVERIFY(backend->closedIds.isEmpty());
        tray.stopCall(41);
        QCOMPARE(backend->closedIds, QList<quint32>{42});
    }

    void serviceResetInvalidatesStaleIdsAndPendingReplies() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QSignalSpy directs(&tray, &SystemTray::directRequested);
        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Before restart"), {});
        backend->resolveNext(42);
        tray.showDirect(8, QStringLiteral("Carol"), QStringLiteral("In flight across restart"), {});

        // Daemon restarts: ID space resets without sending CloseNotification to the new owner.
        backend->triggerServiceReset();
        QVERIFY(backend->closedIds.isEmpty());

        // Stale ID 42 on the new daemon must not open old conversation or be closed by DND.
        backend->triggerActionInvoked(42, QStringLiteral("default"));
        QCOMPARE(directs.count(), 0);

        // Stale reply from old generation must neither track ID 43 nor close it on the new daemon.
        backend->resolveNext(43);
        backend->triggerActionInvoked(43, QStringLiteral("default"));
        QCOMPARE(directs.count(), 0);

        tray.setDoNotDisturb(true);
        QVERIFY(backend->closedIds.isEmpty());
    }

    void clearNotificationsClosesActiveCancelsPendingAndEmitsSignal() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QSignalSpy cleared(&tray, &SystemTray::notificationsCleared);
        QSignalSpy directs(&tray, &SystemTray::directRequested);
        QSignalSpy directShown(&tray, &SystemTray::directShown);

        tray.showDirect(7, QStringLiteral("Account A"), QStringLiteral("Active"), {});
        backend->resolveNext(10);
        tray.showDirect(8, QStringLiteral("Account A"), QStringLiteral("Pending success"), {});
        tray.showDirect(9, QStringLiteral("Account A"), QStringLiteral("Pending error"), {});

        tray.clearNotifications();
        QCOMPARE(cleared.count(), 1);
        QCOMPARE(backend->closedIds, QList<quint32>{10});
        QCOMPARE(backend->cancelledTokens.size(), 2);

        // Old notification click is ignored; late replies close or drop without fallback.
        backend->triggerActionInvoked(10, QStringLiteral("default"));
        QCOMPARE(directs.count(), 0);
        backend->resolveNext(11);
        backend->resolveNext(std::nullopt);
        QCOMPARE(backend->closedIds, (QList<quint32>{10, 11}));
        QCOMPARE(directShown.count(), 0);
    }

    void activeCallNotificationSurvivesMessageBurstEviction() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        tray.showCall(41, QStringLiteral("Riley"), 30000);
        backend->resolveNext(1);

        // Flood more than 64 messages while call 41 is active.
        for (int i = 0; i < 80; ++i) {
            tray.showDirect(100 + i, QStringLiteral("User"), QStringLiteral("Burst"), {});
            backend->resolveNext(static_cast<quint32>(10 + i));
        }
        // Evicted oldest messages (17 of 80) were closed cleanly; call 41 was NOT evicted.
        QCOMPARE(backend->closedIds.size(), 17);
        QVERIFY(!backend->closedIds.contains(1));

        // Call 41 must still be tracked and closable via stopCall.
        tray.stopCall(41);
        QVERIFY(backend->closedIds.contains(1));

        // Clearing notifications closes all remaining 63 active messages.
        tray.clearNotifications();
        QCOMPARE(backend->closedIds.size(), 81);
    }

    void stopCallClosesActiveAndInFlightCallNotifications() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QSignalSpy callShown(&tray, &SystemTray::callShown);
        QSignalSpy callStopped(&tray, &SystemTray::callStopped);

        // Active call replaced then stopped.
        tray.showCall(41, QStringLiteral("Riley"), 8000);
        backend->resolveNext(50);

        tray.showCall(41, QStringLiteral("Riley updated"), 9000);
        QCOMPARE(backend->sent.last().replacesId, quint32{50});
        backend->resolveNext(50);

        // Second independent call stays open when 41 stops.
        tray.showCall(42, QStringLiteral("Jordan"), 8000);
        backend->resolveNext(51);

        tray.stopCall(41);
        QCOMPARE(backend->closedIds, QList<quint32>{50});
        QCOMPARE(callStopped.count(), 1);
        QCOMPARE(callStopped.first().first().toInt(), 41);

        // In-flight call stopped before D-Bus reply: late success closes immediately.
        tray.showCall(43, QStringLiteral("Alex"), 8000);
        tray.stopCall(43);
        backend->resolveNext(52);
        QCOMPARE(backend->closedIds, (QList<quint32>{50, 52}));
        QCOMPARE(callShown.count(), 0);

        // In-flight call stopped before D-Bus error: must NOT emit fallback card.
        tray.showCall(44, QStringLiteral("Sam"), 8000);
        tray.stopCall(44);
        backend->resolveNext(std::nullopt);
        QCOMPARE(callShown.count(), 0);

        // Stop remaining call 42.
        tray.stopCall(42);
        QCOMPARE(backend->closedIds, (QList<quint32>{50, 52, 51}));
    }

    void duplicateInFlightCallCancelsOlderNotification() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        tray.showCall(41, QStringLiteral("Riley"), 8000);
        tray.showCall(41, QStringLiteral("Riley updated"), 9000);
        QCOMPARE(backend->pending.size(), 2);

        // Older reply arrives first: cancelled, so immediately closed.
        backend->resolveNext(60);
        QCOMPARE(backend->closedIds, QList<quint32>{60});

        // Newer reply becomes active, then stopCall closes it.
        backend->resolveNext(61);
        QCOMPARE(backend->closedIds, QList<quint32>{60});
        tray.stopCall(41);
        QCOMPARE(backend->closedIds, (QList<quint32>{60, 61}));
    }

    void doNotDisturbClosesActiveAndCancelsInFlightNotifications() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QSignalSpy directs(&tray, &SystemTray::directShown);
        QSignalSpy calls(&tray, &SystemTray::callShown);

        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Active"), {});
        backend->resolveNext(10);
        tray.showDirect(8, QStringLiteral("Carol"), QStringLiteral("In-flight success"), {});
        tray.showCall(41, QStringLiteral("Riley"), 8000);

        tray.setDoNotDisturb(true);
        QCOMPARE(backend->closedIds, QList<quint32>{10});

        // Late success closes immediately; late failure does not emit fallback.
        backend->resolveNext(11);
        backend->resolveNext(std::nullopt);
        QCOMPARE(backend->closedIds, (QList<quint32>{10, 11}));
        QCOMPARE(directs.count(), 0);
        QCOMPARE(calls.count(), 0);

        // While DND is on, new events are suppressed completely.
        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Blocked"), {});
        tray.showPoke(7, QStringLiteral("Bob"), QStringLiteral("Blocked"), {});
        tray.showCall(42, QStringLiteral("Riley"), 8000);
        QCOMPARE(backend->sent.size(), 3);
    }

    void disablingMessageNotificationsClosesMessagesButKeepsPokesAndCalls() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Msg"), {});
        tray.showGroup(9, QStringLiteral("Group"), QStringLiteral("Msg"), {});
        tray.showChannel(1, 2, QStringLiteral("#chan"), QStringLiteral("Msg"));
        tray.showPoke(7, QStringLiteral("Bob"), QStringLiteral("Hey"), {});
        tray.showCall(41, QStringLiteral("Riley"), 8000);
        for (quint32 id = 20; id <= 24; ++id) backend->resolveNext(id);

        // One more in-flight message and one in-flight poke.
        tray.showDirect(8, QStringLiteral("Carol"), QStringLiteral("Pending msg"), {});
        tray.showPoke(8, QStringLiteral("Carol"), QStringLiteral("Pending poke"), {});

        tray.setNotificationMode(SystemTray::NotificationMode::None);
        QCOMPARE(backend->closedIds.size(), 3);
        QVERIFY(backend->closedIds.contains(20));
        QVERIFY(backend->closedIds.contains(21));
        QVERIFY(backend->closedIds.contains(22));
        QVERIFY(!backend->closedIds.contains(23));
        QVERIFY(!backend->closedIds.contains(24));

        // Pending message cancels on arrival; pending poke stays active.
        backend->resolveNext(25);
        backend->resolveNext(26);
        QVERIFY(backend->closedIds.contains(25));
        QVERIFY(!backend->closedIds.contains(26));

        QSignalSpy directs(&tray, &SystemTray::directRequested);
        backend->triggerActionInvoked(26, QStringLiteral("default"));
        QCOMPARE(directs.count(), 1);
        QCOMPARE(directs.first().first().toInt(), 8);
    }

    void backendFailureFallsBackToInlineSignals() {
        auto ownedBackend = std::make_unique<FakeDesktopNotificationsBackend>();
        auto* backend = ownedBackend.get();
        SystemTray tray(nullptr, nullptr, std::move(ownedBackend), true);

        QSignalSpy directs(&tray, &SystemTray::directShown);
        QSignalSpy groups(&tray, &SystemTray::groupShown);
        QSignalSpy channels(&tray, &SystemTray::channelShown);
        QSignalSpy pokes(&tray, &SystemTray::pokeShown);
        QSignalSpy calls(&tray, &SystemTray::callShown);

        // Async failure path.
        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Hello"), QStringLiteral("https://a/1"));
        tray.showGroup(9, QStringLiteral("Friends"), QStringLiteral("Hi"), QStringLiteral("https://a/2"));
        tray.showChannel(3, 12, QStringLiteral("#general"), QStringLiteral("News"));
        tray.showPoke(11, QStringLiteral("Cara"), QStringLiteral("Hey"), QStringLiteral("https://a/3"));
        tray.showCall(41, QStringLiteral("Riley"), 10000);
        for (int i = 0; i < 5; ++i) backend->resolveNext(std::nullopt);

        QCOMPARE(directs.count(), 1);
        QCOMPARE(groups.count(), 1);
        QCOMPARE(channels.count(), 1);
        QCOMPARE(pokes.count(), 1);
        QCOMPARE(calls.count(), 1);

        // Synchronous failure path (e.g. disconnected session D-Bus).
        backend->immediateReply = std::optional<quint32>{std::nullopt};
        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Sync fallback"), {});
        QCOMPARE(directs.count(), 2);
    }

    void destructorClosesActiveCallsButPreservesMessageHistory() {
        QList<quint32> closedOnShutdown;
        class ObservingBackend final : public DesktopNotificationsBackend {
        public:
            explicit ObservingBackend(QList<quint32>& closed)
                : m_closed(closed) {}
            void notify(quint64, const DesktopNotification&, NotifyCallback callback) override {
                if (callback)
                    callback(++m_nextId);
            }
            void close(quint32 id) override { m_closed.append(id); }

        private:
            QList<quint32>& m_closed;
            quint32 m_nextId = 0;
        };

        {
            SystemTray tray(nullptr, nullptr, std::make_unique<ObservingBackend>(closedOnShutdown), true);
            tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Unread"), {});
            tray.showCall(41, QStringLiteral("Riley"), 10000);
        }
        QCOMPARE(closedOnShutdown, QList<quint32>{2});
    }

    void nonWaylandPlatformKeepsDirectQmlSignals() {
        SystemTray tray(nullptr, nullptr, nullptr, false);
        QVERIFY(!tray.prefersInlineNotifications());

        QSignalSpy directs(&tray, &SystemTray::directShown);
        tray.showDirect(7, QStringLiteral("Bob"), QStringLiteral("Direct"), {});
        QCOMPARE(directs.count(), 1);
    }

    void circularHeadsetIconAndMenuStyleFollowActiveTheme() {
        using namespace driscord::tray;

        const QStringList themes{
            QStringLiteral("dark"),
            QStringLiteral("light"),
            QStringLiteral("amoled"),
            QStringLiteral("contrast"),
            QStringLiteral("classic-98"),
            QStringLiteral("classic-98-graphite"),
            QStringLiteral("classic-hl1"),
        };

        for (const auto& id : themes) {
            const QString base = id == QStringLiteral("classic-98") ? QStringLiteral("light")
                                 : (id == QStringLiteral("classic-98-graphite") || id == QStringLiteral("classic-hl1"))
                                     ? QStringLiteral("dark")
                                     : id;
            const auto palette = resolveTrayPalette(id, base, {}, {});
            const QIcon onlineIcon = renderTrayIcon(palette, TrayBadge::Online);
            QVERIFY(!onlineIcon.isNull());

            const QImage img = onlineIcon.pixmap(64, 64).toImage();
            QCOMPARE(img.size(), QSize(64, 64));
            // Outer corners stay transparent so the tray avatar is always circular.
            QCOMPARE(img.pixelColor(0, 0).alpha(), 0);
            QCOMPARE(img.pixelColor(63, 0).alpha(), 0);
            QCOMPARE(img.pixelColor(0, 63).alpha(), 0);
            // Center of disc is opaque.
            QVERIFY(img.pixelColor(32, 32).alpha() > 200);

            // Disabled mode keeps vivid icon for the disabled menu header action.
            const QImage disabledImg = onlineIcon.pixmap(32, 32, QIcon::Disabled).toImage();
            QCOMPARE(disabledImg, onlineIcon.pixmap(32, 32, QIcon::Normal).toImage());

            // Voice/DND states produce visually distinct icons.
            const QImage mutedImg = renderTrayIcon(palette, TrayBadge::Muted).pixmap(64, 64).toImage();
            const QImage deafenedImg = renderTrayIcon(palette, TrayBadge::Deafened).pixmap(64, 64).toImage();
            const QImage dndImg = renderTrayIcon(palette, TrayBadge::DoNotDisturb).pixmap(64, 64).toImage();
            QVERIFY(mutedImg != img);
            QVERIFY(deafenedImg != mutedImg);
            QVERIFY(dndImg != img);

            const QString qss = buildMenuStyleSheet(palette);
            QVERIFY(qss.contains(palette.menuBg.name()));
            QVERIFY(qss.contains(palette.menuHoverBg.name()));
            QVERIFY(qss.contains(QStringLiteral("border-radius: 0px;")));
            if (palette.classic || palette.highContrast) {
                QVERIFY(!qss.contains(QStringLiteral("border-radius: 5px;")));
            } else {
                QVERIFY(qss.contains(QStringLiteral("border-radius: 5px;")));
            }
        }

        // Built-in catalog entries must not overwrite curated built-in tray palettes.
        const QVariantMap catalog{
            {QStringLiteral("themes"),
             QVariantList{
                 QVariantMap{
                     {QStringLiteral("id"), QStringLiteral("dark")},
                     {QStringLiteral("base"), QStringLiteral("dark")},
                     {QStringLiteral("colors"),
                      QVariantMap{
                          {QStringLiteral("bgCard"), QStringLiteral("#202024")},
                          {QStringLiteral("bgHover"), QStringLiteral("#242428")},
                          {QStringLiteral("red"), QStringLiteral("#ed4245")},
                      }},
                 },
                 QVariantMap{
                     {QStringLiteral("id"), QStringLiteral("emerald-studio")},
                     {QStringLiteral("base"), QStringLiteral("dark")},
                     {QStringLiteral("colors"),
                      QVariantMap{
                          {QStringLiteral("brand"), QStringLiteral("#28ee5c")},
                          {QStringLiteral("popup"), QStringLiteral("#18221c")},
                          {QStringLiteral("textNormal"), QStringLiteral("#e8f5ec")},
                          {QStringLiteral("textMuted"), QStringLiteral("#a7c4b2")},
                          {QStringLiteral("bgSelected"), QStringLiteral("#274031")},
                          {QStringLiteral("popupBorder"), QStringLiteral("#3a5946")},
                          {QStringLiteral("divider"), QStringLiteral("#2a4234")},
                          {QStringLiteral("dangerText"), QStringLiteral("#ff9a9d")},
                      }},
                 },
             }},
        };

        const auto darkWithCatalog = resolveTrayPalette(QStringLiteral("dark"), QStringLiteral("dark"), {}, catalog);
        QCOMPARE(darkWithCatalog.menuBg, QColor(QStringLiteral("#242429")));
        QCOMPARE(darkWithCatalog.menuHoverBg, QColor(QStringLiteral("#31323b")));
        QCOMPARE(darkWithCatalog.menuDanger, QColor(QStringLiteral("#ff8e91")));

        // Custom catalog themes map real Theme.qml / catalog.json tokens and keep wave contrast.
        const auto customTheme =
            resolveTrayPalette(QStringLiteral("emerald-studio"), QStringLiteral("dark"), {}, catalog);
        QCOMPARE(customTheme.menuBg, QColor(QStringLiteral("#18221c")));
        QCOMPARE(customTheme.menuText, QColor(QStringLiteral("#e8f5ec")));
        QCOMPARE(customTheme.menuHoverBg, QColor(QStringLiteral("#274031")));
        QCOMPARE(customTheme.menuBorderLight, QColor(QStringLiteral("#3a5946")));
        QCOMPARE(customTheme.menuSeparator, QColor(QStringLiteral("#2a4234")));
        QCOMPARE(customTheme.menuDanger, QColor(QStringLiteral("#ff9a9d")));
        QCOMPARE(customTheme.iconGlyph, QColor(QStringLiteral("#141525")));
        QCOMPARE(customTheme.iconWave, customTheme.iconGlyph);

        // Bright, black, and white custom accents keep contrasting glyph and visible rim.
        const auto brightAccent = resolveTrayPalette(QStringLiteral("dark"),
                                                     QStringLiteral("dark"),
                                                     QVariantMap{{QStringLiteral("accent"), QStringLiteral("#f2e058")}},
                                                     {});
        QCOMPARE(brightAccent.iconBg, QColor(QStringLiteral("#f2e058")));
        QCOMPARE(brightAccent.iconGlyph, QColor(QStringLiteral("#141525")));
        QVERIFY(brightAccent.iconRim != brightAccent.iconBg);

        const auto blackAccent = resolveTrayPalette(QStringLiteral("dark"),
                                                    QStringLiteral("dark"),
                                                    QVariantMap{{QStringLiteral("accent"), QStringLiteral("#000000")}},
                                                    {});
        QVERIFY(blackAccent.iconRim != blackAccent.iconBg);

        const auto whiteAccent = resolveTrayPalette(QStringLiteral("dark"),
                                                    QStringLiteral("dark"),
                                                    QVariantMap{{QStringLiteral("accent"), QStringLiteral("#ffffff")}},
                                                    {});
        QVERIFY(whiteAccent.iconRim != whiteAccent.iconBg);

        // Simple appearance and high contrast ignore custom accent overrides.
        const auto simpleAccent = resolveTrayPalette(QStringLiteral("dark"),
                                                     QStringLiteral("dark"),
                                                     QVariantMap{{QStringLiteral("accent"), QStringLiteral("#f2e058")},
                                                                 {QStringLiteral("simpleAppearance"), true}},
                                                     {});
        QCOMPARE(simpleAccent.iconBg, QColor(QStringLiteral("#5865f2")));

        // Action icons render distinct Normal vs Active states for styled Qt menus.
        const auto classic98 = resolveTrayPalette(QStringLiteral("classic-98"), QStringLiteral("light"), {}, {});
        const QIcon micIcon = renderActionIcon(ActionGlyph::MicOn, classic98);
        QVERIFY(micIcon.pixmap(16, 16, QIcon::Normal).toImage() != micIcon.pixmap(16, 16, QIcon::Active).toImage());

        // Native Linux DBusMenu follows OS foreground even when app theme polarity differs.
        const QIcon nativeDarkShell = renderActionIcon(ActionGlyph::Updates,
                                                       classic98,
                                                       MenuSurfaceMode::NativeMenu,
                                                       QColor(QStringLiteral("#eef0f5")));
        const QIcon nativeLightShell = renderActionIcon(ActionGlyph::Updates,
                                                        classic98,
                                                        MenuSurfaceMode::NativeMenu,
                                                        QColor(QStringLiteral("#141525")));
        QVERIFY(!nativeDarkShell.isNull());
        QVERIFY(nativeDarkShell.pixmap(16, 16).toImage() != nativeLightShell.pixmap(16, 16).toImage());

        // macOS NSMenu uses template masks for monochrome glyphs and keeps colored alert glyphs non-mask.
        const QIcon macUpdates = renderActionIcon(ActionGlyph::Updates,
                                                  classic98,
                                                  MenuSurfaceMode::MacOsMenu,
                                                  QColor(QStringLiteral("#eef0f5")));
        const QIcon macQuit = renderActionIcon(ActionGlyph::Quit,
                                               classic98,
                                               MenuSurfaceMode::MacOsMenu,
                                               QColor(QStringLiteral("#eef0f5")));
        QVERIFY(macUpdates.isMask());
        QVERIFY(!macQuit.isMask());
    }

private:
    std::unique_ptr<QTemporaryDir> m_configDir;
};

QTEST_MAIN(TestSystemTray)
#include "test_system_tray.moc"
