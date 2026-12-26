pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.SleepBlocker sleepBlocker
    required property App.Tray tray
    required property App.OverlaySettings overlaySettings
    required property App.LanguageSettings languageSettings
    required property App.Messages messages
    required property App.Application application
    readonly property alias scale: scaleEntry
    readonly property alias language: languageEntry
    readonly property alias connectionServer: connectionServerEntry
    readonly property alias callProxy: callProxyEntry
    readonly property alias autoplay: autoplayEntry
    readonly property alias overlayEnabled: overlayEnabledEntry
    readonly property alias overlayMove: overlayMoveEntry
    readonly property alias overlayCorner: overlayCornerEntry
    readonly property alias overlaySpeakers: overlaySpeakersEntry
    readonly property alias awake: awakeEntry
    readonly property alias displays: displaysEntry
    readonly property alias notifications: notificationsEntry
    readonly property alias notificationCorner: notificationCornerEntry
    sectionId: "general"
    translationContext: "GeneralSettingsPage"
    titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "General")

    App.SettingsSearchEntry {
        id: scaleEntry
        key: "user.general.scale"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Interface scale")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Changes text and controls on this device. Applies immediately.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "appearance zoom size")
    }

    App.SettingsSearchEntry {
        id: languageEntry
        key: "user.general.language"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Application language")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Changes apply immediately.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "translation locale Russian English")
    }

    App.SettingsSearchEntry {
        id: connectionServerEntry
        key: "user.general.connection-server"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Connection server")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Automatic chooses an available server.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "network region automatic failover")
        included: definition.application?.serverSelectionAvailable ?? false
    }

    App.SettingsSearchEntry {
        id: callProxyEntry
        key: "user.general.call-proxy"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Proxy")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Use a proxy for calls only or for all of Driscord.")
        aliasesSource: Platform.isAndroid
            ? QT_TRANSLATE_NOOP("GeneralSettingsPage", "network voice audio video system SOCKS5 HTTP CONNECT UDP TCP saved profiles ping check latency timeout")
            : QT_TRANSLATE_NOOP("GeneralSettingsPage", "network voice audio video system SOCKS5 HTTP CONNECT UDP TCP VLESS REALITY Hysteria 2 hy2 saved profiles ping check latency timeout sing-box versions")
        included: !Platform.isWeb
    }

    App.SettingsSearchEntry {
        id: autoplayEntry
        key: "user.general.autoplay"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Automatically play GIFs and videos")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Load GIFs up to %1 MB and play one video at a time without sound while they are visible in the active window.")
        hintArgument: String(definition.messages.autoGifBytes / 1024 / 1024)
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "chat animation autoplay")
    }

    App.SettingsSearchEntry {
        id: overlayEnabledEntry
        key: "user.general.overlay-enabled"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Enable voice overlay")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Show call participants over other apps while Driscord is in the background. Clicks pass through to the app below. Use windowed or borderless games.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "voice participants overlay")
        included: Platform.supportsSeparateWindows
    }

    App.SettingsSearchEntry {
        id: overlayMoveEntry
        key: "user.general.overlay-move"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Move the overlay")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Drag anywhere in the overlay or resize its edges, then press Esc or Done. Default shortcut: Ctrl+Shift+O; change it in Keybinds.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "overlay edit resize")
        included: Platform.supportsSeparateWindows
    }

    App.SettingsSearchEntry {
        id: overlayCornerEntry
        key: "user.general.overlay-corner"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Position")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "The overlay follows Driscord's screen. Choosing a corner resets a dragged position.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "overlay position corner")
        included: Platform.supportsSeparateWindows
        availability: definition.overlaySettings.enabled ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("GeneralSettingsPage", QT_TRANSLATE_NOOP("GeneralSettingsPage", "Enable voice overlay first."))
    }

    App.SettingsSearchEntry {
        id: overlaySpeakersEntry
        key: "user.general.overlay-only-speakers"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Only show speakers")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Hide silent participants and show the overlay only while someone is speaking.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "overlay participants speaking")
        included: Platform.supportsSeparateWindows
        availability: definition.overlaySettings.enabled ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("GeneralSettingsPage", QT_TRANSLATE_NOOP("GeneralSettingsPage", "Enable voice overlay first."))
    }

    App.SettingsSearchEntry {
        id: awakeEntry
        key: "user.general.keep-awake"
        included: !Platform.isWeb
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Keep device awake")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "The device does not go to sleep while you are in a call.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "sleep power awake")
    }

    App.SettingsSearchEntry {
        id: displaysEntry
        key: "user.general.keep-displays-on"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Keep the displays on")
        hintSource: Platform.isWeb
            ? QT_TRANSLATE_NOOP("GeneralSettingsPage", "The screen stays on during a call while this tab is visible.")
            : QT_TRANSLATE_NOOP("GeneralSettingsPage", "The displays do not turn off while you are in a call, even without input.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "sleep display screen power")
        included: !Platform.isWeb || definition.sleepBlocker.available
        availability: Platform.isWeb || definition.sleepBlocker.keepAwake !== App.SleepBlocker.Off
            ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("GeneralSettingsPage", QT_TRANSLATE_NOOP("GeneralSettingsPage", "Keep device awake first."))
    }

    App.SettingsSearchEntry {
        id: notificationsEntry
        key: "user.general.notification-mode"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Message notifications")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Choose which messages create a popup and play a sound.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "notification popup sound")
        included: Platform.supportsSeparateWindows
    }

    App.SettingsSearchEntry {
        id: notificationCornerEntry
        key: "user.general.notification-corner"
        translationContext: "GeneralSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "Position")
        hintSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "The corner of the screen where notifications appear.")
        aliasesSource: QT_TRANSLATE_NOOP("GeneralSettingsPage", "notification position corner")
        included: Platform.supportsSeparateWindows
    }
}
