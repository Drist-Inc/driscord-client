pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Keybinds keybinds
    property bool mobile: Platform.isMobile
    sectionId: "keybinds"
    translationContext: "KeybindsSettingsPage"
    titleSource: QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Keybinds")
    property Instantiator actions: Instantiator {
        model: definition.keybinds
        delegate: App.SettingsSearchEntry {
            required property int action
            key: "user.keybinds/" + action
            translationContext: "KeybindsSettingsPage"
            titleSource: definition.labelSource(action)
            hintSource: QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Click a shortcut to record it; use Remove or Reset to clear or restore it. Esc cancels recording.")
            aliasesSource: QT_TRANSLATE_NOOP("KeybindsSettingsPage", "keyboard shortcut hotkey record clear reset binding")
            included: !definition.mobile
        }
        onObjectAdded: (index, object) => definition.addEntry(object)
        onObjectRemoved: (index, object) => definition.removeEntry(object)
    }
    function entryFor(action: int): App.SettingsSearchEntry {
        for (const entry of definition.entries) {
            if (entry.key === "user.keybinds/" + action)
                return entry;
        }
        return null;
    }
    function labelSource(action: int): string {
        switch (action) {
        case App.Keybinds.ToggleMute:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Toggle mute");
        case App.Keybinds.PushToTalk:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Push to talk");
        case App.Keybinds.ToggleDeafen:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Toggle deafen");
        case App.Keybinds.Disconnect:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Disconnect from voice");
        case App.Keybinds.PreviousServer:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Previous server");
        case App.Keybinds.NextServer:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Next server");
        case App.Keybinds.CreateServer:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Create a server");
        case App.Keybinds.OpenSettings:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Open settings");
        case App.Keybinds.ShowKeybinds:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Show keybinds");
        case App.Keybinds.ToggleOverlayEdit:
            return QT_TRANSLATE_NOOP("KeybindsSettingsPage", "Edit voice overlay");
        }
        return "";
    }
}
