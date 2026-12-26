#include "ui/Keybinds.h"
#include "utils/log.hpp"
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QWindow>
#include <algorithm>
#include <array>
#include <bit>
#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
#ifdef Q_OS_WIN
    class NativeKeybindEvents final : public QAbstractNativeEventFilter {
    public:
        explicit NativeKeybindEvents(Keybinds& keybinds)
            : m_keybinds(keybinds) {}

        bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override {
            return m_keybinds.nativeEventFilter(eventType, message, result);
        }

    private:
        Keybinds& m_keybinds;
    };

#endif
    constexpr auto kGroup = "keybinds";

    constexpr std::array kModifierKeys{
        Qt::Key_Control,
        Qt::Key_Shift,
        Qt::Key_Alt,
        Qt::Key_AltGr,
        Qt::Key_Meta,
        Qt::Key_Super_L,
        Qt::Key_Super_R,
        Qt::Key_Hyper_L,
        Qt::Key_Hyper_R,
    };

    int actionCount() { return QMetaEnum::fromType<Keybinds::Action>().keyCount(); }

    QString settingsKey(Keybinds::Action action) {
        const char* name = QMetaEnum::fromType<Keybinds::Action>().valueToKey(static_cast<int>(action));
        return QStringLiteral("%1/%2").arg(QLatin1StringView(kGroup), QLatin1StringView(name));
    }

    bool isModifierKey(int key) {
        return std::ranges::find(kModifierKeys, static_cast<Qt::Key>(key)) != kModifierKeys.end();
    }

    quint32 nativeKey(const QKeyEvent& event) {
#ifdef Q_OS_MACOS
        // Cocoa puts its hardware code in nativeVirtualKey; zero is the A key.
        return event.nativeVirtualKey() + 1;
#else
        return event.nativeScanCode();
#endif
    }

    Qt::KeyboardModifiers heldModifiers(int modifiers) {
        return Qt::KeyboardModifiers::fromInt(modifiers) &
               (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    }

    bool mouseButton(int button) {
        return button > 0 && button <= static_cast<int>(Qt::ExtraButton24) &&
               std::has_single_bit(static_cast<unsigned int>(button));
    }

    QStringList keyNames(const QKeySequence& sequence) {
        if (sequence.isEmpty())
            return {};
        const QKeyCombination combination = sequence[0];
        const QString key = QKeySequence(combination.key()).toString(QKeySequence::NativeText);
        QString modifiers = QKeySequence(combination).toString(QKeySequence::NativeText);
        modifiers.chop(key.size());
        QStringList names = modifiers.split(u'+', Qt::SkipEmptyParts);
        names.append(key);
        return names;
    }

#ifdef Q_OS_WIN
    Qt::KeyboardModifiers nativeModifiers(const QSet<quint32>& pressed) {
        Qt::KeyboardModifiers modifiers;
        if (pressed.contains(0x1d) || pressed.contains(0x11d))
            modifiers |= Qt::ControlModifier;
        if (pressed.contains(0x38) || pressed.contains(0x138))
            modifiers |= Qt::AltModifier;
        if (pressed.contains(0x2a) || pressed.contains(0x36))
            modifiers |= Qt::ShiftModifier;
        if (pressed.contains(0x15b) || pressed.contains(0x15c))
            modifiers |= Qt::MetaModifier;
        return modifiers;
    }

    QSet<int>& nativeIds() {
        static QSet<int> ids;
        return ids;
    }

    int reserveNativeId() {
        constexpr int maxId = 0xBFFF;
        static int next = 0;
        auto& ids = nativeIds();
        for (int attempt = 0; attempt < maxId; ++attempt) {
            next = next == maxId ? 1 : next + 1;
            if (!ids.contains(next)) {
                ids.insert(next);
                return next;
            }
        }
        return 0;
    }

    struct NativeKeys {
        unsigned int modifiers;
        unsigned int key;
    };

    std::optional<NativeKeys> nativeKeys(const QKeySequence& sequence) {
        if (sequence.count() != 1)
            return std::nullopt;
        const QKeyCombination combination = sequence[0];
        const auto modifiers = combination.keyboardModifiers();
        NativeKeys keys{MOD_NOREPEAT, 0};
        if (modifiers.testFlag(Qt::ControlModifier))
            keys.modifiers |= MOD_CONTROL;
        if (modifiers.testFlag(Qt::AltModifier))
            keys.modifiers |= MOD_ALT;
        if (modifiers.testFlag(Qt::ShiftModifier))
            keys.modifiers |= MOD_SHIFT;
        if (modifiers.testFlag(Qt::MetaModifier))
            keys.modifiers |= MOD_WIN;
        const int key = combination.key();
        // Windows virtual letters retain these values across keyboard layouts.
        if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) {
            keys.key = static_cast<unsigned int>(key);
        } else if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
            keys.key = VK_F1 + static_cast<unsigned int>(key - Qt::Key_F1);
        } else {
            switch (key) {
                case Qt::Key_Backspace:
                    keys.key = VK_BACK;
                    break;
                case Qt::Key_Tab:
                    keys.key = VK_TAB;
                    break;
                case Qt::Key_Backtab:
                    keys.key = VK_TAB;
                    keys.modifiers |= MOD_SHIFT;
                    break;
                case Qt::Key_Return:
                case Qt::Key_Enter:
                    keys.key = VK_RETURN;
                    break;
                case Qt::Key_Escape:
                    keys.key = VK_ESCAPE;
                    break;
                case Qt::Key_Insert:
                    keys.key = VK_INSERT;
                    break;
                case Qt::Key_Delete:
                    keys.key = VK_DELETE;
                    break;
                case Qt::Key_Pause:
                    keys.key = VK_PAUSE;
                    break;
                case Qt::Key_Print:
                    keys.key = VK_SNAPSHOT;
                    break;
                case Qt::Key_Clear:
                    keys.key = VK_CLEAR;
                    break;
                case Qt::Key_Home:
                    keys.key = VK_HOME;
                    break;
                case Qt::Key_End:
                    keys.key = VK_END;
                    break;
                case Qt::Key_Left:
                    keys.key = VK_LEFT;
                    break;
                case Qt::Key_Up:
                    keys.key = VK_UP;
                    break;
                case Qt::Key_Right:
                    keys.key = VK_RIGHT;
                    break;
                case Qt::Key_Down:
                    keys.key = VK_DOWN;
                    break;
                case Qt::Key_PageUp:
                    keys.key = VK_PRIOR;
                    break;
                case Qt::Key_PageDown:
                    keys.key = VK_NEXT;
                    break;
                case Qt::Key_Space:
                    keys.key = VK_SPACE;
                    break;
                case Qt::Key_CapsLock:
                    keys.key = VK_CAPITAL;
                    break;
                case Qt::Key_NumLock:
                    keys.key = VK_NUMLOCK;
                    break;
                case Qt::Key_ScrollLock:
                    keys.key = VK_SCROLL;
                    break;
                case Qt::Key_Menu:
                    keys.key = VK_APPS;
                    break;
                case Qt::Key_Help:
                    keys.key = VK_HELP;
                    break;
                case Qt::Key_VolumeDown:
                    keys.key = VK_VOLUME_DOWN;
                    break;
                case Qt::Key_VolumeMute:
                    keys.key = VK_VOLUME_MUTE;
                    break;
                case Qt::Key_VolumeUp:
                    keys.key = VK_VOLUME_UP;
                    break;
                case Qt::Key_MediaNext:
                    keys.key = VK_MEDIA_NEXT_TRACK;
                    break;
                case Qt::Key_MediaPrevious:
                    keys.key = VK_MEDIA_PREV_TRACK;
                    break;
                case Qt::Key_MediaStop:
                    keys.key = VK_MEDIA_STOP;
                    break;
                case Qt::Key_MediaPlay:
                case Qt::Key_MediaTogglePlayPause:
                    keys.key = VK_MEDIA_PLAY_PAUSE;
                    break;
                default:
                    if (key < Qt::Key_Exclam || key > 0xFFFF)
                        return std::nullopt;
                    QChar character(static_cast<ushort>(key));
                    if (character.isLetter())
                        character = character.toLower();
                    const SHORT mapped = VkKeyScanExW(character.unicode(), GetKeyboardLayout(0));
                    if (mapped == -1 || (HIBYTE(mapped) & ~7) != 0)
                        return std::nullopt;
                    keys.key = LOBYTE(mapped);
                    if (HIBYTE(mapped) & 1)
                        keys.modifiers |= MOD_SHIFT;
                    if (HIBYTE(mapped) & 2)
                        keys.modifiers |= MOD_CONTROL;
                    if (HIBYTE(mapped) & 4)
                        keys.modifiers |= MOD_ALT;
            }
        }
        return keys;
    }
