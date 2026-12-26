pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Directory directory
    required property App.AvatarTint avatarTint
    required property App.Messages messages
    required property App.LanguageSettings languageSettings
    property bool mobile: Platform.isMobile
    readonly property int minimumDesktopWidth: Theme.dp(700)
    readonly property bool compactLayout: root.mobile || root.width < root.minimumDesktopWidth || root.height < Theme.dp(580)
    topPadding: root.compactLayout ? Theme.space8 : Theme.space16
    property bool roleEditorOpen: false
    property int roleId: -1
    property int explicitSearchRoleId: -1
    property int pendingRoleSearchGeneration: -1
    property int revealingSearchRoleId: -1
    onRoleIdChanged: root.validateRoleReveal()
    onExplicitSearchRoleIdChanged: root.validateRoleReveal()
    property alias searchModel: settingsSearchModel
    property alias searchSession: settingsSearchSession
    readonly property bool choosingSearchRole: root.pendingRoleSearchGeneration >= 0
    readonly property bool showSearchResults: settingsSearchSession.mode === SettingsSearchSession.Results

    App.SettingsSearchModel {
        id: settingsSearchModel
        languageSettings: root.languageSettings
        contextKey: "server/" + root.directory.selectedServerId
        onContextKeyChanged: {
            root.explicitSearchRoleId = -1;
            root.pendingRoleSearchGeneration = -1;
        }
        sections: [overviewDefinition, tagDefinition, notificationDefinition, rolesDefinition, rolePermissionsDefinition, membersDefinition, invitesDefinition, activationDefinition, activationPermissionsDefinition, mediaTemplateDefinition]
    }
    SettingsSearchSession {
        id: settingsSearchSession
        model: settingsSearchModel
        currentSectionId: root.page
        onModeChanged: {
            if (mode !== SettingsSearchSession.Revealing)
                root.revealingSearchRoleId = -1;
            if (mode !== SettingsSearchSession.ChoosingTarget && mode !== SettingsSearchSession.Revealing)
                root.pendingRoleSearchGeneration = -1;
        }
        onRouteRequested: (entry, generation) => root.routeSearch(entry, generation)
    }
    ServerOverviewSearchDefinition {
        id: overviewDefinition
        directory: root.directory
    }
    ServerTagSearchDefinition {
        id: tagDefinition
        directory: root.directory
    }
    MessageNotificationSearchDefinition {
        id: notificationDefinition
    }
    ServerMembersSearchDefinition {
        id: membersDefinition
        directory: root.directory
    }
    ServerInvitesSearchDefinition {
        id: invitesDefinition
        directory: root.directory
    }
    ServerMediaTemplateSearchDefinition {
        id: mediaTemplateDefinition
        directory: root.directory
    }
    ServerRolesSearchDefinition {
        id: rolesDefinition
        directory: root.directory
        explicitRoleId: root.explicitSearchRoleId
        editable: root.editable
        isEveryone: !!root.selectedRole.isEveryone
    }
    RolePermissionSearchDefinition {
        id: rolePermissionsDefinition
        directory: root.directory
        explicitRoleId: root.explicitSearchRoleId
        targetLabel: rolesDefinition.explicitRole.name || ""
        editable: root.editable
        disabledReason: rolesDefinition.editReason
    }
    App.SettingsSearchSection {
        id: activationDefinition
        sectionId: "activation"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Activation")
        readonly property bool included: !root.directory.selectedServerRolesEnabled && root.directory.isSelectedServerOwner
        readonly property alias preview: activationPreviewEntry
        App.SettingsSearchEntry {
            id: activationPreviewEntry
            key: "server.activation.preview"
            translationContext: "ServerSettingsDialog"
            titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Review permissions")
            hintSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Activation applies @everyone, assigned roles and channel overrides. The owner keeps full control. Review the changes before activating.")
            included: activationDefinition.included
            availability: !root.directory.roleSaving ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
            disabledReason: qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "Wait for the current role operation to finish."))
        }
    }
    RolePermissionSearchDefinition {
        id: activationPermissionsDefinition
        directory: root.directory
        roleTargets: false
        visibleTargets: activationDefinition.included && root.directory.activationPreview.everyonePermissions !== undefined
        keyPrefix: "server.activation.permissions/"
    }
    closePolicy: (settingsSearchSession.hasQuery() ? Popup.NoAutoClose : Popup.CloseOnEscape) | Popup.CloseOnPressOutside
    Shortcut {
        sequence: "Ctrl+F"
        enabled: root.visible
        onActivated: searchField.focusQuery()
    }

    property bool creating: false
    property bool creationPending: false
    property var existingRoleIds: []
    property var permissions: []
    property string loadedRoleKey: ""
    // "roles", "overview", "serverTag", "members", "invites", "notifications", "activation" or "mediaTemplate".
    property string page: "roles"
    property var savedMediaTemplate: ({})
    property var mediaTemplateDraft: ({})
    property bool mediaTemplateWasSaved: false
    property bool mediaTemplateApplyPending: false
    property int notificationServerId: -1
    property int selectedNotificationMode: App.Messages.NotificationMode.Inherit
    readonly property bool overviewPage: root.page === "overview"
    readonly property bool serverTagPage: root.page === "serverTag"
    readonly property bool membersPage: root.page === "members"
    readonly property bool activationPage: root.page === "activation"
    readonly property bool invitesPage: root.page === "invites"
    readonly property bool notificationsPage: root.page === "notifications"
    readonly property bool mediaTemplatePage: root.page === "mediaTemplate"
    readonly property bool mediaTemplateDirty: root.mediaTemplateDraft.voiceBitrate !== root.savedMediaTemplate.voiceBitrate
        || root.mediaTemplateDraft.streamAudioBitrate !== root.savedMediaTemplate.streamAudioBitrate
        || root.mediaTemplateDraft.streamMaxBitrate !== root.savedMediaTemplate.streamMaxBitrate
        || root.mediaTemplateDraft.streamMaxHeight !== root.savedMediaTemplate.streamMaxHeight
        || root.mediaTemplateDraft.streamMaxFps !== root.savedMediaTemplate.streamMaxFps
    readonly property bool canViewInvites: invitesDefinition.canViewInvites
    onInvitesPageChanged: Qt.callLater(root.revealInvitesTab)
    onCompactLayoutChanged: Qt.callLater(root.revealInvitesTab)
    onOpened: root.revealInvitesTab()
    property int draggedRoleId: -1
    property int dropRoleId: -1
    property bool dropBefore: true
    property point roleDragPointer: Qt.point(0, 0)
    property real roleDragGrabOffsetY: 0
    signal memberProfileRequested(int userId, Item anchor)
    readonly property ServerOverviewPanel overviewPanel: (overviewLoader.item as OverviewTab)?.panel ?? null
    readonly property ServerTagPanel serverTagPanel: (serverTagLoader.item as ServerTagTab)?.panel ?? null
    readonly property ServerInvitesPanel invitesPanel: invitesLoader.item as ServerInvitesPanel
    readonly property RolesTab rolesTab: rolesLoader.item as RolesTab
    readonly property DiscordTextField roleName: root.rolesTab?.roleNameField ?? null
    readonly property ColorPicker roleColor: root.rolesTab?.roleColorPicker ?? null
    readonly property DiscordSwitch hoistSwitch: root.rolesTab?.roleHoistSwitch ?? null
    readonly property ListView roleList: root.rolesTab?.rolesListView ?? null
    readonly property var selectedRole: root.directory.roles.find(role => role.id === root.roleId) || ({})
    readonly property bool editable: root.directory.canManageSelectedRoles && (root.creating || !!root.selectedRole.canEdit) && (!root.directory.roleSaving || root.directory.roleReordering)
    readonly property bool validForm: root.roleName !== null && root.roleColor !== null
        && root.roleName.text.trim() !== ""
        && root.roleName.text.trim().length <= root.directory.nameMaxLength
        && root.roleColor.valid
    readonly property string roleHelpText: qsTr("The highest role with a colour sets the member's name colour. You can manage and assign roles below your highest role. The server owner can manage all roles.") + "\n\n" + qsTr("Drag the handles to reorder. @everyone stays last.")

    objectName: "serverSettingsDialog"
    title: qsTr("Server settings")
    preferredWidth: Overlay.overlay && !root.mobile
        ? Math.min(Theme.dp(1160), Math.max(root.minimumDesktopWidth, Math.round(Overlay.overlay.width * 0.72))) : 780
    preferredHeight: Overlay.overlay && !root.mobile
        ? Math.min(Theme.dp(980), Math.round(Overlay.overlay.height * 0.94)) : 660
    width: Overlay.overlay
        ? Math.max(1, Math.min(root.preferredWidth, Overlay.overlay.width - (root.mobile ? Theme.space16 : Theme.space32)))
        : root.preferredWidth
    height: Overlay.overlay
        ? Math.max(1, Math.min(root.preferredHeight, Overlay.overlay.height - (root.mobile ? Theme.space16 : Theme.space32)))
        : root.preferredHeight
    leftPadding: root.mobile ? Theme.space16 : Theme.space24
    rightPadding: root.mobile ? Theme.space16 : Theme.space24
    acceptText: qsTr("Close")
    acceptVariant: "neutral"
    acceptObjectName: "closeServerRolesButton"
    footerLeading: root.compactLayout ? null : overviewActions
    Component {
        id: overviewActions
        RowLayout {
            spacing: Theme.space8
            DiscordButton {
                objectName: "leaveServerButton"
                visible: root.overviewPage && !root.directory.isSelectedServerOwner
                text: qsTr("Leave Server")
                variant: "danger"
                onClicked: root.overviewPanel?.openLeaveConfirmation()
            }
            DiscordButton {
                objectName: "deleteServerButton"
                visible: root.overviewPage && root.directory.isSelectedServerOwner
                text: qsTr("Delete Server")
                variant: "danger"
                onClicked: root.overviewPanel?.openDeleteConfirmation()
            }
        }
    }
    onAboutToShow: {
        root.loadServerMediaTemplate();
        if (root.mobile) {
            root.contentItem.forceActiveFocus(Qt.PopupFocusReason);
            InputMethod.hide();
        }
    }
    onAboutToHide: {
        settingsSearchSession.clear();
        root.explicitSearchRoleId = -1;
        root.pendingRoleSearchGeneration = -1;
    }
    onClosed: {
        root.cancelRoleDrag();
        activationConfirmation.close();
        applyMediaTemplateConfirmation.close();
        deleteConfirmation.close();
        root.roleColor?.closePickers();
        root.invitesPanel?.reset();
    }

    Connections {
        target: root.messages
        function onNotificationModeChanged() {
            if (root.opened && root.notificationsPage)
                root.syncNotificationMode();
        }
    }

    Shortcut {
        sequence: "Back"
        enabled: root.mobile && root.visible
        onActivated: {
            if (settingsSearchSession.handleEscape())
                return;
            if (root.page === "roles" && root.roleEditorOpen)
                root.showRoleList();
            else
                root.close();
        }
    }

    component LazyTab: Loader {
        id: tab
        required property bool selected
        property bool loadedOnce: false
        active: tab.selected || tab.loadedOnce
        visible: tab.selected
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumWidth: 0
        Layout.minimumHeight: 0
        onStatusChanged: if (status === Loader.Ready) loadedOnce = true
    }

    component OverviewTab: ScrollView {
        id: overviewScroll
        readonly property alias panel: overviewPanel
        objectName: "serverOverviewScroll"
        clip: true
        contentWidth: availableWidth
        rightPadding: overviewScrollBar.reservesSpace ? overviewScrollBar.width + Theme.space8 : 0
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: DiscordScrollBar {
            id: overviewScrollBar
            objectName: "serverOverviewScrollBar"
            parent: overviewScroll
            x: overviewScroll.width - width
            y: overviewScroll.topPadding
            height: overviewScroll.availableHeight
        }
        ColumnLayout {
            width: overviewScroll.availableWidth
            spacing: Theme.space12
            ServerOverviewPanel {
                id: overviewPanel
                avatarTint: root.avatarTint
                objectName: "serverSettingsOverviewPanel"
                directory: root.directory
                searchDefinition: overviewDefinition
                searchSession: settingsSearchSession
                searchViewport: overviewScroll.contentItem
                Layout.fillWidth: true
            }
            Loader {
                active: root.compactLayout && root.overviewPage
                sourceComponent: overviewActions
                Layout.fillWidth: true
            }
        }
    }

    component ServerTagTab: ScrollView {
        id: serverTagScroll
        readonly property alias panel: serverTagPanel
        objectName: "serverTagScroll"
        clip: true
        contentWidth: availableWidth
        rightPadding: serverTagScrollBar.reservesSpace ? serverTagScrollBar.width + Theme.space8 : 0
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: DiscordScrollBar {
            id: serverTagScrollBar
            objectName: "serverTagScrollBar"
            parent: serverTagScroll
            x: serverTagScroll.width - width
            y: serverTagScroll.topPadding
            height: serverTagScroll.availableHeight
        }
        ServerTagPanel {
            id: serverTagPanel
            objectName: "serverSettingsTagPanel"
            directory: root.directory
            searchDefinition: tagDefinition
            searchSession: settingsSearchSession
            searchViewport: serverTagScroll.contentItem
            width: serverTagScroll.availableWidth
            height: implicitHeight
        }
    }

    component RolesTab: RowLayout {
        readonly property alias roleNameField: roleName
        readonly property alias roleColorPicker: roleColor
        readonly property alias roleHoistSwitch: hoistSwitch
        readonly property alias rolesListView: roleList
        spacing: Theme.space16

        ColumnLayout {
            objectName: "serverRoleListPane"
            visible: root.choosingSearchRole || !root.compactLayout || !root.roleEditorOpen
            Layout.preferredWidth: root.compactLayout || root.choosingSearchRole ? -1 : 205
            Layout.minimumWidth: root.compactLayout || root.choosingSearchRole ? 0 : 205
            Layout.maximumWidth: root.compactLayout || root.choosingSearchRole ? Infinity : 205
            Layout.fillWidth: root.compactLayout || root.choosingSearchRole
            Layout.fillHeight: true
            spacing: Theme.space8
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space4
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space4
                    Text {
                        text: qsTr("Roles, highest first")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }
                    IconButton {
                        id: roleHelpButton
                        objectName: "roleHierarchyHelpButton"
                        focusPolicy: Qt.StrongFocus
                        hoverEnabled: true
                        Accessible.name: qsTr("Role hierarchy help")
                        Accessible.description: root.roleHelpText
                        onClicked: {
                            roleHelpPopup.visible ? roleHelpPopup.close() : roleHelpPopup.open();
                        }
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        Keys.onEscapePressed: function (event) {
                            roleHelpPopup.close();
                            event.accepted = true;
                        }
                        onVisibleChanged: if (!visible)
                            roleHelpPopup.close()
                        contentItem: Item {
                            Rectangle {
                                anchors.centerIn: parent
                                width: Theme.space16
                                height: width
                                radius: width / 2
                                color: "transparent"
                                border.color: roleHelpButton.visualFocus ? Theme.focusRing : Theme.textMuted
                                Text {
                                    anchors.centerIn: parent
                                    text: "?"
                                    color: Theme.textMuted
                                    font {
                                        pixelSize: Theme.fontCaption
                                        weight: Font.DemiBold
                                    }
                                }
                            }
                        }
                        Popup {
                            id: roleHelpPopup
                            objectName: "roleHierarchyHelpPopup"
                            enter: SurfaceEnterTransition {}
                            exit: SurfaceExitTransition {}
                            popupType: Popup.Item
                            parent: roleHelpButton
                            function buttonPosition() {
                                let item = roleHelpButton;
                                let x = 0;
                                let y = 0;
                                // Reading the ancestor coordinates keeps this position
                                // reactive when the compact chrome changes its layout.
                                while (item && item !== root.contentItem) {
                                    x += item.x;
                                    y += item.y;
                                    item = item.parent;
                                }
                                return Qt.point(x, y);
                            }
                            x: {
                                const buttonX = roleHelpPopup.buttonPosition().x;
                                const popupX = Math.max(Theme.space8, Math.min(buttonX, root.contentItem.width - width - Theme.space8));
                                return popupX - buttonX;
                            }
                            y: {
                                const buttonY = roleHelpPopup.buttonPosition().y;
                                const desiredY = buttonY + roleHelpButton.height + Theme.space4;
                                const popupY = Math.max(Theme.space8, Math.min(desiredY, root.contentItem.height - height - Theme.space8));
                                return popupY - buttonY;
                            }
                            width: Math.min(320, root.contentItem.width - Theme.space16)
                            padding: Theme.space12
                            focus: true
                            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                            background: Rectangle {
                                color: Theme.popup
                                border.color: Theme.popupBorder
                                border.width: Theme.popupOutlineWidth
                                radius: Theme.radiusSurface
                            }
                            contentItem: Text {
                                objectName: "roleHierarchyExplanation"
                                textFormat: Text.PlainText
                                text: root.roleHelpText
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }
            ListView {
                id: roleList
                objectName: "serverRolesList"
                model: root.directory.roleModel
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: root.draggedRoleId < 0
                cacheBuffer: root.draggedRoleId >= 0 ? contentHeight : 0
                ScrollBar.vertical: DiscordScrollBar {}
                delegate: ItemDelegate {
                    id: roleRow
                    required property var model
                    readonly property var modelData: ({
                            id: roleRow.model.id,
                            name: roleRow.model.name,
                            color: roleRow.model.color,
                            position: roleRow.model.position,
                            hoist: roleRow.model.hoist,
                            isEveryone: roleRow.model.isEveryone,
                            permissions: roleRow.model.permissions,
                            canEdit: roleRow.model.canEdit,
                            canDelete: roleRow.model.canDelete,
                            canMoveUp: roleRow.model.canMoveUp,
                            canMoveDown: roleRow.model.canMoveDown
                        })
                    objectName: "serverRole_" + roleRow.modelData.id
                    width: roleList.width
                    height: Theme.controlHeight
                    opacity: root.draggedRoleId === roleRow.modelData.id ? 0.5 : 1
                    highlighted: !root.creating && root.roleId === roleRow.modelData.id
                    onClicked: root.chooseRole(roleRow.modelData)
                    contentItem: RowLayout {
                        spacing: Theme.space4
                        Item {
                            id: roleGrip
                            objectName: "serverRoleDragHandle_" + roleRow.modelData.id
                            readonly property bool reorderable: root.directory.canManageSelectedRoles && !roleRow.modelData.isEveryone && !!roleRow.modelData.canEdit && (!!roleRow.modelData.canMoveUp || !!roleRow.modelData.canMoveDown)
                            readonly property bool draggable: roleGrip.reorderable && !root.directory.roleSaving
                            readonly property string lockReason: {
                                if (roleRow.modelData.isEveryone)
                                    return qsTr("@everyone always stays last.");
                                if (!root.directory.canManageSelectedRoles)
                                    return "";
                                if (!roleRow.modelData.canEdit)
                                    return qsTr("This role is at or above your highest role.");
                                return qsTr("This role has no other available position.");
                            }
                            Layout.preferredWidth: Theme.space16
                            Layout.fillHeight: true
                            Grid {
                                anchors.centerIn: parent
                                columns: 2
                                spacing: 2
                                visible: roleGrip.reorderable
                                Repeater {
                                    model: 6
                                    Rectangle {
                                        width: 2
                                        height: 2
                                        radius: 1
                                        color: Theme.textMuted
                                    }
                                }
                            }
                            Item {
                                objectName: "serverRoleLock_" + roleRow.modelData.id
                                anchors.fill: parent
                                Accessible.name: qsTr("Role order locked")
                                Accessible.description: roleGrip.lockReason
                                visible: !roleGrip.reorderable
                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.verticalCenterOffset: -Theme.space2
                                    width: Theme.space8
                                    height: Theme.space8
                                    radius: Theme.radiusSmall
                                    color: "transparent"
                                    border.color: Theme.textMuted
                                }
                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.verticalCenterOffset: Theme.space2
                                    width: Theme.space12
                                    height: Theme.space8
                                    radius: Theme.space2
                                    color: Theme.textMuted
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: roleGrip.draggable
                                hoverEnabled: true
                                preventStealing: true
                                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                property point pressPosition: Qt.point(0, 0)
                                property bool movingRole: false
                                onPressed: mouse => {
                                    pressPosition = Qt.point(mouse.x, mouse.y);
                                    movingRole = false;
                                }
                                onPositionChanged: mouse => {
                                    if (!pressed)
                                        return;
                                    if (!movingRole && Math.max(Math.abs(mouse.x - pressPosition.x), Math.abs(mouse.y - pressPosition.y)) >= Theme.space8) {
                                        movingRole = true;
                                        root.roleDragGrabOffsetY = pressPosition.y;
                                        root.draggedRoleId = roleRow.modelData.id;
                                    }
                                    if (movingRole && root.draggedRoleId >= 0)
                                        root.updateRoleDrop(mapToItem(roleList, mouse.x, mouse.y));
                                }
                                onReleased: mouse => {
                                    if (movingRole) {
                                        root.updateRoleDrop(mapToItem(roleList, mouse.x, mouse.y));
                                        root.finishRoleDrag();
                                    } else
                                        root.chooseRole(roleRow.modelData);
                                    movingRole = false;
                                }
                                onCanceled: {
                                    movingRole = false;
                                    root.cancelRoleDrag();
                                }
                            }
                        }
                        Text {
                            text: roleRow.modelData.name
                            textFormat: Text.PlainText
                            color: roleRow.modelData.color
                                ? Theme.withContrast(roleRow.modelData.color,
                                    roleRow.highlighted ? Theme.bgSelected : roleRow.hovered ? Theme.bgHover : root.surfaceColor)
                                : Theme.textNormal
                            font.pixelSize: Theme.fontBody
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    background: Rectangle {
                        color: roleRow.highlighted ? Theme.bgSelected : roleRow.hovered ? Theme.bgHover : "transparent"
                        radius: Theme.radiusControl
                    }
                }
                Rectangle {
                    objectName: "serverRoleDragPreview"
                    visible: root.draggedRoleId >= 0
                    z: 2
                    x: Theme.space4
                    y: Math.max(0, Math.min(roleList.height - height, root.roleDragPointer.y - root.roleDragGrabOffsetY))
                    width: roleList.width - Theme.space8
                    height: Theme.controlHeight
                    color: Theme.bgSelected
                    border.color: Theme.brand
                    radius: Theme.radiusControl
                    Text {
                        anchors.fill: parent
                        anchors.margins: Theme.space8
                        readonly property var role: root.directory.roles.find(value => value.id === root.draggedRoleId) || ({})
                        text: role.name || ""
                        textFormat: Text.PlainText
                        color: role.color || Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                }
                Timer {
                    interval: 60
                    repeat: true
                    running: root.draggedRoleId >= 0 && (root.roleDragPointer.y < Theme.space24 || root.roleDragPointer.y > roleList.height - Theme.space24)
                    onTriggered: {
                        const direction = root.roleDragPointer.y < Theme.space24 ? -1 : 1;
                        const maximum = Math.max(0, roleList.contentHeight - roleList.height);
                        roleList.contentY = Math.max(0, Math.min(maximum, roleList.contentY + direction * Theme.space12));
                        root.updateRoleDrop(root.roleDragPointer);
                    }
                }
            }
            DiscordButton {
                objectName: "createRoleButton"
                variant: "primary"
                text: qsTr("Create role")
                visible: root.directory.canManageSelectedRoles && !root.choosingSearchRole
                enabled: (!root.directory.roleSaving || root.directory.roleReordering) && root.directory.roles.length < 65
                Layout.fillWidth: true
                onClicked: root.newRole()
            }
        }

        ScrollView {
            id: roleEditorPane
            objectName: "serverRoleEditorPane"
            visible: !root.choosingSearchRole && (!root.compactLayout || root.roleEditorOpen)
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            rightPadding: roleEditorScrollBar.reservesSpace ? roleEditorScrollBar.width + Theme.space8 : 0
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: DiscordScrollBar {
                id: roleEditorScrollBar
                objectName: "serverRoleEditorScrollBar"
                parent: roleEditorPane
                x: roleEditorPane.width - width
                y: roleEditorPane.topPadding
                height: roleEditorPane.availableHeight
            }
            ColumnLayout {
                objectName: "serverRoleEditorContent"
                width: roleEditorPane.availableWidth
                spacing: Theme.space12
                visible: root.creating || root.roleId >= 0

                DiscordButton {
                    objectName: "backToServerRolesButton"
                    visible: root.compactLayout
                    text: qsTr("Back to roles")
                    variant: "neutral"
                    onClicked: root.showRoleList()
                }
                Text {
                    text: root.creating ? qsTr("New role") : qsTr("Edit role")
                    color: Theme.textStrong
                    font {
                        pixelSize: Theme.fontLg
                        weight: Font.DemiBold
                    }
                }
                ColumnLayout {
                    id: roleNameRow
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    Text {
                        textFormat: Text.PlainText
                        text: root.entryTitle(rolesDefinition.name)
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                    DiscordTextField {
                        id: roleName
                        objectName: "serverRoleNameField"
                        enabled: rolesDefinition.nameEditable
                        opacity: !enabled ? 0.5 : 1
                        maximumLength: root.directory.nameMaxLength
                        Layout.fillWidth: true
                    }
                    SettingsSearchReason {
                        entry: rolesDefinition.name
                    }
                    Instantiator {
                        model: settingsSearchSession ? 1 : 0
                        delegate: SettingsSearchAnchor {
                            session: root.searchSession
                            entry: rolesDefinition.name
                            targetItem: roleNameRow
                            viewport: roleEditorPane.contentItem
                            focusItem: roleName
                        }
                    }
                }

                ColumnLayout {
                    id: roleColourRow
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    Text {
                        textFormat: Text.PlainText
                        text: root.entryTitle(rolesDefinition.colour)
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                    ColorPicker {
                        id: roleColor
                        objectName: "serverRoleColorPicker"
                        fieldObjectName: "serverRoleColorField"
                        editable: rolesDefinition.editable
                        opacity: !editable ? 0.5 : 1
                        Layout.fillWidth: true
                    }
                    SettingsSearchReason {
                        entry: rolesDefinition.colour
                    }
                    Instantiator {
                        model: settingsSearchSession ? 1 : 0
                        delegate: SettingsSearchAnchor {
                            session: root.searchSession
                            entry: rolesDefinition.colour
                            targetItem: roleColourRow
                            viewport: roleEditorPane.contentItem
                            focusItem: roleColor.focusItem
                        }
                    }
                }

                ColumnLayout {
                    id: hoistRow
                    spacing: Theme.space8
                    Layout.fillWidth: true
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            textFormat: Text.PlainText
                            text: root.entryTitle(rolesDefinition.hoist)
                            color: Theme.textNormal
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        DiscordSwitch {
                            id: hoistSwitch
                            objectName: "serverRoleHoistSwitch"
                            enabled: rolesDefinition.nameEditable
                        }
                    }
                    SettingsSearchReason {
                        entry: rolesDefinition.hoist
                    }
                    Instantiator {
                        model: settingsSearchSession ? 1 : 0
                        delegate: SettingsSearchAnchor {
                            session: root.searchSession
                            entry: rolesDefinition.hoist
                            targetItem: hoistRow
                            viewport: roleEditorPane.contentItem
                            focusItem: hoistSwitch
                        }
                    }
                }

                GridLayout {
                    visible: !root.creating && !root.selectedRole.isEveryone
                    columns: root.compactLayout ? 1 : 2
                    columnSpacing: Theme.space8
                    rowSpacing: Theme.space8
                    Layout.fillWidth: true
                    DiscordButton {
                        objectName: "moveRoleUpButton"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: qsTr("Move up")
                        compact: true
                        variant: "neutral"
                        enabled: root.editable && !!root.selectedRole.canMoveUp
                        onClicked: {
                            if (!root.directory.roleSaving)
                                root.directory.moveRole(root.roleId, 1);
                        }
                    }
                    DiscordButton {
                        objectName: "moveRoleDownButton"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: qsTr("Move down")
                        compact: true
                        variant: "neutral"
                        enabled: root.editable && !!root.selectedRole.canMoveDown
                        onClicked: {
                            if (!root.directory.roleSaving)
                                root.directory.moveRole(root.roleId, -1);
                        }
                    }
                }
                Text {
                    text: qsTr("Permissions")
                    color: Theme.textStrong
                    font {
                        pixelSize: Theme.fontMd
                        weight: Font.DemiBold
                    }
                }
                RolePermissionList {
                    objectName: "serverRolePermissions"
                    searchDefinition: rolePermissionsDefinition
                    searchSession: settingsSearchSession
                    searchViewport: roleEditorPane.contentItem
                    options: root.directory.permissionOptions
                    permissions: root.permissions
                    editable: root.editable
                    onPermissionsEdited: values => root.permissions = values
                    Layout.fillWidth: true
                }
                GridLayout {
                    columns: root.compactLayout ? 1 : 3
                    columnSpacing: Theme.space8
                    rowSpacing: Theme.space8
                    Layout.fillWidth: true
                    DiscordButton {
                        objectName: "deleteRoleButton"
                        Layout.fillWidth: root.compactLayout
                        Layout.minimumWidth: 0
                        text: qsTr("Delete role")
                        variant: "danger"
                        visible: !root.creating && !root.selectedRole.isEveryone
                        enabled: root.editable && !!root.selectedRole.canDelete
                        onClicked: {
                            if (!root.directory.roleSaving)
                                deleteConfirmation.open();
                        }
                    }
                    Item {
                        visible: !root.compactLayout
                        Layout.fillWidth: true
                    }
                    DiscordButton {
                        objectName: "saveRoleButton"
                        Layout.fillWidth: root.compactLayout
                        Layout.minimumWidth: 0
                        variant: "primary"
                        text: root.creating ? qsTr("Create") : qsTr("Save role")
                        enabled: root.editable && root.validForm
                        onClicked: {
                            if (root.directory.roleSaving)
                                return;
                            if (root.creating) {
                                root.creationPending = true;
                                root.existingRoleIds = root.directory.roles.map(role => role.id);
                                root.directory.createRole(roleName.text.trim(), roleColor.color.trim(), hoistSwitch.checked, root.permissions);
                            } else
                                root.directory.updateRole(root.roleId, roleName.text.trim(), roleColor.color.trim(), hoistSwitch.checked, root.permissions);
                        }
                    }
                }
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: root.compactLayout ? Theme.space4 : Theme.space12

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
            needsTargetPrompt: qsTr("Choose a role")
            session: settingsSearchSession
            visible: root.showSearchResults
            Layout.fillWidth: true
            Layout.fillHeight: true
        }
        ColumnLayout {
            id: settingsPages
            visible: !root.showSearchResults
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: root.compactLayout ? Theme.space4 : Theme.space12
            Flickable {
                id: settingsTabsViewport
                objectName: "serverSettingsTabsViewport"
                onWidthChanged: Qt.callLater(root.revealInvitesTab)
                Layout.fillWidth: true
                implicitHeight: settingsTabs.implicitHeight + (root.compactLayout && settingsTabsScrollBar.overflowing ? settingsTabsScrollBar.implicitHeight + Theme.space4 : 0)
                contentWidth: settingsTabs.width
                contentHeight: settingsTabs.height
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                interactive: root.compactLayout
                clip: true
                ScrollBar.horizontal: DiscordScrollBar {
                    id: settingsTabsScrollBar
                    objectName: "serverSettingsTabsScrollBar"
                    policy: root.compactLayout ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                }

                Flow {
                    id: settingsTabs
                    width: root.compactLayout ? implicitWidth : settingsTabsViewport.width
                    height: root.compactLayout ? Theme.controlHeightCompact : implicitHeight
                    flow: root.compactLayout ? Flow.TopToBottom : Flow.LeftToRight
                    spacing: Theme.space8
                    DiscordButton {
                        id: serverOverviewTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverOverviewTabControl)
                        objectName: "serverOverviewTab"
                        text: qsTranslate(overviewDefinition.translationContext, overviewDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.overviewPage ? "neutral" : "secondary"
                        onClicked: root.showOverview()
                    }
                    DiscordButton {
                        id: serverTagTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverTagTabControl)
                        objectName: "serverTagTab"
                        text: qsTranslate(tagDefinition.translationContext, tagDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.serverTagPage ? "neutral" : "secondary"
                        onClicked: root.showServerTag()
                    }
                    DiscordButton {
                        id: serverRolesTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverRolesTabControl)
                        objectName: "serverRolesTab"
                        text: qsTranslate("ServerSettingsDialog", rolesDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.page === "roles" ? "neutral" : "secondary"
                        onClicked: {
                            root.page = "roles";
                            if (root.mobile)
                                root.showRoleList();
                        }
                    }
                    DiscordButton {
                        id: serverMembersTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverMembersTabControl)
                        objectName: "serverMembersTab"
                        text: qsTranslate("ServerSettingsDialog", membersDefinition.members.titleSource)
                        compact: root.compactLayout
                        variant: root.membersPage ? "neutral" : "secondary"
                        onClicked: root.page = "members"
                    }
                    DiscordButton {
                        id: serverNotificationsTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverNotificationsTabControl)
                        objectName: "serverNotificationsTab"
                        text: qsTranslate(notificationDefinition.translationContext, notificationDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.notificationsPage ? "neutral" : "secondary"
                        onClicked: root.showNotifications()
                    }
                    DiscordButton {
                        id: serverInvitesTabControl
                        onXChanged: Qt.callLater(root.revealInvitesTab)
                        onWidthChanged: Qt.callLater(root.revealInvitesTab)
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverInvitesTabControl)
                        objectName: "serverInvitesTab"
                        visible: root.canViewInvites
                        text: qsTranslate("ServerSettingsDialog", invitesDefinition.invites.titleSource)
                        compact: root.compactLayout
                        variant: root.invitesPage ? "neutral" : "secondary"
                        onClicked: root.showInvites()
                    }
                    DiscordButton {
                        id: serverRoleActivationTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverRoleActivationTabControl)
                        objectName: "serverRoleActivationTab"
                        visible: activationDefinition.included
                        text: qsTranslate("ServerSettingsDialog", activationDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.activationPage ? "neutral" : "secondary"
                        onClicked: root.page = "activation"
                    }
                    DiscordButton {
                        id: serverMediaTemplateTabControl
                        onActiveFocusChanged: if (activeFocus)
                            root.revealTab(serverMediaTemplateTabControl)
                        objectName: "serverMediaTemplateTab"
                        visible: mediaTemplateDefinition.available
                        text: qsTranslate(mediaTemplateDefinition.translationContext, mediaTemplateDefinition.titleSource)
                        compact: root.compactLayout
                        variant: root.mediaTemplatePage ? "neutral" : "secondary"
                        onClicked: root.page = "mediaTemplate"
                    }
                }
            }

            Text {
                visible: root.page === "roles" && !root.directory.selectedServerRolesEnabled
                text: qsTr("Role permissions are not active yet. Prepare roles, assignments and channel overrides before activation.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            LazyTab {
                selected: root.notificationsPage
                sourceComponent: Flickable {
                    id: notificationViewport
                    clip: true
                    contentWidth: width
                    contentHeight: Math.max(height, notificationsPageControl.implicitHeight)
                    interactive: contentHeight > height
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    Item {
                        width: notificationViewport.width
                        height: notificationViewport.contentHeight
                        MessageNotificationSettings {
                            id: notificationsPageControl
                            anchors.fill: parent
                            searchDefinition: notificationDefinition
                            searchSession: settingsSearchSession
                            searchViewport: notificationViewport
                            objectName: "serverNotificationsPage"
                            mode: root.selectedNotificationMode
                            inheritLabel: qsTr("Use global setting")
                            onModeSelected: mode => {
                                root.selectedNotificationMode = mode;
                                root.messages.setServerNotificationMode(root.notificationServerId, mode);
                            }
                        }
                    }
                }
            }

            LazyTab {
                id: overviewLoader
                selected: root.overviewPage
                sourceComponent: OverviewTab {}
            }

            LazyTab {
                selected: root.mediaTemplatePage && mediaTemplateDefinition.available
                sourceComponent: ScrollView {
                    id: mediaTemplateScroll
                    objectName: "serverMediaTemplatePage"
                    clip: true
                    contentWidth: availableWidth
                    rightPadding: mediaTemplateScrollBar.reservesSpace ? mediaTemplateScrollBar.width + Theme.space8 : 0
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {
                        id: mediaTemplateScrollBar
                        parent: mediaTemplateScroll
                        x: mediaTemplateScroll.width - width
                        y: mediaTemplateScroll.topPadding
                        height: mediaTemplateScroll.availableHeight
                    }
                    ColumnLayout {
                        width: mediaTemplateScroll.availableWidth
                        spacing: Theme.space12
                        Text {
                            text: qsTr("These defaults are used for new ordinary voice channels. Save and apply them to replace media settings on existing ordinary voice channels.")
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        MediaSettingsFields {
                            objectName: "serverMediaTemplateFields"
                            objectNamePrefix: "serverTemplate"
                            voiceBitrateEntry: mediaTemplateDefinition.voiceBitrate
                            streamAudioBitrateEntry: mediaTemplateDefinition.streamAudioBitrate
                            streamMaxBitrateEntry: mediaTemplateDefinition.streamMaxBitrate
                            streamMaxHeightEntry: mediaTemplateDefinition.streamMaxHeight
                            streamMaxFpsEntry: mediaTemplateDefinition.streamMaxFps
                            searchSession: settingsSearchSession
                            searchViewport: mediaTemplateScroll.contentItem
                            savedMedia: root.savedMediaTemplate
                            mediaValues: root.mediaTemplateDraft
                            enabled: root.directory.canEditSelectedServerMediaTemplate && !root.directory.serverMediaTemplateSaving
                            onValuePicked: (field, value) => {
                                const updated = Object.assign({}, root.mediaTemplateDraft);
                                updated[field] = value;
                                root.mediaTemplateDraft = updated;
                                root.mediaTemplateWasSaved = false;
                            }
                        }
                        Text {
                            objectName: "serverMediaTemplateSavedStatus"
                            text: qsTr("Media settings saved.")
                            visible: root.mediaTemplateWasSaved
                            color: Theme.green
                            font.pixelSize: Theme.fontBody
                            Layout.fillWidth: true
                        }
                        GridLayout {
                            columns: root.compactLayout ? 1 : 3
                            columnSpacing: Theme.space8
                            rowSpacing: Theme.space8
                            Layout.fillWidth: true
                            Item {
                                visible: !root.compactLayout
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "saveServerMediaTemplateButton"
                                text: root.directory.serverMediaTemplateSaving && !root.mediaTemplateApplyPending ? qsTr("Saving…") : qsTr("Save for future channels")
                                variant: "secondary"
                                Layout.fillWidth: root.compactLayout
                                Layout.minimumWidth: 0
                                enabled: root.directory.canEditSelectedServerMediaTemplate
                                    && !root.directory.serverMediaTemplateSaving
                                    && mediaTemplateDefinition.available
                                    && root.mediaTemplateDirty
                                onClicked: {
                                    root.mediaTemplateWasSaved = false;
                                    root.mediaTemplateApplyPending = false;
                                    root.directory.setServerMediaTemplate(root.mediaTemplateDraft, false);
                                }
                            }
                            DiscordButton {
                                objectName: "applyServerMediaTemplateButton"
                                text: root.directory.serverMediaTemplateSaving && root.mediaTemplateApplyPending ? qsTr("Applying…") : qsTr("Save and apply to existing channels")
                                variant: "primary"
                                Layout.fillWidth: root.compactLayout
                                Layout.minimumWidth: 0
                                enabled: root.directory.canEditSelectedServerMediaTemplate
                                    && root.directory.canApplyServerMediaTemplate
                                    && !root.directory.serverMediaTemplateSaving
                                    && mediaTemplateDefinition.available
                                onClicked: applyMediaTemplateConfirmation.open()
                            }
                        }
                    }
                }
            }

            LazyTab {
                id: serverTagLoader
                selected: root.serverTagPage
                sourceComponent: ServerTagTab {}
            }

            LazyTab {
                id: invitesLoader
                selected: root.invitesPage && root.canViewInvites
                sourceComponent: ServerInvitesPanel {
                    id: invitesPanel
                    objectName: "serverSettingsInvitesPanel"
                    directory: root.directory
                    management: true
                    searchDefinition: invitesDefinition
                    searchSession: settingsSearchSession
                    searchViewport: invitesPanel.contentItem
                }
            }

            LazyTab {
                selected: root.membersPage
                sourceComponent: Flickable {
                    id: membersViewport
                    clip: true
                    contentWidth: width
                    contentHeight: height
                    interactive: false
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    Item {
                        width: membersViewport.width
                        height: membersViewport.contentHeight
                        ListView {
                            id: serverMembersList
                            anchors.fill: parent
                            objectName: "serverSettingsMembersList"
                            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                session: settingsSearchSession
                                entry: membersDefinition.members
                                targetItem: serverMembersList
                                viewport: membersViewport
                            }
                            model: root.membersPage ? root.directory.serverMembers : []
                            reuseItems: true
                            clip: true
                            boundsBehavior: Flickable.DragAndOvershootBounds
                            ScrollBar.vertical: DiscordScrollBar {
                                id: serverMembersBar
                            }
                            delegate: ItemDelegate {
                                id: memberRow
                                required property var modelData
                                objectName: "serverSettingsMember_" + memberRow.modelData.id
                                width: serverMembersList.width
                                height: Theme.headerHeight
                                topPadding: Theme.space8
                                bottomPadding: Theme.space8
                                rightPadding: serverMembersBar.reservesSpace ? serverMembersBar.width + Theme.space8 : Theme.space12
                                onClicked: root.memberProfileRequested(memberRow.modelData.id, memberName)
                                contentItem: RowLayout {
                                    spacing: Theme.space8
                                    AvatarBox {
                                        objectName: "serverSettingsMemberAvatar"
                                        avatarTint: root.avatarTint
                                        avatarUrl: memberRow.modelData.avatarUrl || ""
                                        displayName: memberRow.modelData.displayName
                                        size: Theme.space32
                                        Layout.preferredWidth: Theme.space32
                                        Layout.preferredHeight: Theme.space32
                                    }
                                    Item {
                                        Layout.fillWidth: true
                                        implicitHeight: memberName.implicitHeight
                                        Text {
                                            id: memberName
                                            objectName: "serverSettingsMemberName"
                                            width: Math.min(implicitWidth, parent.width)
                                            text: memberRow.modelData.displayName
                                            textFormat: Text.PlainText
                                            color: memberRow.modelData.roleColor || Theme.textNormal
                                            font.pixelSize: Theme.fontMd
                                            elide: Text.ElideRight
                                        }
                                    }
                                    Text {
                                        visible: !!memberRow.modelData.isOwner
                                        text: qsTr("Server owner")
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontCaption
                                    }
                                }
                                background: Rectangle {
                                    color: memberRow.hovered ? Theme.bgHover : "transparent"
                                    radius: Theme.radiusControl
                                }
                            }
                        }
                    }
                }
            }

            LazyTab {
                selected: root.activationPage && activationDefinition.included
                sourceComponent: ScrollView {
                    id: legacyPane
                    clip: true
                    rightPadding: legacyScrollBar.reservesSpace ? legacyScrollBar.width + Theme.space8 : 0
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {
                        id: legacyScrollBar
                        parent: legacyPane
                        x: legacyPane.width - width
                        y: legacyPane.topPadding
                        height: legacyPane.availableHeight
                    }
                    ColumnLayout {
                        id: activationContent
                        width: legacyPane.availableWidth
                        spacing: Theme.space12
                        ColumnLayout {
                            id: activationPreviewRow
                            Layout.fillWidth: true
                            spacing: Theme.space12
                            Text {
                                text: qsTr("This server uses legacy permissions. All members can currently manage the server.")
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            Text {
                                textFormat: Text.PlainText
                                text: qsTranslate(activationDefinition.preview.translationContext, activationDefinition.preview.hintSource)
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                id: activationPreviewButton
                                objectName: "previewRoleActivationButton"
                                visible: root.directory.isSelectedServerOwner
                                enabled: activationDefinition.preview.availability === App.SettingsSearchEntry.Available
                                text: root.entryTitle(activationDefinition.preview)
                                onClicked: root.directory.previewRoleActivation()
                            }
                            SettingsSearchReason {
                                entry: activationDefinition.preview
                            }
                            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                                session: settingsSearchSession
                                entry: activationDefinition.preview
                                targetItem: activationPreviewRow
                                viewport: legacyPane.contentItem
                                focusItem: activationPreviewButton
                            }
                        }
                        Text {
                            objectName: "roleActivationSummary"
                            textFormat: Text.PlainText
                            text: root.directory.activationPreview.summary || ""
                            color: Theme.textNormal
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            visible: text !== ""
                        }
                        RolePermissionList {
                            objectName: "roleActivationPermissions"
                            searchDefinition: activationPermissionsDefinition
                            searchSession: settingsSearchSession
                            searchViewport: legacyPane.contentItem
                            visible: root.directory.activationPreview.everyonePermissions !== undefined
                            options: root.directory.permissionOptions
                            permissions: root.directory.activationPreview.everyonePermissions || []
                            Layout.fillWidth: true
                        }
                        DiscordButton {
                            objectName: "activateRolesButton"
                            text: qsTr("Activate role permissions")
                            variant: "primary"
                            visible: root.directory.isSelectedServerOwner && root.directory.activationPreview.everyonePermissions !== undefined
                            enabled: !root.directory.roleSaving
                            onClicked: activationConfirmation.open()
                        }
                    }
                }
            }

            LazyTab {
                id: rolesLoader
                selected: root.page === "roles"
                onLoaded: {
                    if (!root.creating) {
                        const existing = root.directory.roles.find(value => value.id === root.roleId);
                        if (existing)
                            root.selectRole(existing, false);
                        else if (root.directory.roles.length > 0)
                            root.selectRole(root.directory.roles[0], false);
                    }
                }
                sourceComponent: RolesTab {}
            }

            Text {
                textFormat: Text.PlainText
                text: root.directory.roleError
                visible: text !== "" && !root.invitesPage && !root.overviewPage && !root.serverTagPage && !root.mediaTemplatePage
                color: Theme.danger
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
    }

    DiscordDialog {
        id: activationConfirmation
        objectName: "roleActivationConfirmation"
        title: qsTr("Activate role permissions")
        preferredWidth: 440
        acceptText: qsTr("Activate")
        acceptVariant: "primary"
        rejectText: qsTr("Cancel")
        acceptObjectName: "confirmRoleActivationButton"
        acceptEnabled: root.directory.isSelectedServerOwner && !root.directory.roleSaving
        onAccepted: root.directory.activateRoles()
        Text {
            width: parent.width
            text: qsTr("Members will lose legacy management access. The prepared roles and channel overrides will take effect. Activate roles for this server?")
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }
    DiscordDialog {
        id: applyMediaTemplateConfirmation
        objectName: "applyServerMediaTemplateConfirmation"
        title: qsTr("Apply media settings to existing voice channels?")
        preferredWidth: 460
        acceptText: qsTr("Apply to all")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmApplyServerMediaTemplateButton"
        acceptEnabled: root.directory.canEditSelectedServerMediaTemplate
            && root.directory.canApplyServerMediaTemplate
            && !root.directory.serverMediaTemplateSaving
            && mediaTemplateDefinition.available
        onAccepted: {
            if (!applyMediaTemplateConfirmation.acceptEnabled)
                return;
            root.mediaTemplateWasSaved = false;
            root.mediaTemplateApplyPending = true;
            root.directory.setServerMediaTemplate(root.mediaTemplateDraft, true);
        }
        Text {
            width: parent.width
            text: qsTr("This replaces all five media settings on every existing ordinary voice channel. Existing channel-specific settings will be overwritten.")
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }
    DiscordDialog {
        id: deleteConfirmation
        objectName: "deleteRoleConfirmation"
        title: qsTr("Delete role")
        preferredWidth: 420
        acceptText: qsTr("Delete")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmDeleteRoleButton"
        acceptEnabled: root.editable && !!root.selectedRole.canDelete
        onAccepted: root.directory.deleteRole(root.roleId)
        Text {
            width: parent.width
            text: qsTr("Delete %1? Its assignments and channel overrides will be removed.").arg(root.selectedRole.name || "")
            textFormat: Text.PlainText
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }

    Connections {
        target: root.directory
        function onRolesChanged() {
            root.cancelRoleDrag();
            if (root.explicitSearchRoleId >= 0 && !root.directory.roles.some(role => role.id === root.explicitSearchRoleId)) {
                settingsSearchSession.cancelPending();
                root.explicitSearchRoleId = -1;
                root.pendingRoleSearchGeneration = -1;
            }
            if (!root.visible)
                return;
            if (root.invitesPage && !root.canViewInvites || root.activationPage && root.directory.selectedServerRolesEnabled)
                root.page = "roles";
            if (root.creating) {
                if (root.creationPending && !root.directory.roleSaving) {
                    const created = root.directory.roles.find(value => root.existingRoleIds.indexOf(value.id) === -1);
                    if (created)
                        root.selectRole(created);
                    root.creationPending = false;
                }
                return;
            }
            const role = root.directory.roles.find(value => value.id === root.roleId);
            if (role) {
                if (root.roleKey(role) !== root.loadedRoleKey)
                    root.selectRole(role, false);
            } else if (root.directory.roles.length > 0)
                root.selectRole(root.directory.roles[0], false);
        }
        function onSelectionChanged() {
            root.close();
        }
        function onServerMediaTemplateChanged() {
            if (!root.directory.serverMediaTemplateSaving) {
                root.mediaTemplateApplyPending = false;
                if (!root.mediaTemplateDirty)
                    root.loadServerMediaTemplate();
            }
        }
        function onServerMediaTemplateSaved() {
            root.loadServerMediaTemplate();
            root.mediaTemplateWasSaved = true;
            root.mediaTemplateApplyPending = false;
        }
    }

    function entryTitle(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.titleSource);
    }
    function validateRoleReveal() {
        if (!settingsSearchSession || settingsSearchSession.mode !== SettingsSearchSession.Revealing || root.revealingSearchRoleId < 0 || !settingsSearchSession.pendingKey)
            return;
        if (root.roleId !== root.revealingSearchRoleId || root.explicitSearchRoleId !== root.revealingSearchRoleId || !root.directory.roles.some(role => role.id === root.revealingSearchRoleId))
            settingsSearchSession.cancelPending();
    }
    function chooseRole(role) {
        const visibleRole = root.directory.roles.find(value => value.id === role.id);
        if (!visibleRole) {
            settingsSearchSession.cancelPending();
            root.pendingRoleSearchGeneration = -1;
            return;
        }
        const generation = root.pendingRoleSearchGeneration;
        const resumeSearch = (settingsSearchSession.mode === SettingsSearchSession.ChoosingTarget) && generation === settingsSearchSession.generation && settingsSearchSession.pendingKey !== "";
        if (resumeSearch && !root.creating && root.roleId === role.id)
            root.roleEditorOpen = true;
        else
            root.selectRole(visibleRole);
        root.explicitSearchRoleId = role.id;
        if (resumeSearch)
            root.revealingSearchRoleId = role.id;
        root.pendingRoleSearchGeneration = -1;
        if (resumeSearch && root.explicitSearchRoleId === role.id && root.directory.roles.some(value => value.id === role.id) && generation === settingsSearchSession.generation)
            settingsSearchSession.resume(generation);
    }
    function routeSearch(entry: App.SettingsSearchEntry, generation: int) {
        if (entry.targetKind === App.SettingsSearchEntry.ServerRole) {
            root.page = "roles";
            const role = root.directory.roles.find(value => value.id === root.explicitSearchRoleId);
            if (!role) {
                root.pendingRoleSearchGeneration = generation;
                root.roleEditorOpen = false;
                settingsSearchSession.waitForTarget(generation);
                return;
            }
            root.revealingSearchRoleId = role.id;
            if (root.creating || root.roleId !== role.id)
                root.selectRole(role);
            root.roleEditorOpen = true;
        } else {
            for (const section of settingsSearchModel.sections) {
                if (section.entries.indexOf(entry) < 0)
                    continue;
                if (section.sectionId === "notifications")
                    root.showNotifications();
                else if (section.sectionId === "invites" && !root.invitesPage)
                    root.showInvites();
                else
                    root.page = section.sectionId;
                break;
            }
        }
        settingsSearchSession.resume(generation);
    }
    onPageChanged: {
        if ((settingsSearchSession.mode === SettingsSearchSession.ChoosingTarget) && root.page !== "roles")
            settingsSearchSession.backToResults();
        if (root.page === "roles" && !root.creating && root.roleId < 0 && root.directory.roles.length > 0)
            root.selectRole(root.directory.roles[0], false);
        root.revealCurrentTab();
    }

    function revealCurrentTab() {
        const tab = ({
                overview: serverOverviewTabControl,
                serverTag: serverTagTabControl,
                roles: serverRolesTabControl,
                members: serverMembersTabControl,
                notifications: serverNotificationsTabControl,
                invites: serverInvitesTabControl,
                activation: serverRoleActivationTabControl,
                mediaTemplate: serverMediaTemplateTabControl
            })[root.page];
        root.revealTab(tab);
    }
    function revealTab(tab: Item) {
        if (!root.visible || !root.compactLayout || !tab || !tab.visible)
            return;
        settingsTabs.forceLayout();
        const left = tab.mapToItem(settingsTabsViewport.contentItem, 0, 0).x;
        let next = settingsTabsViewport.contentX;
        if (left < next)
            next = left;
        else if (left + tab.width > next + settingsTabsViewport.width)
            next = left + tab.width - settingsTabsViewport.width;
        settingsTabsViewport.contentX = Math.max(0, Math.min(next, settingsTabsViewport.contentWidth - settingsTabsViewport.width));
    }

    function updateRoleDrop(point) {
        root.roleDragPointer = point;
        root.dropRoleId = -1;
        const list = root.roleList;
        if (!list || root.draggedRoleId < 0 || point.x < 0 || point.x > list.width || point.y < 0 || point.y > list.height)
            return;
        const index = list.indexAt(point.x, point.y + list.contentY);
        const row = list.itemAtIndex(index);
        const role = root.directory.roles[index];
        if (!row || !role)
            return;
        const before = point.y + list.contentY < row.y + row.height / 2;
        if (!root.directory.canMoveRoleTo(root.draggedRoleId, role.id, before))
            return;
        root.dropRoleId = role.id;
        root.dropBefore = before;
    }
    function finishRoleDrag() {
        const source = root.draggedRoleId;
        const target = root.dropRoleId;
        const before = root.dropBefore;
        root.cancelRoleDrag();
        if (source >= 0 && target >= 0 && root.directory.canMoveRoleTo(source, target, before))
            root.directory.moveRoleTo(source, target, before);
    }
    function cancelRoleDrag() {
        root.draggedRoleId = -1;
        root.dropRoleId = -1;
    }
    function newRole() {
        settingsSearchSession.cancelPending();
        root.explicitSearchRoleId = -1;
        root.roleEditorOpen = true;
        root.creating = true;
        root.creationPending = false;
        root.roleId = -1;
        root.loadedRoleKey = "";
        if (root.roleName)
            root.roleName.text = "";
        if (root.roleColor) {
            root.roleColor.closePickers();
            root.roleColor.color = "";
        }
        if (root.hoistSwitch)
            root.hoistSwitch.checked = false;
        root.permissions = [];
        if (root.roleName)
            root.roleName.forceActiveFocus();
    }
    function selectRole(role, openEditor) {
        if (openEditor !== false)
            root.roleEditorOpen = true;
        root.creating = false;
        root.roleId = role.id;
        if (root.roleName)
            root.roleName.text = role.name;
        if (root.roleColor) {
            root.roleColor.closePickers();
            root.roleColor.color = role.color || "";
        }
        if (root.hoistSwitch)
            root.hoistSwitch.checked = role.hoist;
        root.permissions = role.permissions.slice();
        root.loadedRoleKey = root.roleKey(role);
    }
    function roleKey(role) {
        return JSON.stringify([role.id, role.name, role.color || "", !!role.hoist, role.permissions]);
    }
    function showRoleList() {
        if ((settingsSearchSession.mode === SettingsSearchSession.ChoosingTarget))
            settingsSearchSession.backToResults();
        root.cancelRoleDrag();
        root.roleColor?.closePickers();
        root.roleEditorOpen = false;
        if (root.mobile)
            InputMethod.hide();
    }
    // The settings button: the server's own page, which every member sees.
    function openSettings() {
        root.notificationServerId = root.directory.selectedServerId;
        root.loadServerMediaTemplate();
        settingsSearchSession.clear();
        root.explicitSearchRoleId = -1;
        root.pendingRoleSearchGeneration = -1;
        root.creating = false;
        root.roleId = -1;
        if (root.directory.roles.length > 0)
            root.selectRole(root.directory.roles[0], false);
        root.roleEditorOpen = false;
        root.showOverview();
        root.open();
    }
    function loadServerMediaTemplate() {
        const media = root.directory.selectedServerMediaTemplate;
        if (Object.keys(media).length === 0) {
            root.savedMediaTemplate = ({});
            root.mediaTemplateDraft = ({});
            root.mediaTemplateWasSaved = false;
            return;
        }
        root.savedMediaTemplate = ({
            voiceBitrate: media.voiceBitrate,
            streamAudioBitrate: media.streamAudioBitrate,
            streamMaxBitrate: media.streamMaxBitrate,
            streamMaxHeight: media.streamMaxHeight,
            streamMaxFps: media.streamMaxFps
        });
        root.mediaTemplateDraft = Object.assign({}, root.savedMediaTemplate);
        root.mediaTemplateWasSaved = false;
    }
    function showNotifications() {
        root.cancelRoleDrag();
        root.notificationServerId = root.directory.selectedServerId;
        root.syncNotificationMode();
        root.page = "notifications";
    }
    function syncNotificationMode() {
        root.selectedNotificationMode = root.messages.serverNotificationMode(root.notificationServerId);
    }
    function showOverview() {
        root.cancelRoleDrag();
        root.page = "overview";
        root.overviewPanel?.reset();
    }
    function showServerTag() {
        root.cancelRoleDrag();
        root.page = "serverTag";
        root.serverTagPanel?.reset();
    }
    function openRoles() {
        settingsSearchSession.clear();
        root.explicitSearchRoleId = -1;
        root.pendingRoleSearchGeneration = -1;
        root.page = "roles";
        root.creating = false;
        root.roleId = -1;
        if (root.directory.roles.length > 0)
            root.selectRole(root.directory.roles[0]);
        root.roleEditorOpen = false;
        root.open();
    }
    function showInvites() {
        if (!root.canViewInvites)
            return;
        root.cancelRoleDrag();
        root.page = "invites";
        root.invitesPanel?.reset();
        root.directory.loadOwnInvite();
        if (root.directory.canManageSelectedInvites)
            root.directory.loadInvites();
    }
    function revealInvitesTab() {
        if (root.visible && root.invitesPage && root.compactLayout)
            root.revealTab(serverInvitesTabControl);
    }
    function openInvites() {
        if (!root.canViewInvites)
            return;
        root.showInvites();
        root.open();
    }
}
