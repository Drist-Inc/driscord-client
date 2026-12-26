import QtQuick
import QtQuick.Dialogs
import driscord
import driscord as App

// Asks where to save an attachment. The client saves a file and never opens it.
FileDialog {
    id: root

    required property App.Messages messages

    property real attachmentId: -1

    fileMode: FileDialog.SaveFile
    currentFolder: root.messages.downloadsFolder
    onAccepted: root.save(root.selectedFile)

    function openFor(id: real, name: string) {
        if (Platform.isWeb) {
            root.messages.downloadBrowserAttachment(id, name);
            return;
        }
        root.attachmentId = id;
        // The name is its sender's: it suggests a file name, never a folder.
        root.selectedFile = root.currentFolder + "/" + encodeURIComponent(name.replace(/[\/\\]/g, "_"));
        root.open();
    }

    function save(target: url) {
        root.messages.saveAs(root.attachmentId, target);
    }
}