#endif
} // namespace

Keybinds::Keybinds(QObject* parent)
    : QAbstractListModel(parent) {
    const QSettings settings;
    m_bindings.reserve(actionCount());
    for (int row = 0; row < actionCount(); ++row) {
        const auto action = static_cast<Action>(row);
        const QString key = settingsKey(action);
        const bool saved = settings.contains(key);
        auto sequence = saved ? QKeySequence::fromString(settings.value(key).toString(), QKeySequence::PortableText)
                              : defaultSequence(action);
        Binding binding{sequence, settings.value(key + QStringLiteral("/native")).toUInt()};
        if (!saved || (binding.nativeKey == 0 && sequence == defaultSequence(action)))
            binding = defaultBinding(action);
        const QString savedText = settings.value(key).toString();
        if (savedText.startsWith(QLatin1StringView("Mouse:"))) {
            binding = {};
            const auto parts = savedText.split(u':');
            bool validButton = false;
            bool validModifiers = false;
            const int button = parts.value(1).toInt(&validButton);
            const int modifiers = parts.value(2).toInt(&validModifiers);
            if (parts.size() == 3 && validButton && validModifiers && mouseButton(button) &&
                heldModifiers(modifiers) == Qt::KeyboardModifiers::fromInt(modifiers))
                binding = {{}, 0, static_cast<Qt::MouseButton>(button), heldModifiers(modifiers)};
        }
        if (action == Action::ToggleOverlayEdit && !saved && m_bindings.contains(binding))
            binding = {};
        m_bindings.append(binding);
    }
    m_nativeBindings.resize(m_bindings.size());
    m_enabled.fill(false, m_bindings.size());
    QCoreApplication::instance()->installEventFilter(this);
#ifdef Q_OS_WIN
    m_nativeEvents = std::make_unique<NativeKeybindEvents>(*this);
    QCoreApplication::instance()->installNativeEventFilter(m_nativeEvents.get());
#endif
}

