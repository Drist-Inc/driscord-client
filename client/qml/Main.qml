pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ApplicationWindow {
    id: root

    required property App.Application application
    required property App.Notices notices
    required property App.AuthManager authManager
    required property App.Audio audio
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.UpdateManager updateManager
    required property App.LogExporter logExporter
    required property App.Tray tray
    required property App.AvatarTint avatarTint
    required property App.Keybinds keybinds
    required property App.SleepBlocker sleepBlocker
    required property App.OverlaySettings overlaySettings
    required property App.LanguageSettings languageSettings
    property size initialDesktopSize: Qt.size(-1, -1)
    readonly property bool windowVisible: root.visible && root.visibility !== Window.Minimized
    readonly property bool startupUpdateVisible: root.application.screen !== App.Application.Main
        && (root.updateManager.startupPending || root.updateManager.updateRequired)

    objectName: "mainWindow"
    visible: true
    width: Platform.isMobile ? Screen.width : initialDesktopSize.width > 0 ? Math.max(minimumWidth, initialDesktopSize.width) : 1100
    height: Platform.isMobile ? Screen.height : initialDesktopSize.height > 0 ? Math.max(minimumHeight, initialDesktopSize.height) : 700
    minimumWidth: Platform.isMobile ? 0 : 1061
    minimumHeight: Platform.isMobile ? 0 : 500
    visibility: Platform.isMobile ? Window.Maximized : Window.Windowed
    title: Qt.application.organization === "driscord-testing" ? qsTr("Driscord Testing") : qsTr("Driscord")

    color: Theme.bgTertiary

    Binding {
        target: Theme
        property: "uiScale"
        value: root.application.uiScale
    }
    Binding {
        target: Theme
        property: "catalog"
        value: root.application.appearance.catalog
    }
    Binding {
        target: Theme
        property: "catalogLanguage"
        value: root.languageSettings.language
    }
    Binding {
        target: Theme
        property: "softwareRendering"
        value: root.application.softwareRendering
    }

    property var _savedThemeState: null
    property bool _usePaletteBufferA: true
    property int _appliedPaletteRevision: -1

    Palette { id: paletteBufferA }
    Palette { id: paletteBufferB }

    function syncThemeFromAppearance(): void {
        const source = root.application.appearance;
        Theme.applyAppearance(source.values, source.paletteBase, source.palette);
    }

    function syncWindowPalette(): void {
        if (root._appliedPaletteRevision === Theme.paletteRevision)
            return;
        root._appliedPaletteRevision = Theme.paletteRevision;
        // Populate an unconnected Palette buffer so all 21 roles propagate in a
        // single QQuickApplicationWindowPrivate::updateChildrenPalettes() pass.
        const next = root._usePaletteBufferA ? paletteBufferA : paletteBufferB;
        root._usePaletteBufferA = !root._usePaletteBufferA;
        next.window = Theme.popup;
        next.windowText = Theme.textNormal;
        next.base = Theme.bgTertiary;
        next.alternateBase = Theme.bgSecondary;
        next.text = Theme.textNormal;
        next.placeholderText = Theme.textDim;
        next.button = Theme.neutral;
        next.buttonText = Theme.textStrong;
        next.brightText = Theme.textOnAccent;
        next.light = Theme.neutralHover;
        next.midlight = Theme.bgSelected;
        next.mid = Theme.divider;
        next.dark = Theme.popupBorder;
        next.shadow = Theme.bgDeepest;
        next.highlight = Theme.brand;
        next.highlightedText = Theme.textOnAccent;
        next.accent = Theme.brand;
        next.toolTipBase = Theme.popup;
        next.toolTipText = Theme.textStrong;
        next.link = Theme.link;
        next.linkVisited = Theme.link;
        root.palette = next;
    }

    Connections {
        target: root.application.appearance
        function onValuesChanged() { root.syncThemeFromAppearance(); }
        function onPaletteChanged() { root.syncThemeFromAppearance(); }
    }

    Connections {
        target: Theme
        function onPaletteRevisionChanged() { root.syncWindowPalette(); }
    }

    Component.onCompleted: {
        root._savedThemeState = Theme.captureAppearanceState();
        root.syncThemeFromAppearance();
        root.syncWindowPalette();
        root.keepSession();
    }
    Component.onDestruction: {
        if (root._savedThemeState)
            Theme.restoreAppearanceState(root._savedThemeState);
    }
    onClosing: (close) => {
        if (Platform.isMobile) {
            const screen = loader.item as MainScreen;
            if (screen && screen.handleBack()) {
                close.accepted = false
                return
            }
        }
        if (Platform.isAndroid && root.application.backgroundCall()) {
            close.accepted = false
            return
        }
        if (root.tray.available) {
            close.accepted = false
            root.hide()
            root.audio.stopMicrophoneTest()
        } else {
            Qt.quit()
        }
    }

    Connections {
        target: root.tray
        function onShowRequested() { root.bringBack() }
        function onUpdatesRequested() { root.bringBack() }
    }

    Connections {
        target: root.application
        function onSessionChanged() { root.keepSession() }
        function onShowRequested() { root.bringBack() }
        function onCallRequested() {
            const screen = loader.item as MainScreen;
            if (screen)
                screen.showConversation();
            root.bringBack();
        }
    }

    Loader {
        id: startupProxyDialogLoader
        active: false
        onLoaded: (item as CallProxyDialog)?.open()
        sourceComponent: CallProxyDialog {
            application: root.application
            onClosed: startupProxyDialogLoader.active = false
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Banner {
            objectName: "errorBanner"
            color: root.notices.kind === App.Notices.Kind.Info ? Theme.brand : Theme.red
            visible: text !== ""
            text: root.notices.text
            Layout.fillWidth: true
            onActivated: root.notices.dismiss()
        }

        Banner {
            objectName: "cachedSessionBanner"
            visible: loader.session !== null && loader.session.restoring && !root.authManager.authPending
            color: Theme.brand
            text: qsTr("Showing saved data. Click to sign in.")
            onActivated: root.application.signIn()
            Layout.fillWidth: true
        }

        Loader {
            id: loader
            objectName: "screenLoader"
            property App.Session session: null
            sourceComponent: root.application.screen === App.Application.Login || root.startupUpdateVisible ? loginScreen
                           : root.application.screen === App.Application.Main && loader.session !== null ? mainScreen
                           : null
            Layout.fillWidth: true
            Layout.fillHeight: true

            IconButton {
                id: loginProxyButton
                objectName: "loginProxyButton"
                z: 1
                visible: !Platform.isWeb && root.application.screen !== App.Application.Main
                width: height
                height: Platform.isMobile ? Theme.touchTarget : Theme.controlHeight
                background: Rectangle {
                    radius: Theme.cornerRadius(Theme.radiusControl)
                    color: loginProxyButton.hovered || loginProxyButton.down ? Theme.bgSelected : Theme.bgTertiary
                    border.width: Theme.classicChrome ? 0 : 1
                    border.color: loginProxyButton.visualFocus ? Theme.focusRing : Theme.bgSelected

                    ClassicBevel {
                        anchors.fill: parent
                        visible: Theme.classicChrome
                        raised: !loginProxyButton.down
                        focused: loginProxyButton.visualFocus
                    }
                }
                icon.source: "qrc:/icons/proxy.svg"
                iconColor: root.application.callProxySettings.needsCredentials
                    || root.application.callProxySettings.type === "invalid" ? Theme.dangerText : Theme.textNormal
                Accessible.name: ToolTip.text
                ToolTip.text: qsTranslate("GeneralSettingsPage", "Proxy")
                ToolTip.visible: hovered || visualFocus
                anchors {
                    right: parent.right
                    top: parent.top
                    topMargin: Theme.space16 + loader.SafeArea.margins.top
                    rightMargin: Theme.space16 + loader.SafeArea.margins.right
                }
                onClicked: startupProxyDialogLoader.active = true
            }
        }

        Item {
            id: updateFeedback
            readonly property bool rolledBack: root.updateManager.rolledBackVersion !== ""
            readonly property string version: rolledBack ? root.updateManager.rolledBackVersion
                                                         : root.updateManager.installedUpdateVersion
            readonly property string feedbackKey: (rolledBack ? "rollback/" : "installed/") + version
            property string dismissedKey: ""
            objectName: "startupUpdateFeedback"
            visible: !root.startupUpdateVisible && root.application.screen !== App.Application.Restoring
                     && version !== "" && feedbackKey !== dismissedKey
            Layout.fillWidth: true
            implicitHeight: feedbackCard.height + Theme.space24

            Timer {
                interval: 5000
                running: updateFeedback.visible && !updateFeedback.rolledBack
                onTriggered: updateFeedback.dismissedKey = updateFeedback.feedbackKey
            }

            Rectangle {
                id: feedbackCard
                width: Math.min(Theme.dp(420), Math.max(0, parent.width - Theme.space32))
                height: feedbackContent.implicitHeight + 2 * Theme.space12
                anchors.centerIn: parent
                radius: Theme.radiusSurface
                color: Theme.bgSecondary
                border.color: Theme.popupBorder
                border.width: Theme.popupOutlineWidth

                RowLayout {
                    id: feedbackContent
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.top
                        margins: Theme.space12
                    }
                    spacing: Theme.space8

                    IconBox {
                        size: Theme.space16
                        source: updateFeedback.rolledBack ? "qrc:/icons/rotate-left.svg" : "qrc:/icons/check.svg"
                        color: updateFeedback.rolledBack ? Theme.yellow : Theme.green
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space4

                        Text {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.textStrong
                            font.pixelSize: Theme.fontBody
                            Accessible.role: Accessible.AlertMessage
                            text: updateFeedback.rolledBack
                                ? qsTr("Restored version %1").arg(root.updateManager.currentVersion)
                                : qsTr("Client updated to %1").arg(updateFeedback.version)
                        }
                        Text {
                            visible: updateFeedback.rolledBack
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            text: qsTr("Version %1 could not start.").arg(updateFeedback.version)
                        }
                        DiscordButton {
                            visible: updateFeedback.rolledBack
                            compact: true
                            Layout.minimumWidth: 0
                            variant: "neutral"
                            text: qsTr("Open updates")
                            onClicked: {
                                const login = loader.item as LoginScreen;
                                const main = loader.item as MainScreen;
                                if (login)
                                    login.openUpdateSettings();
                                else if (main)
                                    main.openUpdateSettings();
                                updateFeedback.dismissedKey = updateFeedback.feedbackKey;
                            }
                        }
                    }

                    IconButton {
                        Layout.alignment: Qt.AlignTop
                        implicitWidth: Theme.space24
                        implicitHeight: Theme.space24
                        icon.source: "qrc:/icons/x.svg"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTranslate("LoginScreen", "Close")
                        Accessible.name: ToolTip.text
                        onClicked: updateFeedback.dismissedKey = updateFeedback.feedbackKey
                    }
                }
            }
        }
    }

    Component {
        id: loginScreen
        LoginScreen {
            proxyButtonWidth: loginProxyButton.visible ? loginProxyButton.width : 0
            authManager: root.authManager
            application: root.application
            updateManager: root.updateManager
        }
    }
    Component {
        id: mainScreen
        MainScreen {
            authManager: root.authManager
            audio: root.audio
            media: root.media
            videoSinks: root.videoSinks
            updateManager: root.updateManager
            logExporter: root.logExporter
            tray: root.tray
            avatarTint: root.avatarTint
            keybinds: root.keybinds
            sleepBlocker: root.sleepBlocker
            overlaySettings: root.overlaySettings
            languageSettings: root.languageSettings
            application: root.application
            session: loader.session
            pendingInvite: root.application.pendingInvite
            onInvitePresented: root.application.clearPendingInvite()
        }
    }

    Item {
        id: inlineNotifications
        anchors.fill: parent
        visible: Platform.isWeb || root.tray.prefersInlineNotifications
        z: 1000
    }

    MessageNotifications {
        objectName: "messageNotifications"
        tray: root.tray
        avatarTint: root.avatarTint
        screen: root.screen
        inlineParent: (Platform.isWeb || root.tray.prefersInlineNotifications) ? inlineNotifications : null
    }

    BusyIndicator {
        objectName: "sessionRestoreIndicator"
        anchors.centerIn: parent
        visible: root.application.screen === App.Application.Restoring && !root.startupUpdateVisible
        running: visible && root.windowVisible
    }

    function keepSession() {
        if (root.application.session)
            loader.session = root.application.session
    }

    function bringBack() {
        if (root.visibility === Window.Minimized)
            root.showNormal()
        else
            root.show()
        root.raise()
        root.requestActivate()
    }

}
