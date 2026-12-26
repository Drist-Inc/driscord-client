pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Directory directory
    required property App.LanguageSettings languageSettings
    property bool mobile: Platform.isMobile
    readonly property bool compactLayout: root.mobile || root.width < Theme.dp(600) || root.height < Theme.dp(580)
    topPadding: root.compactLayout ? Theme.space8 : Theme.space16
    bottomPadding: root.compactLayout ? Theme.space4 : Theme.space16
    property alias searchModel: settingsSearchModel
    property alias searchSession: settingsSearchSession
    property int pendingTargetGeneration: -1
    property string revealingTargetType: ""
    property int revealingTargetId: -1
    readonly property bool showSearchResults: settingsSearchSession.mode === SettingsSearchSession.Results

    App.SettingsSearchModel {
        id: settingsSearchModel
        languageSettings: root.languageSettings
        contextKey: "channel/" + root.directory.selectedServerId + "/" + root.channelId
        sections: [generalDefinition, mediaDefinition, permissionDefinition]
        onContextKeyChanged: {
            root.pendingTargetGeneration = -1;
            permissionEditor.resetExplicitTarget();
        }
    }
    SettingsSearchSession {
        id: settingsSearchSession
        model: settingsSearchModel
        currentSectionId: root.currentPage === 0 ? "general" : root.currentPage === 1 ? "permissions" : "media"
        onModeChanged: {
            if (mode !== SettingsSearchSession.Revealing) {
                root.revealingTargetType = "";
                root.revealingTargetId = -1;
            }
            if (mode !== SettingsSearchSession.ChoosingTarget && mode !== SettingsSearchSession.Revealing)
                root.pendingTargetGeneration = -1;
        }
        onRouteRequested: (entry, generation) => root.routeSearch(entry, generation)
    }
    ChannelGeneralSearchDefinition {
        id: generalDefinition
        editable: root.canManage
        deleting: root.directory.channelDeleting
    }
    ChannelMediaSearchDefinition {
        id: mediaDefinition
        visibleSettings: root.voiceChannel && root.canManage
        editable: generalDefinition.nameEditable
        disabledReason: generalDefinition.name.disabledReason
        voiceRegionVisible: root.ordinaryVoiceChannel
        voiceRegionStatus: {
            if (root.directory.voiceRegionsLoading)
                return qsTr("Loading voice regions...");
            if (!root.directory.voiceRegionsAvailable)
                return qsTr("Could not load voice regions.");
            if (root.directory.voiceRegionOptions.length === 0 && root.savedVoiceRegion === "")
                return qsTr("No manual regions are available.");
            return "";
        }
    }
    ChannelPermissionSearchDefinition {
        id: permissionDefinition
        directory: root.directory
        visibleTargets: root.canEditPermissions && permissionEditor.targets.length > 0
        editable: permissionEditor.editable && !root.directory.channelDeleting
        explicitTargetType: permissionEditor.explicitTargetType
        explicitTargetId: permissionEditor.explicitTargetId
        targetLabel: permissionEditor.explicitTargetId >= 0 ? permissionEditor.selectedTargetLabel : ""
        disabledReason: root.directory.channelDeleting ? generalDefinition.name.disabledReason : permissionEditor.editReason
    }
    Connections {
        target: permissionEditor
        function onTargetTypeChanged() {
            root.validateTargetReveal();
        }
        function onTargetIdChanged() {
            root.validateTargetReveal();
        }
        function onTargetsChanged() {
            root.validateTargetReveal();
        }
        function onExplicitTargetTypeChanged() {
            root.validateTargetReveal();
        }
        function onExplicitTargetIdChanged() {
            root.validateTargetReveal();
        }
        function onTargetInvalidated() {
            settingsSearchSession.cancelPending();
            root.pendingTargetGeneration = -1;
        }
        function onTargetChoiceCancelled() {
            settingsSearchSession.backToResults();
        }
        function onTargetChosenExplicitly(targetType: string, targetId: int) {
            root.resumeTargetSearch(targetType, targetId);
        }
    }
    closePolicy: settingsSearchSession.hasQuery() ? Popup.NoAutoClose : Popup.CloseOnEscape
    Shortcut {
        sequence: "Ctrl+F"
        enabled: root.visible
        onActivated: searchField.focusQuery()
    }

    property int channelId: -1
    property string channelName: ""
    property int currentPage: 0
    property bool deletionRequested: false
    property bool canManage: false
    property bool canEditPermissions: false
    property bool voiceChannel: false
    property bool ordinaryVoiceChannel: false
    property string savedVoiceRegion: ""
    property string voiceRegion: ""
    readonly property bool voiceRegionDirty: mediaDefinition.voiceRegion.included
        && mediaDefinition.voiceRegion.availability === App.SettingsSearchEntry.Available
        && root.voiceRegion !== root.savedVoiceRegion
    property var savedMedia: ({})
    property int voiceBitrate: 64
    property int streamAudioBitrate: 128
    property int streamMaxBitrate: 0
    property int streamMaxHeight: 0
    property int streamMaxFps: 0
    readonly property bool mediaDirty: root.voiceChannel && (root.voiceBitrate !== root.savedMedia.voiceBitrate || root.streamAudioBitrate !== root.savedMedia.streamAudioBitrate || root.streamMaxBitrate !== root.savedMedia.streamMaxBitrate || root.streamMaxHeight !== root.savedMedia.streamMaxHeight || root.streamMaxFps !== root.savedMedia.streamMaxFps)
    readonly property bool renamable: root.directory.canRenameChannel(root.channelId, nameField.text)

    onChannelIdChanged: {
        settingsSearchSession.clear();
        permissionEditor.resetExplicitTarget();
        root.refreshCapabilities();
    }
    Connections {
        target: root.directory
        function onRolesChanged() {
            const couldManage = root.canManage;
            root.refreshCapabilities();
            if (root.visible && !couldManage && root.canManage && root.ordinaryVoiceChannel)
                root.directory.loadVoiceRegions();
        }
        function onSelectionChanged() {
            root.close();
        }
        function onChannelDeleted(channelId: int) {
            if (channelId === root.channelId)
                root.close();
        }
        function onVoiceChannelsChanged() {
            appearanceAccent.savedValue = root.directory.channelAppearanceAccent(root.channelId);
            const region = root.directory.channelVoiceRegion(root.channelId);
            if (root.voiceRegion === root.savedVoiceRegion)
                root.voiceRegion = region;
            root.savedVoiceRegion = region;
        }
    }

    objectName: "channelSettingsDialog"
    title: qsTr("Channel Settings")
    readonly property real nominalWidth: root.canEditPermissions ? 620 : 460
    readonly property real nominalHeight: Theme.dp(root.canEditPermissions || root.voiceChannel ? 660 : 500)
    preferredWidth: Overlay.overlay && !root.mobile
        ? Math.max(root.nominalWidth, Math.min(Theme.dp(root.canEditPermissions ? 920 : 680),
                   Math.round(Overlay.overlay.width * (root.canEditPermissions ? 0.56 : 0.42))))
        : root.nominalWidth
    preferredHeight: Overlay.overlay && !root.mobile
        ? Math.max(root.nominalHeight, Math.min(Theme.dp(920),
                   Math.round(Overlay.overlay.height * (root.canEditPermissions || root.voiceChannel ? 0.94 : 0.72))))
        : root.nominalHeight
    leftPadding: root.mobile ? Theme.space16 : Theme.space24
    rightPadding: root.mobile ? Theme.space16 : Theme.space24
    width: Overlay.overlay ? Math.max(1, Math.min(root.preferredWidth, Overlay.overlay.width - Theme.space16)) : root.preferredWidth
    height: Overlay.overlay ? Math.max(1, Math.min(root.preferredHeight, Overlay.overlay.height - Theme.space16)) : root.preferredHeight
    acceptEnabled: root.currentPage !== 1 && root.canManage && !root.directory.channelDeleting
        && (root.renamable || root.mediaDirty || root.voiceRegionDirty)

    onAccepted: {
        if (!root.acceptEnabled)
            return;
        if (root.renamable)
            root.directory.renameChannel(root.channelId, nameField.text);
        const media = root.mediaDirty ? {
            voiceBitrate: root.voiceBitrate,
            streamAudioBitrate: root.streamAudioBitrate,
            streamMaxBitrate: root.streamMaxBitrate,
            streamMaxHeight: root.streamMaxHeight,
            streamMaxFps: root.streamMaxFps
        } : {};
        if (root.voiceRegionDirty)
            root.directory.setChannelMediaAndVoiceRegion(root.channelId, media, root.voiceRegion);
        else if (root.mediaDirty)
            root.directory.setChannelMedia(root.channelId, media);
    }
    onAboutToHide: {
        settingsSearchSession.clear();
        root.pendingTargetGeneration = -1;
        permissionEditor.resetExplicitTarget();
    }
    onClosed: deleteConfirmation.close()

    footer: Rectangle {
        id: channelFooter
        readonly property bool stacked: saveButton.visible && closeButton.implicitWidth + saveButton.implicitWidth + Theme.space8 > width - 2 * Theme.space24
        implicitHeight: Theme.controlHeight * (stacked ? 2 : 1) + Theme.space24 + (stacked ? Theme.space8 : 0)
        color: Theme.bgSecondary
        radius: Theme.radiusSurface
        topLeftRadius: 0
        topRightRadius: 0
        GridLayout {
            columns: channelFooter.stacked ? 1 : 3
            columnSpacing: Theme.space8
            rowSpacing: Theme.space8
            anchors.fill: parent
            anchors.leftMargin: Theme.space24
            anchors.rightMargin: Theme.space24
            anchors.topMargin: Theme.space12
            anchors.bottomMargin: Theme.space12
            Item {
                visible: !channelFooter.stacked
                Layout.fillWidth: true
            }
            DiscordButton {
                id: closeButton
                Layout.fillWidth: channelFooter.stacked
                Layout.minimumWidth: 0
                objectName: "closeChannelSettingsButton"
                text: root.currentPage !== 1 ? qsTr("Cancel") : qsTr("Close")
                variant: "neutral"
                onClicked: root.reject()
            }
            DiscordButton {
                id: saveButton
                Layout.fillWidth: channelFooter.stacked
                Layout.minimumWidth: 0
                objectName: "saveChannelButton"
                variant: "primary"
                text: qsTr("Save")
                visible: root.currentPage !== 1
                enabled: root.acceptEnabled
                onClicked: root.accept()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: root.compactLayout ? Theme.space8 : Theme.space12

        Keys.priority: Keys.AfterItem
        Keys.onEscapePressed: event => {
            event.accepted = settingsSearchSession.handleEscape();
        }
        SettingsSearchField {
            id: searchField
            session: settingsSearchSession
            compact: root.compactLayout
            Layout.fillWidth: true
        }
        SettingsSearchResults {
            needsTargetPrompt: qsTr("Choose a role or member")
            session: settingsSearchSession
            visible: root.showSearchResults
            Layout.fillWidth: true
            Layout.fillHeight: true
        }
        ColumnLayout {
            visible: !root.showSearchResults
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: root.compactLayout ? Theme.space8 : Theme.space12

            Flickable {
                id: tabsViewport
                objectName: "channelSettingsTabsViewport"
                Layout.fillWidth: true
                implicitHeight: channelTabs.implicitHeight + (tabsScrollBar.overflowing ? tabsScrollBar.implicitHeight + Theme.space4 : 0)
                contentWidth: channelTabs.width
                contentHeight: channelTabs.height
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                ScrollBar.horizontal: DiscordScrollBar {
                    id: tabsScrollBar
                    objectName: "channelSettingsTabsScrollBar"
                    visible: overflowing
                }
                Row {
                    id: channelTabs
                    spacing: Theme.space8
                    width: Math.max(implicitWidth, tabsViewport.width)
                    DiscordButton {
                        id: generalTab
                        compact: root.compactLayout
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(generalTab)
                        objectName: "channelGeneralTab"
                        text: qsTranslate(generalDefinition.translationContext, generalDefinition.titleSource)
                        variant: root.currentPage === 0 ? "neutral" : "secondary"
                        onClicked: root.currentPage = 0
                    }
                    DiscordButton {
                        id: permissionsTab
                        compact: root.compactLayout
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(permissionsTab)
                        objectName: "channelPermissionsTab"
                        text: qsTranslate(permissionDefinition.translationContext, permissionDefinition.titleSource)
                        visible: root.canEditPermissions
                        variant: root.currentPage === 1 ? "neutral" : "secondary"
                        onClicked: root.currentPage = 1
                    }
                    DiscordButton {
                        id: mediaTab
                        compact: root.compactLayout
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(mediaTab)
                        objectName: "channelMediaTab"
                        text: qsTranslate(mediaDefinition.translationContext, mediaDefinition.titleSource)
                        visible: root.voiceChannel && root.canManage
                        variant: root.currentPage === 2 ? "neutral" : "secondary"
                        onClicked: root.currentPage = 2
                    }
                }
            }

            StackLayout {
                objectName: "channelSettingsPages"
                currentIndex: root.currentPage
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0

                ScrollView {
                    id: generalScroll
                    objectName: "channelGeneralPage"
                    clip: true
                    contentWidth: availableWidth
                    rightPadding: generalScrollBar.reservesSpace ? generalScrollBar.width + Theme.space8 : 0
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {
                        id: generalScrollBar
                    }
                    ColumnLayout {
                        width: generalScroll.contentItem.width
                        height: Math.max(implicitHeight, generalScroll.availableHeight)
                        spacing: Theme.space16
                        ColumnLayout {
                            id: nameGroup
                            spacing: Theme.space4
                            Layout.fillWidth: true
                            Text {
                                textFormat: Text.PlainText
                                text: root.entryTitle(generalDefinition.name)
                                color: Theme.textMuted
                                font {
                                    pixelSize: Theme.fontCaption
                                    bold: true
                                }
                            }
                            DiscordTextField {
                                id: nameField
                                objectName: "channelSettingsNameField"
                                enabled: generalDefinition.nameEditable
                                opacity: !enabled ? 0.5 : 1
                                maximumLength: root.directory.nameMaxLength
                                Layout.fillWidth: true
                                onAccepted: if (root.acceptEnabled)
                                    root.accept()
                            }
                            SettingsSearchReason {
                                entry: generalDefinition.name
                            }
                            SettingsSearchAnchor {
                                session: settingsSearchSession
                                entry: generalDefinition.name
                                targetItem: nameGroup
                                viewport: generalScroll.contentItem
                                focusItem: nameField
                            }
                        }
                        AppearanceAccentField {
                            id: appearanceAccent
                            visible: root.canManage && root.voiceChannel
                            enabled: !root.directory.channelDeleting
                            Layout.fillWidth: true
                            fallbackLabel: qsTr("Inherit server accent")
                            onApplyRequested: value => root.directory.setChannelAppearanceAccent(root.channelId, value)
                        }
                        Item {
                            Layout.fillHeight: true
                        }
                        ColumnLayout {
                            visible: root.canManage
                            spacing: Theme.space12
                            Layout.fillWidth: true
                            Divider {
                                Layout.fillWidth: true
                            }
                            Text {
                                text: qsTr("Deleting a channel is permanent. Its permission overrides will also be removed.")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "deleteChannelButton"
                                text: root.directory.channelDeleting ? qsTr("Deleting...") : qsTr("Delete channel")
                                variant: "danger"
                                enabled: root.canManage && !root.directory.channelDeleting && root.directory.canDeleteChannel(root.channelId)
                                onClicked: deleteConfirmation.open()
                            }
                        }
                    }
                }

                ScrollView {
                    id: permissionsPane
                    objectName: "channelPermissionsPage"
                    clip: true
                    contentWidth: availableWidth
                    rightPadding: permissionsScrollBar.reservesSpace ? permissionsScrollBar.width + Theme.space8 : 0
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {
                        id: permissionsScrollBar
                        parent: permissionsPane
                        x: permissionsPane.width - width
                        y: permissionsPane.topPadding
                        height: permissionsPane.availableHeight
                    }
                    ChannelPermissionEditor {
                        id: permissionEditor
                        directory: root.directory
                        channelId: root.channelId
                        searchDefinition: permissionDefinition
                        searchSession: settingsSearchSession
                        searchViewport: permissionsPane.contentItem
                        choosingTarget: root.pendingTargetGeneration >= 0
                        enabled: !root.directory.channelDeleting
                        width: permissionsPane.contentItem.width
                    }
                }

                ScrollView {
                    id: channelMediaScroll
                    objectName: "channelMediaPage"
                    clip: true
                    contentWidth: availableWidth
                    rightPadding: channelMediaScrollBar.reservesSpace ? channelMediaScrollBar.width + Theme.space8 : 0
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {
                        id: channelMediaScrollBar
                        objectName: "channelMediaScrollBar"
                        parent: channelMediaScroll
                        x: channelMediaScroll.width - width
                        y: channelMediaScroll.topPadding
                        height: channelMediaScroll.availableHeight
                    }
                    ColumnLayout {
                        width: channelMediaScroll.contentItem.width
                        spacing: Theme.space12
                        MediaSettingsFields {
                            objectNamePrefix: "channel"
                            Layout.fillWidth: true
                            voiceBitrateEntry: mediaDefinition.voiceBitrate
                            streamAudioBitrateEntry: mediaDefinition.streamAudioBitrate
                            streamMaxBitrateEntry: mediaDefinition.streamMaxBitrate
                            streamMaxHeightEntry: mediaDefinition.streamMaxHeight
                            streamMaxFpsEntry: mediaDefinition.streamMaxFps
                            searchSession: settingsSearchSession
                            searchViewport: channelMediaScroll.contentItem
                            savedMedia: root.savedMedia
                            mediaValues: ({
                                voiceBitrate: root.voiceBitrate,
                                streamAudioBitrate: root.streamAudioBitrate,
                                streamMaxBitrate: root.streamMaxBitrate,
                                streamMaxHeight: root.streamMaxHeight,
                                streamMaxFps: root.streamMaxFps
                            })
                            onValuePicked: (field, value) => {
                                if (field === "voiceBitrate")
                                    root.voiceBitrate = value;
                                else if (field === "streamAudioBitrate")
                                    root.streamAudioBitrate = value;
                                else if (field === "streamMaxBitrate")
                                    root.streamMaxBitrate = value;
                                else if (field === "streamMaxHeight")
                                    root.streamMaxHeight = value;
                                else if (field === "streamMaxFps")
                                    root.streamMaxFps = value;
                            }
                        }
                        ColumnLayout {
                            id: voiceRegionField
                            objectName: "channelVoiceRegion"
                            visible: mediaDefinition.voiceRegion.included
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Theme.space4

                            Text {
                                id: voiceRegionLabel
                                textFormat: Text.PlainText
                                text: root.entryTitle(mediaDefinition.voiceRegion)
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: Theme.textMuted
                                font {
                                    pixelSize: Theme.fontCaption
                                    bold: true
                                }
                            }
                            DiscordComboBox {
                                id: voiceRegionBox
                                objectName: "channelVoiceRegionBox"
                                model: root.voiceRegionChoices()
                                textRole: "label"
                                valueRole: "value"
                                currentValue: root.voiceRegion
                                enabled: mediaDefinition.voiceRegion.availability === App.SettingsSearchEntry.Available
                                opacity: enabled ? 1 : 0.5
                                Accessible.name: voiceRegionLabel.text
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                onActivated: index => root.voiceRegion = voiceRegionBox.valueAt(index)
                            }
                            Text {
                                objectName: "channelVoiceRegionStatus"
                                textFormat: Text.PlainText
                                visible: text.length > 0
                                text: voiceRegionBox.enabled
                                    ? qsTr("Changing the region reconnects everyone in this room.")
                                    : mediaDefinition.voiceRegion.disabledReason
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                            }
                            SettingsSearchAnchor {
                                session: settingsSearchSession
                                entry: mediaDefinition.voiceRegion
                                targetItem: voiceRegionField
                                viewport: channelMediaScroll.contentItem
                                focusItem: voiceRegionBox
                            }
                        }
                    }
                }
            }
        }

        Text {
            objectName: "channelSettingsError"
            textFormat: Text.PlainText
            text: root.deletionRequested && root.directory.channelDeleteError !== "" ? root.directory.channelDeleteError : root.directory.roleError
            visible: text !== ""
            color: Theme.danger
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }

    DiscordDialog {
        id: deleteConfirmation
        objectName: "deleteChannelConfirmation"
        title: qsTr("Delete channel")
        preferredWidth: 420
        acceptText: qsTr("Delete")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmDeleteChannelButton"
        acceptEnabled: root.canManage && !root.directory.channelDeleting && root.directory.canDeleteChannel(root.channelId)
        onAccepted: {
            if (!deleteConfirmation.acceptEnabled)
                return;
            root.deletionRequested = true;
            root.directory.deleteChannel(root.channelId);
        }
        Text {
            objectName: "deleteChannelConfirmationText"
            width: parent.width
            text: qsTr("Delete %1? This cannot be undone.").arg(root.channelName)
            textFormat: Text.PlainText
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }

    function loadMedia() {
        const media = root.directory.channelMedia(root.channelId);
        root.voiceChannel = media.voiceBitrate !== undefined;
        root.savedMedia = media;
        if (!root.voiceChannel)
            return;
        root.voiceBitrate = media.voiceBitrate;
        root.streamAudioBitrate = media.streamAudioBitrate;
        root.streamMaxBitrate = media.streamMaxBitrate;
        root.streamMaxHeight = media.streamMaxHeight;
        root.streamMaxFps = media.streamMaxFps;
    }

    function voiceRegionChoices() {
        const choices = [{value: "", label: qsTr("Auto")}];
        for (const option of root.directory.voiceRegionOptions)
            choices.push({value: option.value, label: Theme.serverRegionLabel(option.value, option.label, 0)});
        if (root.savedVoiceRegion !== "" && !choices.some(option => option.value === root.savedVoiceRegion)) {
            const name = Theme.serverRegionLabel(root.savedVoiceRegion, "", 0);
            const label = root.directory.voiceRegionsAvailable ? qsTr("%1 (unavailable)").arg(name) : name;
            choices.push({value: root.savedVoiceRegion, label: label});
        }
        return choices;
    }

    function refreshCapabilities() {
        root.canManage = root.directory.canManageChannel(root.channelId);
        root.canEditPermissions = root.directory.canEditChannelOverwrites(root.channelId);
        if (!root.canEditPermissions) {
            root.pendingTargetGeneration = -1;
            permissionEditor.resetExplicitTarget();
        }
        if (!root.canEditPermissions && root.currentPage === 1)
            root.currentPage = 0;
        if (!root.canManage && root.currentPage === 2)
            root.currentPage = 0;
        if (root.visible && !root.canManage)
            deleteConfirmation.close();
    }

    function entryTitle(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.titleSource);
    }

    function validateTargetReveal() {
        if (settingsSearchSession.mode !== SettingsSearchSession.Revealing || root.revealingTargetId < 0 || !settingsSearchSession.pendingKey)
            return;
        if (permissionEditor.targetType !== root.revealingTargetType || permissionEditor.targetId !== root.revealingTargetId || permissionEditor.explicitTargetType !== root.revealingTargetType || permissionEditor.explicitTargetId !== root.revealingTargetId || !permissionEditor.targets.some(target => target.targetType === root.revealingTargetType && target.targetId === root.revealingTargetId))
            settingsSearchSession.cancelPending();
    }

    function resumeTargetSearch(targetType: string, targetId: int) {
        const generation = root.pendingTargetGeneration;
        const pending = settingsSearchSession.mode === SettingsSearchSession.ChoosingTarget && generation === settingsSearchSession.generation && settingsSearchSession.pendingKey !== "";
        if (pending) {
            root.revealingTargetType = targetType;
            root.revealingTargetId = targetId;
        }
        // Show the existing row before guarded resume; mode must not drive its geometry.
        root.pendingTargetGeneration = -1;
        if (pending && permissionEditor.targetType === targetType && permissionEditor.targetId === targetId && permissionEditor.targets.some(target => target.targetType === targetType && target.targetId === targetId))
            settingsSearchSession.resume(generation);
    }

    function routeSearch(entry: App.SettingsSearchEntry, generation: int) {
        if (entry.targetKind === App.SettingsSearchEntry.ChannelOverwrite) {
            const target = permissionEditor.targets.find(value => value.targetType === permissionEditor.explicitTargetType && value.targetId === permissionEditor.explicitTargetId && value.targetType === permissionEditor.targetType && value.targetId === permissionEditor.targetId);
            if (!target) {
                root.pendingTargetGeneration = generation;
                root.currentPage = 1;
                settingsSearchSession.waitForTarget(generation);
                permissionEditor.revealTargetPicker();
                return;
            }
            root.revealingTargetType = target.targetType;
            root.revealingTargetId = target.targetId;
            root.currentPage = 1;
        } else {
            root.currentPage = entry.key.startsWith("channel.media.") ? 2 : 0;
        }
        settingsSearchSession.resume(generation);
    }

    onCurrentPageChanged: {
        if (root.currentPage !== 1 && root.pendingTargetGeneration >= 0)
            settingsSearchSession.backToResults();
        root.revealTab(root.currentPage === 0 ? generalTab : root.currentPage === 1 ? permissionsTab : mediaTab);
    }

    function revealTab(tab: Item) {
        if (!root.visible || !tab || !tab.visible)
            return;
        channelTabs.forceLayout();
        const left = tab.mapToItem(tabsViewport.contentItem, 0, 0).x;
        let next = tabsViewport.contentX;
        if (left < next)
            next = left;
        else if (left + tab.width > next + tabsViewport.width)
            next = left + tab.width - tabsViewport.width;
        tabsViewport.contentX = Math.max(0, Math.min(next, tabsViewport.contentWidth - tabsViewport.width));
    }

    function openFor(channelId, name) {
        settingsSearchSession.clear();
        permissionEditor.resetExplicitTarget();
        deleteConfirmation.close();
        root.currentPage = 0;
        root.deletionRequested = false;
        root.channelName = name;
        root.channelId = channelId;
        root.refreshCapabilities();
        root.loadMedia();
        root.ordinaryVoiceChannel = root.directory.isOrdinaryVoiceChannel(root.channelId);
        root.savedVoiceRegion = root.directory.channelVoiceRegion(root.channelId);
        root.voiceRegion = root.savedVoiceRegion;
        if (root.ordinaryVoiceChannel && root.canManage)
            root.directory.loadVoiceRegions();
        appearanceAccent.savedValue = root.directory.channelAppearanceAccent(root.channelId);
        appearanceAccent.reset();
        nameField.text = name;
        if (root.canEditPermissions)
            permissionEditor.load();
        open();
        nameField.forceActiveFocus();
        nameField.selectAll();
    }
}