Keybinds::~Keybinds() {
    setActive(false);
    if (auto* application = QCoreApplication::instance()) {
        application->removeEventFilter(this);
#ifdef Q_OS_WIN
        application->removeNativeEventFilter(m_nativeEvents.get());
#endif
    }
}

void Keybinds::retranslate() {
    if (!m_bindings.isEmpty())
        emit dataChanged(index(0), index(m_bindings.size() - 1), {KeysRole});
}

int Keybinds::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_bindings.size());
}

QVariant Keybinds::data(const QModelIndex& index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const auto action = static_cast<Action>(index.row());
    const Binding& binding = m_bindings.at(index.row());
    const QKeySequence& sequence = binding.sequence;
    switch (role) {
        case ActionRole:
            return index.row();
        case SequenceRole:
            return sequence.toString(QKeySequence::PortableText);
        case KeysRole:
            if (binding.button != Qt::NoButton) {
                auto names = keyNames(QKeySequence(QKeyCombination(binding.modifiers, Qt::Key_F1)));
                names.removeLast();
                names.append(tr("Mouse %1").arg(std::countr_zero(static_cast<unsigned int>(binding.button)) + 1));
                return names;
            }
            return keyNames(sequence);
        case CustomizedRole:
            return binding != defaultBinding(action);
        case GlobalRegisteredRole:
#ifdef Q_OS_WIN
            if (binding.nativeKey != 0 || (binding.button != Qt::NoButton && binding.button <= Qt::ForwardButton))
                return m_state == State::Active && m_inputWindow != nullptr;
#endif
            return m_nativeBindings.at(index.row()).id != 0;
    }
    return {};
}

