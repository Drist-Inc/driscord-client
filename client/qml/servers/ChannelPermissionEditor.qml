pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    required property App.Directory directory
    property int channelId: -1
    property var targets: []
    property string targetType: ""
    property int targetId: -1
    onTargetTypeChanged: root.syncTargetPicker()
    onTargetIdChanged: root.syncTargetPicker()
    property string explicitTargetType: ""
    property int explicitTargetId: -1
    property bool draftDirty: false
    property int submittedWrite: 0
    onChannelIdChanged: root.resetDraft()
    property bool choosingTarget: false
    onChoosingTargetChanged: {
        if (!root.choosingTarget)
            targetPicker.popup.close();
    }
    property bool compactLayout: root.width < Theme.dp(440)
    property SettingsSearchSession searchSession
    property Item searchViewport
    signal targetChosenExplicitly(string targetType, int targetId)
    signal targetChoiceCancelled
    signal targetInvalidated
    property var allow: []
    property var deny: []
    property bool canEditPermissions: false
    readonly property var selectedTarget: root.targets.find(target => target.targetType === root.targetType && target.targetId === root.targetId) || ({})
    readonly property string selectedTargetLabel: root.targetDisplayLabel(root.selectedTarget)
    readonly property var displayTargets: root.targets.map(target => Object.assign({}, target, {
            displayLabel: root.targetDisplayLabel(target)
        }))
    readonly property bool editable: root.canEditPermissions && !!root.selectedTarget.canEdit && !root.directory.roleSaving
    readonly property var options: root.searchDefinition.options
    readonly property string editReason: !root.canEditPermissions
        ? ""
        : !root.selectedTarget.canEdit ? qsTr("This target is read-only at your current role hierarchy position.") : qsTr("Wait for the current role operation to finish.")
    property ChannelPermissionSearchDefinition searchDefinition: ChannelPermissionSearchDefinition {
        directory: root.directory
        visibleTargets: root.canEditPermissions && root.targets.length > 0
        editable: root.editable
        explicitTargetType: root.explicitTargetType
        explicitTargetId: root.explicitTargetId
        targetLabel: root.explicitTargetId >= 0 ? root.selectedTargetLabel : ""
        disabledReason: root.editReason
    }

    objectName: "channelPermissionEditor"
    spacing: Theme.space12

    Text {
        text: qsTr("Channel permissions")
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.textStrong
        font {
            pixelSize: Theme.fontMd
            weight: Font.DemiBold
        }
    }
    Text {
        text: qsTr("Overrides apply to a role or member. Inherit keeps the server's permissions.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
        Layout.fillWidth: true
        Layout.minimumWidth: 0
    }
    DiscordComboBox {
        id: targetPicker
        objectName: "channelOverwriteTarget"
        model: root.displayTargets
        textRole: "displayLabel"
        onModelChanged: root.syncTargetPicker()
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        onActivated: root.chooseExplicitTarget(root.targets[currentIndex])
    }
    Text {
        visible: root.targets.length === 0
        text: qsTr("No permission overrides available.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
        wrapMode: Text.Wrap
    }
    Repeater {
        model: root.targetId >= 0 ? root.options : []
        delegate: ColumnLayout {
            id: permission
            required property var modelData
            readonly property App.SettingsSearchEntry entry: root.searchDefinition.entryFor(permission.modelData.id)
            visible: !root.choosingTarget
            spacing: Theme.space4
            Layout.fillWidth: true
            Layout.minimumWidth: 0

            GridLayout {
                columns: width >= permissionTitle.implicitWidth + Theme.space12 + Theme.dp(130) ? 2 : 1
                columnSpacing: Theme.space12
                rowSpacing: Theme.space4
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Text {
                    id: permissionTitle
                    text: permission.entry ? qsTranslate(permission.entry.translationContext, permission.entry.titleSource) : qsTranslate(permission.modelData.translationContext, permission.modelData.sourceLabel)
                    textFormat: Text.PlainText
                    color: Theme.textNormal
                    font.pixelSize: Theme.fontBody
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    wrapMode: Text.Wrap
                }
                DiscordComboBox {
                    id: permissionBox
                    objectName: "channelPermission_" + permission.modelData.id
                    model: [qsTr("Inherit"), qsTr("Allow"), qsTr("Deny")]
                    currentIndex: root.allow.indexOf(permission.modelData.id) !== -1 ? 1 : root.deny.indexOf(permission.modelData.id) !== -1 ? 2 : 0
                    enabled: root.searchDefinition.permissionEditable(permission.modelData)
                    opacity: !enabled ? 0.5 : 1
                    Layout.fillWidth: root.compactLayout
                    Layout.preferredWidth: Theme.dp(130)
                    Layout.minimumWidth: 0
                    onActivated: root.setPermission(permission.modelData.id, currentIndex)
                }
            }
            Instantiator {
                model: permission.entry ? 1 : 0
                delegate: SettingsSearchReason {
                    parent: permission
                    entry: permission.entry
                }
            }
            Instantiator {
                model: root.searchSession && permission.entry ? 1 : 0
                delegate: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: permission.entry
                    targetItem: permission
                    viewport: root.searchViewport
                    focusItem: permissionBox
                }
            }
        }
    }
    GridLayout {
        columns: root.compactLayout ? 1 : 3
        columnSpacing: Theme.space8
        rowSpacing: Theme.space8
        Layout.fillWidth: true
        visible: root.targetId >= 0 && !root.choosingTarget
        DiscordButton {
            objectName: "resetChannelOverwriteButton"
            text: qsTr("Reset to inherit")
            variant: "neutral"
            Layout.fillWidth: root.compactLayout
            Layout.minimumWidth: 0
            enabled: root.editable
            onClicked: root.writeDraft(true)
        }
        Item {
            visible: !root.compactLayout
            Layout.fillWidth: true
        }
        DiscordButton {
            objectName: "saveChannelOverwriteButton"
            variant: "primary"
            Layout.fillWidth: root.compactLayout
            Layout.minimumWidth: 0
            text: qsTr("Save permissions")
            enabled: root.editable
            onClicked: root.writeDraft(false)
        }
    }

    Connections {
        target: root.directory
        function onChannelOverwriteFinished(request, applied) {
            if (!root.submittedWrite || root.submittedWrite !== request)
                return;
            root.submittedWrite = 0;
            if (applied && root.directory.channelOverwritesChannelId === root.channelId) {
                root.draftDirty = false;
                root.loadTargetValues();
            }
        }
        function onRolesChanged() {
            root.canEditPermissions = root.directory.canEditChannelOverwrites(root.channelId);
            root.targets = root.directory.overwriteTargets(root.channelId);
            if (root.targetId >= 0 && root.selectedTarget.targetId === undefined) {
                root.targetInvalidated();
                root.resetDraft();
                root.resetExplicitTarget();
                root.targetType = "";
                root.targetId = -1;
                root.allow = [];
                root.deny = [];
            } else if (root.targetId >= 0 && !root.draftDirty) {
                root.loadTargetValues();
            }
            root.syncTargetPicker();
        }
    }

    Connections {
        target: targetPicker.popup
        function onAboutToHide() {
            if (root.choosingTarget)
                root.targetChoiceCancelled();
        }
    }

    function resetExplicitTarget() {
        root.explicitTargetType = "";
        root.explicitTargetId = -1;
    }

    function targetDisplayLabel(target): string {
        const label = target.label || "";
        if (target.targetType === "role")
            return qsTr("Role: %1").arg(label);
        if (target.targetType === "member")
            return qsTr("Member: %1").arg(label);
        return label;
    }

    function syncTargetPicker() {
        if (targetPicker)
            targetPicker.currentIndex = root.targets.findIndex(target => target.targetType === root.targetType && target.targetId === root.targetId);
    }

    function revealTargetPicker() {
        if (!root.choosingTarget)
            return;
        targetPicker.forceActiveFocus(Qt.OtherFocusReason);
        if (root.choosingTarget)
            targetPicker.popup.open();
    }

    function resetDraft() {
        root.submittedWrite = 0;
        root.draftDirty = false;
    }

    function load() {
        root.resetExplicitTarget();
        root.resetDraft();
        root.canEditPermissions = root.directory.canEditChannelOverwrites(root.channelId);
        root.targetType = "";
        root.targetId = -1;
        root.allow = [];
        root.deny = [];
        root.targets = root.directory.overwriteTargets(root.channelId);
        if (root.targets.length > 0) {
            targetPicker.currentIndex = 0;
            root.chooseTarget(root.targets[0]);
        }
        root.directory.loadChannelOverwrites(root.channelId);
    }

    function chooseTarget(target) {
        if (!target || target.targetId === undefined)
            return;
        if (root.targetType === target.targetType && root.targetId === target.targetId)
            return;
        root.targetType = target.targetType;
        root.targetId = target.targetId;
        root.resetDraft();
        root.allow = [];
        root.deny = [];
        root.loadTargetValues();
    }

    function loadTargetValues() {
        if (root.directory.channelOverwritesChannelId !== root.channelId)
            return;
        const record = root.directory.channelOverwrites.find(value => value.targetType === root.targetType && value.targetId === root.targetId);
        root.allow = record ? record.allow.slice() : [];
        root.deny = record ? record.deny.slice() : [];
    }

    function chooseExplicitTarget(target) {
        const visibleTarget = target && root.targets.find(value => value.targetType === target.targetType && value.targetId === target.targetId);
        if (!visibleTarget) {
            root.targetInvalidated();
            return;
        }
        root.chooseTarget(visibleTarget);
        root.explicitTargetType = visibleTarget.targetType;
        root.explicitTargetId = visibleTarget.targetId;
        root.targetChosenExplicitly(visibleTarget.targetType, visibleTarget.targetId);
    }

    function setPermission(id, state) {
        root.submittedWrite = 0;
        root.draftDirty = true;
        const nextAllow = root.allow.filter(value => value !== id);
        const nextDeny = root.deny.filter(value => value !== id);
        if (state === 1)
            nextAllow.push(id);
        if (state === 2)
            nextDeny.push(id);
        root.allow = nextAllow;
        root.deny = nextDeny;
    }

    function writeDraft(reset: bool) {
        if (!root.editable || root.targetId < 0)
            return;
        root.draftDirty = true;
        root.submittedWrite = reset
            ? root.directory.deleteChannelOverwrite(root.channelId, root.targetType, root.targetId)
            : root.directory.setChannelOverwrite(root.channelId, root.targetType, root.targetId, root.allow, root.deny);
    }
}
