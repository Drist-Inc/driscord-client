#include "ui/Keybinds.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <algorithm>
#include <array>

#ifdef Q_OS_WIN
#include <qt_windows.h>

namespace {
    constexpr int kProbeId = 0xBFFF;
    constexpr UINT kProbeModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
    constexpr UINT kProbeKey = VK_F23;

    class NativeProbe {
    public:
        NativeProbe()
            : m_registered(RegisterHotKey(nullptr, kProbeId, kProbeModifiers, kProbeKey)) {}
        ~NativeProbe() {
            if (m_registered)
                UnregisterHotKey(nullptr, kProbeId);
        }
        bool registered() const { return m_registered; }

    private:
        bool m_registered;
    };

    void bindProbe(Keybinds& keybinds) {
        for (int row = 0; row < keybinds.rowCount(); ++row) keybinds.unbind(static_cast<Keybinds::Action>(row));
        keybinds.record(Keybinds::Action::ToggleMute,
                        Qt::Key_F23,
                        Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    }

    bool sendProbe(WORD key = kProbeKey, bool repeat = false) {
        const std::array<WORD, 4> keys{VK_CONTROL, VK_MENU, VK_SHIFT, key};
        std::array<INPUT, 8> input{};
        for (std::size_t i = 0; i < keys.size(); ++i) {
            input[i].type = INPUT_KEYBOARD;
            input[i].ki.wVk = keys[i];
            input[input.size() - i - 1].type = INPUT_KEYBOARD;
            input[input.size() - i - 1].ki.wVk = keys[i];
            input[input.size() - i - 1].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        if (repeat) {
            std::array<INPUT, 9> repeated{};
            std::copy_n(input.begin(), 4, repeated.begin());
            repeated[4] = input[3];
            std::copy_n(input.begin() + 4, 4, repeated.begin() + 5);
            return SendInput(static_cast<UINT>(repeated.size()), repeated.data(), sizeof(INPUT)) == repeated.size();
        }
        return SendInput(static_cast<UINT>(input.size()), input.data(), sizeof(INPUT)) == input.size();
    }
} // namespace
#endif

using Action = Keybinds::Action;

class TestKeybinds : public QObject {
    Q_OBJECT

    QTemporaryDir m_settings;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("keybinds-test");
        QVERIFY(m_settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    }

    void init() { QSettings().remove(QStringLiteral("keybinds")); }
    void cleanup() { QSettings().remove(QStringLiteral("keybinds")); }

    void everyActionIsARowWithItsDefault() {
        const Keybinds keybinds;
        QCOMPARE(keybinds.rowCount(), 10);
        const QModelIndex mute = keybinds.index(static_cast<int>(Action::ToggleMute));
        QCOMPARE(mute.data(Keybinds::ActionRole).toInt(), static_cast<int>(Action::ToggleMute));
        QCOMPARE(mute.data(Keybinds::SequenceRole).toString(), QStringLiteral("Ctrl+Shift+M"));
        QCOMPARE(mute.data(Keybinds::KeysRole).toStringList(),
                 (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Shift"), QStringLiteral("M")}));
        QCOMPARE(mute.data(Keybinds::CustomizedRole).toBool(), false);
        for (const auto action : {Action::ToggleDeafen,
                                  Action::Disconnect,
                                  Action::PreviousServer,
                                  Action::NextServer,
                                  Action::CreateServer,
                                  Action::OpenSettings}) {
            QVERIFY(keybinds.sequence(action).isEmpty());
            QVERIFY(keybinds.index(static_cast<int>(action)).data(Keybinds::KeysRole).toStringList().isEmpty());
        }
        QCOMPARE(keybinds.sequence(Action::ShowKeybinds), QKeySequence(Qt::CTRL | Qt::Key_Slash));
        QCOMPARE(static_cast<int>(Action::ToggleOverlayEdit), 8);
        QCOMPARE(keybinds.sequence(Action::ToggleOverlayEdit), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
        QVERIFY(keybinds.sequence(Action::PushToTalk).isEmpty());
    }

    void overlayEditShortcutPreservesExistingBindingsAndSupportsCustomization() {
        const auto overlayEditDefault = QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O);
        QSettings().setValue("keybinds/ToggleMute", overlayEditDefault.toString(QKeySequence::PortableText));
        {
            const Keybinds keybinds;
            QCOMPARE(keybinds.sequence(Action::ToggleMute), overlayEditDefault);
            QVERIFY(keybinds.sequence(Action::ToggleOverlayEdit).isEmpty());
        }
        QCOMPARE(QSettings().value("keybinds/ToggleMute").toString(), QStringLiteral("Ctrl+Shift+O"));

        {
            Keybinds keybinds;
            QVERIFY(keybinds.record(Action::ToggleOverlayEdit, Qt::Key_F9, Qt::AltModifier));
            QCOMPARE(keybinds.sequence(Action::ToggleOverlayEdit), QKeySequence(Qt::ALT | Qt::Key_F9));
        }
        const Keybinds reloaded;
        QCOMPARE(reloaded.sequence(Action::ToggleMute), overlayEditDefault);
        QCOMPARE(reloaded.sequence(Action::ToggleOverlayEdit), QKeySequence(Qt::ALT | Qt::Key_F9));
        QCOMPARE(QSettings().value("keybinds/ToggleOverlayEdit").toString(), QStringLiteral("Alt+F9"));
    }

    void explicitlyUnboundOverlayEditShortcutRemainsUnbound() {
        QSettings().setValue("keybinds/ToggleMute", QStringLiteral("Ctrl+Shift+O"));
        QSettings().setValue("keybinds/ToggleOverlayEdit", QString());
        const Keybinds keybinds;
        QCOMPARE(keybinds.sequence(Action::ToggleMute), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
        QVERIFY(keybinds.sequence(Action::ToggleOverlayEdit).isEmpty());
    }

    void aPunctuationKeyStaysOneKey() {
        Keybinds keybinds;
        QVERIFY(keybinds.record(Action::OpenSettings, Qt::Key_Comma, Qt::ControlModifier));
        QCOMPARE(keybinds.index(static_cast<int>(Action::OpenSettings)).data(Keybinds::KeysRole).toStringList(),
                 (QStringList{QStringLiteral("Ctrl"), QStringLiteral(",")}));
    }

    void aRecordedKeyIsBoundAndKept() {
        {
            Keybinds keybinds;
            QSignalSpy changed(&keybinds, &Keybinds::dataChanged);
            QVERIFY(keybinds.record(Action::ToggleMute, Qt::Key_F8, Qt::AltModifier | Qt::KeypadModifier));
            QCOMPARE(keybinds.sequence(Action::ToggleMute), QKeySequence(Qt::ALT | Qt::Key_F8));
            QCOMPARE(changed.count(), 1);
            QVERIFY(keybinds.index(static_cast<int>(Action::ToggleMute)).data(Keybinds::CustomizedRole).toBool());
        }
        QCOMPARE(Keybinds().sequence(Action::ToggleMute), QKeySequence(Qt::ALT | Qt::Key_F8));
        QCOMPARE(QSettings().value("keybinds/ToggleMute").toString(), QStringLiteral("Alt+F8"));
    }

    void physicalBindingsDoNotDependOnAnyParticularAlphabet() {
#ifdef Q_OS_WIN
        constexpr quint32 scan = 0x32;
#elif defined(Q_OS_MACOS)
        constexpr quint32 scan = 47;
#else
        constexpr quint32 scan = 58;
#endif
        {
            Keybinds keybinds;
            QVERIFY(keybinds.record(Action::ToggleDeafen, 0x042C, Qt::ControlModifier | Qt::ShiftModifier, scan));
            QVERIFY(keybinds.sequence(Action::ToggleMute).isEmpty());
            QCOMPARE(keybinds.sequence(Action::ToggleDeafen), QKeySequence(Qt::CTRL | Qt::SHIFT | 0x042C));
        }
        Keybinds reloaded;
        // The same hardware position with a different logical symbol still owns one binding.
        QVERIFY(reloaded.record(Action::OpenSettings, 0x03A9, Qt::ControlModifier | Qt::ShiftModifier, scan));
        QVERIFY(reloaded.sequence(Action::ToggleDeafen).isEmpty());
        QCOMPARE(QSettings().value("keybinds/OpenSettings/native").toUInt(), scan);
        reloaded.unbind(Action::OpenSettings);
        QVERIFY(!QSettings().contains("keybinds/OpenSettings/native"));
    }

    void mouseBindingsPersistMoveAndReset() {
        {
            Keybinds keybinds;
            QVERIFY(keybinds.recordMouse(Action::ToggleMute, Qt::BackButton, Qt::ControlModifier));
            QCOMPARE(keybinds.index(0).data(Keybinds::KeysRole).toStringList(),
                     (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Mouse 4")}));
            QVERIFY(keybinds.index(0).data(Keybinds::CustomizedRole).toBool());
            QVERIFY(keybinds.recordMouse(Action::ToggleDeafen, Qt::BackButton, Qt::ControlModifier));
            QVERIFY(keybinds.index(0).data(Keybinds::KeysRole).toStringList().isEmpty());
            QVERIFY(!keybinds.recordMouse(Action::ToggleMute, Qt::NoButton, 0));
            QVERIFY(!keybinds.recordMouse(Action::ToggleMute, Qt::LeftButton | Qt::RightButton, 0));
        }
        Keybinds reloaded;
        QCOMPARE(reloaded.index(1).data(Keybinds::KeysRole).toStringList(),
                 (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Mouse 4")}));
        reloaded.unbind(Action::ToggleDeafen);
        QVERIFY(Keybinds().index(1).data(Keybinds::KeysRole).toStringList().isEmpty());
        reloaded.recordMouse(Action::ToggleMute, Qt::ExtraButton24, Qt::AltModifier);
        reloaded.resetAll();
        QCOMPARE(reloaded.sequence(Action::ToggleMute), Keybinds::defaultSequence(Action::ToggleMute));
        QVERIFY(!QSettings().contains("keybinds/ToggleMute"));
    }

    void malformedMouseSettingsDoNotBindAnything() {
        for (const auto& value : {"Mouse:3:0", "Mouse:8:1", "Mouse:8:0:extra", "Mouse:bad:0"}) {
            QSettings().setValue("keybinds/ToggleMute", value);
            const Keybinds keybinds;
            QVERIFY(keybinds.index(0).data(Keybinds::KeysRole).toStringList().isEmpty());
        }
    }

    void localInputHonorsPhysicalKeysModifiersAndSessionState() {
        QWindow window;
        window.show();
        window.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &window);
        Keybinds keybinds;
        keybinds.setProperty("window", QVariant::fromValue(&window));
        keybinds.setActionEnabled(Action::ToggleMute, true);
        QSignalSpy triggered(&keybinds, &Keybinds::triggered);
#ifdef Q_OS_WIN
        constexpr quint32 scan = 0x32;
#elif defined(Q_OS_MACOS)
        constexpr quint32 scan = 0;
#else
        constexpr quint32 scan = 58;
#endif
        QKeyEvent russian(QEvent::KeyPress,
                          0x042C,
                          Qt::ControlModifier | Qt::ShiftModifier,
                          scan,
#ifdef Q_OS_MACOS
                          46,
#else
                          0,
#endif
                          0);
        QVERIFY(!keybinds.eventFilter(&window, &russian));
        keybinds.setActive(true);
#ifndef Q_OS_WIN
        QVERIFY(keybinds.eventFilter(&window, &russian));
        QCOMPARE(triggered.count(), 1);
        QKeyEvent otherLayout(QEvent::KeyPress,
                              0x03A9,
                              Qt::ControlModifier | Qt::ShiftModifier,
                              scan,
#ifdef Q_OS_MACOS
                              46,
#else
                              0,
#endif
                              0);
        QVERIFY(keybinds.eventFilter(&window, &otherLayout));
        QCOMPARE(triggered.count(), 2);
        QKeyEvent wrongPosition(QEvent::KeyPress,
                                Qt::Key_M,
                                Qt::ControlModifier | Qt::ShiftModifier,
                                scan + 1,
#ifdef Q_OS_MACOS
                                47,
#else
                                0,
#endif
                                0);
        QVERIFY(!keybinds.eventFilter(&window, &wrongPosition));
        keybinds.setRecording(true);
        QSignalSpy recorded(&keybinds, &Keybinds::recordingKeyPressed);
        QVERIFY(keybinds.eventFilter(&window, &russian));
        QCOMPARE(recorded.count(), 1);
#ifdef Q_OS_MACOS
        QCOMPARE(recorded.front().at(2).toUInt(), quint32(47));
#else
        QCOMPARE(recorded.front().at(2).toUInt(), scan);
#endif
        keybinds.setRecording(false);
        keybinds.setActionEnabled(Action::ToggleMute, false);
        QVERIFY(!keybinds.eventFilter(&window, &russian));
        keybinds.setActionEnabled(Action::ToggleMute, true);
#endif
        triggered.clear();
        // A high mouse button exercises the focused-window fallback on Windows too.
        keybinds.recordMouse(Action::ToggleMute, Qt::ExtraButton4, Qt::AltModifier);
        QMouseEvent mouse(QEvent::MouseButtonPress,
                          QPointF(),
                          QPointF(),
                          Qt::ExtraButton4,
                          Qt::ExtraButton4,
                          Qt::AltModifier);
        QVERIFY(!keybinds.eventFilter(&window, &mouse));
        QCOMPARE(triggered.count(), 1);
        QMouseEvent wrongModifiers(QEvent::MouseButtonPress,
                                   QPointF(),
                                   QPointF(),
                                   Qt::ExtraButton4,
                                   Qt::ExtraButton4,
                                   Qt::NoModifier);
        QVERIFY(!keybinds.eventFilter(&window, &wrongModifiers));
        keybinds.setActive(false);
        QVERIFY(!keybinds.eventFilter(&window, &mouse));
    }

    void pushToTalkReleasesOnKeyMouseRebindAndRecording() {
        QWindow window;
        window.show();
        window.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &window);
        Keybinds keybinds;
        keybinds.setProperty("window", QVariant::fromValue(&window));
        keybinds.setActionEnabled(Action::PushToTalk, true);
        keybinds.setActive(true);
        QVERIFY(keybinds.record(Action::PushToTalk, Qt::Key_F8, Qt::AltModifier));
        QSignalSpy pressed(&keybinds, &Keybinds::triggered);
        QSignalSpy released(&keybinds, &Keybinds::released);
        QKeyEvent down(QEvent::KeyPress, Qt::Key_F8, Qt::AltModifier);
        QKeyEvent up(QEvent::KeyRelease, Qt::Key_F8, Qt::NoModifier);
        QVERIFY(keybinds.eventFilter(&window, &down));
        QCOMPARE(pressed.count(), 1);
        QVERIFY(!keybinds.eventFilter(&window, &up));
        QCOMPARE(released.count(), 1);
        QVERIFY(keybinds.eventFilter(&window, &down));
        keybinds.setRecording(true);
        QCOMPARE(released.count(), 2);
        keybinds.setRecording(false);

        QVERIFY(keybinds.recordMouse(Action::PushToTalk, Qt::ExtraButton4, Qt::NoModifier));
        QMouseEvent mouseDown(QEvent::MouseButtonPress, {}, {}, Qt::ExtraButton4, Qt::ExtraButton4, Qt::NoModifier);
        QMouseEvent mouseUp(QEvent::MouseButtonRelease, {}, {}, Qt::ExtraButton4, Qt::NoButton, Qt::NoModifier);
        keybinds.eventFilter(&window, &mouseDown);
        QCOMPARE(pressed.count(), 3);
        keybinds.eventFilter(&window, &mouseUp);
        QCOMPARE(released.count(), 3);
        keybinds.eventFilter(&window, &mouseDown);
        keybinds.unbind(Action::PushToTalk);
        QCOMPARE(released.count(), 4);
    }

    void escapeAndLoneModifiersBindNothing() {
        Keybinds keybinds;
        QVERIFY(!keybinds.record(Action::ToggleMute, Qt::Key_Escape, Qt::NoModifier));
        QVERIFY(!keybinds.record(Action::ToggleMute, Qt::Key_Control, Qt::ControlModifier));
        QVERIFY(!keybinds.record(Action::ToggleMute, Qt::Key_Shift, Qt::ShiftModifier));
        QVERIFY(!keybinds.record(Action::ToggleMute, 0, Qt::NoModifier));
        QCOMPARE(keybinds.sequence(Action::ToggleMute), Keybinds::defaultSequence(Action::ToggleMute));
        QVERIFY(!QSettings().contains("keybinds/ToggleMute"));
    }

    void aKeyMovesToTheActionThatRecordsIt() {
        Keybinds keybinds;
        QVERIFY(keybinds.record(Action::Disconnect, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier));
        QCOMPARE(keybinds.sequence(Action::Disconnect), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
        QVERIFY(keybinds.sequence(Action::ToggleMute).isEmpty());

        // Its default comes back and takes the key again.
        keybinds.reset(Action::ToggleMute);
        QCOMPARE(keybinds.sequence(Action::ToggleMute), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
        QVERIFY(keybinds.sequence(Action::Disconnect).isEmpty());
        QVERIFY(!QSettings().contains("keybinds/ToggleMute"));
        QVERIFY(!QSettings().contains("keybinds/Disconnect"));
    }

    void anUnboundActionStaysUnbound() {
        Keybinds().unbind(Action::ToggleMute);
        QVERIFY(Keybinds().sequence(Action::ToggleMute).isEmpty());
        QCOMPARE(QSettings().value("keybinds/ToggleMute").toString(), QString());
    }

    void resetAllRestoresEveryDefault() {
        Keybinds keybinds;
        keybinds.record(Action::NextServer, Qt::Key_PageDown, Qt::ControlModifier);
        keybinds.unbind(Action::ToggleMute);
        QSignalSpy reset(&keybinds, &Keybinds::modelReset);
        keybinds.resetAll();
        QCOMPARE(reset.count(), 1);
        QCOMPARE(keybinds.sequence(Action::NextServer), Keybinds::defaultSequence(Action::NextServer));
        QCOMPARE(keybinds.sequence(Action::ToggleMute), Keybinds::defaultSequence(Action::ToggleMute));
        QVERIFY(!QSettings().childGroups().contains(QStringLiteral("keybinds")));
    }

    void recordingSuspendsTheActiveSessionAndLogoutEndsRecording() {
        Keybinds keybinds;
#ifdef Q_OS_WIN
        bindProbe(keybinds);
#endif
        QSignalSpy changed(&keybinds, &Keybinds::recordingChanged);
        keybinds.setRecording(true);
        QVERIFY(!keybinds.recording());
        keybinds.setActive(true);
        keybinds.setRecording(true);
        QVERIFY(keybinds.recording());
        keybinds.setRecording(true);
        QCOMPARE(changed.count(), 1);
        keybinds.setRecording(false);
        QVERIFY(!keybinds.recording());
        keybinds.setRecording(true);
        keybinds.setActive(false);
        QVERIFY(!keybinds.recording());
        QCOMPARE(changed.count(), 4);
        for (int row = 0; row < keybinds.rowCount(); ++row)
            QVERIFY(!keybinds.index(row).data(Keybinds::GlobalRegisteredRole).toBool());
    }

#ifdef Q_OS_WIN
    void nativePushToTalkReleasesAfterTheKeyAndIgnoresRepeat() {
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000 || GetAsyncKeyState(VK_MENU) & 0x8000 ||
            GetAsyncKeyState(VK_SHIFT) & 0x8000)
            QSKIP("Release the keyboard modifiers before testing native shortcuts");
        HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (!desktop)
            QSKIP("Native input needs an interactive Windows desktop");
        CloseDesktop(desktop);
        Keybinds keybinds;
        keybinds.record(Action::PushToTalk,
                        Qt::Key_F8,
                        Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier,
                        0x42);
        keybinds.setActionEnabled(Action::PushToTalk, true);
        keybinds.setActive(true);
        QVERIFY(keybinds.index(static_cast<int>(Action::PushToTalk)).data(Keybinds::GlobalRegisteredRole).toBool());
        QSignalSpy pressed(&keybinds, &Keybinds::triggered);
        QSignalSpy released(&keybinds, &Keybinds::released);
        if (!sendProbe(VK_F8, true))
            QSKIP("Windows did not accept native input on this desktop");
        QTRY_COMPARE(pressed.count(), 1);
        QTRY_COMPARE(released.count(), 1);
    }

    void nativeRegistrationIsReleasedForRecordingRebindingAndDestruction() {
        {
            const NativeProbe probe;
            if (!probe.registered())
                QSKIP("The native test shortcut is already reserved");
        }
        {
            Keybinds keybinds;
            bindProbe(keybinds);
            keybinds.setActive(true);
            const auto row = keybinds.index(static_cast<int>(Action::ToggleMute));
            QVERIFY(row.data(Keybinds::GlobalRegisteredRole).toBool());
            {
                const NativeProbe probe;
                QVERIFY(!probe.registered());
            }
            keybinds.setRecording(true);
            QVERIFY(!row.data(Keybinds::GlobalRegisteredRole).toBool());
            {
                const NativeProbe probe;
                QVERIFY(probe.registered());
            }
            keybinds.setRecording(false);
            QVERIFY(row.data(Keybinds::GlobalRegisteredRole).toBool());
            keybinds.unbind(Action::ToggleMute);
            {
                const NativeProbe probe;
                QVERIFY(probe.registered());
            }
            bindProbe(keybinds);
            QVERIFY(row.data(Keybinds::GlobalRegisteredRole).toBool());
        }
        const NativeProbe probe;
        QVERIFY(probe.registered());
    }

    void anOccupiedNativeShortcutKeepsItsLocalFallbackAndCanBeRetried() {
        Keybinds keybinds;
        bindProbe(keybinds);
        const auto row = keybinds.index(static_cast<int>(Action::ToggleMute));
        {
            const NativeProbe probe;
            if (!probe.registered())
                QSKIP("The native test shortcut is already reserved");
            keybinds.setActive(true);
            QVERIFY(!row.data(Keybinds::GlobalRegisteredRole).toBool());
            QCOMPARE(row.data(Keybinds::SequenceRole).toString(), QStringLiteral("Ctrl+Alt+Shift+F23"));
        }
        keybinds.setRecording(true);
        keybinds.setRecording(false);
        QVERIFY(row.data(Keybinds::GlobalRegisteredRole).toBool());
    }

    void physicalNativeShortcutUsesRawKeyboardInputWithoutFocus() {
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000 || GetAsyncKeyState(VK_MENU) & 0x8000 ||
            GetAsyncKeyState(VK_SHIFT) & 0x8000)
            QSKIP("Release the keyboard modifiers before testing native shortcuts");
        HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (!desktop)
            QSKIP("Native input needs an interactive Windows desktop");
        CloseDesktop(desktop);
        Keybinds keybinds;
        keybinds.record(Action::ToggleMute,
                        Qt::Key_F8,
                        Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier,
                        0x42);
        keybinds.setActionEnabled(Action::ToggleMute, true);
        keybinds.setActive(true);
        QVERIFY(keybinds.index(0).data(Keybinds::GlobalRegisteredRole).toBool());
        QSignalSpy activated(&keybinds, &Keybinds::triggered);
        if (!sendProbe(VK_F8, true))
            QSKIP("Windows did not accept native input on this desktop");
        QTRY_COMPARE(activated.count(), 1);
        QTest::qWait(50);
        QCOMPARE(activated.count(), 1);
        keybinds.setRecording(true);
        QVERIFY(sendProbe(VK_F8));
        QTest::qWait(50);
        QCOMPARE(activated.count(), 1);
        keybinds.setRecording(false);
        QVERIFY(sendProbe(VK_F8));
        QTRY_COMPARE(activated.count(), 2);
    }

    void aNativeShortcutReachesQtWithoutAFocusedApplicationWindow() {
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000 || GetAsyncKeyState(VK_MENU) & 0x8000 ||
            GetAsyncKeyState(VK_SHIFT) & 0x8000)
            QSKIP("Release the keyboard modifiers before testing native shortcuts");
        HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (!desktop)
            QSKIP("Native input needs an interactive Windows desktop");
        CloseDesktop(desktop);
        Keybinds keybinds;
        bindProbe(keybinds);
        keybinds.setActive(true);
        if (!keybinds.index(static_cast<int>(Action::ToggleMute)).data(Keybinds::GlobalRegisteredRole).toBool())
            QSKIP("The native test shortcut is already reserved");
        QVERIFY(QGuiApplication::focusWindow() == nullptr);
        QSignalSpy activated(&keybinds, &Keybinds::triggered);
        if (!sendProbe())
            QSKIP("Windows did not accept native input on this desktop");
        QTRY_COMPARE(activated.count(), 1);
        QCOMPARE(qvariant_cast<Action>(activated.front().front()), Action::ToggleMute);
        keybinds.setActive(false);
        const NativeProbe probe;
        QVERIFY(probe.registered());
    }
#endif
};

QTEST_MAIN(TestKeybinds)
#include "test_keybinds.moc"