QHash<int, QByteArray> Keybinds::roleNames() const {
    return {
        {ActionRole, "action"},
        {SequenceRole, "sequence"},
        {KeysRole, "keys"},
        {CustomizedRole, "customized"},
        {GlobalRegisteredRole, "globalRegistered"},
    };
}

bool Keybinds::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) {
#ifdef Q_OS_WIN
    if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG")
        return false;
    const auto* event = static_cast<MSG*>(message);
    if (event->message == WM_INPUT && m_state != State::Inactive && m_inputWindow &&
        event->hwnd == reinterpret_cast<HWND>(m_inputWindow->winId())) {
        RAWINPUT input{};
        UINT size = sizeof(input);
        const UINT bytes = GetRawInputData(reinterpret_cast<HRAWINPUT>(event->lParam),
                                           RID_INPUT,
                                           &input,
                                           &size,
                                           sizeof(RAWINPUTHEADER));
        if (bytes == static_cast<UINT>(-1) || bytes < sizeof(RAWINPUTHEADER))
            return false;
        if (input.header.dwType == RIM_TYPEMOUSE && bytes >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE)) {
            constexpr std::array buttons{Qt::LeftButton,
                                         Qt::RightButton,
                                         Qt::MiddleButton,
                                         Qt::BackButton,
                                         Qt::ForwardButton};
            for (unsigned int i = 0; i < buttons.size(); ++i) {
                if (input.data.mouse.usButtonFlags & (1u << (i * 2)))
                    if (m_state == State::Active)
                        triggerMouse(buttons[i], nativeModifiers(m_pressedKeys), true);
                if ((input.data.mouse.usButtonFlags & (1u << (i * 2 + 1))) && m_heldButton == buttons[i])
                    releasePushToTalk();
            }
        } else if (input.header.dwType == RIM_TYPEKEYBOARD && bytes >= offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD)) {
            const auto& keyboard = input.data.keyboard;
            const quint32 scan = (keyboard.Flags & RI_KEY_E1)
                                     ? MapVirtualKeyW(keyboard.VKey, MAPVK_VK_TO_VSC)
                                     : keyboard.MakeCode | ((keyboard.Flags & RI_KEY_E0) ? 0x100u : 0u);
            if (keyboard.Flags & RI_KEY_BREAK) {
                m_pressedKeys.remove(scan);
                const auto& pushToTalk = m_bindings.at(static_cast<int>(Action::PushToTalk));
                if (m_pushToTalkGlobal && m_pushToTalkHeld &&
                    (m_heldKey == scan ||
                     (pushToTalk.button != Qt::NoButton
                          ? pushToTalk.modifiers != nativeModifiers(m_pressedKeys)
                          : pushToTalk.sequence[0].keyboardModifiers() != nativeModifiers(m_pressedKeys))))
                    releasePushToTalk();
            } else if (scan != 0 && !m_pressedKeys.contains(scan)) {
                // Pause has no key-up packet and must not stay held.
                if (keyboard.VKey != VK_PAUSE)
                    m_pressedKeys.insert(scan);
                for (int row = 0; row < m_bindings.size(); ++row) {
                    const auto& binding = m_bindings.at(row);
                    if (m_state == State::Active && m_enabled.at(row) && binding.nativeKey == scan &&
                        binding.sequence[0].keyboardModifiers() == nativeModifiers(m_pressedKeys)) {
                        if (static_cast<Action>(row) == Action::PushToTalk)
                            pressPushToTalk(scan, Qt::NoButton, true);
                        else
                            emit triggered(static_cast<Action>(row));
                        break;
                    }
                }
            }
        }
        // Qt/DefWindowProc must release foreground raw-input resources.
        return false;
    }
    if (event->message == WM_INPUTLANGCHANGE) {
        updateGlobalShortcuts();
        return false;
    }
    if (event->message != WM_HOTKEY || m_state != State::Active)
        return false;
    for (int row = 0; row < m_nativeBindings.size(); ++row) {
        const auto& binding = m_nativeBindings.at(row);
        if (binding.id == 0 || event->wParam != static_cast<WPARAM>(binding.id) ||
            LOWORD(event->lParam) != (binding.modifiers & ~MOD_NOREPEAT) || HIWORD(event->lParam) != binding.key)
            continue;
        if (result)
            *result = 0;
        emit triggered(static_cast<Action>(row));
        return true;
    }
