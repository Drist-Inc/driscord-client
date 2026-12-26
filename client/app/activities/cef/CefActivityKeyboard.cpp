#include "activities/cef/CefActivityKeyboard.h"

#if defined(DRISCORD_CEF_ACTIVITIES)
#include <QKeyEvent>
#include <algorithm>

namespace {
    int windowsKeyCode(const QKeyEvent& event) {
#if defined(Q_OS_WIN)
        if (event.nativeVirtualKey())
            return static_cast<int>(event.nativeVirtualKey());
#endif
        switch (event.key()) {
            case Qt::Key_Backspace:
                return 8;
            case Qt::Key_Tab:
                return 9;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                return 13;
            case Qt::Key_Escape:
                return 27;
            case Qt::Key_PageUp:
                return 33;
            case Qt::Key_PageDown:
                return 34;
            case Qt::Key_End:
                return 35;
            case Qt::Key_Home:
                return 36;
            case Qt::Key_Left:
                return 37;
            case Qt::Key_Up:
                return 38;
            case Qt::Key_Right:
                return 39;
            case Qt::Key_Down:
                return 40;
            case Qt::Key_Delete:
                return 46;
            case Qt::Key_Insert:
                return 45;
            case Qt::Key_Shift:
                return 16;
            case Qt::Key_Control:
                return 17;
            case Qt::Key_Alt:
                return 18;
            case Qt::Key_Meta:
                return 91;
            default:
                if (event.key() >= Qt::Key_F1 && event.key() <= Qt::Key_F24)
                    return 112 + event.key() - Qt::Key_F1;
#if defined(Q_OS_WIN)
                return event.key() >= 0 && event.key() <= 0x7f ? event.key() : 0;
#else
                return event.key();
#endif
        }
    }
} // namespace

std::vector<CefKeyEvent> cefActivityKeyEvents(const QKeyEvent& event, bool release, uint32_t modifiers) {
    CefKeyEvent key;
    key.type = release ? KEYEVENT_KEYUP : KEYEVENT_RAWKEYDOWN;
    key.modifiers = modifiers;
#if defined(Q_OS_MACOS)
    key.native_key_code = static_cast<int>(event.nativeVirtualKey());
    if (!event.text().isEmpty()) {
        key.character = event.text().front().unicode();
        key.unmodified_character = key.character;
    }
#else
    key.native_key_code = static_cast<int>(event.nativeScanCode());
#endif
    key.windows_key_code = windowsKeyCode(event);
#if defined(Q_OS_WIN)
    key.is_system_key = !event.modifiers().testFlag(Qt::ControlModifier) &&
                        (event.modifiers().testFlag(Qt::AltModifier) || event.key() == Qt::Key_F10);
#endif
    std::vector<CefKeyEvent> events{key};
    const auto text = event.text();
#if defined(Q_OS_MACOS)
    const bool altGrText = false;
#else
    const bool altGrText = event.modifiers().testFlag(Qt::AltModifier) &&
                           std::any_of(text.begin(), text.end(), [](QChar character) { return character.isPrint(); });
#endif
    const bool shortcut =
        (modifiers & EVENTFLAG_COMMAND_DOWN) != 0 || ((modifiers & EVENTFLAG_CONTROL_DOWN) != 0 && !altGrText);
    if (!release && !text.isEmpty() && !shortcut)
        for (const auto character : text) {
            key.type = KEYEVENT_CHAR;
#if defined(Q_OS_WIN)
            // The Windows CEF converter reads WM_CHAR's UTF-16 value from this field.
            key.windows_key_code = character.unicode();
#endif
            key.character = character.unicode();
            key.unmodified_character = character.unicode();
            events.push_back(key);
        }
    return events;
}
#endif
