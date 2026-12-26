import QtQuick
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "Roles"

    Component {
        id: backgroundInputComponent
        DiscordTextField { width: 390; text: "draft" }
    }

    SignalSpy {
        id: roleCalls
        target: testCase.directory
        signalName: "callsChanged"
    }

    function finishChannelOverwriteReload(channelId, records) {
        directory.channelOverwritesChannelId = -1;
        directory.channelOverwrites = records;
        directory.channelOverwritesChannelId = channelId;
        directory.finishChannelOverwrite(true);
    }

    function setupRoles() {
        directory.selectedServerId = 1;
        directory.selectedServerOwnerId = 1;
        directory.selectedServerRolesEnabled = true;
        directory.isSelectedServerOwner = true;
        directory.canManageSelectedRoles = true;
        directory.permissionOptions = [
            {
                id: "view_channel",
                label: "View channel",
                description: "See channels and their members",
                channel: true,
                grantable: true
            },
            {
                id: "connect",
                label: "Connect",
                description: "Join voice",
                channel: true,
                grantable: true
            },
            {
                id: "speak",
                label: "Speak",
                description: "Publish microphone",
                channel: true,
                grantable: true
            },
            {
                id: "manage_roles",
                label: "Manage roles",
                description: "Edit and assign lower roles",
                channel: false,
                grantable: true
            },
            {
                id: "manage_space_rooms",
                label: "Manage Space rooms",
                description: "Edit Space rooms independently of terrain",
                channel: false,
                grantable: true
            },
            {
                id: "administrator",
                label: "Administrator",
                description: "Bypass channel overrides",
                channel: false,
                grantable: false
            }
        ];
        directory.roles = [
            {
                id: 2,
                name: "Builders",
                color: "#7db7ff",
                position: 2,
                hoist: true,
                isEveryone: false,
                permissions: ["view_channel", "connect"],
                canEdit: true,
                canDelete: true,
                canMoveUp: false,
                canMoveDown: true
            },
            {
                id: 3,
                name: "Helpers",
                color: "",
                position: 1,
                hoist: false,
                isEveryone: false,
                permissions: ["view_channel"],
                canEdit: false,
                canDelete: false,
                canMoveUp: false,
                canMoveDown: false
            },
            {
                id: 1,
                name: "@everyone",
                color: "",
                position: 0,
                hoist: false,
                isEveryone: true,
                permissions: ["view_channel", "connect"],
                canEdit: true,
                canDelete: false,
                canMoveUp: false,
                canMoveDown: false
            }
        ];
    }

    function findVisibleText(object, expectedText) {
        if (object.visible === true && object.text === expectedText)
            return object;
        for (const childObject of object.children) {
            const match = findVisibleText(childObject, expectedText);
            if (match)
                return match;
        }
        return null;
    }

    function test_mobileRolesUseFullWidthPagesAndOneScrollingTabRow_data() {
        return [{ tag: "narrow", dialogWidth: 320 }, { tag: "phone", dialogWidth: 390 }];
    }

    function test_mobileRolesUseFullWidthPagesAndOneScrollingTabRow(data) {
        setupRoles();
        directory.canCreateSelectedInvite = true;
        const dialog = load("ServerSettingsDialog", {
            directory: directory,
            mobile: true,
            preferredWidth: data.dialogWidth,
            preferredHeight: 550
        });
        try {
            dialog.openRoles();
            tryCompare(dialog, "opened", true);
            const list = child(dialog, "serverRoleListPane");
            const editor = child(dialog, "serverRoleEditorPane");
            waitForRendering(dialog.contentItem);
            verify(list.visible);
            verify(!editor.visible);
            compare(list.width, dialog.contentItem.width);

            const tabs = child(dialog, "serverSettingsTabsViewport");
            const tabsScrollBar = child(dialog, "serverSettingsTabsScrollBar");
            verify(tabsScrollBar.visible && tabsScrollBar.overflowing);
            compare(tabs.contentHeight, Theme.controlHeightCompact);
            compare(child(dialog, "serverOverviewTab").height, Theme.controlHeightCompact);
            compare(tabs.height, Theme.controlHeightCompact + tabsScrollBar.implicitHeight + Theme.space4);
            compare(child(dialog, "serverOverviewTab").y, child(dialog, "serverInvitesTab").y);
            verify(tabs.contentWidth > tabs.width);
            mouseDrag(tabs, tabs.width - Theme.space12, tabs.height / 2, -150, 0);
            tryVerify(() => tabs.contentX > 0);

            mouseClick(child(dialog, "serverRole_2"), Theme.space32, Theme.controlHeight / 2);
            verify(editor.visible);
            verify(!list.visible);
            tryCompare(editor, "width", dialog.contentItem.width);
            verify(child(dialog, "serverRoleNameField").enabled);
            const editorContent = child(dialog, "serverRoleEditorContent");
            verify(editorContent.height > editor.height);
            editor.contentItem.contentY = editorContent.height - editor.height;
            waitForRendering(editor);
            const save = child(dialog, "saveRoleButton");
            const point = save.mapToItem(editor, 0, 0);
            verify(point.x >= 0 && point.x + save.width <= editor.width);
            verify(point.y >= 0 && point.y + save.height <= editor.height + 1);
            mouseClick(save);
            compare(directory.lastRoleCall.action, "update");

            editor.contentItem.contentY = 0;
            child(dialog, "backToServerRolesButton").clicked();
            tryCompare(list, "visible", true);
            directory.roles = directory.roles.map(role => role.id === 2 ? Object.assign({}, role, {
                name: "Updated role"
            }) : role);
            verify(list.visible, "A background role refresh must keep the role list open");
            waitForRendering(list);
            mouseClick(child(dialog, "serverRole_3"), Theme.space32, Theme.controlHeight / 2);
            verify(editor.visible);
            verify(!child(dialog, "serverRoleNameField").enabled);
            verify(!child(dialog, "saveRoleButton").enabled);
            child(dialog, "backToServerRolesButton").clicked();
            child(dialog, "createRoleButton").clicked();
            verify(editor.visible);
            verify(dialog.creating);
            keyClick(Qt.Key_Back);
            tryCompare(list, "visible", true);
            keyClick(Qt.Key_Back);
            tryCompare(dialog, "visible", false);
        } finally {
            dialog.destroy();
        }
    }

    function test_mobileRoleListScrollsFromTheRowBody() {
        setupRoles();
        const roles = [];
        for (let index = 0; index < 30; ++index)
            roles.push(Object.assign({}, directory.roles[0], {
                id: index + 2, name: "Role " + index, position: 30 - index
            }));
        directory.roles = roles.concat([directory.roles[2]]);
        const dialog = load("ServerSettingsDialog", {
            directory: directory, mobile: true, preferredWidth: 390, preferredHeight: 550
        });
        try {
            dialog.openRoles();
            tryCompare(dialog, "opened", true);
            const list = child(dialog, "serverRolesList");
            waitForRendering(list);
            mouseDrag(list, list.width / 2, list.height - Theme.space32, 0, -200);
            tryVerify(() => list.contentY > 0);
            compare(dialog.draggedRoleId, -1);
            compare(dialog.roleEditorOpen, false);
        } finally {
            dialog.destroy();
        }
    }

    function test_settingsReopenOnlyClearsMobileEditingFocus_data() {
        return [{ tag: "mobile", mobile: true }, { tag: "desktop", mobile: false }];
    }

    function test_settingsReopenOnlyClearsMobileEditingFocus(data) {
        setupRoles();
        directory.canEditSelectedServer = true;
        const backgroundInput = createTemporaryObject(backgroundInputComponent, testCase.Window.contentItem);
        verify(backgroundInput !== null);
        backgroundInput.forceActiveFocus();
        verify(backgroundInput.activeFocus);
        const dialog = load("ServerSettingsDialog", {
            directory: directory, mobile: data.mobile, preferredWidth: 390, preferredHeight: 550
        });
        try {
            dialog.openSettings();
            keyClick(Qt.Key_O);
            compare(backgroundInput.text, "draft");
            tryCompare(dialog, "opened", true);
            const field = child(dialog, "serverNameSettingField");
            verify(!field.activeFocus);
            verify(!backgroundInput.activeFocus);
            keyClick(Qt.Key_W);
            compare(backgroundInput.text, "draft");
            mouseClick(field);
            tryCompare(field, "activeFocus", true);
            keyClick(Qt.Key_X);
            verify(field.text.endsWith("x"));
            compare(backgroundInput.text, "draft");
            dialog.close();
            tryCompare(dialog, "visible", false);
            dialog.openSettings();
            tryCompare(dialog, "opened", true);
            compare(field.activeFocus, !data.mobile);
            keyClick(Qt.Key_R);
            compare(backgroundInput.text, "draft");
            if (data.mobile) {
                child(dialog, "serverRolesTab").clicked();
                child(dialog, "createRoleButton").clicked();
                tryCompare(child(dialog, "serverRoleNameField"), "activeFocus", true);
            }
        } finally {
            dialog.destroy();
        }
    }

    function test_roleEditorSendsCompleteMetadataAndPermissionNames() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        compare(dialog.roleId, 2);
        compare(child(dialog, "serverRoleNameField").text, "Builders");
        compare(child(dialog, "serverRoleHoistSwitch").checked, true);
        child(dialog, "serverRoleNameField").text = "Game & design";
        child(dialog, "serverRoleColorField").text = "#abcdef";
        child(dialog, "serverRoleHoistSwitch").checked = false;
        const permissionList = child(dialog, "serverRolePermissions");
        const speak = child(permissionList, "rolePermission_speak");
        speak.checked = true;
        speak.toggled();
        compare(child(permissionList, "rolePermission_administrator").enabled, false);
        child(dialog, "saveRoleButton").clicked();
        compare(directory.lastRoleCall.action, "update");
        compare(directory.lastRoleCall.roleId, 2);
        compare(directory.lastRoleCall.name, "Game & design");
        compare(directory.lastRoleCall.color, "#abcdef");
        compare(directory.lastRoleCall.hoist, false);
        compare(directory.lastRoleCall.permissions.join(","), "view_channel,connect,speak");
        directory.roleSaving = true;
        compare(child(dialog, "saveRoleButton").enabled, false);
        directory.roleSaving = false;
        directory.canManageSelectedRoles = false;
        compare(child(dialog, "serverRoleNameField").enabled, false);
        compare(child(dialog, "saveRoleButton").enabled, false);
        dialog.destroy();
    }

    function test_roleCreationValidatesNameAndRgbAndKeepsFailureDraft() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        child(dialog, "createRoleButton").clicked();
        const save = child(dialog, "saveRoleButton");
        compare(save.enabled, false);
        child(dialog, "serverRoleNameField").text = "  Team  ";
        child(dialog, "serverRoleColorField").text = "red";
        compare(save.enabled, false);
        child(dialog, "serverRoleColorField").text = "";
        compare(save.enabled, true);
        save.clicked();
        compare(directory.lastRoleCall.action, "create");
        compare(directory.lastRoleCall.name, "Team");
        compare(directory.lastRoleCall.color, "");
        directory.roleSaving = true;
        directory.roleError = "Role hierarchy changed";
        directory.roleSaving = false;
        compare(dialog.creating, true);
        compare(child(dialog, "serverRoleNameField").text, "  Team  ");
        dialog.destroy();
    }

    function test_roleHierarchyHelpOpensOnlyOnClickAsClampedPopup() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        waitForRendering(dialog.contentItem);
        const help = child(dialog, "roleHierarchyHelpButton");
        const popup = child(dialog, "roleHierarchyHelpPopup");
        const explanation = child(dialog, "roleHierarchyExplanation");
        const roles = child(dialog, "serverRolesList");
        compare(popup.visible, false);
        compare(explanation.visible, false);
        mouseMove(help, help.width / 2, help.height / 2);
        compare(popup.visible, false, "Hovering over the help button must not open the popup");
        mouseClick(help, help.width / 2, help.height / 2);
        tryCompare(popup, "visible", true);
        tryVerify(function () {
            const button = help.mapToItem(dialog.contentItem, 0, 0);
            const popupX = button.x + popup.x;
            const popupY = button.y + popup.y;
            return popupX >= 0 && popupY >= 0 && popupX + popup.width <= dialog.contentItem.width && popupY + popup.height <= dialog.contentItem.height;
        });
        verify(roles.height > 0);
        verify(roles.interactive);
        keyClick(Qt.Key_Escape);
        tryCompare(popup, "visible", false);
        mouseClick(help, help.width / 2, help.height / 2);
        tryCompare(popup, "visible", true);
        mouseClick(help, help.width / 2, help.height / 2);
        tryCompare(popup, "visible", false);
        mouseClick(help, help.width / 2, help.height / 2);
        tryCompare(popup, "visible", true);
        mouseClick(roles, roles.width / 2, roles.height / 2);
        tryCompare(popup, "visible", false);
        dialog.destroy();
    }

    function test_lockedRoleReasonsStayAccessibleWithoutHoverPopups() {
        setupRoles();
        directory.canManageSelectedRoles = false;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);

        const managedRoleGrip = child(dialog, "serverRoleDragHandle_2");
        compare(managedRoleGrip.draggable, false);
        compare(managedRoleGrip.lockReason, "");
        mouseMove(managedRoleGrip, managedRoleGrip.width / 2, managedRoleGrip.height / 2);
        wait(700);
        compare(findVisibleText(testCase.Window.contentItem, "You do not have permission to reorder roles."), null);

        const everyoneGrip = child(dialog, "serverRoleDragHandle_1");
        compare(everyoneGrip.draggable, false);
        compare(everyoneGrip.lockReason, "@everyone always stays last.");
        mouseMove(everyoneGrip, everyoneGrip.width / 2, everyoneGrip.height / 2);
        wait(700);
        compare(findVisibleText(testCase.Window.contentItem, everyoneGrip.lockReason), null);
        dialog.destroy();
    }

    function test_roleEditDraftSurvivesSavingErrorsAndCapabilityRefresh() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        const name = child(dialog, "serverRoleNameField");
        const color = child(dialog, "serverRoleColorField");
        const hoist = child(dialog, "serverRoleHoistSwitch");
        name.text = "Unsaved name";
        color.text = "#aabbcc";
        hoist.checked = false;
        dialog.permissions = ["speak"];
        directory.roleSaving = true;
        directory.rolesChanged();
        directory.roleError = "Failed to change server roles.";
        directory.roleSaving = false;
        directory.roles = directory.roles.map(role => Object.assign({}, role, {
                canMoveDown: false
            }));
        compare(name.text, "Unsaved name");
        compare(color.text, "#aabbcc");
        compare(hoist.checked, false);
        compare(dialog.permissions.join(","), "speak");
        directory.roles = directory.roles.map(role => role.id === 2 ? Object.assign({}, role, {
                name: "Confirmed name",
                color: "#112233",
                hoist: false,
                permissions: ["connect"]
            }) : role);
        compare(name.text, "Confirmed name");
        compare(color.text, "#112233");
        compare(dialog.permissions.join(","), "connect");
        dialog.destroy();
    }

    function test_roleOrderDeleteAndEveryoneRestrictionsUseCapabilities() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "moveRoleUpButton").enabled, false);
        child(dialog, "moveRoleDownButton").clicked();
        compare(directory.lastRoleCall.action, "move");
        compare(directory.lastRoleCall.direction, -1);
        child(dialog, "deleteRoleButton").clicked();
        const confirmation = child(dialog, "deleteRoleConfirmation");
        tryCompare(confirmation, "opened", true);
        compare(directory.lastRoleCall.action, "move");
        child(confirmation, "confirmDeleteRoleButton").clicked();
        compare(directory.lastRoleCall.action, "delete");
        compare(directory.lastRoleCall.roleId, 2);
        dialog.selectRole(directory.roles[2]);
        compare(child(dialog, "serverRoleNameField").enabled, false);
        compare(child(dialog, "serverRoleHoistSwitch").enabled, false);
        compare(child(dialog, "deleteRoleButton").visible, false);
        dialog.selectRole(directory.roles[1]);
        compare(child(dialog, "saveRoleButton").enabled, false);
        compare(child(dialog, "deleteRoleButton").enabled, false);
        dialog.destroy();
    }

    function setupReorderRoles() {
        setupRoles();
        directory.roles = [Object.assign({}, directory.roles[0], {
                canMoveDown: true
            }), Object.assign({}, directory.roles[1], {
                canEdit: true,
                canDelete: true,
                canMoveUp: true,
                canMoveDown: true
            }),
            {
                id: 4,
                name: "Newcomers",
                color: "",
                position: 0,
                hoist: false,
                isEveryone: false,
                permissions: [],
                canEdit: true,
                canDelete: true,
                canMoveUp: true,
                canMoveDown: false
            },
            directory.roles[2]];
    }

    function test_roleReorderKeepsRowsAndDraftStableWhileSaving_data() {
        return [{
                tag: "move up",
                direction: 1,
                responseOrder: [3, 2, 4, 1]
            }, {
                tag: "move down",
                direction: -1,
                responseOrder: [2, 4, 3, 1]
            }];
    }

    function test_roleReorderKeepsRowsAndDraftStableWhileSaving(data) {
        setupReorderRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        try {
            dialog.openRoles();
            tryCompare(dialog, "opened", true);
            const list = child(dialog, "serverRolesList");
            waitForRendering(list);
            const model = directory.roleModel;
            compare(list.model, model);

            const ids = [2, 3, 4, 1];
            const rows = {};
            const grips = {};
            const locks = {};
            for (const id of ids) {
                rows[id] = child(dialog, "serverRole_" + id);
                grips[id] = child(dialog, "serverRoleDragHandle_" + id);
                locks[id] = child(dialog, "serverRoleLock_" + id);
                verify(rows[id] !== null);
                verify(grips[id] !== null);
                verify(locks[id] !== null);
                compare(grips[id].reorderable, id !== 1);
                compare(locks[id].visible, id === 1);
            }

            dialog.selectRole(directory.roles[1]);
            const permissionList = child(dialog, "serverRolePermissions");
            const permissionIds = directory.permissionOptions.map(option => option.id);
            const permissionSwitches = {};
            for (const id of permissionIds) {
                permissionSwitches[id] = child(permissionList, "rolePermission_" + id);
                verify(permissionSwitches[id] !== null);
            }
            roleCalls.clear();
            child(dialog, data.direction === 1 ? "moveRoleUpButton" : "moveRoleDownButton").clicked();
            compare(roleCalls.count, 1);
            compare(directory.lastRoleCall.action, "move");
            compare(directory.lastRoleCall.direction, data.direction);

            directory.roleReordering = true;
            directory.roleSaving = true;
            compare(directory.roleReordering, true);
            compare(directory.roleSaving, true);
            compare(list.model, model);
            for (const id of permissionIds)
                compare(child(permissionList, "rolePermission_" + id), permissionSwitches[id]);
            for (const id of ids) {
                compare(child(dialog, "serverRole_" + id), rows[id]);
                compare(child(dialog, "serverRoleDragHandle_" + id), grips[id]);
                compare(grips[id].reorderable, id !== 1);
                compare(grips[id].draggable, false);
                compare(child(dialog, "serverRoleLock_" + id).visible, id === 1);
            }

            const name = child(dialog, "serverRoleNameField");
            const color = child(dialog, "serverRoleColorField");
            const hoist = child(dialog, "serverRoleHoistSwitch");
            compare(name.enabled, true);
            name.text = "Draft during reorder";
            color.text = "#12AB34";
            hoist.checked = false;
            const connect = child(permissionList, "rolePermission_connect");
            connect.checked = true;
            connect.toggled();
            const speak = child(permissionList, "rolePermission_speak");
            speak.checked = true;
            speak.toggled();
            verify(dialog.permissions.indexOf("connect") >= 0);
            verify(dialog.permissions.indexOf("speak") >= 0);
            const moveUp = child(dialog, "moveRoleUpButton");
            const moveDown = child(dialog, "moveRoleDownButton");
            const save = child(dialog, "saveRoleButton");
            const remove = child(dialog, "deleteRoleButton");
            compare(moveUp.enabled, true);
            compare(moveDown.enabled, true);
            compare(save.enabled, true);
            compare(remove.enabled, true);
            moveUp.clicked();
            moveDown.clicked();
            save.clicked();
            remove.clicked();
            compare(child(dialog, "deleteRoleConfirmation").opened, false);
            compare(roleCalls.count, 1, "Repeated changes are ignored while a reorder is saving");

            const response = data.responseOrder.map((id, index) => {
                const original = directory.roles.find(role => role.id === id);
                return Object.assign({}, original, {
                    position: data.responseOrder.length - index - 1,
                    canMoveUp: id !== 1 && index > 0,
                    canMoveDown: id !== 1 && index < data.responseOrder.length - 2
                });
            });
            directory.roleSaving = false;
            directory.roleReordering = false;
            directory.roles = response;
            compare(list.model, model);
            for (const id of permissionIds)
                compare(child(permissionList, "rolePermission_" + id), permissionSwitches[id]);
            compare(dialog.roleId, 3);
            compare(name.text, "Draft during reorder");
            compare(color.text, "#12AB34");
            compare(hoist.checked, false);
            verify(dialog.permissions.indexOf("connect") >= 0);
            verify(dialog.permissions.indexOf("speak") >= 0);
            const serverRole = directory.roles.find(role => role.id === 3);
            compare(serverRole.name, "Helpers");
            compare(serverRole.color, "");
            compare(serverRole.hoist, false);
            compare(serverRole.permissions.join(","), "view_channel");
            for (const id of ids) {
                compare(child(dialog, "serverRole_" + id), rows[id]);
                compare(child(dialog, "serverRoleDragHandle_" + id), grips[id]);
                compare(grips[id].reorderable, id !== 1);
                compare(child(dialog, "serverRoleLock_" + id).visible, id === 1);
            }
            compare(roleCalls.count, 1);
        } finally {
            dialog.destroy();
        }
    }

    function dragRoleTo(dialog, sourceId, targetId, before) {
        const grip = child(dialog, "serverRoleDragHandle_" + sourceId);
        const target = child(dialog, "serverRole_" + targetId);
        verify(grip.draggable);
        const grabOffsetY = grip.height / 2;
        mousePress(grip, grip.width / 2, grabOffsetY);
        const point = target.mapToItem(grip, 20, target.height * (before ? 0.25 : 0.75));
        mouseMove(grip, point.x, point.y, 20);
        compare(dialog.draggedRoleId, sourceId);
        return {
            grip: grip,
            point: point,
            grabOffsetY: grabOffsetY
        };
    }

    function test_roleDraggingSubmitsOnceOnReleaseAndKeepsEditDraft() {
        setupReorderRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        waitForRendering(child(dialog, "serverRolesList"));
        child(dialog, "serverRoleNameField").text = "Unsaved name";
        roleCalls.clear();
        const gesture = dragRoleTo(dialog, 4, 2, true);
        compare(dialog.dropRoleId, 2);
        compare(dialog.dropBefore, true);
        compare(findChild(dialog, "serverRoleDropIndicator"), null);
        const preview = child(dialog, "serverRoleDragPreview");
        compare(preview.visible, true);
        waitForRendering(preview);
        const pointer = gesture.grip.mapToItem(child(dialog, "serverRolesList"), gesture.point.x, gesture.point.y);
        tryVerify(function () {
            return Math.abs(preview.y + gesture.grabOffsetY - pointer.y) < 1;
        }, 5000, "The grabbed point on the floating role preview must stay under the cursor");
        compare(roleCalls.count, 0, "Moving the pointer must not send role mutations");
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 1);
        compare(directory.lastRoleCall.action, "moveTo");
        compare(directory.lastRoleCall.roleId, 4);
        compare(directory.lastRoleCall.targetRoleId, 2);
        compare(directory.lastRoleCall.before, true);
        compare(dialog.draggedRoleId, -1);
        compare(findChild(dialog, "serverRoleDropIndicator"), null);
        directory.roles = [directory.roles[2], directory.roles[0], directory.roles[1], directory.roles[3]];
        compare(dialog.roleId, 2);
        compare(child(dialog, "serverRoleNameField").text, "Unsaved name");
        dialog.destroy();
    }

    function test_roleDraggingRejectsProtectedRolesAndEveryoneBottom() {
        setupReorderRoles();
        directory.isSelectedServerOwner = false;
        directory.roles = directory.roles.map(role => role.id === 2 ? Object.assign({}, role, {
                canEdit: false,
                canMoveDown: false
            }) : role);
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        waitForRendering(child(dialog, "serverRolesList"));
        compare(child(dialog, "serverRoleDragHandle_2").draggable, false);
        compare(child(dialog, "serverRoleDragHandle_1").draggable, false);
        roleCalls.clear();
        let gesture = dragRoleTo(dialog, 4, 2, true);
        compare(dialog.dropRoleId, -1);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 0);
        gesture = dragRoleTo(dialog, 3, 1, false);
        compare(dialog.dropRoleId, -1);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 0);
        gesture = dragRoleTo(dialog, 3, 1, true);
        compare(dialog.dropRoleId, 1);
        compare(dialog.dropBefore, true);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(directory.lastRoleCall.action, "moveTo");
        compare(directory.lastRoleCall.targetRoleId, 1);
        compare(directory.lastRoleCall.before, true);
        dialog.destroy();
    }

    function test_roleDraggingCancelsWhenCapabilitiesRefreshOrSavingStarts() {
        setupReorderRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        waitForRendering(child(dialog, "serverRolesList"));
        roleCalls.clear();
        let gesture = dragRoleTo(dialog, 4, 2, true);
        directory.roleSaving = true;
        compare(dialog.draggedRoleId, -1);
        compare(child(dialog, "serverRoleDragHandle_4").draggable, false);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 0);
        directory.roleSaving = false;
        gesture = dragRoleTo(dialog, 4, 2, true);
        directory.canManageSelectedRoles = false;
        compare(dialog.draggedRoleId, -1);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 0);
        dialog.destroy();
    }

    function test_roleDraggingRejectsNoOpAndReleaseOutsideTheList() {
        setupReorderRoles();
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverRolesList");
        waitForRendering(list);
        roleCalls.clear();
        let gesture = dragRoleTo(dialog, 4, 4, false);
        compare(dialog.dropRoleId, -1);
        mouseRelease(gesture.grip, gesture.point.x, gesture.point.y);
        compare(roleCalls.count, 0);
        gesture = dragRoleTo(dialog, 4, 2, true);
        compare(dialog.dropRoleId, 2);
        mouseRelease(list, list.width + Theme.space16, list.height / 2);
        compare(dialog.draggedRoleId, -1);
        compare(roleCalls.count, 0, "A release outside the list must discard the last valid target");
        dialog.destroy();
    }

    function test_roleDraggingScrollsLongListsWithoutSendingUntilDrop() {
        setupRoles();
        const roles = [];
        for (let index = 0; index < 30; ++index)
            roles.push({
                id: index + 2,
                name: "Role " + index,
                color: "",
                position: 30 - index,
                hoist: false,
                isEveryone: false,
                permissions: [],
                canEdit: true,
                canDelete: true,
                canMoveUp: index > 0,
                canMoveDown: index < 29
            });
        roles.push(directory.roles[2]);
        directory.roles = roles;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverRolesList");
        waitForRendering(list);
        const grip = child(dialog, "serverRoleDragHandle_2");
        roleCalls.clear();
        mousePress(grip, grip.width / 2, grip.height / 2);
        mouseMove(list, 20, list.height - 4, 20);
        compare(dialog.draggedRoleId, 2);
        tryVerify(() => list.contentY > Theme.controlHeight * 10);
        compare(dialog.draggedRoleId, 2, "The source delegate must survive scrolling offscreen");
        compare(roleCalls.count, 0);
        mouseRelease(list, 20, list.height / 2);
        compare(roleCalls.count, 1);
        compare(directory.lastRoleCall.action, "moveTo");
        compare(directory.lastRoleCall.roleId, 2);
        dialog.destroy();
    }

    function test_legacyActivationRequiresOwnerReviewAndSeparateConfirmation() {
        setupRoles();
        directory.selectedServerRolesEnabled = false;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "serverRoleNameField").enabled, true, "roles can be prepared before activation");
        child(dialog, "serverRoleActivationTab").clicked();
        compare(child(dialog, "activateRolesButton").visible, false);
        child(dialog, "previewRoleActivationButton").clicked();
        compare(directory.lastRoleCall.action, "previewActivation");
        directory.activationPreview = {
            everyonePermissions: ["view_channel", "connect"],
            affectedMembers: 12,
            summary: "12 members will receive @everyone permissions."
        };
        compare(child(dialog, "roleActivationSummary").text, directory.activationPreview.summary);
        child(dialog, "activateRolesButton").clicked();
        const confirmation = child(dialog, "roleActivationConfirmation");
        tryCompare(confirmation, "opened", true);
        compare(directory.lastRoleCall.action, "previewActivation");
        child(confirmation, "confirmRoleActivationButton").clicked();
        compare(directory.lastRoleCall.action, "activate");
        directory.isSelectedServerOwner = false;
        compare(child(dialog, "activateRolesButton").visible, false);
        compare(child(dialog, "previewRoleActivationButton").visible, false);
        dialog.destroy();
    }

    function test_legacyRolePreparationUsesHierarchyCapabilities() {
        setupRoles();
        directory.selectedServerRolesEnabled = false;
        directory.isSelectedServerOwner = false;
        directory.canManageSelectedRoles = false;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "serverRoleActivationTab").visible, false);
        compare(child(dialog, "serverRoleNameField").enabled, false);
        compare(child(dialog, "createRoleButton").visible, false);
        directory.canManageSelectedRoles = true;
        compare(child(dialog, "serverRoleNameField").enabled, true);
        compare(child(dialog, "createRoleButton").visible, true);
        dialog.destroy();
    }

    function test_memberProfileAssignsMultipleRolesAndDisplaysActualOwner() {
        setupRoles();
        directory.memberProfiles = {
            "9": {
                id: 9,
                displayName: "Bob",
                username: "bob",
                avatarUrl: "",
                isOwner: false,
                roles: [
                    {
                        id: 2,
                        name: "Builders",
                        color: "#7db7ff"
                    },
                    {
                        id: 3,
                        name: "Helpers",
                        color: ""
                    }
                ],
                assignableRoles: [
                    {
                        id: 2,
                        name: "Builders",
                        color: "#7db7ff",
                        assigned: true,
                        canAssign: true
                    },
                    {
                        id: 3,
                        name: "Helpers",
                        color: "",
                        assigned: true,
                        canAssign: false
                    }
                ]
            },
            "1": {
                id: 1,
                displayName: "Alice",
                username: "Alice",
                avatarUrl: "",
                isOwner: true,
                roles: [],
                assignableRoles: []
            }
        };
        const dialog = load("ServerMemberDialog", {
            directory: directory
        });
        dialog.openFor(9);
        tryCompare(dialog, "opened", true);
        tryCompare(dialog, "sizingFrames", 0);
        compare(child(dialog, "memberProfileOwner").visible, false);
        compare(findChild(dialog, "transferOwnershipButton"), null);
        compare(child(dialog, "memberRoleChip_2").visible, true);
        compare(child(dialog, "memberRoleChip_3").visible, true);
        compare(child(dialog, "removeMemberRole_3").visible, false);
        child(dialog, "removeMemberRole_2").clicked();
        compare(directory.lastRoleCall.action, "assign");
        compare(directory.lastRoleCall.userId, 9);
        compare(directory.lastRoleCall.roleId, 2);
        compare(directory.lastRoleCall.assigned, false);
        dialog.openFor(1);
        tryCompare(dialog, "sizingFrames", 0);
        compare(child(dialog, "memberProfileOwner").visible, true);
        compare(child(dialog, "memberProfileUsername").visible, false);
        compare(findChild(dialog, "transferOwnershipButton"), null);
        directory.selectedServerId = 2;
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_channelOverridesSubmitThreeStatesAndRoleOrMemberTargets() {
        setupRoles();
        directory.canEditSelectedChannelOverwrites = true;
        directory.overwriteTargetRows = [
            {
                targetType: "role",
                targetId: 2,
                label: "Builders",
                color: "#7db7ff",
                canEdit: true
            },
            {
                targetType: "member",
                targetId: 9,
                label: "Bob",
                color: "",
                canEdit: false
            }
        ];
        directory.channelOverwrites = [
            {
                targetType: "role",
                targetId: 2,
                label: "Builders",
                color: "#7db7ff",
                allow: ["view_channel"],
                deny: ["speak"],
                canEdit: true
            }
        ];
        directory.channelOverwritesChannelId = 10;
        const editor = load("ChannelPermissionEditor", {
            directory: directory,
            channelId: 10,
            width: 480
        }, testCase.Window.contentItem);
        editor.load();
        compare(directory.lastRoleCall.action, "loadOverwrites");
        compare(child(editor, "channelPermission_view_channel").currentIndex, 1);
        compare(child(editor, "channelPermission_connect").currentIndex, 0);
        compare(child(editor, "channelPermission_speak").currentIndex, 2);
        compare(findChild(editor, "channelPermission_manage_roles"), null);
        editor.setPermission("speak", 1);
        editor.setPermission("connect", 2);
        editor.setPermission("view_channel", 0);
        child(editor, "saveChannelOverwriteButton").clicked();
        compare(directory.lastRoleCall.action, "overwrite");
        compare(directory.lastRoleCall.channelId, 10);
        compare(directory.lastRoleCall.targetType, "role");
        compare(directory.lastRoleCall.targetId, 2);
        compare(directory.lastRoleCall.allow.join(","), "speak");
        compare(directory.lastRoleCall.deny.join(","), "connect");
        finishChannelOverwriteReload(10, [
            {targetType: "role", targetId: 2, label: "Builders", allow: ["speak"], deny: ["connect"], canEdit: true}
        ]);
        verify(!editor.draftDirty);
        child(editor, "resetChannelOverwriteButton").clicked();
        compare(directory.lastRoleCall.action, "deleteOverwrite");
        finishChannelOverwriteReload(10, []);
        editor.chooseTarget(directory.overwriteTargetRows[1]);
        compare(editor.targetType, "member");
        compare(child(editor, "saveChannelOverwriteButton").enabled, false);
        directory.overwriteTargetRows = [
            {
                targetType: "member",
                targetId: 9,
                label: "Bob",
                color: "",
                canEdit: true
            }
        ];
        editor.setPermission("connect", 1);
        child(editor, "saveChannelOverwriteButton").clicked();
        compare(directory.lastRoleCall.targetType, "member");
        compare(directory.lastRoleCall.targetId, 9);
        compare(directory.lastRoleCall.allow.join(","), "connect");
        finishChannelOverwriteReload(10, [
            {targetType: "member", targetId: 9, label: "Bob", allow: ["connect"], deny: [], canEdit: true}
        ]);
        directory.canEditSelectedChannelOverwrites = false;
        compare(child(editor, "saveChannelOverwriteButton").enabled, false);
        editor.destroy();
    }

    function test_channelOverwriteWritesTrackTheirOwnBusyAndFailureState() {
        setupRoles();
        directory.canEditSelectedChannelOverwrites = true;
        directory.overwriteTargetRows = [
            {targetType: "role", targetId: 2, label: "Builders", canEdit: true}
        ];
        directory.channelOverwritesChannelId = 10;
        const editor = load("ChannelPermissionEditor", {directory: directory, channelId: 10, width: 480}, testCase.Window.contentItem);
        editor.load();
        editor.setPermission("speak", 1);

        directory.roleSaving = true;
        const beforeBusyWrite = directory.roleCallCount;
        verify(!directory.setChannelOverwrite(10, "role", 2, ["speak"], []));
        compare(directory.roleCallCount, beforeBusyWrite, "fresh busy state rejects the write synchronously");
        directory.roleSaving = false;

        editor.writeDraft(false);
        verify(editor.submittedWrite > 0);
        const first = editor.submittedWrite;
        const beforeConcurrentWrite = directory.roleCallCount;
        verify(!directory.deleteChannelOverwrite(10, "role", 2));
        compare(directory.roleCallCount, beforeConcurrentWrite);
        directory.finishChannelOverwrite(false);
        verify(editor.draftDirty);
        compare(editor.allow, ["speak"]);
        editor.writeDraft(false);
        verify(editor.submittedWrite > first);
        directory.channelOverwriteFinished(first, true);
        verify(editor.draftDirty, "A stale success cannot confirm a retry");
        directory.overwriteTargetRows = [
            {targetType: "role", targetId: 2, label: "Builders", canEdit: true},
            {targetType: "member", targetId: 9, label: "Bob", canEdit: true}
        ];
        editor.chooseTarget(directory.overwriteTargetRows[1]);
        editor.setPermission("connect", 2);
        directory.finishChannelOverwrite(false);
        compare(editor.targetId, 9);
        compare(editor.deny, ["connect"]);
        verify(editor.draftDirty, "A different target keeps its edits after a late failure");

        directory.overwriteTargetRows = [{targetType: "role", targetId: 2, label: "Builders", canEdit: false}];
        const beforeRevokedWrite = directory.roleCallCount;
        verify(!directory.setChannelOverwrite(10, "role", 2, ["speak"], []));
        compare(directory.roleCallCount, beforeRevokedWrite, "fresh target capability rejects a stale editor");
        editor.destroy();
    }

    function test_serverActionsUseIndependentCapabilitiesAndConnectRevocation() {
        setupRoles();
        directory.canManageSelectedServer = true;
        directory.canCreateSelectedChannel = false;
        directory.canInviteSelectedUsers = false;
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        directory.voiceChannels = [
            {
                id: 10,
                name: "General"
            }
        ];
        directory.canConnectChannels = false;
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        waitForRendering(sidebar);
        compare(child(sidebar, "sidebarInviteButton").visible, false);
        compare(child(sidebar, "addChannelButton").visible, false);
        compare(child(sidebar, "serverSettingsButton").visible, true);
        const row = child(sidebar, "voiceChannelRow");
        mouseClick(row, row.width / 2, row.height / 2);
        compare(directory.selectedChannelId, 10);
        compare(session.joinVoiceChannelCalls, 0);
        directory.canConnectChannels = true;
        mouseClick(row, row.width / 2, row.height / 2);
        compare(session.joinVoiceChannelCalls, 1);
        directory.canCreateSelectedChannel = true;
        compare(child(sidebar, "addChannelButton").visible, true);
        directory.canCreateSelectedInvite = true;
        compare(child(sidebar, "sidebarInviteButton").visible, true);
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = true;
        compare(child(sidebar, "sidebarInviteButton").visible, false);
        directory.canManageSelectedInvites = false;
        compare(child(sidebar, "sidebarInviteButton").visible, false);
        directory.canInviteSelectedUsers = true;
        compare(child(sidebar, "sidebarInviteButton").visible, true);
        sidebar.destroy();
    }

    function test_serverInviteSettingsUseSeparatePermissions_data() {
        return [
            {tag: "create only", create: true, manage: false},
            {tag: "manage only", create: false, manage: true},
            {tag: "create and manage", create: true, manage: true},
            {tag: "own history only", create: false, manage: false}
        ];
    }

    function test_serverInviteSettingsUseSeparatePermissions(data) {
        setupRoles();
        directory.canCreateSelectedInvite = data.create;
        directory.canManageSelectedInvites = data.manage;
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        compare(dialog.invitesPage, true);
        compare(child(dialog, "serverInvitesTab").visible, true);
        compare(child(dialog, "newInviteButton").visible, data.create);
        compare(child(dialog, "createInviteButton").visible, false);
        compare(child(dialog, "serverInvitesList").visible, true);
        compare(child(dialog, "inviteHistoryScope").visible, data.manage);
        compare(child(dialog, "inviteTemplateButton").visible, data.manage);
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(child(dialog, "copyCreatedInviteCodeButton").enabled, false);
        compare(directory.loadInvitesCalls, data.manage ? 1 : 0);
        compare(directory.loadOwnInviteCalls, 1);
        compare(directory.createInviteCalls, 0);
        if (data.create) {
            child(dialog, "newInviteButton").clicked();
            compare(child(dialog, "createInviteButton").visible, true);
            child(dialog, "createInviteButton").clicked();
            compare(child(dialog, "createdInviteCodeField").text, "Fresh123");
            child(dialog, "copyCreatedInviteCodeButton").clicked();
            compare(directory.copiedInviteText, "Fresh123");
            child(dialog, "copyCreatedInviteLinkButton").clicked();
            compare(directory.copiedInviteText, "https://api.driscord.test/invites/Fresh123");
        }
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverInvitesTab").clicked();
        compare(dialog.invitesPage, true);
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(child(dialog, "createdInviteCodeField").text, "");
        compare(directory.loadOwnInviteCalls, 2);
        compare(directory.createInviteCalls, data.create ? 1 : 0);
        dialog.destroy();
    }

    function test_serverInvitesKeepOwnHistoryWhenCreateAndManageAreRevoked() {
        setupRoles();
        directory.invites = [{code: "Other123", creatorId: 2}];
        directory.ownInvites = {items: [{code: "Owned123", creatorId: 1}]};
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        child(list.itemAtIndex(0), "selectInviteButton").clicked();
        compare(child(dialog, "createdInviteCodeField").text, "Other123");
        directory.canManageSelectedInvites = false;
        directory.canCreateSelectedInvite = false;
        compare(dialog.invitesPage, true);
        compare(child(dialog, "serverInvitesTab").visible, true);
        compare(list.visible, true);
        tryCompare(list, "count", 1);
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(child(dialog, "copyCreatedInviteCodeButton").enabled, false);
        tryVerify(() => list.itemAtIndex(0) !== null);
        compare(list.itemAtIndex(0).code, "Owned123");
        child(list.itemAtIndex(0), "selectInviteButton").clicked();
        child(dialog, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Owned123");
        directory.canViewSelectedInvites = false;
        compare(dialog.invitesPage, false);
        compare(child(dialog, "serverInvitesTab").visible, false);
        compare(child(dialog, "createdInviteCodeField").text, "");
        dialog.destroy();
    }

    function test_createOnlyOwnHistoryRequiresSelectionAndCopiesInCompactSettings() {
        setupRoles();
        directory.canCreateSelectedInvite = true;
        directory.canManageSelectedInvites = false;
        directory.serverOwnInvites = {"1": "Store123"};
        directory.ownInvites = {items: [{code: "Store123"}]};
        const dialog = load("ServerSettingsDialog", {directory: directory, width: 360});
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        tryCompare(list, "count", 1);
        compare(child(dialog, "createdInviteDetails").visible, false);
        tryVerify(() => list.itemAtIndex(0) !== null);
        child(list.itemAtIndex(0), "selectInviteButton").clicked();
        compare(child(dialog, "createdInviteCodeField").text, "Store123");
        const panel = child(dialog, "serverSettingsInvitesPanel");
        const link = child(dialog, "createdInviteLinkField");
        const copy = child(dialog, "copyCreatedInviteLinkButton");
        tryVerify(() => panel.width > 0 && panel.width <= dialog.availableWidth);
        verify(link.width > 0);
        verify(copy.mapToItem(panel, copy.width, 0).x <= panel.width);
        compare(link.readOnly, true);
        compare(link.cursorPosition, 0);
        copy.clicked();
        compare(directory.copiedInviteText, "https://api.driscord.test/invites/Store123");
        compare(directory.createInviteCalls, 0);
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(directory.createInviteCalls, 0);
        dialog.destroy();
    }

    function test_serverInviteCreationIsRevokedFromSettings() {
        setupRoles();
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(child(dialog, "createdInviteCodeField").text, "Fresh123");
        const list = child(dialog, "serverInvitesList");
        verify(!list.visible);
        child(dialog, "revokeInviteButton").clicked();
        compare(directory.lastDeletedInviteCode, "Fresh123");
        compare(list.count, 0);
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(child(dialog, "copyCreatedInviteCodeButton").enabled, false);
        compare(child(dialog, "newInviteButton").visible, true);
        compare(child(dialog, "newInviteButton").enabled, true);
        compare(directory.createInviteCalls, 1);
        dialog.destroy();
    }

    function test_legacyInviteCapabilitiesExposeSettingsAndCreateEntry() {
        directory.selectedServerId = 1;
        directory.selectedServerOwnerId = 0;
        directory.canInviteSelectedUsers = true;
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        // Every member reaches the settings: they may leave the server there.
        compare(child(sidebar, "serverSettingsButton").visible, true);
        compare(child(sidebar, "sidebarInviteButton").visible, true);
        directory.canManageSelectedInvites = true;
        compare(child(sidebar, "serverSettingsButton").visible, true);
        compare(child(sidebar, "sidebarInviteButton").visible, true);
        directory.canCreateSelectedInvite = true;
        compare(child(sidebar, "serverSettingsButton").visible, true);
        compare(child(sidebar, "sidebarInviteButton").visible, true);
        directory.selectedServerId = -1;
        compare(child(sidebar, "serverSettingsButton").visible, false);
        sidebar.destroy();
    }

    function test_publishingControlsFollowChannelPermissions() {
        directory.selectedServerId = 1;
        const started = connectedCall([]);
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const camera = child(sidebar, "cameraButton");
        const share = child(sidebar, "shareButton");
        const microphone = child(sidebar, "selfMuteButton");
        compare(camera.enabled, true);
        compare(share.enabled, true);
        compare(microphone.enabled, true);
        started.canSpeak = false;
        started.canVideo = false;
        started.canStream = false;
        compare(camera.enabled, false);
        compare(share.enabled, false);
        compare(microphone.enabled, false);
        compare(child(sidebar, "selfDeafenButton").enabled, true);
        media.cameraOn = true;
        media.sharing = true;
        compare(camera.enabled, true, "stopping an existing publication remains available");
        compare(share.enabled, true);
        camera.clicked();
        share.clicked();
        compare(media.stopCameraCalls, 1);
        compare(media.stopSharingCalls, 1);

        const shareDialog = load("ShareDialog", {
            publicationAllowed: false
        });
        shareDialog.goLive();
        compare(media.startSharingCalls, 0);
        const cameraDialog = load("CameraDialog", {
            publicationAllowed: false
        });
        compare(cameraDialog.acceptEnabled, false);
        cameraDialog.accepted();
        compare(media.startCameraCalls, 0);
        shareDialog.destroy();
        cameraDialog.destroy();
        sidebar.destroy();
    }

    function test_serverSettingsListsAllServerMembersOutsideTheChannelRoster() {
        setupRoles();
        directory.members = [
            {
                id: 1,
                displayName: "Viewer",
                username: "viewer",
                avatarUrl: "",
                isYou: true,
                status: "online",
                activity: {},
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Online"
            }
        ];
        directory.serverMembers = [
            {
                id: 1,
                displayName: "Viewer",
                username: "viewer",
                avatarUrl: "",
                isOwner: true,
                roleColor: ""
            },
            {
                id: 9,
                displayName: "Hidden channel member",
                username: "hidden",
                avatarUrl: "http://driscord.test/users/9/avatar/a1",
                isOwner: false,
                roleColor: "#7db7ff"
            }
        ];
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        let openedMember = -1;
        dialog.memberProfileRequested.connect(id => openedMember = id);
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        child(dialog, "serverMembersTab").clicked();
        const members = child(dialog, "serverSettingsMembersList");
        tryCompare(members, "count", 2);
        tryVerify(() => members.itemAtIndex(1) !== null);
        const firstMember = members.itemAtIndex(0);
        const firstAvatar = child(firstMember, "serverSettingsMemberAvatar");
        const firstName = child(firstMember, "serverSettingsMemberName");
        compare(firstAvatar.avatarUrl, "");
        const avatarCenterY = firstAvatar.mapToItem(firstMember, 0, firstAvatar.height / 2).y;
        const nameCenterY = firstName.mapToItem(firstMember, 0, firstName.height / 2).y;
        verify(Math.abs(avatarCenterY - firstMember.height / 2) <= 1,
               "The member avatar should be centered in its row");
        verify(Math.abs(nameCenterY - firstMember.height / 2) <= 1,
               "The member name should be centered in its row");
        verify(Math.abs(avatarCenterY - nameCenterY) <= 1,
               "The member name should align vertically with its avatar");
        compare(child(members.itemAtIndex(1), "serverSettingsMemberAvatar").avatarUrl,
                "http://driscord.test/users/9/avatar/a1");
        members.itemAtIndex(1).clicked();
        compare(openedMember, 9);
        compare(directory.memberCount, 1);
        dialog.destroy();
    }

    function test_serverOverviewRenamesAndSetsTheAvatarForManagersOnly() {
        setupRoles();
        directory.selectedServerName = "Team";
        directory.canEditSelectedServer = false;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        // Every member sees the page; only manage_server changes it.
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "serverOverviewTab").visible, true);
        compare(dialog.page, "overview");
        compare(child(dialog, "serverNameSettingField").text, "Team");
        compare(child(dialog, "serverNameSettingField").readOnly, true);
        compare(child(dialog, "serverNameSaveButton").visible, false);
        compare(child(dialog, "serverAfkTimeoutField").readOnly, true);
        compare(child(dialog, "serverAfkTimeoutSaveButton").visible, false);
        compare(child(dialog, "serverAvatarButton").visible, false);
        compare(child(dialog, "systemChannelBox").enabled, false);
        dialog.close();
        tryCompare(dialog, "visible", false);

        directory.canEditSelectedServer = true;
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        compare(dialog.overviewPage, true);
        compare(child(dialog, "serverSettingsOverviewPanel").visible, true);
        const field = child(dialog, "serverNameSettingField");
        const save = child(dialog, "serverNameSaveButton");
        compare(field.text, "Team");
        compare(field.maximumLength, directory.nameMaxLength);
        compare(save.enabled, false);
        field.text = "   ";
        compare(save.enabled, false);
        field.text = " Crew ";
        compare(save.enabled, true);
        save.clicked();
        compare(directory.renameServerCalls, 1);
        compare(directory.lastName, " Crew ");

        child(dialog, "serverAvatarButton").clicked();
        const crop = child(dialog, "serverAvatarCropDialog");
        tryCompare(crop, "opened", true);
        const cropSave = child(crop, "avatarSaveButton");
        compare(cropSave.enabled, false);
        crop.imageUrl = uiTestHarness.makeImage(300, 200, "blue");
        tryCompare(cropSave, "enabled", true);
        crop.accept();
        compare(directory.uploadServerAvatarCalls, 1);

        // With an avatar the dialog opens on it and crops it again without a file.
        directory.selectedServerAvatarUrl = uiTestHarness.makeImage(256, 256, "red").toString();
        child(dialog, "serverAvatarButton").clicked();
        tryCompare(crop, "opened", true);
        compare(crop.hasImage, false);
        tryCompare(cropSave, "enabled", true);
        crop.accept();
        compare(directory.uploadServerAvatarCalls, 2);

        // Losing manage_server leaves the page to be read only.
        directory.canEditSelectedServer = false;
        compare(dialog.page, "overview");
        compare(child(dialog, "serverNameSettingField").readOnly, true);
        compare(child(dialog, "serverNameSaveButton").visible, false);
        dialog.destroy();
    }

    function test_serverOverviewEditsTheAppearanceAccentForManagers() {
        setupRoles();
        directory.selectedServerAppearanceAccent = "#345678";
        directory.canEditSelectedServer = false;
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        const field = child(dialog, "appearanceAccentValue");
        compare(field.visible, false);
        directory.canEditSelectedServer = true;
        tryCompare(field, "visible", true);
        compare(field.text, "#345678");
        field.text = "#nothex";
        field.accepted();
        compare(directory.lastServerCall.action, undefined);
        field.text = "#abcdef";
        field.accepted();
        compare(directory.lastServerCall.action, "appearanceAccent");
        compare(directory.lastServerCall.accent, "#ABCDEF");
        directory.selectedServerAppearanceAccent = "#ABCDEF";
        compare(field.text, "#ABCDEF");
        field.text = "";
        field.accepted();
        compare(directory.lastServerCall.accent, "");
        dialog.destroy();
    }

    function test_serverOverviewDescribesChoosesTheSystemChannelAndLeavesOrDeletes() {
        setupRoles();
        directory.selectedServerId = 4;
        directory.selectedServerName = "Team";
        directory.selectedServerDescription = "Old";
        directory.systemChannelOptions = [
            {
                id: -1,
                name: "No system messages"
            },
            {
                id: 7,
                name: "general"
            },
            {
                id: 8,
                name: "<b>news</b>"
            }
        ];
        directory.systemChannelId = 7;
        directory.canEditSelectedServer = true;
        directory.isSelectedServerOwner = false;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openSettings();
        tryCompare(dialog, "opened", true);

        const description = child(dialog, "serverDescriptionSettingField");
        const save = child(dialog, "serverDescriptionSaveButton");
        compare(description.text, "Old");
        compare(description.maximumLength, directory.descriptionMaxLength);
        compare(save.enabled, false);
        description.text = "";
        compare(save.enabled, true);
        save.clicked();
        compare(directory.lastServerCall.action, "describe");
        compare(directory.lastServerCall.description, "");

        const timeout = child(dialog, "serverAfkTimeoutField");
        const apply = child(dialog, "serverAfkTimeoutSaveButton");
        compare(timeout.text, "4320");
        for (const value of ["", "0", "4321", "4320"]) {
            timeout.text = value;
            compare(apply.enabled, false);
        }
        timeout.text = "1";
        compare(apply.enabled, true);
        apply.clicked();
        compare(directory.lastServerCall.action, "afkTimeout");
        compare(directory.lastServerCall.minutes, 1);
        directory.selectedServerAfkTimeoutMinutes = 1;
        compare(apply.enabled, false);

        const box = child(dialog, "systemChannelBox");
        compare(box.currentIndex, 1);
        compare(box.displayText, "general");
        compare(box.contentItem.textFormat, Text.PlainText);
        box.activated(2);
        compare(directory.lastServerCall.action, "systemChannel");
        compare(directory.lastServerCall.channelId, 8);
        // The server's answer is what the box shows.
        directory.systemChannelId = -1;
        compare(box.currentIndex, 0);
        compare(box.displayText, "No system messages");
        directory.systemChannelId = 8;
        compare(box.displayText, "<b>news</b>");

        // A member leaves after a confirmation.
        compare(child(dialog, "leaveServerButton").visible, true);
        compare(child(dialog, "deleteServerButton").visible, false);
        child(dialog, "leaveServerButton").clicked();
        const leave = child(dialog, "leaveServerDialog");
        tryCompare(leave, "opened", true);
        compare(child(leave, "leaveServerText").textFormat, Text.PlainText);
        verify(child(leave, "leaveServerText").text.indexOf("Team") !== -1);
        leave.reject();
        tryCompare(leave, "visible", false);
        compare(directory.lastServerCall.action, "systemChannel");
        child(dialog, "leaveServerButton").clicked();
        tryCompare(leave, "opened", true);
        child(leave, "confirmLeaveServerButton").clicked();
        compare(directory.lastServerCall.action, "leave");
        compare(directory.lastServerCall.serverId, 4);
        tryCompare(leave, "visible", false);

        // The owner deletes it by typing its name.
        directory.isSelectedServerOwner = true;
        compare(child(dialog, "leaveServerButton").visible, false);
        child(dialog, "deleteServerButton").clicked();
        const removal = child(dialog, "deleteServerDialog");
        tryCompare(removal, "opened", true);
        const confirm = child(removal, "confirmDeleteServerButton");
        const name = child(removal, "deleteServerNameField");
        compare(confirm.enabled, false);
        name.text = "team";
        compare(confirm.enabled, false);
        name.text = "Team";
        compare(confirm.enabled, true);
        confirm.clicked();
        compare(directory.lastServerCall.action, "delete");
        compare(directory.lastServerCall.serverId, 4);
        tryCompare(removal, "visible", false);
        dialog.destroy();
    }
}