#else
    Q_UNUSED(eventType)
    Q_UNUSED(message)
    Q_UNUSED(result)
#endif
    return false;
}

void Keybinds::setActive(bool active) {
    if (active == (m_state != State::Inactive))
        return;
    const bool wasRecording = recording();
    releasePushToTalk();
    m_state = active ? State::Active : State::Inactive;
    updateGlobalShortcuts();
    if (wasRecording)
        emit recordingChanged();
}

bool Keybinds::recording() const { return m_state == State::Recording; }

void Keybinds::setRecording(bool recording) {
    if (m_state == State::Inactive || recording == this->recording())
        return;
    if (recording)
        releasePushToTalk();
    m_state = recording ? State::Recording : State::Active;
    updateGlobalShortcuts();
    emit recordingChanged();
}

bool Keybinds::globalShortcutsSupported() const {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

void Keybinds::updateGlobalShortcuts() {
    updateNativeInput();
#ifdef Q_OS_WIN
    QList<bool> previouslyRegistered;
    previouslyRegistered.reserve(m_nativeBindings.size());
    for (auto& binding : m_nativeBindings) {
        previouslyRegistered.append(binding.id != 0);
        if (binding.id == 0)
            continue;
        UnregisterHotKey(nullptr, binding.id);
        nativeIds().remove(binding.id);
        binding = {};
    }
    for (int row = 0; row < m_nativeBindings.size(); ++row) {
        auto& binding = m_nativeBindings[row];
        if (m_state == State::Active && static_cast<Action>(row) != Action::PushToTalk &&
            m_bindings.at(row).nativeKey == 0) {
            if (const auto keys = nativeKeys(m_bindings.at(row).sequence)) {
                const int id = reserveNativeId();
                if (id != 0 && RegisterHotKey(nullptr, id, keys->modifiers, keys->key)) {
                    binding = {id, keys->modifiers, keys->key};
                } else {
                    const auto error = GetLastError();
                    nativeIds().remove(id);
                    LOG_WARNING() << "[keybinds] could not register global shortcut for action " << row << ", error "
                                  << error;
                }
            }
        }
        if (previouslyRegistered.at(row) != (binding.id != 0)) {
            const auto changed = index(row);
            emit dataChanged(changed, changed, {GlobalRegisteredRole});
        }
    }
    if (m_inputWindow && !m_bindings.isEmpty())
        emit dataChanged(index(0), index(m_bindings.size() - 1), {GlobalRegisteredRole});
#endif
}

bool Keybinds::record(Action action, int key, int modifiers, quint32 nativeKey) {
    if (key == 0 || key == Qt::Key_unknown || key == Qt::Key_Escape ||
        (action == Action::PushToTalk && key == Qt::Key_Pause) || isModifierKey(key) || static_cast<int>(action) < 0 ||
        static_cast<int>(action) >= m_bindings.size())
        return false;
    bind(action, {QKeySequence(QKeyCombination(heldModifiers(modifiers), static_cast<Qt::Key>(key))), nativeKey});
#ifdef Q_OS_WIN
    if (recording() && nativeKey != 0 && key != Qt::Key_Pause)
        m_pressedKeys.insert(nativeKey);
#endif
    return true;
}

void Keybinds::unbind(Action action) { assign(action, {}); }

void Keybinds::reset(Action action) { bind(action, defaultBinding(action)); }

void Keybinds::resetAll() {
    beginResetModel();
    releasePushToTalk();
    QSettings().remove(QLatin1StringView(kGroup));
    for (int row = 0; row < m_bindings.size(); ++row) m_bindings[row] = defaultBinding(static_cast<Action>(row));
    endResetModel();
    updateGlobalShortcuts();
}

QKeySequence Keybinds::sequence(Action action) const {
    const auto row = static_cast<qsizetype>(action);
    return row >= 0 && row < m_bindings.size() ? m_bindings.at(row).sequence : QKeySequence();
}

QKeySequence Keybinds::defaultSequence(Action action) {
    switch (action) {
        case Action::ToggleMute:
            return QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M);
        case Action::ToggleDeafen:
        case Action::PushToTalk:
        case Action::Disconnect:
        case Action::PreviousServer:
        case Action::NextServer:
        case Action::CreateServer:
        case Action::OpenSettings:
            return {};
        case Action::ShowKeybinds:
            return QKeySequence(Qt::CTRL | Qt::Key_Slash);
        case Action::ToggleOverlayEdit:
            return QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O);
    }
    LOG_ERROR() << "[keybinds] unknown action" << static_cast<int>(action);
    return {};
}

