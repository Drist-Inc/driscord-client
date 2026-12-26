pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import QtQuick.Window
import driscord as App

Item {
    id: root

    required property App.CefActivityBrowser browser
    property string pendingRequestId: ""
    property var fileNameFilters: []

    objectName: "cefActivityFileDialog"

    function requestFileDialog(requestId, dialogTitle, nameFilters) {
        if (!root.browser || requestId.length === 0)
            return;
        if (root.pendingRequestId.length !== 0) {
            root.browser.rejectFileDialog(requestId);
            return;
        }
        if (!nameFilters || nameFilters.length === 0) {
            root.browser.rejectFileDialog(requestId);
            return;
        }

        root.pendingRequestId = requestId;
        root.fileNameFilters = nameFilters;
        picker.title = dialogTitle.length > 0 ? dialogTitle : qsTr("Select a text file");
        picker.open();
    }

    function rejectPendingRequest() {
        const requestId = root.pendingRequestId;
        root.pendingRequestId = "";
        root.fileNameFilters = [];
        if (picker.visible)
            picker.close();
        if (requestId.length !== 0 && root.browser)
            root.browser.rejectFileDialog(requestId);
    }

    function discardPendingRequest() {
        root.pendingRequestId = "";
        root.fileNameFilters = [];
        if (picker.visible)
            picker.close();
    }

    Connections {
        target: root.browser

        function onFileDialogRequested(requestId, title, _defaultFileName, nameFilters) {
            root.requestFileDialog(requestId, title, nameFilters);
        }

        function onFileDialogFinished(requestId) {
            if (requestId !== root.pendingRequestId)
                return;
            root.discardPendingRequest();
        }

    }

    onBrowserChanged: {
        if (!root.browser)
            root.discardPendingRequest();
    }

    FileDialog {
        id: picker
        objectName: "cefActivityFilePicker"
        parentWindow: root.browser ? root.browser.Window.window : null
        fileMode: FileDialog.OpenFile
        nameFilters: root.fileNameFilters

        onAccepted: {
            const selectedFile = picker.selectedFile;
            const requestId = root.pendingRequestId;
            root.pendingRequestId = "";
            root.fileNameFilters = [];
            if (requestId.length === 0 || !root.browser)
                return;
            if (selectedFile.toString().startsWith("file:"))
                root.browser.acceptFileDialog(requestId, selectedFile);
            else
                root.browser.rejectFileDialog(requestId);
        }

        onRejected: {
            const requestId = root.pendingRequestId;
            root.pendingRequestId = "";
            root.fileNameFilters = [];
            if (requestId.length !== 0 && root.browser)
                root.browser.rejectFileDialog(requestId);
        }
    }

    Component.onDestruction: root.rejectPendingRequest()
}
