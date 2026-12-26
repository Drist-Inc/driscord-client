#include "activities/cef/CefActivityKeyboard.h"

#include <QKeyEvent>
#include <QtTest>

class CefKeyboardTest : public QObject {
    Q_OBJECT

private slots:
    void cefKeyboardUsesTranslatedShortcutModifiers() {
        QKeyEvent command(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier, 0, 0, 0, QStringLiteral("v"));
        QCOMPARE(cefActivityKeyEvents(command, false, EVENTFLAG_COMMAND_DOWN).size(), std::size_t{1});
        QKeyEvent control(QEvent::KeyPress, Qt::Key_V, Qt::MetaModifier, 0, 0, 0, QStringLiteral("v"));
        QCOMPARE(cefActivityKeyEvents(control, false, EVENTFLAG_CONTROL_DOWN).size(), std::size_t{1});
        QKeyEvent commandAlt(QEvent::KeyPress,
                             Qt::Key_V,
                             Qt::ControlModifier | Qt::AltModifier,
                             0,
                             0,
                             0,
                             QStringLiteral("v"));
        QCOMPARE(cefActivityKeyEvents(commandAlt, false, EVENTFLAG_COMMAND_DOWN | EVENTFLAG_ALT_DOWN).size(),
                 std::size_t{1});
    }
#if defined(Q_OS_WIN)
    void cefKeyboardUsesPhysicalWindowsKeyAndCyrillicText() {
        QKeyEvent cyrillicTe(QEvent::KeyPress, 0x0422, Qt::NoModifier, 0x31, 0x4e, 0, QStringLiteral("т"));
        const auto te = cefActivityKeyEvents(cyrillicTe, false, EVENTFLAG_NONE);
        QCOMPARE(te.size(), std::size_t{2});
        QCOMPARE(te[0].type, KEYEVENT_RAWKEYDOWN);
        QCOMPARE(te[0].windows_key_code, 0x4e);
        QCOMPARE(te[1].type, KEYEVENT_CHAR);
        QCOMPARE(te[1].windows_key_code, 0x0442);
        QCOMPARE(te[1].character, char16_t{0x0442});

        QKeyEvent cyrillicEf(QEvent::KeyPress, 0x0424, Qt::NoModifier, 0x1e, 0x41, 0, QStringLiteral("ф"));
        const auto ef = cefActivityKeyEvents(cyrillicEf, false, EVENTFLAG_NONE);
        QCOMPARE(ef.size(), std::size_t{2});
        QCOMPARE(ef[0].windows_key_code, 0x41);
        QCOMPARE(ef[1].windows_key_code, 0x0444);
        QCOMPARE(ef[1].character, char16_t{0x0444});

        QCOMPARE(te[0].native_key_code, 0x31);
        QCOMPARE(ef[0].native_key_code, 0x1e);
    }

    void cefKeyboardKeepsLatinAndShiftedCyrillicCharactersDistinct() {
        QKeyEvent latinT(QEvent::KeyPress, Qt::Key_T, Qt::NoModifier, 0x14, 0x54, 0, QStringLiteral("t"));
        const auto t = cefActivityKeyEvents(latinT, false, EVENTFLAG_NONE);
        QCOMPARE(t.size(), std::size_t{2});
        QCOMPARE(t[0].windows_key_code, 0x54);
        QCOMPARE(t[1].windows_key_code, u't');

        QKeyEvent latinF(QEvent::KeyPress, Qt::Key_F, Qt::NoModifier, 0x21, 0x46, 0, QStringLiteral("f"));
        const auto f = cefActivityKeyEvents(latinF, false, EVENTFLAG_NONE);
        QCOMPARE(f.size(), std::size_t{2});
        QCOMPARE(f[0].windows_key_code, 0x46);
        QCOMPARE(f[1].windows_key_code, u'f');

        QKeyEvent uppercaseTe(QEvent::KeyPress, 0x0422, Qt::ShiftModifier, 0x31, 0x4e, 0, QStringLiteral("Т"));
        const auto upper = cefActivityKeyEvents(uppercaseTe, false, EVENTFLAG_SHIFT_DOWN);
        QCOMPARE(upper.size(), std::size_t{2});
        QCOMPARE(upper[0].windows_key_code, 0x4e);
        QCOMPARE(upper[1].windows_key_code, 0x0422);
        QCOMPARE(upper[1].character, char16_t{0x0422});

        QKeyEvent uppercaseEf(QEvent::KeyPress, 0x0424, Qt::ShiftModifier, 0x1e, 0x41, 0, QStringLiteral("Ф"));
        const auto upperEf = cefActivityKeyEvents(uppercaseEf, false, EVENTFLAG_SHIFT_DOWN);
        QCOMPARE(upperEf.size(), std::size_t{2});
        QCOMPARE(upperEf[0].windows_key_code, 0x41);
        QCOMPARE(upperEf[1].windows_key_code, 0x0424);
        QCOMPARE(upperEf[1].character, char16_t{0x0424});
    }