bool Keybinds::Binding::operator==(const Binding& other) const {
    if (button != Qt::NoButton || other.button != Qt::NoButton)
        return button == other.button && modifiers == other.modifiers;
    if (nativeKey != 0 && other.nativeKey != 0)
        return nativeKey == other.nativeKey && sequence[0].keyboardModifiers() == other.sequence[0].keyboardModifiers();
    return sequence == other.sequence;
}

Keybinds::Binding Keybinds::defaultBinding(Action action) {
    // These are the three default physical positions, independent of the active layout.
#ifdef Q_OS_WIN
    constexpr std::array<quint32, 3> keys{0x32, 0x35, 0x18};
#elif defined(Q_OS_LINUX)
    constexpr std::array<quint32, 3> keys{58, 61, 32};
#elif defined(Q_OS_MACOS)
    constexpr std::array<quint32, 3> keys{47, 45, 32};
#else
    constexpr std::array<quint32, 3> keys{};
#endif
    quint32 key = 0;
    switch (action) {
        case Action::ToggleMute:
            key = keys[0];
            break;
        case Action::ShowKeybinds:
            key = keys[1];
            break;
        case Action::ToggleOverlayEdit:
            key = keys[2];
            break;
        case Action::ToggleDeafen:
        case Action::PushToTalk:
        case Action::Disconnect:
        case Action::PreviousServer:
        case Action::NextServer:
        case Action::CreateServer:
        case Action::OpenSettings:
            break;
    }
    return {defaultSequence(action), key};
}

void Keybinds::bind(Action action, const Binding& binding) {
    if (static_cast<int>(action) < 0 || static_cast<int>(action) >= m_bindings.size())
        return;
    if (!binding.sequence.isEmpty() || binding.button != Qt::NoButton) {
        for (int row = 0; row < m_bindings.size(); ++row) {
            if (row != static_cast<int>(action) && m_bindings.at(row) == binding)
                assign(static_cast<Action>(row), {});
        }
    }
    assign(action, binding);
}

