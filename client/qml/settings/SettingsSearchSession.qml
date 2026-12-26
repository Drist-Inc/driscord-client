pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import driscord
import driscord as App

QtObject {
    id: root
    required property App.SettingsSearchModel model

    enum Mode { Page, Results, ChoosingTarget, Revealing }
    property int mode: SettingsSearchSession.Page
    property string selectedKey: ""
    property string currentSectionId: ""
    property string pendingKey: ""
    property App.SettingsSearchEntry pendingEntry
    property int pendingAvailability: App.SettingsSearchEntry.Available
    property int pendingTargetKind: App.SettingsSearchEntry.Direct
    property int generation: 0
    property int resumedGeneration: -1
    readonly property int resultCount: resultItems.items.count
    property var anchors: ({})
    property bool active: false
    signal routeRequested(App.SettingsSearchEntry entry, int generation)

    // Read roles without creating result rows or settings pages.
    property DelegateModel resultItems: DelegateModel {
        model: root.model
        delegate: QtObject { required property string key }
        items.onChanged: root.reconcileSelection()
    }
    property Connections modelConnections: Connections {
        target: root.active ? root.model : null
        function onQueryChanged() {
            root.cancelPending();
            root.mode = root.hasQuery() ? SettingsSearchSession.Results : SettingsSearchSession.Page;
            root.reconcileSelection();
        }
        function onContextKeyChanged() { root.clear(); }
        function onModelReset() {
            root.validatePending();
        }
    }
    property Connections pendingConnections: Connections {
        target: root.pendingKey ? root.model.entry(root.pendingKey) : null
        enabled: root.active
        function onMetadataChanged() { root.validatePending(); }
    }

    function hasQuery(): bool { return root.model.query.trim().length > 0; }
    function keyAt(index: int): string {
        if (index < 0 || index >= root.resultItems.items.count)
            return "";
        return root.resultItems.items.get(index).model.key;
    }
    function selectionIndex(): int {
        for (let index = 0; index < root.resultItems.items.count; ++index) {
            if (root.keyAt(index) === root.selectedKey)
                return index;
        }
        return -1;
    }
    function reconcileSelection() {
        if (!root.hasQuery())
            root.selectedKey = "";
        else if (root.selectionIndex() < 0)
            root.selectedKey = root.keyAt(0);
    }
    function moveSelection(delta: int) {
        if (root.resultCount === 0)
            return;
        const index = root.selectionIndex();
        const next = Math.max(0, Math.min(root.resultCount - 1, index < 0 ? 0 : index + delta));
        root.selectedKey = root.keyAt(next);
    }
    function activate(key: string) {
        root.cancelPending();
        const selected = key || root.keyAt(0);
        const entry = root.model.entry(selected);
        if (!entry || !entry.included)
            return;
        root.selectedKey = selected;
        root.pendingEntry = entry;
        root.pendingAvailability = entry.availability;
        root.pendingTargetKind = entry.targetKind;
        root.pendingKey = selected;
        root.mode = SettingsSearchSession.Revealing;
        root.routeRequested(entry, root.generation);
    }
    function waitForTarget(requestGeneration: int) {
        if (requestGeneration !== root.generation || !root.pendingKey || !root.validatePending())
            return;
        root.mode = SettingsSearchSession.ChoosingTarget;
    }
    function resume(requestGeneration: int) {
        if (requestGeneration !== root.generation || !root.pendingKey || !root.validatePending())
            return;
        const entry = root.model.entry(root.pendingKey);
        if (entry.availability === App.SettingsSearchEntry.NeedsTarget) {
            root.mode = SettingsSearchSession.ChoosingTarget;
            return;
        }
        root.pendingAvailability = entry.availability;
        root.resumedGeneration = requestGeneration;
        root.mode = SettingsSearchSession.Revealing;
        root.retryReveal();
    }
    function retryReveal() {
        if (root.resumedGeneration !== root.generation || !root.pendingKey
            || root.mode !== SettingsSearchSession.Revealing || !root.validatePending())
            return;
        const requestGeneration = root.generation;
        const requestKey = root.pendingKey;
        const requestEntry = root.pendingEntry;
        const anchor = root.anchors[requestKey];
        if (!anchor || anchor.entry !== requestEntry)
            return;
        const revealed = anchor.reveal();
        if (root.generation !== requestGeneration) {
            if (root.resumedGeneration === root.generation && root.pendingKey
                && root.mode === SettingsSearchSession.Revealing && root.validatePending())
                root.retryReveal();
            return;
        }
        if (!revealed || !root.isCurrentReveal(requestGeneration, requestKey, requestEntry, anchor))
            return;
        root.pendingKey = "";
        root.pendingEntry = null;
        root.mode = SettingsSearchSession.Page;
    }
    function isCurrentReveal(requestGeneration: int, requestKey: string,
                             requestEntry: App.SettingsSearchEntry, anchor: SettingsSearchAnchor): bool {
        return anchor && anchor.session === root && anchor.entry === requestEntry
            && root.active && requestGeneration === root.generation && root.pendingKey === requestKey
            && root.pendingEntry === requestEntry && root.anchors[requestKey] === anchor
            && root.mode === SettingsSearchSession.Revealing && root.validatePending();
    }
    function validatePending(): bool {
        if (!root.pendingKey)
            return false;
        const entry = root.model.entry(root.pendingKey);
        if (!entry || !entry.included || entry !== root.pendingEntry
            || entry.targetKind !== root.pendingTargetKind) {
            root.cancelPending();
            return false;
        }
        if (root.mode !== SettingsSearchSession.ChoosingTarget && entry.availability !== root.pendingAvailability) {
            const wasEditableTarget = root.pendingAvailability === App.SettingsSearchEntry.Available
                || root.pendingAvailability === App.SettingsSearchEntry.Disabled;
            const isEditableTarget = entry.availability === App.SettingsSearchEntry.Available
                || entry.availability === App.SettingsSearchEntry.Disabled;
            if (!wasEditableTarget || !isEditableTarget) {
                root.cancelPending();
                return false;
            }
            root.pendingAvailability = entry.availability;
        }
        return true;
    }
    function cancelPending() {
        ++root.generation;
        root.resumedGeneration = -1;
        root.pendingKey = "";
        root.pendingEntry = null;
        if (root.mode === SettingsSearchSession.ChoosingTarget || root.mode === SettingsSearchSession.Revealing)
            root.mode = root.hasQuery() ? SettingsSearchSession.Results : SettingsSearchSession.Page;
    }
    function backToResults() {
        root.cancelPending();
        root.mode = root.hasQuery() ? SettingsSearchSession.Results : SettingsSearchSession.Page;
    }
    function clear() {
        // Detach visual result delegates before the query resets their source model.
        root.mode = SettingsSearchSession.Page;
        root.cancelPending();
        root.model.query = "";
        root.selectedKey = "";
    }
    function handleEscape(): bool {
        if (!root.hasQuery())
            return false;
        if (root.mode === SettingsSearchSession.Results)
            root.clear();
        else
            root.backToResults();
        return true;
    }
    function registerAnchor(key: string, anchor: QtObject) {
        root.anchors[key] = anchor;
        if (root.pendingKey === key && root.mode === SettingsSearchSession.Revealing)
            root.retryReveal();
    }
    function unregisterAnchor(key: string, anchor: QtObject) {
        if (root.anchors[key] === anchor)
            delete root.anchors[key];
    }
    Component.onCompleted: {
        root.active = true;
        root.mode = root.hasQuery() ? SettingsSearchSession.Results : SettingsSearchSession.Page;
        root.reconcileSelection();
    }
    Component.onDestruction: {
        root.active = false;
        root.anchors = ({});
    }
}
