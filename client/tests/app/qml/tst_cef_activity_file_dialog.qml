import QtQuick
import QtQuick.Dialogs
import QtTest
import driscord as App

UiTestCase {
    id: testCase
    name: "CefActivityFileDialog"
    property App.CefActivityBrowser browser: null
    property Item fileDialogHost: null
    property string lastRejectedRequestId: ""

    Connections {
        target: testCase.browser

        function onRejectRequested(requestId) {
            testCase.lastRejectedRequestId = requestId;
        }
    }

    SignalSpy {
        id: acceptedSpy
        target: testCase.fileDialogHost ? testCase.picker() : null
        signalName: "accepted"
    }

    SignalSpy {
        id: rejectedSpy
        target: testCase.fileDialogHost ? testCase.picker() : null
        signalName: "rejected"
    }

    Component {
        id: browserComponent
        App.CefActivityBrowser {}
    }

    Component {
        id: fileDialogComponent
        App.CefActivityFileDialog {}
    }

    function init() {
        browser = browserComponent.createObject(testCase);
        verify(browser !== null);
        fileDialogHost = fileDialogComponent.createObject(testCase, {browser: browser});
        verify(fileDialogHost !== null);
        picker().options = FileDialog.DontUseNativeDialog;
        lastRejectedRequestId = "";
        acceptedSpy.clear();
        rejectedSpy.clear();
    }

    function cleanup() {
        if (fileDialogHost)
            fileDialogHost.destroy();
        fileDialogHost = null;
        if (browser)
            browser.destroy();
        browser = null;
    }

    function picker() {
        return child(fileDialogHost, "cefActivityFilePicker");
    }

    function test_opensSingleTextFilePickerAndCorrelatesSelection() {
        const selected = browser.textFileFixture();
        verify(selected.toString().startsWith("file:"));
        picker().selectedFile = selected;

        browser.requestFileDialog("request-1",
                                  "Choose a file",
                                  "../../playlist.txt",
                                  ["Text files (*.txt *.text)"]);

        const filePicker = picker();
        verify(filePicker !== null);
        compare(filePicker.fileMode, FileDialog.OpenFile);
        compare(filePicker.nameFilters.length, 1);
        compare(filePicker.nameFilters[0], "Text files (*.txt *.text)");
        compare(fileDialogHost.pendingRequestId, "request-1");

        compare(filePicker.selectedFile.toString(), selected.toString());
        filePicker.accept();

        tryVerify(() => browser.acceptedRequestIds.length === 1,
                  1000,
                  "accepted=" + acceptedSpy.count + ", rejected=" + rejectedSpy.count +
                          ", selectedFile=" + filePicker.selectedFile +
                          ", pending=" + fileDialogHost.pendingRequestId +
                          ", pickerVisible=" + filePicker.visible);
        compare(browser.acceptedRequestIds, ["request-1"]);
        compare(browser.acceptedFile.toString(), selected.toString());
        compare(fileDialogHost.pendingRequestId, "");
    }

    function test_nativeCancellationAndCefCancellationClearPendingRequest() {
        browser.requestFileDialog("request-cancel", "Choose a file", "playlist.txt", ["Text files (*.txt)"]);
        picker().reject();

        tryVerify(() => browser.rejectedRequestIds.length === 1);
        compare(browser.rejectedRequestIds, ["request-cancel"]);
        compare(fileDialogHost.pendingRequestId, "");

        browser.requestFileDialog("request-finished", "Choose a file", "playlist.txt", ["Text files (*.txt)"]);
        browser.finishFileDialog("request-finished");

        compare(browser.rejectedRequestIds, ["request-cancel"]);
        compare(fileDialogHost.pendingRequestId, "");
        compare(picker().visible, false);
    }

    function test_componentTeardownRejectsPendingRequest() {
        browser.requestFileDialog("request-teardown", "Choose a file", "playlist.txt", ["Text files (*.txt)"]);
        fileDialogHost.destroy();
        fileDialogHost = null;

        tryVerify(() => browser.rejectedRequestIds.length === 1);
        compare(browser.rejectedRequestIds, ["request-teardown"]);
    }

    function test_browserDestructionClosesPickerWithoutReplying() {
        browser.requestFileDialog("request-browser-destroyed",
                                  "Choose a file",
                                  "playlist.txt",
                                  ["Text files (*.txt)"]);
        verify(picker().visible);

        browser.destroy();

        tryVerify(() => fileDialogHost.browser === null);
        compare(fileDialogHost.pendingRequestId, "");
        compare(picker().visible, false);
        compare(lastRejectedRequestId, "");
        browser = null;
    }

    function test_missingMimeFilterDoesNotOpenUnrestrictedPicker() {
        browser.requestFileDialog("request-no-filter", "Choose a file", "playlist.txt", []);

        compare(browser.rejectedRequestIds, ["request-no-filter"]);
        compare(fileDialogHost.pendingRequestId, "");
        compare(picker().visible, false);
    }
}