void Keybinds::assign(Action action, const Binding& binding) {
    const auto row = static_cast<int>(action);
    if (row < 0 || row >= m_bindings.size())
        return;
    if (action == Action::PushToTalk)
        releasePushToTalk();
    m_bindings[row] = binding;
    updateGlobalShortcuts();
    QSettings settings;
    if (binding == defaultBinding(action))
        settings.remove(settingsKey(action));
    else
        settings.setValue(
            settingsKey(action),
            binding.button == Qt::NoButton
                ? binding.sequence.toString(QKeySequence::PortableText)
                : QStringLiteral("Mouse:%1:%2").arg(static_cast<int>(binding.button)).arg(binding.modifiers.toInt()));
    const QString nativeSettingsKey = settingsKey(action) + QStringLiteral("/native");
    if (binding.nativeKey != 0 && binding != defaultBinding(action))
        settings.setValue(nativeSettingsKey, binding.nativeKey);
    else
        settings.remove(nativeSettingsKey);
    const QModelIndex changed = index(row);
    emit dataChanged(changed, changed, {SequenceRole, KeysRole, CustomizedRole});
}

void Keybinds::setActionEnabled(Action action, bool enabled) {
    const int row = static_cast<int>(action);
    if (action == Action::PushToTalk && !enabled)
        releasePushToTalk();
    if (row >= 0 && row < m_enabled.size())
        m_enabled[row] = enabled;
}

bool Keybinds::recordMouse(Action action, int button, int modifiers) {
    if (!mouseButton(button) || static_cast<int>(action) < 0 || static_cast<int>(action) >= m_bindings.size())
        return false;
    bind(action, {{}, 0, static_cast<Qt::MouseButton>(button), heldModifiers(modifiers)});
    return true;
}

void Keybinds::triggerMouse(Qt::MouseButton button, Qt::KeyboardModifiers modifiers, bool global) {
    for (int row = 0; row < m_bindings.size(); ++row) {
        const auto& binding = m_bindings.at(row);
        if (m_enabled.at(row) && binding.button == button && binding.modifiers == heldModifiers(modifiers.toInt())) {
            if (static_cast<Action>(row) == Action::PushToTalk)
                pressPushToTalk(0, button, global);
            else
                emit triggered(static_cast<Action>(row));
            return;
        }
    }
}

void Keybinds::pressPushToTalk(quint32 key, Qt::MouseButton button, bool global) {
    if (m_pushToTalkHeld)
        return;
    m_pushToTalkHeld = true;
    m_heldKey = key;
    m_heldButton = button;
    m_pushToTalkGlobal = global;
    emit triggered(Action::PushToTalk);
}

void Keybinds::releasePushToTalk() {
    if (!m_pushToTalkHeld)
        return;
    m_pushToTalkHeld = false;
    m_heldKey = 0;
    m_heldButton = Qt::NoButton;
    m_pushToTalkGlobal = false;
    emit released(Action::PushToTalk);
}

