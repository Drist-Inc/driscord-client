pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    property alias searchModel: settingsSearchModel
    property alias searchSession: settingsSearchSession
    App.SettingsSearchModel {
        id: settingsSearchModel
        languageSettings: root.languageSettings
        contextKey: "user/" + root.profile.id
        sections: [accountDefinition, profileAppearanceDefinition, generalDefinition, audioDefinition, videoDefinition.cameraBackground,
            videoDefinition, keybindsDefinition, advancedDefinition, spacesDefinition, appearanceDefinition]
    }
    SettingsSearchSession {
        id: settingsSearchSession
        model: settingsSearchModel
        currentSectionId: root.sectionIds[root.currentPage] ?? ""
        onRouteRequested: (entry, generation) => {
            for (const section of settingsSearchModel.sections) {
                if (section.entries.indexOf(entry) < 0)
                    continue;
                const page = root.sectionIds.indexOf(section.sectionId);
                if (page < 0 || root.navigationPages.indexOf(page) < 0)
                    return;
                root.currentPage = page;
                settingsSearchSession.resume(generation);
                return;
            }
        }
    }
    readonly property var sectionIds: ["account", "general", "audio", "video", "keybinds", "advanced", "spaces", "appearance", "profile-appearance"]
    AccountSettingsSearchDefinition {
        id: accountDefinition
        avatarTint: root.avatarTint
        profile: root.profile
        messages: root.messages
        directory: root.directory
    }
    App.SettingsSearchSection {
        id: profileAppearanceDefinition
        sectionId: "profile-appearance"
        translationContext: "ProfileAppearanceDialog"
        titleSource: QT_TRANSLATE_NOOP("ProfileAppearanceDialog", "Profile appearance")
        App.SettingsSearchEntry {
            id: profileBannerEntry
            key: "user.account.profile-banner"
            translationContext: "AccountSettingsPage"
            titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Profile banner")
        }
        App.SettingsSearchEntry {
            id: profileCosmeticsEntry
            key: "user.profile-appearance.customize"
            translationContext: "AccountSettingsPage"
            titleSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "Customize profile")
            aliasesSource: QT_TRANSLATE_NOOP("AccountSettingsPage", "profile appearance avatar frame effect display name font")
        }
    }
    GeneralSettingsSearchDefinition {
        id: generalDefinition
        sleepBlocker: root.sleepBlocker
        tray: root.tray
        overlaySettings: root.overlaySettings
        languageSettings: root.languageSettings
        messages: root.messages
        application: root.application
    }
    AudioSettingsSearchDefinition {
        id: audioDefinition
        inCall: root.inCall
        audio: root.audio
        activities: root.activities
    }
    VideoSettingsSearchDefinition {
        id: videoDefinition
        media: root.media
    }
    KeybindsSettingsSearchDefinition {
        id: keybindsDefinition
        keybinds: root.keybinds
        mobile: root.mobile
    }
    UpdateSettingsSearchDefinition {
        id: advancedDefinition
        updateManager: root.updateManager
        logExporter: root.logExporter
    }
    SpacesSearchDefinition {
        id: spacesDefinition
        directory: root.directory
        spaceScene: root.spaceScene
    }
    App.SettingsSearchSection {
        id: appearanceDefinition
        sectionId: "appearance"
        translationContext: "SettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Client appearance")
        App.SettingsSearchEntry {
            id: themeEntry
            key: "user.appearance.theme"
            translationContext: "AppearanceControls"
            titleSource: QT_TRANSLATE_NOOP("AppearanceControls", "Theme editor")
            aliasesSource: QT_TRANSLATE_NOOP("AppearanceControls", "appearance wallpaper theme palette accent high contrast compact layout reduce motion")
        }
    }
    component SpacesSearchDefinition: App.SettingsSearchSection {
        id: definition
        required property App.Directory directory
        required property App.SpaceScene spaceScene
        readonly property alias monitor: monitorEntry
        readonly property alias movement: movementEntry
        readonly property alias voice: voiceEntry
        sectionId: "spaces"
        translationContext: "SettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Spaces")
        App.SettingsSearchEntry {
            id: monitorEntry
            key: "user.spaces.monitor-playback"
            translationContext: "SettingsDialog"
            titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Play videos on monitors")
            hintSource: QT_TRANSLATE_NOOP("SettingsDialog", "Show moving previews and live video on Space monitors. When off, screens stay white and can still be clicked to open their viewer.")
            aliasesSource: QT_TRANSLATE_NOOP("SettingsDialog", "space monitor video playback preview")
            included: definition.directory.spacesEnabled
        }
        App.SettingsSearchEntry {
            id: movementEntry
            key: "user.spaces.movement"
            translationContext: "SettingsDialog"
            titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Avatar movement")
            hintSource: QT_TRANSLATE_NOOP("SettingsDialog", "Choose how you move between cells in a Space.")
            aliasesSource: QT_TRANSLATE_NOOP("SettingsDialog", "space avatar movement cells")
            included: definition.directory.spacesEnabled
        }
        App.SettingsSearchEntry {
            id: voiceEntry
            key: "user.spaces.auto-join-voice"
            translationContext: "SettingsDialog"
            titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Automatically join room voice chats")
            hintSource: QT_TRANSLATE_NOOP("SettingsDialog", "Join voice when entering a room. You can always join or leave manually.")
            aliasesSource: QT_TRANSLATE_NOOP("SettingsDialog", "space room voice auto join")
            included: definition.directory.spacesEnabled
        }
    }

    required property App.AuthManager authManager
    required property App.Audio audio
    required property App.Activities activities
    required property App.Media media
    required property App.UpdateManager updateManager
    required property App.LogExporter logExporter
    required property App.AvatarTint avatarTint
    required property App.Keybinds keybinds
    required property App.SleepBlocker sleepBlocker
    required property App.Tray tray
    required property App.OverlaySettings overlaySettings
    required property App.LanguageSettings languageSettings
    required property App.Application application

    required property App.Profile profile
    required property App.Messages messages
    required property App.SpaceScene spaceScene
    required property App.Directory directory
    property bool inCall: false

    property bool mobile: Platform.isMobile
    property bool deferContent: false
    property bool contentLoaded: false
    property int unloadDelayMs: 5000
    property int currentPage: mobile ? -1 : 0
    readonly property int keybindsPage: 4
    readonly property int advancedPage: 5
    readonly property int profileAppearancePage: root.sectionIds.indexOf("profile-appearance")
    readonly property var profilePages: [0, root.profileAppearancePage]
    readonly property int navigationWidth: Theme.dp(224)
    readonly property bool compactLayout: root.width < Theme.dp(700)
    readonly property var pageTitles: [qsTr("Account"), qsTr("General"), qsTr("Audio"), qsTr("Video"),
        qsTr("Keybinds"), qsTr("Advanced"), qsTr("Spaces"), qsTr("Client appearance"),
        qsTranslate("ProfileAppearanceDialog", "Profile appearance")]
    readonly property var navigationPages: root.profilePages.concat(root.sectionIds.map((section, index) => index).filter(page =>
        !root.profilePages.includes(page) && (!root.mobile || page !== root.keybindsPage) && (page !== 6 || root.directory.spacesEnabled)))
    readonly property real mobileTopInset: root.mobile && Overlay.overlay ? Overlay.overlay.SafeArea.margins.top : 0
    readonly property real mobileBottomInset: root.mobile && Overlay.overlay ? Overlay.overlay.SafeArea.margins.bottom : 0
    // Keep the bevel outside the full-width header, pages and footer.
    readonly property int frameInset: Theme.classicChrome && !root.mobile ? (Theme.classicHalfLife ? -1 : -2) : 0

    title: qsTr("Settings")
    preferredWidth: Overlay.overlay ? Math.min(Theme.dp(1440), Math.round(Overlay.overlay.width * 0.84)) : 920
    preferredHeight: Overlay.overlay ? Math.min(Theme.dp(1040), Math.round(Overlay.overlay.height * 0.92)) : 640
    width: Overlay.overlay
        ? (root.mobile ? Overlay.overlay.width : Math.max(1, Math.min(root.preferredWidth, Overlay.overlay.width - Theme.space32)))
        : root.preferredWidth
    height: Overlay.overlay
        ? (root.mobile ? Overlay.overlay.height : Math.max(1, Math.min(root.preferredHeight, Overlay.overlay.height - Theme.space32)))
        : root.preferredHeight
    margins: root.mobile ? 0 : -1
    topInset: root.frameInset
    bottomInset: root.frameInset
    leftInset: root.frameInset
    rightInset: root.frameInset
    padding: 0
    topPadding: 0
    bottomPadding: root.mobileBottomInset
    closePolicy: (settingsSearchSession.hasQuery() ? Popup.NoAutoClose : Popup.CloseOnEscape) | Popup.CloseOnPressOutside
    Shortcut {
        sequence: "Ctrl+F"
        enabled: root.visible
        onActivated: searchField.focusQuery()
    }

    header: Rectangle {
        implicitHeight: (root.mobile ? Math.max(Theme.navigationHeaderHeight, Theme.touchTarget) : Theme.navigationHeaderHeight) + root.mobileTopInset
        color: Theme.bgPrimary
        radius: root.mobile ? 0 : Theme.cornerRadius(Theme.radiusSurface)
        bottomLeftRadius: 0
        bottomRightRadius: 0
        RowLayout {
            anchors {
                fill: parent
                topMargin: root.mobileTopInset
                leftMargin: root.mobile ? Theme.space4 : Theme.space8
                rightMargin: Theme.space16
            }
            spacing: root.mobile ? Theme.space4 : Theme.space8
            IconButton {
                objectName: "mobileSettingsBack"
                visible: root.mobile
                implicitWidth: Theme.touchTarget
                implicitHeight: Theme.touchTarget
                icon.source: "qrc:/icons/arrow-left.svg"
                Accessible.name: root.currentPage < 0 ? qsTr("Back to chats") : qsTr("Back to settings")
                onClicked: root.handleBack()
            }
            Text {
                textFormat: Text.PlainText
                text: root.mobile && root.currentPage >= 0 ? root.pageTitles[root.currentPage] : root.title
                color: Theme.textStrong
                font {
                    pixelSize: Theme.fontTitle
                    weight: Font.DemiBold
                }
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.leftMargin: root.mobile ? 0 : Theme.space16
            }
        }
        Divider {
            anchors {
                left: parent.left
                right: parent.right
                bottom: parent.bottom
            }
        }
    }

    footer: Rectangle {
        visible: !root.mobile
        implicitHeight: Theme.controlHeight + Theme.space32
        color: Theme.bgSecondary
        radius: Theme.cornerRadius(Theme.radiusSurface)
        topLeftRadius: 0
        topRightRadius: 0

        Divider {
            anchors {
                top: parent.top
                left: parent.left
                right: parent.right
                leftMargin: Theme.space16
                rightMargin: Theme.space16
            }
        }

        RowLayout {
            anchors {
                fill: parent
                margins: Theme.space16
            }
            spacing: Theme.space32

            DiscordButton {
                objectName: "settingsLogoutButton"
                text: qsTr("Log Out")
                variant: "danger"
                Layout.preferredWidth: root.compactLayout ? implicitWidth : root.navigationWidth - Theme.space32
                onClicked: {
                    root.close();
                    root.authManager.logout();
                }
            }
            DiscordButton {
                objectName: "keybindsResetAllButton"
                visible: !Platform.isMobile && root.currentPage === root.keybindsPage && !root.compactLayout
                text: qsTr("Reset all to defaults")
                variant: "neutral"
                onClicked: pagesLoader.resetKeybinds()
            }
            Item {
                Layout.fillWidth: true
            }
            DiscordButton {
                objectName: "settingsCloseButton"
                text: qsTr("Close")
                variant: "neutral"
                onClicked: root.accept()
            }
        }
    }

    Timer {
        id: unloadTimer
        interval: root.unloadDelayMs
        repeat: false
        onTriggered: {
            if (!root.visible && !root.opened)
                root.contentLoaded = false;
        }
    }

    onVisibleChanged: {
        if (visible) {
            unloadTimer.stop();
            contentLoaded = true;
        } else if (root.deferContent && contentLoaded) {
            unloadTimer.restart();
        }
    }
    onOpened: {
        unloadTimer.stop();
        root.audio.refreshAudioDevices();
        root.application?.appearance?.refreshCatalog();
        pagesLoader.resetVideo();
        root.advancedShown();
    }
    onAboutToHide: settingsSearchSession.cancelPending()
    onClosed: {
        settingsSearchSession.clear();
        if (root.mobile)
            root.currentPage = -1;
        if (root.deferContent && contentLoaded && !root.visible)
            unloadTimer.restart();
    }
    onCurrentPageChanged: {
        if (root.mobile && root.currentPage === root.keybindsPage)
            root.currentPage = -1;
        root.advancedShown();
    }

    component LazyPage: Loader {
        id: slot
        required property bool selected
        property bool loadedOnce: false
        active: slot.selected || slot.loadedOnce
        onStatusChanged: if (status === Loader.Ready) loadedOnce = true
    }

    component NavItem: DiscordButton {
        id: navItem
        property bool selected: false
        compact: true
        variant: selected ? "neutral" : "secondary"
        textColor: selected || (hovered && !down) ? Theme.textStrong : Theme.textMuted
        font.pixelSize: Theme.fontMd
        font.weight: Font.Normal
        focusPolicy: Qt.StrongFocus
        Accessible.name: text
        Keys.onReturnPressed: event => {
            if (!event.isAutoRepeat)
                navItem.click();
        }
        Keys.onEnterPressed: event => {
            if (!event.isAutoRepeat)
                navItem.click();
        }
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.leftMargin: Theme.space8
        Layout.rightMargin: Theme.space8
        contentItem: Text {
            text: navItem.text
            textFormat: Text.PlainText
            font: navItem.font
            color: navItem.enabled ? navItem.textColor : Theme.textFaint
            horizontalAlignment: Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Keys.priority: Keys.AfterItem
        Keys.onEscapePressed: event => {
            event.accepted = settingsSearchSession.handleEscape();
        }

        SettingsSearchField {
            id: searchField
            session: settingsSearchSession
            compact: root.compactLayout
            Layout.fillWidth: true
            Layout.margins: Theme.space12
        }
        SettingsSearchResults {
            visible: settingsSearchSession.mode === SettingsSearchSession.Results
            session: settingsSearchSession
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.space16
        }
        DiscordComboBox {
            objectName: "mobileSettingsNavigation"
            visible: !root.mobile && root.compactLayout && settingsSearchSession.mode !== SettingsSearchSession.Results
            model: root.navigationPages.map(page => root.pageTitles[page])
            currentIndex: root.navigationPages.indexOf(root.currentPage)
            Layout.fillWidth: true
            Layout.margins: Theme.space12
            onActivated: index => root.currentPage = root.navigationPages[index]
        }

        RowLayout {
            visible: settingsSearchSession.mode !== SettingsSearchSession.Results
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                visible: !root.mobile && !root.compactLayout
                color: Theme.bgSecondary
                Layout.preferredWidth: root.navigationWidth
                Layout.fillHeight: true

                Flickable {
                    id: navigationScroll
                    objectName: "settingsNavigationScroll"
                    anchors.fill: parent
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    contentWidth: width
                    contentHeight: navigationColumn.implicitHeight + 2 * Theme.space16
                    onHeightChanged: if (navigationItems)
                        reveal(navigationItems.itemAt(root.navigationPages.indexOf(root.currentPage)))

                    function reveal(item: Item): void {
                        if (!item || !visible || height <= 0)
                            return;
                        if (contentHeight <= height) {
                            contentY = 0;
                            return;
                        }
                        const top = item.mapToItem(contentItem, 0, 0).y;
                        if (top < contentY)
                            contentY = Math.max(0, top - Theme.space4);
                        else if (top + item.height > contentY + height)
                            contentY = Math.min(contentHeight - height, top + item.height + Theme.space4 - height);
                    }

                    ScrollBar.vertical: DiscordScrollBar {
                        id: navigationBar
                        thin: true
                        enabled: overflowing
                    }

                    ColumnLayout {
                        id: navigationColumn
                        y: Theme.space16
                        width: navigationScroll.width - (navigationBar.overflowing ? navigationBar.width : 0)
                        spacing: Theme.space2

                        SettingCaption {
                            objectName: "settingsProfileHeading"
                            text: qsTr("My Profile")
                            Accessible.role: Accessible.Heading
                            Layout.fillWidth: true
                            Layout.leftMargin: Theme.space8 + Theme.space12
                            Layout.bottomMargin: Theme.space4
                        }

                        Repeater {
                            id: navigationItems
                            model: root.navigationPages
                            delegate: NavItem {
                                id: navItem
                                required property int modelData
                                required property int index
                                objectName: "settingsNavigation-" + root.sectionIds[modelData]
                                text: root.pageTitles[modelData]
                                Layout.leftMargin: root.profilePages.includes(modelData) ? Theme.space16 : Theme.space8
                                Layout.topMargin: index === root.profilePages.length ? Theme.space8 : 0
                                selected: root.currentPage === modelData
                                onClicked: root.currentPage = modelData
                                onSelectedChanged: if (navItem.selected)
                                    navigationScroll.reveal(navItem)
                                onActiveFocusChanged: if (navItem.activeFocus)
                                    navigationScroll.reveal(navItem)
                            }
                        }
                    }
                }
            }

            Loader {
                id: pagesLoader
                signal resetVideo()
                signal resetKeybinds()
                active: !root.deferContent || root.visible || root.contentLoaded
                Layout.fillWidth: true
                Layout.fillHeight: true
                sourceComponent: StackLayout {
                    id: pagesStack
                    currentIndex: root.currentPage < 0 ? root.pageTitles.length : root.currentPage
                    transform: MobileSlide {
                        depth: !root.mobile || !root.opened ? -1 : root.currentPage < 0 ? 0 : 1
                    }

                    Connections {
                        target: pagesLoader
                        function onResetVideo() {
                            const page = videoPageLoader.item as VideoSettingsPage;
                            if (page)
                                page.reset();
                        }
                        function onResetKeybinds() {
                            const page = keybindPageLoader.item as KeybindsSettingsPage;
                            if (page)
                                page.resetAll();
                        }
                    }

                    LazyPage {
                        selected: pagesStack.currentIndex === 0
                        sourceComponent: AccountSettingsPage {
                            searchDefinition: accountDefinition
                            searchSession: settingsSearchSession
                            mobile: root.mobile
                            avatarTint: root.avatarTint
                            authManager: root.authManager
                            profile: root.profile
                            messages: root.messages
                            directory: root.directory
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 1
                        sourceComponent: GeneralSettingsPage {
                            mobile: root.mobile
                            searchDefinition: generalDefinition
                            searchSession: settingsSearchSession
                            application: root.application
                            messages: root.messages
                            sleepBlocker: root.sleepBlocker
                            tray: root.tray
                            overlaySettings: root.overlaySettings
                            languageSettings: root.languageSettings
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 2
                        sourceComponent: AudioSettingsPage {
                            mobile: root.mobile
                            searchDefinition: audioDefinition
                            searchSession: settingsSearchSession
                            audio: root.audio
                            activities: root.activities
                            inCall: root.inCall
                        }
                    }
                    LazyPage {
                        id: videoPageLoader
                        selected: pagesStack.currentIndex === 3
                        sourceComponent: VideoSettingsPage {
                            mobile: root.mobile
                            searchDefinition: videoDefinition
                            searchSession: settingsSearchSession
                            media: root.media
                        }
                    }
                    LazyPage {
                        id: keybindPageLoader
                        selected: pagesStack.currentIndex === 4
                        sourceComponent: KeybindsSettingsPage {
                            mobile: root.mobile
                            searchDefinition: keybindsDefinition
                            searchSession: settingsSearchSession
                            keybinds: root.keybinds
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 5
                        sourceComponent: UpdateSettingsPage {
                            mobile: root.mobile
                            searchDefinition: advancedDefinition
                            searchSession: settingsSearchSession
                            updateManager: root.updateManager
                            logExporter: root.logExporter
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 6
                        sourceComponent: SettingsPage {
                            id: spacesPage
                            mobile: root.mobile
                            title: qsTr("Spaces")
                            visible: spacesDefinition.monitor.included
                            SettingsCard {
                                SettingCaption {
                                    text: qsTr("Monitors")
                                }
                                RowLayout {
                                    id: spacemonitorRow
                                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                        session: settingsSearchSession
                                        entry: spacesDefinition.monitor
                                        targetItem: spacemonitorRow
                                        focusItem: spaceMonitorPlaybackControl
                                        viewport: spacesPage.contentItem
                                    }

                                    Layout.fillWidth: true
                                    spacing: Theme.space16
                                    SettingText {
                                        title: qsTranslate(spacesDefinition.monitor.translationContext, spacesDefinition.monitor.titleSource)
                                        hint: qsTranslate(spacesDefinition.monitor.translationContext, spacesDefinition.monitor.hintSource)
                                    }
                                    DiscordSwitch {
                                        id: spaceMonitorPlaybackControl
                                        objectName: "spaceMonitorPlayback"
                                        Accessible.name: qsTranslate(spacesDefinition.monitor.translationContext, spacesDefinition.monitor.titleSource)
                                        checked: root.spaceScene.monitorPlaybackEnabled
                                        onToggled: root.spaceScene.monitorPlaybackEnabled = checked
                                    }
                                }
                            }
                            SettingsCard {
                                SettingCaption {
                                    text: qsTr("Movement")
                                }
                                RowLayout {
                                    id: spacemovementRow
                                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                        session: settingsSearchSession
                                        entry: spacesDefinition.movement
                                        targetItem: spacemovementRow
                                        focusItem: spaceMovementModeControl
                                        viewport: spacesPage.contentItem
                                    }

                                    Layout.fillWidth: true
                                    spacing: Theme.space16
                                    SettingText {
                                        title: qsTranslate(spacesDefinition.movement.translationContext, spacesDefinition.movement.titleSource)
                                        hint: qsTranslate(spacesDefinition.movement.translationContext, spacesDefinition.movement.hintSource)
                                    }
                                    DiscordComboBox {
                                        id: spaceMovementModeControl
                                        objectName: "spaceMovementMode"
                                        model: root.spaceScene.movementModes
                                        currentIndex: root.spaceScene.movementMode
                                        Layout.preferredWidth: 180
                                        onActivated: index => root.spaceScene.movementMode = index
                                    }
                                }
                            }
                            SettingsCard {
                                SettingCaption {
                                    text: qsTr("Voice")
                                }
                                RowLayout {
                                    id: spacevoiceRow
                                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                        session: settingsSearchSession
                                        entry: spacesDefinition.voice
                                        targetItem: spacevoiceRow
                                        focusItem: spaceAutoJoinVoiceControl
                                        viewport: spacesPage.contentItem
                                    }

                                    Layout.fillWidth: true
                                    spacing: Theme.space16
                                    SettingText {
                                        title: qsTranslate(spacesDefinition.voice.translationContext, spacesDefinition.voice.titleSource)
                                        hint: qsTranslate(spacesDefinition.voice.translationContext, spacesDefinition.voice.hintSource)
                                    }
                                    DiscordCheckBox {
                                        id: spaceAutoJoinVoiceControl
                                        objectName: "spaceAutoJoinVoice"
                                        Accessible.name: qsTranslate(spacesDefinition.voice.translationContext, spacesDefinition.voice.titleSource)
                                        checked: root.spaceScene.autoJoinVoice
                                        onToggled: root.spaceScene.autoJoinVoice = checked
                                        Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                    }
                                }
                            }
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 7
                        sourceComponent: SettingsPage {
                            id: appearancePage
                            mobile: root.mobile
                            title: qsTr("Client appearance")
                            AppearanceControls {
                                id: appearanceControls
                                appearance: root.application?.appearance ?? null
                                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                    session: settingsSearchSession
                                    entry: themeEntry
                                    targetItem: appearanceControls
                                    viewport: appearancePage.contentItem
                                    focusItem: appearanceControls.modeControl
                                }
                            }
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 8
                        sourceComponent: ProfileAppearanceSettingsPage {
                            mobile: root.mobile
                            objectName: "profileAppearanceSettingsPage"
                            title: root.mobile ? "" : qsTranslate("ProfileAppearanceDialog", "Profile appearance")
                            bannerEntry: profileBannerEntry
                            cosmeticsEntry: profileCosmeticsEntry
                            searchSession: settingsSearchSession
                            avatarTint: root.avatarTint
                            profile: root.profile
                            appearance: root.application?.appearance ?? null
                        }
                    }
                    LazyPage {
                        selected: pagesStack.currentIndex === 9
                        sourceComponent: MobileSettingsHome {
                            profile: root.profile
                            avatarTint: root.avatarTint
                            directory: root.directory
                            onPageRequested: page => root.currentPage = page
                            onProfileAppearanceRequested: root.currentPage = root.profileAppearancePage
                            onLogoutRequested: {
                                root.close();
                                root.authManager.logout();
                            }
                        }
                    }
                }
            }
        }
    }

    function openKeybinds() {
        if (root.mobile)
            return;
        currentPage = keybindsPage;
        open();
    }
    function openProfileAppearance() {
        currentPage = profileAppearancePage;
        open();
    }
    function handleBack(): bool {
        if (!root.visible)
            return false;
        InputMethod.hide();
        if (settingsSearchSession.handleEscape())
            return true;
        if (root.mobile && root.currentPage >= 0)
            root.currentPage = -1;
        else
            root.close();
        return true;
    }
    function openAdvanced() {
        currentPage = advancedPage;
        open();
    }
    function advancedShown() {
        if (!root.opened || root.currentPage !== root.advancedPage)
            return;
        root.updateManager.dismissNotice();
        root.updateManager.loadReleases();
    }
}
