import QtQuick
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "KickMember"

    function setupMember(flags) {
        directory.selectedServerId = 1
        directory.memberProfiles = {
            "9": Object.assign({ id: 9, displayName: "<b>Bob</b>", username: "bob", status: "online",
                isYou: false, isOwner: false, canKick: true, rolesSupported: true,
                activity: { streaming: false, watching: false },
                roles: [], assignableRoles: [] }, flags || {})
        }
    }

    function openMember() {
        const dialog = load("ServerMemberDialog", { directory: directory })
        dialog.openFor(9)
        tryCompare(dialog, "opened", true)
        tryCompare(dialog, "sizingFrames", 0)
        return dialog
    }

    function test_kickNeedsConfirmationAndCancelDoesNotSend() {
        setupMember()
        const dialog = openMember()
        try {
            const kick = child(dialog, "kickMemberButton")
            compare(kick.visible, true)
            compare(kick.enabled, true)
            mouseClick(kick, kick.width / 2, kick.height / 2)
            const confirmation = child(dialog, "kickMemberConfirmation")
            tryCompare(confirmation, "opened", true)
            compare(directory.lastRoleCall.action, undefined)
            const explanation = child(confirmation, "kickMemberConfirmationText")
            verify(explanation.text.includes("<b>Bob</b>"))
            compare(explanation.textFormat, Text.PlainText)
            confirmation.reject()
            tryCompare(confirmation, "opened", false)
            tryCompare(confirmation, "visible", false)
            compare(dialog.opened, true)
            compare(directory.lastRoleCall.action, undefined)
            mouseClick(kick, kick.width / 2, kick.height / 2)
            tryCompare(confirmation, "opened", true)
            const confirm = child(confirmation, "confirmKickMemberButton")
            mouseClick(confirm, confirm.width / 2, confirm.height / 2)
            compare(directory.lastRoleCall.action, "kick")
            compare(directory.lastRoleCall.userId, 9)
        } finally {
            dialog.destroy()
        }
    }

    function test_pendingAndPermissionRefreshDisableConfirmationAndReportErrors() {
        setupMember()
        const dialog = openMember()
        try {
            const kick = child(dialog, "kickMemberButton")
            kick.clicked()
            const confirmation = child(dialog, "kickMemberConfirmation")
            tryCompare(confirmation, "opened", true)
            const confirm = child(confirmation, "confirmKickMemberButton")
            directory.roleSaving = true
            compare(kick.enabled, false)
            compare(confirm.enabled, false)
            directory.roleSaving = false
            directory.memberKicking = true
            compare(kick.enabled, false)
            compare(kick.text, "Kicking...")
            compare(confirm.enabled, false)
            confirmation.accepted()
            compare(directory.lastRoleCall.action, undefined)
            directory.memberKicking = false
            directory.kickError = "Failed to kick the member. Please try again."
            const error = child(dialog, "memberProfileKickError")
            compare(error.visible, true)
            compare(error.text, directory.kickError)
            compare(kick.enabled, true)
            directory.memberProfiles = {
                "9": Object.assign({}, directory.memberProfiles["9"], { canKick: false })
            }
            compare(kick.visible, false)
            compare(confirm.enabled, false)
            confirmation.accepted()
            compare(directory.lastRoleCall.action, undefined)
        } finally {
            dialog.destroy()
        }
    }

    function test_selfOwnerAndUnauthorizedMembersHideKick_data() {
        return [
            { tag: "self", flags: { isYou: true } },
            { tag: "owner", flags: { isOwner: true } },
            { tag: "no-permission-or-hierarchy", flags: { canKick: false } }
        ]
    }

    function test_selfOwnerAndUnauthorizedMembersHideKick(data) {
        setupMember(data.flags)
        const dialog = openMember()
        try {
            compare(child(dialog, "kickMemberButton").visible, false)
        } finally {
            dialog.destroy()
        }
    }

    function test_removedMemberOrServerSelectionClosesProfileAndConfirmation() {
        setupMember()
        const dialog = openMember()
        try {
            child(dialog, "kickMemberButton").clicked()
            const confirmation = child(dialog, "kickMemberConfirmation")
            tryCompare(confirmation, "opened", true)
            directory.memberProfiles = {}
            tryCompare(dialog, "opened", false)
            tryCompare(confirmation, "opened", false)
            setupMember()
            dialog.openFor(9)
            tryCompare(dialog, "opened", true)
            child(dialog, "kickMemberButton").clicked()
            tryCompare(confirmation, "opened", true)
            directory.selectServer(2)
            tryCompare(dialog, "opened", false)
            tryCompare(confirmation, "opened", false)
            compare(directory.lastRoleCall.action, undefined)
        } finally {
            dialog.destroy()
        }
    }
}
