pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    required property App.UpdateManager updateManager
    property bool showTitle: true
    property string statusObjectName: ""
    property var linkOpener: link => Qt.openUrlExternally(link)
    readonly property alias trackPicker: trackBox
    readonly property alias versionPicker: releaseBox
    readonly property alias versionGroup: releaseBoxGroup
    readonly property alias actionButton: updateActionControl

    spacing: Theme.space12
    Layout.fillWidth: true

    readonly property int updateState: root.updateManager.state
    readonly property bool canInstall: updateState === App.UpdateState.ReadyToApply && root.updateManager.canApply
    readonly property bool includesBeta: root.updateManager.track === "beta"
    readonly property var releaseNotes: root.updateManager.releaseNotes
        .filter(release => root.includesBeta || release.channel !== "beta")
    property string selectedReleaseKey: ""
    readonly property var releaseItems: [{ label: qsTranslate("UpdateSettingsPage", "By update channel"), key: "" }].concat(
        root.updateManager.releases
            .filter(release => root.includesBeta || release.channel !== "beta")
            .map(release => ({
                label: release.version + (release.channel === "beta" ? qsTranslate("UpdateSettingsPage", " (beta)") : "") + (release.installed ? qsTranslate("UpdateSettingsPage", " - installed") : ""),
                key: release.version + "@" + release.channel,
                version: release.version,
                channel: release.channel,
                installed: release.installed
            })))
    readonly property var selectedRelease: selectedReleaseKey ? releaseItems.find(release => release.key === selectedReleaseKey) : null
    readonly property bool downloadedForManualInstall: updateState === App.UpdateState.ReadyToApply && !root.updateManager.canApply && (!selectedRelease || selectedRelease.version === root.updateManager.latestVersion)
    readonly property int downloadPercent: Math.round(root.updateManager.downloadProgress * 100)

    onReleaseItemsChanged: {
        if (selectedReleaseKey && !releaseItems.some(release => release.key === selectedReleaseKey))
            selectedReleaseKey = "";
    }

    function sanitizeMarkdownNotes(notes: string): string {
        if (!notes)
            return "";
        // Neutralize CommonMark image openers (including even-backslash escapes
        // like \\![ and nested ![![) so MarkdownText never issues remote image
        // fetches, and escape raw HTML resource/script tags.
        let safe = notes;
        let previous = "";
        while (safe !== previous) {
            previous = safe;
            safe = safe.replace(/(^|[^\\])((?:\\\\)*)!\[/g, "$1$2\\![");
        }
        return safe.replace(/<(img|iframe|object|embed|link|style|svg|body|script)(?=[\s/])/gi, "&lt;$1");
    }

    function isAllowedNoteLink(link: string): bool {
        return /^https?:\/\/[^\/\s]+/i.test(link);
    }

    RowLayout {
        Layout.fillWidth: true
        Text {
            visible: root.showTitle
            text: qsTranslate("UpdateSettingsPage", "Updates")
            color: Theme.textStrong
            font {
                pixelSize: Theme.fontMd
                bold: true
            }
        }
        Item {
            visible: root.showTitle
            Layout.fillWidth: true
        }
        Text {
            text: qsTranslate("UpdateSettingsPage", "Version %1").arg(root.updateManager.currentVersion)
            textFormat: Text.PlainText
            Layout.minimumWidth: 0
            elide: Text.ElideRight
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
    }

    GridLayout {
        id: updateGrid
        visible: root.updateState !== App.UpdateState.Disabled
        columns: width < Theme.dp(360) ? 1 : 2
        columnSpacing: Theme.space12
        rowSpacing: Theme.space8
        Layout.fillWidth: true
        Layout.topMargin: Theme.space4

        SettingCaption {
            text: qsTranslate("UpdateSettingsPage", "Channel")
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: updateGrid.columns === 1 ? 0 : Math.max(0, (trackBox.height - implicitHeight) / 2)
        }
        GridLayout {
            id: trackActions
            columns: width >= minimumTrackWidth + automaticUpdates.implicitWidth + columnSpacing ? 2 : 1
            columnSpacing: Theme.space12
            rowSpacing: Theme.space8
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            readonly property real minimumTrackWidth: Math.max(Theme.dp(150),
                Math.ceil(trackMetrics.advanceWidth(trackBox.displayText)) + trackBox.leftPadding + trackBox.rightPadding)

            FontMetrics {
                id: trackMetrics
                font: trackBox.font
            }

            DiscordComboBox {
                id: trackBox
                objectName: "updateTrackBox"
                model: [
                    {
                        text: qsTranslate("UpdateSettingsPage", "Stable"),
                        value: "stable"
                    },
                    {
                        text: qsTranslate("UpdateSettingsPage", "Beta - the newest of beta and stable"),
                        value: "beta"
                    }
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: root.includesBeta ? 1 : 0
                enabled: !root.updateManager.busy
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                onActivated: root.updateManager.track = currentValue
            }

            DiscordCheckBox {
                id: automaticUpdates
                objectName: "automaticUpdatesCheckBox"
                text: qsTr("Automatic updates")
                font.pixelSize: Theme.fontBody
                palette.windowText: Theme.textNormal
                checked: root.updateManager.automaticUpdates
                enabled: root.updateState !== App.UpdateState.Applying
                Layout.alignment: Qt.AlignLeft | Qt.AlignVCenter
                onToggled: root.updateManager.automaticUpdates = checked
            }
        }

        SettingCaption {
            text: qsTranslate("UpdateSettingsPage", "Version")
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: updateGrid.columns === 1 ? 0 : Math.max(0, (releaseBox.height - implicitHeight) / 2)
        }
        ColumnLayout {
            id: releaseBoxGroup
            spacing: Theme.space4
            Layout.fillWidth: true

            GridLayout {
                id: versionActions
                columns: width >= actionWidth + minimumComboWidth + columnSpacing ? 2 : 1
                columnSpacing: Theme.space12
                rowSpacing: Theme.space8
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                readonly property int minimumComboWidth: 150
                readonly property real actionWidth: Math.ceil(actionMetrics.advanceWidth(qsTranslate("UpdateSettingsPage", "Restart and install"))) + updateActionControl.leftPadding + updateActionControl.rightPadding + Theme.space8

                FontMetrics {
                    id: actionMetrics
                    font: updateActionControl.font
                }

                DiscordComboBox {
                    id: releaseBox
                    objectName: "releaseBox"
                    model: root.releaseItems
                    textRole: "label"
                    valueRole: "key"
                    currentValue: root.selectedReleaseKey
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    onActivated: index => root.selectedReleaseKey = root.releaseItems[index].key
                }

                DiscordButton {
                    id: updateActionControl
                    objectName: "updateActionButton"
                    variant: "primary"
                    font.pixelSize: Theme.fontBody
                    Layout.fillWidth: versionActions.columns === 1
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: versionActions.actionWidth
                    enabled: !root.updateManager.busy
                             && (root.canInstall || (!root.downloadedForManualInstall && !root.selectedRelease?.installed))
                    text: {
                        switch (root.updateState) {
                        case App.UpdateState.Checking:
                            return qsTranslate("UpdateSettingsPage", "Checking…");
                        case App.UpdateState.Downloading:
                            return qsTranslate("UpdateSettingsPage", "Downloading… %1%").arg(root.downloadPercent);
                        case App.UpdateState.Verifying:
                            return qsTranslate("UpdateSettingsPage", "Verifying…");
                        case App.UpdateState.Extracting:
                            return qsTranslate("UpdateSettingsPage", "Unpacking…");
                        case App.UpdateState.Applying:
                            return qsTranslate("UpdateSettingsPage", "Installing…");
                        case App.UpdateState.ReadyToApply:
                            if (root.canInstall)
                                return Platform.isAndroid ? qsTranslate("UpdateSettingsPage", "Install update") : qsTranslate("UpdateSettingsPage", "Restart and install");
                            if (root.downloadedForManualInstall)
                                return qsTranslate("UpdateSettingsPage", "Downloaded");
                            break;
                        }
                        if (root.selectedRelease?.installed)
                            return qsTranslate("UpdateSettingsPage", "Installed");
                        if (root.selectedRelease)
                            return qsTranslate("UpdateSettingsPage", "Download %1").arg(root.selectedRelease.version);
                        if (root.updateState === App.UpdateState.UpdateAvailable)
                            return qsTranslate("UpdateSettingsPage", "Download %1").arg(root.updateManager.latestVersion);
                        return qsTranslate("UpdateSettingsPage", "Check for updates");
                    }
                    Loader {
                        active: updateActionControl.hovered
                            && actionMetrics.advanceWidth(updateActionControl.text) > updateActionControl.availableWidth
                        sourceComponent: PlainToolTip {
                            parent: updateActionControl
                            visible: true
                            text: updateActionControl.text
                        }
                    }
                    onClicked: {
                        if (root.canInstall)
                            root.updateManager.applyAndRestart();
                        else if (root.selectedRelease)
                            root.updateManager.installVersion(root.selectedRelease.version, root.selectedRelease.channel);
                        else if (root.updateState === App.UpdateState.UpdateAvailable)
                            root.updateManager.downloadUpdate();
                        else {
                            root.updateManager.checkForUpdates();
                            root.updateManager.loadReleases();
                        }
                    }
                }
            }

            Rectangle {
                id: updateProgressTrack
                objectName: "updateDownloadProgress"
                implicitHeight: Theme.space4
                radius: height / 2
                color: Theme.bgTertiary
                opacity: root.updateState === App.UpdateState.Downloading ? 1 : 0
                Layout.fillWidth: true
                Rectangle {
                    objectName: "updateDownloadFill"
                    width: updateProgressTrack.width * root.updateManager.downloadProgress
                    height: updateProgressTrack.height
                    radius: height / 2
                    color: Theme.withContrast(Theme.brand, updateProgressTrack.color)
                }
            }

            Text {
                id: updateStatus
                objectName: root.statusObjectName
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
                Accessible.role: root.updateState === App.UpdateState.Error
                    ? Accessible.AlertMessage : Accessible.StaticText
                Layout.minimumHeight: statusMetrics.height
                FontMetrics {
                    id: statusMetrics
                    font: updateStatus.font
                }
                color: {
                    switch (root.updateState) {
                    case App.UpdateState.Error:
                        return Theme.red;
                    case App.UpdateState.UpToDate:
                    case App.UpdateState.UpdateAvailable:
                    case App.UpdateState.ReadyToApply:
                        return Theme.green;
                    default:
                        return Theme.textMuted;
                    }
                }
                text: {
                    switch (root.updateState) {
                    case App.UpdateState.UpToDate:
                        return root.selectedRelease ? "" : qsTranslate("UpdateSettingsPage", "You are up to date.");
                    case App.UpdateState.UpdateAvailable:
                        return root.selectedRelease ? "" : qsTranslate("UpdateSettingsPage", "Version %1 is available.").arg(root.updateManager.latestVersion);
                    case App.UpdateState.Downloading:
                        return qsTranslate("UpdateSettingsPage", "Downloading version %1…").arg(root.updateManager.latestVersion);
                    case App.UpdateState.ReadyToApply:
                        return root.updateManager.applyHint || qsTranslate("UpdateSettingsPage", "Version %1 is ready to install.").arg(root.updateManager.latestVersion);
                    case App.UpdateState.Error:
                        return root.updateManager.errorText;
                    default:
                        return root.updateManager.busy ? qsTranslate("UpdateSettingsPage", "An update is in progress.") : "";
                    }
                }
            }
        }
    }

    Text {
        visible: root.updateState === App.UpdateState.Disabled
        text: qsTranslate("UpdateSettingsPage", "Updates are disabled in this build.")
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
    }

    Rectangle {
        objectName: "updateNotesBox"
        implicitHeight: releaseNotesContent.implicitHeight + 2 * Theme.space12
        visible: root.releaseNotes.length > 0
        color: Theme.bgTertiary
        radius: Theme.radiusControl
        border {
            color: Theme.popupBorder
            width: Theme.popupOutlineWidth
        }
        Layout.fillWidth: true

        ColumnLayout {
            id: releaseNotesContent
            spacing: Theme.space16
            anchors {
                left: parent.left
                right: parent.right
                top: parent.top
                margins: Theme.space12
            }

            Repeater {
                objectName: "releaseNotesList"
                model: root.releaseNotes

                ColumnLayout {
                    id: releaseNotesEntry
                    required property var modelData

                    spacing: Theme.space8
                    Layout.fillWidth: true

                    Text {
                        objectName: "updateNotesHeading"
                        text: qsTranslate("UpdateSettingsPage", "Changes in version %1").arg(releaseNotesEntry.modelData.version) + (releaseNotesEntry.modelData.channel === "beta" ? qsTranslate("UpdateSettingsPage", " (beta)") : "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: Theme.textStrong
                        font {
                            pixelSize: Theme.fontBody
                            bold: true
                        }
                        Layout.fillWidth: true
                    }

                    Text {
                        objectName: "updateNotes"
                        text: root.sanitizeMarkdownNotes(releaseNotesEntry.modelData.notes)
                        textFormat: Text.MarkdownText
                        wrapMode: Text.Wrap
                        color: Theme.textMuted
                        linkColor: Theme.link
                        font.pixelSize: Theme.fontBody
                        Layout.fillWidth: true
                        onLinkActivated: link => {
                            if (root.isAllowedNoteLink(link))
                                root.linkOpener(link);
                        }
                    }
                }
            }
        }
    }
}