    void cefKeyboardSendsEachUtf16CharacterAndAllowsAltGrText() {
        QKeyEvent multiple(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, 0x1e, 0x41, 0, QStringLiteral("ab"));
        const auto pair = cefActivityKeyEvents(multiple, false, EVENTFLAG_NONE);
        QCOMPARE(pair.size(), std::size_t{3});
        QCOMPARE(pair[1].type, KEYEVENT_CHAR);
        QCOMPARE(pair[1].windows_key_code, u'a');
        QCOMPARE(pair[2].type, KEYEVENT_CHAR);
        QCOMPARE(pair[2].windows_key_code, u'b');
        QCOMPARE(pair[1].character, char16_t{u'a'});
        QCOMPARE(pair[2].character, char16_t{u'b'});

        QKeyEvent
            supplementary(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, 0, 0, 0, QString::fromUcs4(U"\U0001F600"));
        const auto emoji = cefActivityKeyEvents(supplementary, false, EVENTFLAG_NONE);
        QCOMPARE(emoji.size(), std::size_t{3});
        QCOMPARE(emoji[1].windows_key_code, 0xd83d);
        QCOMPARE(emoji[2].windows_key_code, 0xde00);
        QCOMPARE(emoji[1].character, char16_t{0xd83d});
        QCOMPARE(emoji[2].character, char16_t{0xde00});

        QKeyEvent
            altGr(QEvent::KeyPress, 0x20ac, Qt::ControlModifier | Qt::AltModifier, 0x12, 0x45, 0, QStringLiteral("€"));
        const auto euro = cefActivityKeyEvents(altGr, false, EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN);
        QCOMPARE(euro.size(), std::size_t{2});
        QCOMPARE(euro[1].type, KEYEVENT_CHAR);
        QCOMPARE(euro[1].windows_key_code, 0x20ac);
        QCOMPARE(euro[1].character, char16_t{0x20ac});
    }

    void cefKeyboardOmitsCharacterEventsForShortcutsReleasesAndControlKeys() {
        QKeyEvent controlA(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier, 0x1e, 0x41, 0, QStringLiteral("a"));
        const auto a = cefActivityKeyEvents(controlA, false, EVENTFLAG_CONTROL_DOWN);
        QCOMPARE(a.size(), std::size_t{1});

        QKeyEvent controlV(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier, 0x2f, 0x56, 0, QStringLiteral("v"));
        const auto v = cefActivityKeyEvents(controlV, false, EVENTFLAG_CONTROL_DOWN);
        QCOMPARE(v.size(), std::size_t{1});

        QKeyEvent controlC(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, 0x2e, 0x43, 0, QStringLiteral("c"));
        const auto c = cefActivityKeyEvents(controlC, false, EVENTFLAG_CONTROL_DOWN);
        QCOMPARE(c.size(), std::size_t{1});

        QKeyEvent release(QEvent::KeyRelease, 0x0422, Qt::NoModifier, 0x31, 0x4e, 0, QStringLiteral("т"));
        const auto up = cefActivityKeyEvents(release, true, EVENTFLAG_NONE);
        QCOMPARE(up.size(), std::size_t{1});
        QCOMPARE(up[0].type, KEYEVENT_KEYUP);
        QCOMPARE(up[0].windows_key_code, 0x4e);
        QCOMPARE(up[0].native_key_code, 0x31);

        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, 0x1c, 0x0d, 0, QStringLiteral("\r"));
        const auto returnKey = cefActivityKeyEvents(enter, false, EVENTFLAG_NONE);
        QCOMPARE(returnKey.size(), std::size_t{2});
        QCOMPARE(returnKey[0].windows_key_code, 13);
        QCOMPARE(returnKey[1].type, KEYEVENT_CHAR);
        QCOMPARE(returnKey[1].windows_key_code, 13);

        QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, 0x0f, 0x09, 0, QStringLiteral("\t"));
        const auto tabKey = cefActivityKeyEvents(tab, false, EVENTFLAG_NONE);
        QCOMPARE(tabKey.size(), std::size_t{2});
        QCOMPARE(tabKey[0].windows_key_code, 9);
        QCOMPARE(tabKey[1].type, KEYEVENT_CHAR);
        QCOMPARE(tabKey[1].windows_key_code, 9);

        QKeyEvent backspace(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier, 0x0e, 0x08, 0, QStringLiteral("\b"));
        const auto deleteKey = cefActivityKeyEvents(backspace, false, EVENTFLAG_NONE);
        QCOMPARE(deleteKey.size(), std::size_t{2});
        QCOMPARE(deleteKey[0].windows_key_code, 8);
        QCOMPARE(deleteKey[1].type, KEYEVENT_CHAR);
        QCOMPARE(deleteKey[1].windows_key_code, 8);

        QKeyEvent arrow(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier, 0xe04b, 0x25, 0, QString());
        const auto left = cefActivityKeyEvents(arrow, false, EVENTFLAG_NONE);
        QCOMPARE(left.size(), std::size_t{1});
        QCOMPARE(left[0].windows_key_code, 37);
        QCOMPARE(left[0].native_key_code, 0xe04b);
    }

#endif

#if defined(Q_OS_MACOS)
    void cefMacKeyboardUsesCocoaKeyCodesAndActualCyrillicCharacters() {
        QKeyEvent cyrillicTe(QEvent::KeyPress, 0x0422, Qt::NoModifier, 0, 45, 0, QStringLiteral("т"));
        const auto te = cefActivityKeyEvents(cyrillicTe, false, EVENTFLAG_NONE);
        QCOMPARE(te.size(), std::size_t{2});
        QCOMPARE(te[0].type, KEYEVENT_RAWKEYDOWN);
        QCOMPARE(te[0].native_key_code, 45);
        QCOMPARE(te[0].character, char16_t{0x0442});
        QCOMPARE(te[0].unmodified_character, char16_t{0x0442});
        QCOMPARE(te[1].type, KEYEVENT_CHAR);
        QCOMPARE(te[1].native_key_code, 45);
        QCOMPARE(te[1].character, char16_t{0x0442});
        QCOMPARE(te[1].unmodified_character, char16_t{0x0442});

        QKeyEvent cyrillicEf(QEvent::KeyPress, 0x0424, Qt::NoModifier, 0, 0, 0, QStringLiteral("ф"));
        const auto ef = cefActivityKeyEvents(cyrillicEf, false, EVENTFLAG_NONE);
        QCOMPARE(ef.size(), std::size_t{2});
        QCOMPARE(ef[0].native_key_code, 0);
        QCOMPARE(ef[0].character, char16_t{0x0444});
        QCOMPARE(ef[1].native_key_code, 0);
        QCOMPARE(ef[1].character, char16_t{0x0444});

        QKeyEvent efRelease(QEvent::KeyRelease, 0x0424, Qt::NoModifier, 0, 0, 0, QStringLiteral("ф"));
        const auto efUp = cefActivityKeyEvents(efRelease, true, EVENTFLAG_NONE);
        QCOMPARE(efUp.size(), std::size_t{1});
        QCOMPARE(efUp[0].type, KEYEVENT_KEYUP);
        QCOMPARE(efUp[0].native_key_code, 0);
        QCOMPARE(efUp[0].character, char16_t{0x0444});

        QKeyEvent release(QEvent::KeyRelease, 0x0422, Qt::NoModifier, 0, 45, 0, QStringLiteral("т"));
        const auto up = cefActivityKeyEvents(release, true, EVENTFLAG_NONE);
        QCOMPARE(up.size(), std::size_t{1});
        QCOMPARE(up[0].type, KEYEVENT_KEYUP);
        QCOMPARE(up[0].native_key_code, 45);
        QCOMPARE(up[0].character, char16_t{0x0442});
    }
#endif
};

QTEST_GUILESS_MAIN(CefKeyboardTest)
#include "test_cef_keyboard.moc"
