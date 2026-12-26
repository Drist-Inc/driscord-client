pragma ComponentBehavior: Bound
import QtQuick
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.AvatarTint avatarTint
    required property App.Profile profile
    required property App.Messages messages
    required property App.Directory directory
    readonly property alias avatar: avatarEntry
    readonly property alias displayName: displayNameEntry
    readonly property alias username: usernameEntry
    readonly property alias email: emailEntry
    readonly property alias password: passwordEntry
    readonly property alias tag: tagEntry
    readonly property alias blocked: blockedEntry
    readonly property alias telegram: telegramEntry
    sectionId: "account"
    translationContext: "SettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Account")

    App.SettingsSearchEntry {
        id: avatarEntry
        key: "user.account.avatar"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Avatar")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "profile picture crop image")
    }


    App.SettingsSearchEntry {
        id: displayNameEntry
        key: "user.account.display-name"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Display name")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "account nickname name")
    }

    App.SettingsSearchEntry {
        id: usernameEntry
        key: "user.account.username"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Username")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "account login username")
    }

    App.SettingsSearchEntry {
        id: emailEntry
        key: "user.account.email"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Email")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "account email")
    }

    App.SettingsSearchEntry {
        id: passwordEntry
        key: "user.account.password"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Change password")
    }

    App.SettingsSearchEntry {
        id: tagEntry
        key: "user.account.server-tag"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Server tag")
        hintSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Choose one server tag to show beside your name. You can change or clear it at any time.")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "membership server tag")
        availability: !definition.profile.serverTagSaving ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: blockedEntry
        key: "user.account.blocked-users"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Blocked users")
        hintSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "You haven't blocked anyone.")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "privacy block unblock users")
    }

    App.SettingsSearchEntry {
        id: telegramEntry
        key: "user.account.telegram"
        translationContext: "AccountSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Telegram")
        hintSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Message the bot in private: /login username password")
        aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "telegram link bot account")
    }
}
