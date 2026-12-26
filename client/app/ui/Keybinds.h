#pragma once
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QVariant>
#include <QWindow>
#include <QtQml/qqmlregistration.h>
#include <memory>

class QAbstractNativeEventFilter;

class Keybinds : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QWindow* window MEMBER m_window)
    Q_PROPERTY(bool recording READ recording WRITE setRecording NOTIFY recordingChanged)
    Q_PROPERTY(bool globalShortcutsSupported READ globalShortcutsSupported CONSTANT)
public:
    enum class Action
    {
        ToggleMute,
        ToggleDeafen,
        Disconnect,
        PreviousServer,
        NextServer,
        CreateServer,
        OpenSettings,
        ShowKeybinds,
        ToggleOverlayEdit,
        PushToTalk,
    };
    Q_ENUM(Action)

    enum Role
    {
        ActionRole = Qt::UserRole + 1,
        SequenceRole,
        KeysRole,
        CustomizedRole,
        GlobalRegisteredRole,
    };

    explicit Keybinds(QObject* parent = nullptr);
    ~Keybinds() override;

    void retranslate();
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result);
    bool eventFilter(QObject* watched, QEvent* event) override;
    Q_INVOKABLE void setActionEnabled(Keybinds::Action action, bool enabled);

    void setActive(bool active);
    bool recording() const;
    void setRecording(bool recording);
    bool globalShortcutsSupported() const;

    Q_INVOKABLE bool record(Keybinds::Action action, int key, int modifiers, quint32 nativeKey = 0);
    Q_INVOKABLE bool recordMouse(Keybinds::Action action, int button, int modifiers);
    Q_INVOKABLE void unbind(Keybinds::Action action);
    Q_INVOKABLE void reset(Keybinds::Action action);
    Q_INVOKABLE void resetAll();

    QKeySequence sequence(Action action) const;
    static QKeySequence defaultSequence(Action action);

signals:
    void triggered(Keybinds::Action action);
    void released(Keybinds::Action action);
    void recordingChanged();
    void recordingKeyPressed(int key, int modifiers, quint32 nativeKey);

private:
    enum class State
    {
        Inactive,
        Active,
        Recording
    };

    struct NativeBinding {
        int id = 0;
        unsigned int modifiers = 0;
        unsigned int key = 0;
    };

    struct Binding {
        QKeySequence sequence;
        quint32 nativeKey = 0;
        Qt::MouseButton button = Qt::NoButton;
        Qt::KeyboardModifiers modifiers = Qt::NoModifier;
        bool operator==(const Binding& other) const;
    };

    static Binding defaultBinding(Action action);
    void bind(Action action, const Binding& binding);
    void assign(Action action, const Binding& binding);
    void triggerMouse(Qt::MouseButton button, Qt::KeyboardModifiers modifiers, bool global = false);
    void pressPushToTalk(quint32 key, Qt::MouseButton button = Qt::NoButton, bool global = false);
    void releasePushToTalk();
    void updateGlobalShortcuts();
    void updateNativeInput();

    QList<Binding> m_bindings;
    QList<bool> m_enabled;
    QPointer<QWindow> m_window;
#ifdef Q_OS_WIN
    std::unique_ptr<QWindow> m_inputWindow;
    QSet<quint32> m_pressedKeys;
#endif
    QList<NativeBinding> m_nativeBindings;
    std::unique_ptr<QAbstractNativeEventFilter> m_nativeEvents;
    State m_state = State::Inactive;
    quint32 m_heldKey = 0;
    Qt::MouseButton m_heldButton = Qt::NoButton;
    bool m_pushToTalkHeld = false;
    bool m_pushToTalkGlobal = false;
};
