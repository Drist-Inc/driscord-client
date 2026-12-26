import QtQuick
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "RoleAssignment"

    function setupMember(roles, assignableRoles, flags) {
        directory.selectedServerId = 1;
        directory.selectedServerOwnerId = 1;
        directory.canManageSelectedRoles = true;
        directory.memberProfiles = {
            "9": Object.assign({
                id: 9,
                displayName: "Bob",
                username: "bob",
                status: "online",
                isYou: false,
                isOwner: false,
                rolesSupported: true,
                roles: roles,
                avatarUrl: "",
                roleColor: "",
                canKick: false,
                inVoice: false,
                channelId: -1,
                channelName: "",
                activity: {
                    voiceChannelId: 0,
                    streaming: false,
                    watching: false
                },
                assignableRoles: assignableRoles
            }, flags || {})
        };
    }

    function openMember() {
        const dialog = load("ServerMemberDialog", {
            directory: directory
        });
        dialog.openFor(9);
        tryCompare(dialog, "opened", true);
        tryCompare(dialog, "sizingFrames", 0);
        return dialog;
    }

    function openPicker(dialog) {
        const add = child(dialog, "addMemberRoleButton");
        compare(add.visible, true);
        add.clicked();
        const picker = child(dialog, "memberRolePicker");
        tryCompare(picker, "opened", true);
        return picker;
    }

    function test_pickerShowsOnlyAssignableRoles() {
        const reason = "Your highest role must be above this role. Having this role does not let you assign it.";
        setupMember([
            {
                id: 12,
                name: "Players",
                color: ""
            }
        ], [
            {
                id: 10,
                name: "киевский улун",
                color: "#ff0000",
                assigned: false,
                canAssign: false,
                assignmentReason: reason
            },
            {
                id: 11,
                name: "Helpers",
                color: "",
                assigned: false,
                canAssign: true,
                assignmentReason: ""
            },
            {
                id: 12,
                name: "Players",
                color: "",
                assigned: true,
                canAssign: true,
                assignmentReason: ""
            }
        ]);
        const dialog = openMember();
        try {
            const picker = openPicker(dialog);
            const list = child(picker, "memberRolePickerList");
            compare(list.count, 1, "assigned and non-assignable roles must stay out of the picker");
            tryVerify(() => list.itemAtIndex(0) !== null);
            verify(visualChild(picker, "assignMemberRole_10") === null);
            verify(visualChild(picker, "memberRoleAssignmentReason_10") === null);
            const allowed = child(picker, "assignMemberRole_11");
            compare(allowed.enabled, true);
            verify(visualChild(picker, "memberRoleAssignmentReason_11") === null);
            directory.roleSaving = true;
            compare(allowed.enabled, false);
            allowed.clicked();
            compare(directory.lastRoleCall.action, undefined);
            directory.roleSaving = false;
            compare(allowed.enabled, true);
            allowed.clicked();
            compare(directory.lastRoleCall.userId, 9);
            compare(directory.lastRoleCall.roleId, 11);
            compare(directory.lastRoleCall.assigned, true);
            tryCompare(picker, "opened", false);
        } finally {
            dialog.destroy();
        }
    }

    function test_unassignableRolesAreHiddenWithoutHidingAssignedRoles_data() {
        return [
            {
                tag: "self",
                isYou: true,
                isOwner: false
            },
            {
                tag: "owner",
                isYou: false,
                isOwner: true
            },
            {
                tag: "member-above-you",
                isYou: false,
                isOwner: false
            }
        ];
    }

    function test_unassignableRolesAreHiddenWithoutHidingAssignedRoles(data) {
        setupMember([
            {
                id: 10,
                name: "Managers",
                color: ""
            }
        ], [
            {
                id: 10,
                name: "Managers",
                color: "",
                assigned: true,
                canAssign: false
            },
            {
                id: 11,
                name: "Helpers",
                color: "",
                assigned: false,
                canAssign: false
            }
        ], {
            isYou: data.isYou,
            isOwner: data.isOwner
        });
        const dialog = openMember();
        try {
            compare(dialog.availableRoles.length, 0);
            compare(child(dialog, "addMemberRoleButton").visible, false);
            compare(child(dialog, "memberRoleChip_10").visible, true);
            compare(child(dialog, "removeMemberRole_10").visible, false);
        } finally {
            dialog.destroy();
        }
    }

    function test_selfProfileCanAssignAndRemoveALowerRole_data() {
        return [
            {
                tag: "role-manager",
                owner: false
            },
            {
                tag: "server-owner",
                owner: true
            }
        ];
    }

    function test_selfProfileCanAssignAndRemoveALowerRole(data) {
        setupMember([
            {
                id: 10,
                name: "Managers",
                color: ""
            }
        ], [
            {
                id: 10,
                name: "Managers",
                color: "",
                assigned: true,
                canAssign: data.owner,
                assignmentReason: data.owner ? "" : "Your highest role must be above this role. Having this role does not let you assign it."
            },
            {
                id: 11,
                name: "Created role",
                color: "",
                assigned: false,
                canAssign: true,
                assignmentReason: ""
            }
        ], {
            isYou: true,
            isOwner: data.owner
        });
        directory.selectedServerOwnerId = data.owner ? 9 : 1;
        directory.isSelectedServerOwner = data.owner;
        const dialog = openMember();
        try {
            compare(dialog.member.isYou, true);
            compare(dialog.member.isOwner, data.owner);
            compare(child(dialog, "removeMemberRole_10").visible, data.owner);
            const picker = openPicker(dialog);
            tryVerify(() => visualChild(picker, "assignMemberRole_11") !== null);
            const assign = child(picker, "assignMemberRole_11");
            compare(assign.enabled, true);
            assign.clicked();
            compare(directory.lastRoleCall.userId, 9);
            compare(directory.lastRoleCall.roleId, 11);
            compare(directory.lastRoleCall.assigned, true);
            tryCompare(picker, "opened", false);

            directory.memberProfiles = {
                "9": Object.assign({}, directory.memberProfiles["9"], {
                    roles: [
                        {
                            id: 11,
                            name: "Created role",
                            color: ""
                        }
                    ],
                    assignableRoles: [
                        {
                            id: 11,
                            name: "Created role",
                            color: "",
                            assigned: true,
                            canAssign: true,
                            assignmentReason: ""
                        }
                    ]
                })
            };
            directory.membersChanged();
            tryVerify(() => visualChild(dialog, "removeMemberRole_11") !== null);
            const remove = child(dialog, "removeMemberRole_11");
            tryCompare(remove, "visible", true);
            remove.clicked();
            compare(directory.lastRoleCall.userId, 9);
            compare(directory.lastRoleCall.roleId, 11);
            compare(directory.lastRoleCall.assigned, false);
        } finally {
            dialog.destroy();
        }
    }

    function test_ownerCanAssignTopRole() {
        setupMember([], [
            {
                id: 10,
                name: "Top role",
                color: "",
                assigned: false,
                canAssign: true,
                assignmentReason: ""
            }
        ]);
        directory.isSelectedServerOwner = true;
        const dialog = openMember();
        try {
            const picker = openPicker(dialog);
            tryVerify(() => visualChild(picker, "assignMemberRole_10") !== null);
            const assign = child(picker, "assignMemberRole_10");
            compare(assign.enabled, true);
            assign.clicked();
            compare(directory.lastRoleCall.roleId, 10);
            compare(directory.lastRoleCall.assigned, true);
        } finally {
            dialog.destroy();
        }
    }

    function test_pickerPermissionRevocationBlocksStaleAssignment() {
        setupMember([], [
            {
                id: 10,
                name: "Helpers",
                color: "",
                assigned: false,
                canAssign: true,
                assignmentReason: ""
            }
        ]);
        const dialog = openMember();
        try {
            const picker = openPicker(dialog);
            tryVerify(() => visualChild(picker, "assignMemberRole_10") !== null);
            const assign = child(picker, "assignMemberRole_10");
            compare(assign.enabled, true);
            directory.canManageSelectedRoles = false;
            if (assign)
                assign.clicked();
            compare(directory.lastRoleCall.action, undefined);
            compare(dialog.availableRoles.length, 0);
            compare(child(dialog, "addMemberRoleButton").visible, false);
        } finally {
            dialog.destroy();
        }
    }

    function test_pickerTargetRoleRevocationBlocksStaleAssignment() {
        setupMember([], [
            {
                id: 10,
                name: "Helpers",
                color: "",
                assigned: false,
                canAssign: true,
                assignmentReason: ""
            }
        ]);
        const dialog = openMember();
        try {
            const picker = openPicker(dialog);
            tryVerify(() => visualChild(picker, "assignMemberRole_10") !== null);
            const assign = child(picker, "assignMemberRole_10");
            compare(assign.enabled, true);
            directory.memberProfiles = {
                "9": Object.assign({}, directory.memberProfiles["9"], {
                    assignableRoles: [{
                        id: 10,
                        name: "Helpers",
                        color: "",
                        assigned: false,
                        canAssign: false,
                        assignmentReason: ""
                    }]
                })
            };
            directory.membersChanged();
            tryVerify(() => visualChild(picker, "assignMemberRole_10") === null);
            if (assign)
                assign.clicked();
            compare(directory.lastRoleCall.action, undefined);
            compare(dialog.availableRoles.length, 0);
            compare(child(dialog, "addMemberRoleButton").visible, false);
        } finally {
            dialog.destroy();
        }
    }
}