bool Keybinds::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::ApplicationDeactivate || event->type() == QEvent::WindowDeactivate)
        releasePushToTalk();
    if (m_state == State::Recording &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        event->accept();
        if (event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            emit recordingKeyPressed(key->key(), heldModifiers(key->modifiers().toInt()).toInt(), nativeKey(*key));
        }
        return true;
    }
    if (m_state != State::Active)
        return false;
    if (event->type() == QEvent::MouseButtonRelease && watched == m_window) {
        if (m_heldButton == static_cast<QMouseEvent*>(event)->button())
            releasePushToTalk();
        return false;
    }
    if (event->type() == QEvent::KeyRelease) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (!m_pushToTalkGlobal && m_pushToTalkHeld) {
            const auto& binding = m_bindings.at(static_cast<int>(Action::PushToTalk));
            const auto modifiers =
                m_heldButton == Qt::NoButton ? binding.sequence[0].keyboardModifiers() : binding.modifiers;
            if ((m_heldButton == Qt::NoButton &&
                 m_heldKey == (nativeKey(*key) ? nativeKey(*key) : static_cast<quint32>(key->key()))) ||
                (isModifierKey(key->key()) && heldModifiers(key->modifiers().toInt()) != modifiers))
                releasePushToTalk();
        }
        return false;
    }
    const bool mainWindow = m_window && QGuiApplication::focusWindow() == m_window;
    if (event->type() == QEvent::MouseButtonPress && watched == m_window) {
        auto* mouse = static_cast<QMouseEvent*>(event);
#ifdef Q_OS_WIN
        if (m_inputWindow && mouse->button() <= Qt::ForwardButton)
            return false;
#endif
        if (mainWindow)
            triggerMouse(mouse->button(), mouse->modifiers());
        return false;
    }
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)
        return false;
    auto* key = static_cast<QKeyEvent*>(event);
    const Binding pressed{
        QKeySequence(QKeyCombination(heldModifiers(key->modifiers().toInt()), static_cast<Qt::Key>(key->key()))),
        nativeKey(*key)};
    for (int row = 0; row < m_bindings.size(); ++row) {
        const auto action = static_cast<Action>(row);
#ifdef Q_OS_WIN
        if (m_inputWindow && m_bindings.at(row).nativeKey != 0)
            continue;
#endif
        if (!m_enabled.at(row) || m_nativeBindings.at(row).id != 0 ||
            (!mainWindow && !(action == Action::ToggleOverlayEdit && QGuiApplication::focusWindow())) ||
            m_bindings.at(row).sequence.isEmpty() || m_bindings.at(row) != pressed)
            continue;
        event->accept();
        if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) {
            if (action == Action::PushToTalk)
                pressPushToTalk(pressed.nativeKey ? pressed.nativeKey : static_cast<quint32>(key->key()));
            else
                emit triggered(action);
        }
        return true;
    }
    return false;
}

void Keybinds::updateNativeInput() {
#ifdef Q_OS_WIN
    const bool needed =
        m_state != State::Inactive && std::ranges::any_of(m_bindings, [](const Binding& binding) {
            return binding.nativeKey != 0 || (binding.button != Qt::NoButton && binding.button <= Qt::ForwardButton);
        });
    if (needed == (m_inputWindow != nullptr))
        return;
    if (needed) {
        auto window = std::make_unique<QWindow>();
        const std::array devices{
            RAWINPUTDEVICE{0x01, 0x02, RIDEV_INPUTSINK, reinterpret_cast<HWND>(window->winId())},
            RAWINPUTDEVICE{0x01, 0x06, RIDEV_INPUTSINK, reinterpret_cast<HWND>(window->winId())},
        };
        if (RegisterRawInputDevices(devices.data(), static_cast<UINT>(devices.size()), sizeof(RAWINPUTDEVICE))) {
            m_inputWindow = std::move(window);
            constexpr std::array
                modifierKeys{VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU, VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN};
            constexpr std::array<quint32, 8> scans{0x1d, 0x11d, 0x38, 0x138, 0x2a, 0x36, 0x15b, 0x15c};
            for (std::size_t i = 0; i < modifierKeys.size(); ++i)
                if (GetAsyncKeyState(modifierKeys[i]) & 0x8000)
                    m_pressedKeys.insert(scans[i]);
        } else
            LOG_WARNING() << "[keybinds] could not register global input, error " << GetLastError();
    } else {
        const std::array devices{
            RAWINPUTDEVICE{0x01, 0x02, RIDEV_REMOVE, nullptr},
            RAWINPUTDEVICE{0x01, 0x06, RIDEV_REMOVE, nullptr},
        };
        if (!RegisterRawInputDevices(devices.data(), static_cast<UINT>(devices.size()), sizeof(RAWINPUTDEVICE)))
            LOG_WARNING() << "[keybinds] could not unregister global input, error " << GetLastError();
        m_inputWindow.reset();
        m_pressedKeys.clear();
    }
    if (!m_bindings.isEmpty())
        emit dataChanged(index(0), index(m_bindings.size() - 1), {GlobalRegisteredRole});
#endif
}
