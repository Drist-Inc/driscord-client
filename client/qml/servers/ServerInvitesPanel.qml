pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import driscord
import driscord as App

ScrollView {
    id: root
    required property App.Directory directory
    property ServerInvitesSearchDefinition searchDefinition: ServerInvitesSearchDefinition {
        directory: root.directory
    }
    property SettingsSearchSession searchSession
    property Item searchViewport
    Instantiator {
        model: root.searchSession ? 1 : 0
        delegate: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.invites
            targetItem: inviteActions
            viewport: root.searchViewport
        }
    }
    property bool management: false
    property bool followCreatedInvite: false
    property bool creationExpanded: false
    property bool showAll: true
    property string shownCreatedCode: ""
    property string selectedInviteCode: ""
    property bool awaitingCreated: false
    property string draftLifetime: "30d"
    property int draftTargetId: 0
    property string dismissedCreatedCode: ""
    property bool templateOpen: false
    property bool templateInitialized: false
    property bool editingAppearance: false
    property string appearanceSection: "basics"
    property string draftEffect: ""
    property string draftFrame: ""
    property string draftFont: ""
    readonly property bool listOpen: !root.creationExpanded && !root.templateOpen && root.detailsCode === ""
    readonly property bool appearanceOpen: root.templateOpen || root.editingAppearance
    readonly property var appearanceRecord: root.templateOpen ? root.directory.inviteTemplate : root.detailsRecord
    readonly property var inheritedAppearance: root.templateOpen ? ({}) : root.directory.inviteTemplate
    readonly property bool appearanceWorking: root.templateOpen ? root.directory.inviteTemplateLoading : root.working
    readonly property var appearanceSections: [
        {id: "basics", label: qsTr("Basics")},
        {id: "effect", label: qsTr("Effect")},
        {id: "frame", label: qsTr("Frame")}
    ]
    readonly property var previewAppearance: root.appearanceOpen ? ({
        state: "ready",
        serverName: root.directory.selectedServerName,
        serverDescription: root.directory.selectedServerDescription,
        avatarUrl: root.directory.selectedServerAvatarUrl,
        memberCount: root.directory.memberCount,
        greeting: editGreetingField.text.trim() || root.inheritedAppearance.greeting || "",
        appearanceAccent: (editAccentPicker.valid ? editAccentPicker.color.trim() : "")
            || root.inheritedAppearance.appearanceAccent || root.directory.selectedServerAppearanceAccent,
        coverUrl: root.appearanceRecord.coverUrl || root.inheritedAppearance.coverUrl || "",
        appearanceEffect: root.draftEffect || root.inheritedAppearance.appearanceEffect || "",
        appearanceFrame: root.draftFrame || root.inheritedAppearance.appearanceFrame || "",
        appearanceFont: root.draftFont || root.inheritedAppearance.appearanceFont || ""
    }) : null
    readonly property bool allHistory: root.management && root.showAll && root.directory.canManageSelectedInvites
    readonly property var records: (root.allHistory ? root.directory.allInvites : root.directory.ownInvites).items || []
    readonly property string detailsCode: root.directory.canViewSelectedInvites ? root.selectedInviteCode || root.shownCreatedCode : ""
    readonly property var detailsRecord: root.records.find(invite => invite.code === root.detailsCode) || ({})
    readonly property bool working: root.directory.inviteBusy || root.directory.ownInviteLoading
    readonly property string statusError: root.templateOpen ? root.directory.inviteTemplateError : root.directory.inviteError || root.directory.ownInviteError
    readonly property bool validLimit: limitField.text === "" || /^[0-9]+$/.test(limitField.text) && /[1-9]/.test(limitField.text)
    Layout.minimumWidth: 0
    Layout.minimumHeight: 0
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    ScrollBar.vertical: DiscordScrollBar {
        thin: true
    }

    component HistoryName: Text {
        id: nameLabel
        required property string inviteCode
        textFormat: Text.PlainText
        elide: Text.ElideRight
        maximumLineCount: 1
        Layout.fillWidth: true
        onTextChanged: nameTip.close()
        onInviteCodeChanged: nameTip.close()
        HoverHandler {
            id: nameHover
        }
        ToolTip {
            id: nameTip
            objectName: "inviteNameTooltip"
            visible: (nameHover.hovered || tipHover.hovered) && nameLabel.truncated && nameLabel.visible
            text: nameLabel.text
            width: Math.min(Math.max(implicitWidth, Theme.dp(160)), Theme.dp(480), (Overlay.overlay ? Overlay.overlay.width : root.width) - 2 * margins)
            height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : root.height) - 2 * margins)
            // Keep a continuous hover path from the label into scrollable text.
            y: -height + Theme.space2
            margins: Theme.space8
            padding: Theme.space8
            onOpened: nameScroll.contentY = 0
            contentItem: Flickable {
                id: nameScroll
                objectName: "inviteNameTooltipScroll"
                readonly property real gutter: nameBar.mobile ? 0 : nameBar.width + Theme.space4
                implicitWidth: fullName.implicitWidth + gutter
                implicitHeight: fullName.implicitHeight
                contentWidth: width
                contentHeight: fullName.height
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                Text {
                    id: fullName
                    objectName: "inviteNameTooltipText"
                    width: nameScroll.width - nameScroll.gutter
                    text: nameTip.text
                    textFormat: Text.PlainText
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                }
                ScrollBar.vertical: DiscordScrollBar {
                    id: nameBar
                    thin: true
                    revealed: true
                }
            }
            background: Rectangle {
                color: Theme.popup
                radius: Theme.radiusControl
                HoverHandler {
                    id: tipHover
                }
            }
            enter: SurfaceEnterTransition {
                startScale: 1
            }
            exit: SurfaceExitTransition {
                startScale: 1
            }
        }
        Connections {
            target: invitesList
            function onContentYChanged() {
                nameTip.close();
            }
        }
    }

    function reset() {
        root.cancelCoverSelection();
        root.shownCreatedCode = "";
        root.dismissedCreatedCode = "";
        root.selectedInviteCode = "";
        root.awaitingCreated = false;
        root.creationExpanded = false;
        root.draftLifetime = "30d";
        root.draftTargetId = 0;
        root.editingAppearance = false;
        root.templateOpen = false;
        root.templateInitialized = false;
        limitField.text = "";
    }

    function restoreCreated() {
        if (root.followCreatedInvite && root.directory.canViewSelectedInvites)
            root.shownCreatedCode = root.directory.createdInviteCode;
    }

    function refreshSelection() {
        if (root.selectedInviteCode !== "" && !root.records.some(invite => invite.code === root.selectedInviteCode))
            root.selectedInviteCode = "";
    }

    function back() {
        root.cancelCoverSelection();
        if (root.templateOpen) {
            root.templateOpen = false;
        } else if (root.editingAppearance) {
            root.editingAppearance = false;
        } else if (root.creationExpanded) {
            root.creationExpanded = false;
        } else {
            root.dismissedCreatedCode = root.shownCreatedCode;
            root.shownCreatedCode = "";
            root.selectedInviteCode = "";
        }
    }

    function chooseCover(): void {
        inviteCoverDialog.serverId = root.directory.selectedServerId;
        inviteCoverDialog.inviteCode = root.templateOpen ? "" : root.detailsCode;
        inviteCoverDialog.open();
    }

    function cancelCoverSelection(): void {
        inviteCoverDialog.serverId = 0;
        inviteCoverDialog.inviteCode = "";
        inviteCoverDialog.close();
    }

    function fillAppearance(record: var): void {
        editGreetingField.text = record.greeting || "";
        editGreetingField.cursorPosition = 0;
        editAccentPicker.color = record.appearanceAccent || "";
        root.draftEffect = record.appearanceEffect || "";
        root.draftFrame = record.appearanceFrame || "";
        root.draftFont = record.appearanceFont || "";
    }

    function saveAppearance(): void {
        const decorations = {};
        if (root.draftEffect !== (root.appearanceRecord.appearanceEffect || ""))
            decorations.appearanceEffect = root.draftEffect;
        if (root.draftFrame !== (root.appearanceRecord.appearanceFrame || ""))
            decorations.appearanceFrame = root.draftFrame;
        if (root.draftFont !== (root.appearanceRecord.appearanceFont || ""))
            decorations.appearanceFont = root.draftFont;
        if (root.templateOpen)
            root.directory.updateInviteTemplate(editGreetingField.text, editAccentPicker.color.trim(), decorations);
        else
            root.directory.updateInviteAppearance(root.detailsCode, editGreetingField.text, editAccentPicker.color.trim(), decorations);
    }

    function fillTemplate(): void {
        if (!root.templateOpen || root.templateInitialized || root.directory.inviteTemplateLoading)
            return;
        if (root.directory.inviteTemplateError !== "" && !root.directory.inviteTemplate.hasCover)
            return;
        root.fillAppearance(root.directory.inviteTemplate);
        root.templateInitialized = true;
    }

    function openTemplate(): void {
        root.appearanceSection = "basics";
        root.templateInitialized = false;
        root.templateOpen = true;
        root.directory.loadInviteTemplate();
        root.fillTemplate();
    }

    function editInviteAppearance(): void {
        root.appearanceSection = "basics";
        root.fillAppearance(root.detailsRecord);
        root.editingAppearance = true;
        root.directory.loadInviteTemplate();
    }

    function scrollToTop(): void {
        const flickable = root.contentItem as Flickable;
        if (flickable)
            flickable.contentY = 0;
    }

    onRecordsChanged: root.refreshSelection()
    onDetailsCodeChanged: {
        root.editingAppearance = false;
        root.cancelCoverSelection();
        root.scrollToTop();
    }
    onCreationExpandedChanged: root.scrollToTop()
    onAppearanceOpenChanged: root.scrollToTop()

    Connections {
        target: root.directory
        function onInviteTemplateChanged() {
            root.fillTemplate();
        }
        function onInvitesChanged() {
            root.refreshSelection();
            const createdCode = root.directory.createdInviteCode;
            const followResult = createdCode !== "" && createdCode !== root.dismissedCreatedCode && root.followCreatedInvite
                && root.visible && root.directory.canViewSelectedInvites && root.selectedInviteCode === "" && root.shownCreatedCode !== createdCode;
            if (!root.directory.inviteBusy && (root.awaitingCreated || followResult)) {
                root.awaitingCreated = false;
                if (createdCode !== "") {
                    root.creationExpanded = false;
                    root.shownCreatedCode = createdCode;
                    root.selectedInviteCode = "";
                }
            }
            if (root.shownCreatedCode !== "" && root.shownCreatedCode !== createdCode)
                root.shownCreatedCode = "";
        }
        function onSelectionChanged() {
            root.reset();
        }
        function onRolesChanged() {
            if (!root.directory.canViewSelectedInvites)
                root.reset();
            if (!root.directory.canCreateSelectedInvite) {
                root.creationExpanded = false;
                root.awaitingCreated = false;
            }
            if (!root.directory.canManageSelectedInvites && root.appearanceOpen)
                root.back();
        }
    }

    FileDialog {
        id: inviteCoverDialog
        objectName: "inviteCoverFilePicker"
        title: qsTr("Choose cover image…")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTranslate("AvatarCropDialog", "Images (*.png *.jpg *.jpeg *.gif *.webp)")]
        property string inviteCode: ""
        property int serverId: 0
        onAccepted: {
            if (serverId !== root.directory.selectedServerId || !root.appearanceOpen)
                return;
            if (root.templateOpen && inviteCode === "")
                root.directory.uploadInviteTemplateCover(selectedFile);
            else if (inviteCode !== "" && inviteCode === root.detailsCode)
                root.directory.uploadInviteCover(inviteCode, selectedFile);
        }
    }

    component PanelHeading: Text {
        color: Theme.textStrong
        font.pixelSize: Theme.fontMd
        font.weight: Font.DemiBold
        elide: Text.ElideRight
        Layout.fillWidth: true
    }

    component FormLabel: Text {
        color: Theme.textNormal
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
    }

    ColumnLayout {
        width: root.availableWidth
        height: Math.max(implicitHeight, root.availableHeight)
        spacing: Theme.space12

        Flow {
            id: inviteActions
            objectName: "inviteCreationRow"
            visible: root.listOpen || !root.management
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight

            DiscordButton {
                objectName: "newInviteButton"
                text: root.creationExpanded ? qsTr("Cancel") : qsTr("Create invite")
                visible: root.directory.canCreateSelectedInvite
                variant: root.creationExpanded ? "neutral" : "primary"
                compact: true
                enabled: !root.working
                onClicked: {
                    if (root.creationExpanded) {
                        root.back();
                    } else {
                        if (root.detailsCode !== "")
                            root.back();
                        root.draftLifetime = "30d";
                        root.draftTargetId = 0;
                        limitField.text = "";
                        root.creationExpanded = true;
                    }
                }
            }

            DiscordButton {
                objectName: "inviteTemplateButton"
                text: qsTr("Invitation template")
                visible: root.management && root.directory.canManageSelectedInvites
                variant: "neutral"
                compact: true
                onClicked: root.openTemplate()
            }

            DiscordButton {
                objectName: "reloadInvitesButton"
                visible: root.listOpen
                text: qsTr("Refresh")
                variant: "neutral"
                compact: true
                onClicked: {
                    if (!root.working) {
                        root.directory.loadOwnInvite();
                        if (root.management && root.directory.canManageSelectedInvites)
                            root.directory.loadInvites();
                    }
                }
            }
        }

        RowLayout {
            visible: root.management && !root.listOpen
            Layout.fillWidth: true
            spacing: Theme.space8
            DiscordButton {
                objectName: "inviteBackButton"
                text: qsTr("Back")
                compact: true
                variant: "neutral"
                onClicked: root.back()
            }
            PanelHeading {
                text: root.creationExpanded ? qsTr("Create invite")
                    : root.templateOpen ? qsTr("Invitation template")
                    : root.editingAppearance ? qsTr("Edit invitation appearance")
                    : qsTr("Invitation details")
            }
        }

        ColumnLayout {
            objectName: "inviteCreationForm"
            visible: root.creationExpanded && root.directory.canCreateSelectedInvite
            spacing: Theme.space8
            Layout.fillWidth: true

            FormLabel {
                text: qsTr("Destination")
            }
            DiscordComboBox {
                objectName: "inviteTargetSelector"
                model: root.directory.inviteTargetOptions
                textRole: "label"
                placeholderText: qsTr("Unavailable voice channel - choose a destination")
                currentIndex: root.directory.inviteTargetOptions.findIndex(option => option.id === root.draftTargetId)
                Layout.fillWidth: true
                Accessible.name: qsTr("Destination")
                onActivated: index => root.draftTargetId = root.directory.inviteTargetOptions[index].id
            }
            FormLabel {
                text: qsTr("Expires after")
            }
            DiscordComboBox {
                objectName: "inviteLifetimeSelector"
                model: root.directory.inviteLifetimeOptions
                textRole: "label"
                currentIndex: root.directory.inviteLifetimeOptions.findIndex(option => option.value === root.draftLifetime)
                Layout.fillWidth: true
                Accessible.name: qsTr("Expires after")
                onActivated: index => root.draftLifetime = root.directory.inviteLifetimeOptions[index].value
            }
            FormLabel {
                text: qsTr("Maximum uses")
            }
            DiscordTextField {
                id: limitField
                objectName: "inviteMaxUsesField"
                placeholderText: qsTr("Unlimited")
                maximumLength: 2147483647
                inputMethodHints: Qt.ImhDigitsOnly
                Layout.fillWidth: true
                Accessible.name: qsTr("Maximum uses")
            }
            Text {
                objectName: "inviteUnlimitedHint"
                text: qsTr("Leave this field empty for unlimited uses")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Text {
                objectName: "inviteLimitError"
                visible: !root.validLimit
                text: qsTr("Enter a whole number greater than zero")
                color: Theme.dangerText
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            DiscordButton {
                objectName: "createInviteButton"
                compact: true
                text: qsTr("Create invite")
                variant: "primary"
                enabled: !root.working && root.directory.canCreateSelectedInvite
                    && root.directory.inviteTargetOptions.some(option => option.id === root.draftTargetId)
                    && root.directory.canCreateInvite(root.draftLifetime, limitField.text, root.draftTargetId)
                Layout.fillWidth: true
                onClicked: {
                    if (!enabled)
                        return;
                    root.awaitingCreated = true;
                    root.directory.createConfiguredInvite(root.draftLifetime, limitField.text, root.draftTargetId, "", "");
                }
            }
        }

        Text {
            objectName: "inviteErrorLabel"
            visible: root.statusError !== ""
            text: root.statusError
            textFormat: Text.PlainText
            color: Theme.dangerText
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        ColumnLayout {
            objectName: "createdInviteDetails"
            visible: root.detailsCode !== "" && !root.creationExpanded && !root.appearanceOpen
            spacing: Theme.space8
            Layout.fillWidth: true

            RowLayout {
                Layout.fillWidth: true
                DiscordTextField {
                    objectName: "createdInviteLinkField"
                    text: root.detailsCode !== "" ? root.directory.inviteLink(root.detailsCode) : ""
                    readOnly: true
                    selectByMouse: true
                    Accessible.name: qsTr("Invite link")
                    Layout.fillWidth: true
                    onTextChanged: cursorPosition = 0
                }
                DiscordButton {
                    objectName: "copyCreatedInviteLinkButton"
                    text: qsTr("Copy link")
                    variant: "primary"
                    enabled: root.detailsCode !== ""
                    onClicked: root.directory.copyInviteLink(root.detailsCode)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                DiscordTextField {
                    objectName: "createdInviteCodeField"
                    text: root.detailsCode
                    readOnly: true
                    selectByMouse: true
                    Accessible.name: qsTr("Invite code")
                    Layout.fillWidth: true
                }
                DiscordButton {
                    objectName: "copyCreatedInviteCodeButton"
                    text: qsTr("Copy code")
                    variant: "neutral"
                    enabled: root.detailsCode !== ""
                    onClicked: root.directory.copyInviteCode(root.detailsCode)
                }
            }
            Flow {
                visible: root.management
                spacing: Theme.space8
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                DiscordButton {
                    objectName: "editInviteAppearanceButton"
                    text: qsTr("Edit invitation appearance")
                    visible: root.directory.canManageSelectedInvites
                    compact: true
                    variant: "neutral"
                    enabled: !root.working
                    onClicked: root.editInviteAppearance()
                }
                DiscordButton {
                    objectName: "revokeInviteButton"
                    text: qsTr("Revoke")
                    visible: root.detailsRecord.canRevoke === true
                    enabled: !root.working
                    compact: true
                    variant: "danger"
                    onClicked: root.directory.deleteInvite(root.detailsCode)
                }
            }
            Text {
                visible: root.management && text !== ""
                text: root.detailsRecord.targetName || ""
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Text {
                objectName: "inviteUsesLabel"
                textFormat: Text.PlainText
                visible: root.management && root.detailsRecord.usesCount !== undefined
                text: root.detailsRecord.maxUses ? qsTr("%1 / %2 uses").arg(root.detailsRecord.usesCount).arg(root.detailsRecord.maxUses)
                    : qsTr("%1 uses - Unlimited").arg(root.detailsRecord.usesCount || "0")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Text {
                textFormat: Text.PlainText
                visible: root.management && !!root.detailsRecord.status
                text: root.detailsRecord.expiresAt ? qsTr("Expires %1").arg(root.dateText(root.detailsRecord.expiresAt)) : qsTr("Never expires")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
            Text {
                objectName: "inviteCreatedAtLabel"
                textFormat: Text.PlainText
                visible: root.management && !!root.detailsRecord.createdAt
                text: root.detailsRecord.createdAt ? qsTr("Created %1").arg(root.dateText(root.detailsRecord.createdAt)) : ""
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
            Text {
                objectName: "inviteUsageSinceLabel"
                textFormat: Text.PlainText
                visible: root.management && !!root.detailsRecord.usageCountSince
                text: root.detailsRecord.usageCountSince ? qsTr("Uses counted since %1; earlier joins are not included.").arg(root.dateText(root.detailsRecord.usageCountSince)) : ""
                color: Theme.textFaint
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        ColumnLayout {
            objectName: "inviteAppearanceEditor"
            visible: root.appearanceOpen && root.directory.canManageSelectedInvites
            Layout.fillWidth: true
            spacing: Theme.space8
            Text {
                text: root.templateOpen ? qsTr("Applies to invitations that use the server template.")
                    : qsTr("Empty fields use the server’s invitation template.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            BusyIndicator {
                visible: root.templateOpen && !root.templateInitialized && root.appearanceWorking
                running: visible
                Layout.alignment: Qt.AlignHCenter
            }
            DiscordButton {
                objectName: "retryInviteTemplateButton"
                text: qsTr("Retry")
                compact: true
                variant: "neutral"
                visible: root.templateOpen && !root.templateInitialized && !root.appearanceWorking
                onClicked: root.directory.loadInviteTemplate()
            }
            GridLayout {
                id: appearanceForm
                visible: !root.templateOpen || root.templateInitialized
                columns: width >= Theme.dp(640) ? 2 : 1
                columnSpacing: Theme.space16
                rowSpacing: Theme.space16
                Layout.fillWidth: true

                ColumnLayout {
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: Theme.dp(400)
                    Layout.alignment: Qt.AlignTop

                    Flow {
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        spacing: Theme.space4

                        Repeater {
                            model: root.appearanceSections
                            delegate: DiscordButton {
                                required property var modelData
                                objectName: "inviteAppearanceTab-" + modelData.id
                                compact: true
                                text: modelData.label
                                variant: root.appearanceSection === modelData.id ? "neutral" : "secondary"
                                Accessible.selected: root.appearanceSection === modelData.id
                                onClicked: {
                                    root.appearanceSection = modelData.id;
                                    decorationGrid.positionViewAtBeginning();
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        visible: root.appearanceSection === "basics"
                        spacing: Theme.space8
                        Layout.fillWidth: true

                        FormLabel {
                            text: qsTr("Invitation greeting")
                        }
                        DiscordTextField {
                            id: editGreetingField
                            objectName: "editInviteGreetingField"
                            placeholderText: qsTr("Optional greeting shown to invitees")
                            maximumLength: 280
                            Layout.fillWidth: true
                            Accessible.name: qsTr("Invitation greeting")
                        }
                        FormLabel {
                            text: qsTranslate("ProfileAppearanceDialog", "Font")
                        }
                        DiscordComboBox {
                            objectName: "editInviteFontCombo"
                            readonly property string inheritedLabel: root.templateOpen ? qsTr("Use default font") : qsTr("Use template font")
                            model: Theme.displayNameFontIds.map(id => id ? Theme.displayNameFontLabel(id) : inheritedLabel)
                            currentIndex: Theme.displayNameFontIds.indexOf(root.draftFont)
                            previewAt: index => Theme.displayNameFontPreview(Theme.displayNameFontIds[index])
                            placeholderText: inheritedLabel
                            Layout.fillWidth: true
                            enabled: !root.appearanceWorking && count > 1
                            Accessible.name: qsTranslate("ProfileAppearanceDialog", "Font")
                            Accessible.description: currentText
                            onActivated: index => root.draftFont = Theme.displayNameFontIds[index]
                        }
                        ColorPicker {
                            id: editAccentPicker
                            objectName: "editInviteAccentPicker"
                            defaultColor: root.inheritedAppearance.appearanceAccent
                                || root.directory.selectedServerAppearanceAccent || Theme.brand
                            defaultColorLabel: root.templateOpen ? qsTr("Use server accent") : qsTr("Use template accent")
                            swatchAccessibleName: qsTr("Choose color")
                            fieldAccessibleName: qsTr("Appearance accent")
                            resetAccessibleDescription: defaultColorLabel
                            Layout.fillWidth: true
                        }
                        FormLabel {
                            text: qsTr("Cover image")
                        }
                        GridLayout {
                            id: coverActions
                            columns: width >= Theme.dp(360) ? 2 : 1
                            columnSpacing: Theme.space8
                            rowSpacing: Theme.space8
                            Layout.fillWidth: true
                            readonly property bool hasCover: root.appearanceRecord.hasCover === true || !!root.appearanceRecord.coverUrl
                            DiscordButton {
                                objectName: "chooseInviteCoverButton"
                                text: coverActions.hasCover ? qsTr("Change cover image") : qsTr("Choose cover image")
                                compact: true
                                variant: "neutral"
                                Layout.fillWidth: true
                                enabled: !root.appearanceWorking
                                onClicked: root.chooseCover()
                            }
                            DiscordButton {
                                objectName: "removeInviteCoverButton"
                                text: qsTr("Remove cover image")
                                compact: true
                                variant: "neutral"
                                Layout.fillWidth: true
                                enabled: coverActions.hasCover && !root.appearanceWorking
                                onClicked: {
                                    if (root.templateOpen)
                                        root.directory.removeInviteTemplateCover();
                                    else
                                        root.directory.removeInviteCover(root.detailsCode);
                                }
                            }
                        }
                    }

                    GridView {
                        id: decorationGrid
                        objectName: "inviteAppearanceOptions"
                        readonly property bool pickingFrame: root.appearanceSection === "frame"
                        readonly property var entries: pickingFrame ? Theme.profileFrameDefinitions : Theme.profileEffectDefinitions
                        readonly property string selected: pickingFrame ? root.draftFrame : root.draftEffect
                        readonly property var inheritedOption: Theme.decorationById(entries,
                            (pickingFrame ? root.inheritedAppearance.appearanceFrame : root.inheritedAppearance.appearanceEffect) || "")
                        readonly property int gap: decorationBar.width + Theme.space4
                        readonly property int columns: Math.max(1, Math.floor(width / (Theme.dp(94) + gap)))
                        visible: root.appearanceSection !== "basics"
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(2, Math.max(1, Math.ceil(count / columns))) * cellHeight
                        cellWidth: Math.max(1, Math.floor(width / columns))
                        cellHeight: Theme.dp(94)
                        model: visible ? [{id: ""}].concat(entries) : []
                        cacheBuffer: 0
                        boundsBehavior: Flickable.StopAtBounds
                        clip: true
                        activeFocusOnTab: visible

                        ScrollBar.vertical: DiscordScrollBar {
                            id: decorationBar
                            thin: true
                        }

                        delegate: DiscordButton {
                            id: tile
                            required property var modelData
                            readonly property var decoration: modelData.id ? modelData : decorationGrid.inheritedOption
                            objectName: "inviteAppearanceOption-" + (modelData.id || "default")
                            width: Math.max(1, decorationGrid.cellWidth - decorationGrid.gap)
                            height: decorationGrid.cellHeight - Theme.space4
                            focus: GridView.isCurrentItem
                            activeFocusOnTab: false
                            enabled: !root.appearanceWorking
                            compact: true
                            text: modelData.id ? Theme.catalogName(modelData)
                                : root.templateOpen ? qsTranslate("ProfileAppearanceDialog", "None") : qsTr("Use template")
                            checked: decorationGrid.selected === modelData.id
                            variant: checked ? "primary" : "neutral"
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: tile.text
                            Accessible.checkable: true
                            Accessible.checked: checked
                            onClicked: tile.choose()
                            Keys.onReturnPressed: tile.choose()

                            function choose(): void {
                                if (decorationGrid.pickingFrame)
                                    root.draftFrame = tile.modelData.id;
                                else
                                    root.draftEffect = tile.modelData.id;
                            }

                            contentItem: ColumnLayout {
                                spacing: Theme.space4

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Layout.minimumHeight: Theme.space24
                                    color: Theme.bgPrimary
                                    radius: Theme.cornerRadius(Theme.radiusSmall)

                                    ProfileOrnament {
                                        anchors.fill: parent
                                        cornerRadius: parent.radius
                                        appearancePreview: true
                                        frame: decorationGrid.pickingFrame ? tile.decoration : null
                                        effect: decorationGrid.pickingFrame ? null : tile.decoration
                                        motionActive: false
                                    }
                                }
                                Text {
                                    objectName: "appearanceOptionName"
                                    visible: !tile.modelData.id
                                    Layout.fillWidth: true
                                    text: tile.text
                                    textFormat: Text.PlainText
                                    color: tile.textColor
                                    font.pixelSize: Theme.fontCaption
                                    horizontalAlignment: Text.AlignHCenter
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8

                        DiscordButton {
                            objectName: "saveInviteAppearanceButton"
                            text: qsTr("Save appearance")
                            variant: "primary"
                            compact: true
                            Layout.fillWidth: true
                            enabled: !root.appearanceWorking && editAccentPicker.valid
                                && (editGreetingField.text.trim() !== (root.appearanceRecord.greeting || "")
                                    || editAccentPicker.color.trim().toUpperCase() !== (root.appearanceRecord.appearanceAccent || "").toUpperCase()
                                    || root.draftEffect !== (root.appearanceRecord.appearanceEffect || "")
                                    || root.draftFrame !== (root.appearanceRecord.appearanceFrame || "")
                                    || root.draftFont !== (root.appearanceRecord.appearanceFont || ""))
                            onClicked: root.saveAppearance()
                        }

                        Item {
                            Layout.preferredWidth: Theme.space24
                            Layout.preferredHeight: Theme.space24

                            BusyIndicator {
                                objectName: "inviteAppearanceBusyIndicator"
                                anchors.fill: parent
                                visible: root.appearanceWorking || (!root.templateOpen && root.directory.inviteTemplateLoading)
                                running: visible
                            }
                        }
                    }
                }

                ColumnLayout {
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: Theme.dp(360)
                    Layout.preferredWidth: Theme.dp(360)
                    Layout.alignment: Qt.AlignTop

                    FormLabel {
                        text: qsTr("Invitation preview")
                    }
                    Loader {
                        objectName: "inviteAppearancePreview"
                        active: appearanceForm.visible && root.appearanceOpen
                        Layout.fillWidth: true
                        sourceComponent: InviteCard {
                            directory: root.directory
                            code: ""
                            previewData: root.previewAppearance
                        }
                    }
                }
            }
        }

        RowLayout {
            visible: root.management && root.listOpen
            spacing: Theme.space8
            Layout.fillWidth: true
            PanelHeading {
                objectName: "activeInvitesHeading"
                text: qsTr("Invite history")
            }
            DiscordComboBox {
                objectName: "inviteHistoryScope"
                visible: root.directory.canManageSelectedInvites
                model: [qsTr("All invites"), qsTr("My invites")]
                currentIndex: root.showAll ? 0 : 1
                compact: true
                Layout.preferredWidth: Theme.dp(150)
                onActivated: index => root.showAll = index === 0
            }
        }

        Item {
            visible: root.management && root.listOpen && root.directory.canViewSelectedInvites
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: Theme.dp(120)

            ListView {
                id: invitesList
                objectName: "serverInvitesList"
                anchors.fill: parent
                anchors.rightMargin: invitesBar.reservesSpace ? invitesBar.width + Theme.space8 : 0
                clip: true
                spacing: Theme.space4
                model: root.allHistory ? root.directory.inviteModel : root.directory.ownInviteModel
                currentIndex: -1
                delegate: Rectangle {
                    id: row
                    required property string code
                    required property string creatorName
                    required property string creatorUsername
                    required property string status
                    required property string targetName
                    width: invitesList.width
                    height: rowContent.implicitHeight + Theme.space16
                    color: rowHover.hovered ? Theme.bgHover : Theme.bgCard
                    radius: Theme.radiusControl
                    HoverHandler {
                        id: rowHover
                    }
                    TapHandler {
                        onTapped: root.selectedInviteCode = row.code
                    }
                    RowLayout {
                        id: rowContent
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.space8
                        spacing: Theme.space8
                        ColumnLayout {
                            spacing: Theme.space4
                            Layout.fillWidth: true
                            RowLayout {
                                spacing: Theme.space8
                                Layout.fillWidth: true
                                Text {
                                    objectName: "inviteCodeLabel"
                                    text: row.code
                                    textFormat: Text.PlainText
                                    color: Theme.textStrong
                                    font.pixelSize: Theme.fontBody
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: Theme.dp(94)
                                    Layout.alignment: Qt.AlignBaseline
                                }
                                Text {
                                    objectName: "inviteStatusLabel"
                                    text: row.status === "expired" ? qsTr("Expired") : row.status === "exhausted" ? qsTr("Exhausted") : qsTr("Active")
                                    color: row.status === "active" ? Theme.textMuted : Theme.dangerText
                                    font.pixelSize: Theme.fontCaption
                                    Layout.alignment: Qt.AlignBaseline
                                }
                                Item {
                                    Layout.fillWidth: true
                                }
                            }
                            GridLayout {
                                columns: row.width >= Theme.dp(440) ? 2 : 1
                                columnSpacing: Theme.space8
                                rowSpacing: Theme.space2
                                Layout.fillWidth: true
                                HistoryName {
                                    objectName: "inviteCreatorLabel"
                                    inviteCode: row.code
                                    text: qsTr("Created by %1").arg(row.creatorName) + (row.creatorUsername !== "" ? " (@" + row.creatorUsername + ")" : "")
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                    Layout.preferredWidth: 1
                                }
                                HistoryName {
                                    objectName: "inviteTargetLabel"
                                    inviteCode: row.code
                                    text: row.targetName
                                    visible: text !== ""
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                    Layout.preferredWidth: 1
                                }
                            }
                        }
                        DiscordButton {
                            objectName: "selectInviteButton"
                            text: qsTr("Details")
                            compact: true
                            variant: "neutral"
                            onClicked: root.selectedInviteCode = row.code
                        }
                    }
                }

                ScrollBar.vertical: DiscordScrollBar {
                    id: invitesBar
                    thin: true
                    revealed: invitesHover.hovered
                }
                HoverHandler {
                    id: invitesHover
                }
            }

            Text {
                objectName: "serverInvitesEmpty"
                anchors.centerIn: parent
                text: root.working ? qsTr("Loading invites...") : qsTr("No invites yet")
                visible: invitesList.count === 0 && root.statusError === ""
                color: Theme.textFaint
                font.pixelSize: Theme.fontBody
            }
        }

        Item {
            visible: !root.management || !root.listOpen
            Layout.fillHeight: true
        }
    }

    function dateText(value: string): string {
        const date = new Date(value);
        return isNaN(date.getTime()) ? value : Qt.formatDateTime(date, "dd MMM yyyy, HH:mm");
    }
}
