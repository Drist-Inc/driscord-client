pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root
    required property App.Application application

    readonly property App.CallProxyCheck probe: application?.callProxyCheck ?? null
    readonly property string mode: editing ? (modeBox.currentValue ?? "")
        : selected.type === "invalid" ? "" : (selected.type ?? "default")
    readonly property bool manual: mode === "socks5" || mode === "http"
    readonly property bool profileMode: manual || mode === "link"
    readonly property bool checking: probe?.status === "checking"
    readonly property var activeProfile: application?.callProxySettings ?? ({})
    readonly property var profiles: application?.savedProxies ?? []
    readonly property bool browsing: !editing && profiles.length > 0
    readonly property bool canReuse: !!selected.id && selected.type === mode && !selected.needsCredentials
    readonly property string engineError: qsTr("Cannot start sing-box. Check that it is installed and available to Driscord.")
    readonly property string checkHint: qsTr("Tests the TCP tunnel to the server. UDP is not tested.")

    readonly property int fastLimitMs: 100
    readonly property int mediumLimitMs: 250

    property var selected: ({})
    property string preferredId: ""
    property bool editing: false
    property string errorMessage: ""
    property string checkingId: ""
    property var results: ({})

    objectName: "callProxyDialog"
    title: qsTr("Proxy settings")
    preferredWidth: Theme.dp(520)
    constrainHeightToOverlay: true
    acceptText: editing ? qsTr("Save") : qsTr("Apply")
    rejectText: qsTr("Cancel")
    acceptObjectName: "callProxySave"
    acceptKeepsOpen: true
    acceptEnabled: !!application && mode.length > 0 && !checking

    function resetCheck() {
        errorMessage = "";
        checkingId = "";
        probe?.reset();
    }

    function addProfile() {
        showProfile({ type: Platform.isAndroid ? "socks5" : "link" }, true);
    }

    function chooseCustom() {
        if (profileMode)
            return;
        if (!profiles.length) {
            addProfile();
            return;
        }
        const profile = profiles.find(item => item.id === preferredId) ?? profiles[0];
        showProfile(profile, !!profile.needsCredentials);
    }

    function showProfile(profile: var, edit: bool) {
        resetCheck();
        proxyLink.clear();
        proxyUser.clear();
        proxyPassword.clear();
        selected = Object.assign({}, profile);
        if (selected.id)
            preferredId = selected.id;
        editing = edit;
        modeBox.currentIndex = modeBox.indexOfValue(selected.type ?? "default");
        scopeBox.currentIndex = selected.allTraffic ? 1 : 0;
        proxyName.text = selected.name ?? "";
        proxyHost.text = selected.host ?? "";
        proxyPort.text = selected.port ?? "";
        authSwitch.checked = selected.authenticate ?? false;
        if (selected.type === "invalid")
            errorMessage = qsTr("The saved proxy is invalid. Choose a connection method to reconnect.");
        else if (selected.needsCredentials)
            errorMessage = selected.type === "link" ? qsTr("Paste your proxy link again to reconnect.")
                : qsTr("Enter your proxy credentials to reconnect.");
        const view = scroll.contentItem as Flickable;
        if (view)
            view.contentY = 0;
    }

    function submit(save: bool) {
        if (!application)
            return;
        const settings = { type: mode, allTraffic: scopeBox.currentIndex === 1,
                           id: profileMode ? (selected.id ?? "") : "", name: proxyName.text.trim(),
                           host: proxyHost.text, port: proxyPort.text, authenticate: manual && authSwitch.checked };
        if (mode === "link")
            settings.link = proxyLink.text;
        errorMessage = save
            ? application.saveCallProxy(settings, proxyUser.text, proxyPassword.text)
            : application.checkCallProxy(settings, proxyUser.text, proxyPassword.text);
        if (errorMessage === "engine")
            errorMessage = engineError;
        if (save && errorMessage.length === 0)
            accept();
    }

    function rememberResult(id: string, status: string, elapsed: int) {
        const updated = Object.assign({}, results);
        updated[id] = { status: status, elapsed: elapsed };
        results = updated;
    }

    function checkProfile(profile: var) {
        resetCheck();
        checkingId = profile.id;
        errorMessage = application.checkCallProxy(profile, "", "");
        if (errorMessage) {
            rememberResult(profile.id, "failed", -1);
            if (errorMessage === "engine")
                errorMessage = engineError;
            checkingId = "";
        }
    }

    function resultText(status: string): string {
        if (status === "idle")
            return checkHint;
        if (status === "checking")
            return qsTr("Checking…");
        let result = qsTr("Connection failed");
        if (status === "engine")
            result = engineError;
        else if (status === "ok")
            result = qsTr("Connected");
        else if (status === "timeout")
            result = qsTr("Timed out");
        else if (status === "unavailable")
            result = qsTr("Check unavailable for this proxy or server");
        return result;
    }

    function profileLabel(profile: var): string {
        if (profile.name)
            return profile.name;
        if (profile.type === "link")
            return qsTr("Proxy link");
        return qsTr("%1:%2").arg(profile.host).arg(profile.port);
    }

    Connections {
        target: root.probe
        function onChanged() {
            if (!root.checkingId || !root.probe || root.checking || root.probe.status === "idle")
                return;
            root.rememberResult(root.checkingId, root.probe.status, root.probe.elapsedMs);
            root.checkingId = "";
        }
    }

    onAcceptAction: submit(true)
    onAboutToShow: {
        preferredId = activeProfile.id ?? "";
        showProfile(activeProfile, !!activeProfile.needsCredentials);
    }
    onClosed: {
        resetCheck();
        results = {};
        proxyLink.clear();
        proxyUser.clear();
        proxyPassword.clear();
    }

    component Note: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        font.pixelSize: Theme.fontBody
        color: Theme.textMuted
        wrapMode: Text.Wrap
    }

    component CheckResult: RowLayout {
        id: result
        required property string status
        required property int elapsed
        required property color surface
        required property string statusName
        required property string latencyName
        readonly property bool measured: status === "ok" && elapsed >= 0
        Layout.fillWidth: true
        spacing: Theme.space8

        Note {
            objectName: result.statusName
            Layout.fillWidth: !result.measured
            Layout.minimumWidth: 0
            color: Theme.withContrast(result.status === "ok" ? Theme.green
                : result.status === "idle" || result.status === "checking" ? Theme.textMuted : Theme.dangerText,
                result.surface)
            text: root.resultText(result.status)
        }
        Text {
            objectName: result.latencyName
            visible: result.measured
            textFormat: Text.PlainText
            font.pixelSize: Theme.fontBody
            font.bold: true
            color: Theme.withContrast(result.elapsed <= root.fastLimitMs ? Theme.green
                : result.elapsed <= root.mediumLimitMs ? Theme.yellow : Theme.dangerText, result.surface)
            text: visible ? qsTr("%1 ms").arg(result.elapsed) : ""
        }
        Item {
            visible: result.measured
            Layout.fillWidth: true
        }
    }

    component RowAction: IconButton {
        id: rowAction
        required property string label
        Accessible.name: label
        implicitWidth: Platform.isMobile ? Theme.touchTarget : Theme.controlHeight
        implicitHeight: implicitWidth
        Loader {
            active: rowAction.hovered
            sourceComponent: PlainToolTip {
                parent: rowAction
                visible: true
                text: rowAction.label
            }
        }
    }

    ProxyVersionsDialog {
        id: versionsDialog
        manager: root.application?.proxyVersions ?? null
    }

    DiscordDialog {
        id: removeDialog
        property string profileId: ""
        objectName: "removeProxyDialog"
        preferredWidth: Theme.dp(400)
        title: qsTr("Delete proxy?")
        acceptText: qsTr("Delete")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmRemoveProxy"
        contentItem: Note {
            text: removeDialog.profileId === root.activeProfile.id
                ? qsTr("This proxy is active. Deleting it restores the default connection and may connect directly.")
                : qsTr("The profile and its saved credentials will be removed from this device.")
        }
        onAccepted: {
            root.errorMessage = root.application.removeCallProxy(profileId);
            if (!root.errorMessage && (root.selected.id === profileId || root.profiles.length === 0))
                root.showProfile(root.activeProfile, false);
        }
    }

    contentItem: ScrollView {
        id: scroll
        clip: true
        contentWidth: availableWidth
        contentHeight: form.implicitHeight
        implicitHeight: contentHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: form
            width: scroll.availableWidth
            spacing: Theme.space8

            Note {
                objectName: "proxyStorageError"
                visible: text.length > 0
                color: Theme.dangerText
                text: root.application?.proxyStorageError ?? ""
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.space2
                ProxyRadio {
                    enabled: !root.checking
                    objectName: "callProxyDefault"
                    text: qsTr("Default")
                    checked: root.mode === "default"
                    onClicked: root.showProfile({ type: "default" }, false)
                }
                ProxyRadio {
                    enabled: !root.checking
                    objectName: "callProxySystem"
                    text: qsTr("System proxy")
                    checked: root.mode === "system"
                    onClicked: {
                        if (root.mode !== "system")
                            root.showProfile({ type: "system", allTraffic: root.activeProfile.allTraffic }, false);
                    }
                }
                ProxyRadio {
                    enabled: !root.checking
                    objectName: "callProxyCustom"
                    text: qsTr("Custom proxy")
                    checked: root.profileMode
                    onClicked: root.chooseCustom()
                }
            }

            GridLayout {
                id: proxyOptions
                visible: root.mode === "system" || root.profileMode || root.profiles.length > 0
                Layout.fillWidth: true
                columns: width < Theme.dp(420) ? 1 : 2
                columnSpacing: Theme.space16
                rowSpacing: Theme.space8
                DiscordComboBox {
                    id: scopeBox
                    objectName: "callProxyScope"
                    visible: root.mode === "system" || root.profileMode
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Use proxy for")
                    model: [qsTr("Calls only"), qsTr("All of Driscord")]
                    onActivated: root.resetCheck()
                }
                RowLayout {
                    Layout.fillWidth: !scopeBox.visible || proxyOptions.columns === 1
                    spacing: Theme.space8
                    Note {
                        id: timeoutLabel
                        color: Theme.textNormal
                        text: qsTr("Check timeout")
                    }
                    DiscordComboBox {
                        objectName: "callProxyTimeout"
                        Accessible.name: timeoutLabel.text
                        Layout.preferredWidth: Theme.dp(92)
                        enabled: !!root.probe && !root.checking
                        model: Array.from({ length: 60 }, (_, index) => qsTr("%1 s").arg(index + 1))
                        currentIndex: (root.probe?.timeoutSeconds ?? 8) - 1
                        onActivated: index => {
                            if (root.probe)
                                root.probe.timeoutSeconds = index + 1;
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space8
                Note {
                    font.pixelSize: Theme.fontMd
                    font.bold: true
                    color: Theme.textStrong
                    text: root.editing ? (root.selected.id ? qsTr("Edit proxy") : qsTr("New proxy"))
                        : root.profiles.length ? qsTr("Saved proxies") : qsTr("No saved proxies yet")
                }
                DiscordButton {
                    objectName: "proxyVersionsButton"
                    visible: !Platform.isAndroid && !Platform.isWeb
                    enabled: !!versionsDialog.manager && !root.checking
                    compact: true
                    Accessible.name: versionsDialog.title
                    text: versionsDialog.manager?.current
                        ? qsTr("sing-box %1").arg(versionsDialog.manager.current) : versionsDialog.title
                    onClicked: versionsDialog.open()
                }
                DiscordButton {
                    objectName: "callProxyAdd"
                    visible: !root.editing
                    text: qsTr("Add")
                    compact: !Platform.isMobile
                    enabled: !root.checking
                    onClicked: root.addProfile()
                }
                DiscordButton {
                    objectName: "callProxyBack"
                    visible: root.editing && root.profiles.length > 0
                    text: qsTr("Back to list")
                    compact: !Platform.isMobile
                    onClicked: root.showProfile(root.activeProfile, false)
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: root.browsing
                spacing: Theme.space8
                Repeater {
                    model: root.browsing ? root.profiles : []
                    delegate: Rectangle {
                        id: row
                        required property var modelData
                        readonly property string profileId: modelData.id
                        readonly property bool chosen: root.selected.id === profileId
                        readonly property bool current: root.activeProfile.id === profileId
                        readonly property var result: root.results[profileId]
                        readonly property bool pending: root.checkingId === profileId
                        readonly property string protocol: modelData.type === "link" ? (modelData.protocol || qsTr("Proxy link"))
                            : modelData.type === "http" ? "HTTP CONNECT" : "SOCKS5"
                        Layout.fillWidth: true
                        implicitHeight: rowContent.implicitHeight + Theme.space16
                        color: chosen ? Theme.bgSelected : choice.hovered ? Theme.bgHover : Theme.bgTertiary
                        radius: Theme.cornerRadius(Theme.radiusControl)
                        border.width: chosen || choice.visualFocus ? 1 : 0
                        border.color: choice.visualFocus ? Theme.focusRing : Theme.brand

                        RowLayout {
                            id: rowContent
                            anchors {
                                fill: parent
                                margins: Theme.space8
                            }
                            spacing: Theme.space4
                            ProxyRadio {
                                enabled: !root.checking
                                id: choice
                                objectName: "proxySelect-" + row.profileId
                                text: root.profileLabel(row.modelData)
                                checked: row.chosen
                                implicitHeight: contentItem.implicitHeight
                                contentItem: ColumnLayout {
                                    spacing: Theme.space4
                                    Text {
                                        Layout.fillWidth: true
                                        textFormat: Text.PlainText
                                        text: root.profileLabel(row.modelData)
                                        font.pixelSize: Theme.fontMd
                                        font.bold: true
                                        elide: Text.ElideRight
                                        color: Theme.textStrong
                                    }
                                    Note {
                                        font.pixelSize: Theme.fontSm
                                        color: row.current ? Theme.link : Theme.textMuted
                                        text: row.current ? qsTr("Active (%1)").arg(row.protocol) : row.protocol
                                    }
                                    CheckResult {
                                        visible: row.pending || !!row.result
                                        statusName: "proxyResult-" + row.profileId
                                        latencyName: "proxyLatency-" + row.profileId
                                        surface: row.color
                                        status: row.pending ? "checking" : row.result?.status ?? "idle"
                                        elapsed: row.result?.elapsed ?? -1
                                    }
                                }
                                onClicked: root.showProfile(row.modelData, !!row.modelData.needsCredentials)
                            }
                            RowAction {
                                objectName: "proxyCheck-" + row.profileId
                                label: qsTr("Check")
                                enabled: !root.checking
                                icon.source: "qrc:/icons/signal.svg"
                                onClicked: root.checkProfile(row.modelData)
                            }
                            RowAction {
                                objectName: "proxyEdit-" + row.profileId
                                label: qsTr("Edit")
                                enabled: !root.checking
                                icon.source: "qrc:/icons/pencil.svg"
                                onClicked: root.showProfile(row.modelData, true)
                            }
                            RowAction {
                                objectName: "proxyDelete-" + row.profileId
                                label: qsTr("Delete")
                                enabled: !root.checking
                                icon.source: "qrc:/icons/trash.svg"
                                iconColor: Theme.dangerText
                                onClicked: {
                                    removeDialog.profileId = row.profileId;
                                    removeDialog.open();
                                }
                            }
                        }
                    }
                }
                Note {
                    visible: root.mode !== "system"
                    text: root.checkHint
                }
            }
            DiscordTextField {
                id: proxyName
                objectName: "callProxyName"
                visible: !root.browsing && root.profileMode
                placeholderText: qsTr("Profile name (optional)")
                Accessible.name: placeholderText
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                maximumLength: 80
            }
            DiscordComboBox {
                id: modeBox
                visible: root.editing
                objectName: "callProxyType"
                Layout.fillWidth: true
                Accessible.name: qsTr("Connection method")
                textRole: "text"
                valueRole: "value"
                model: [
                    { value: "link", text: qsTr("Proxy link (VLESS or Hysteria 2)") },
                    { value: "socks5", text: "SOCKS5" },
                    { value: "http", text: "HTTP CONNECT" }
                ].filter(item => item.value !== "link" || (!Platform.isAndroid && !Platform.isWeb))
                onActivated: root.resetCheck()
            }
            DiscordTextField {
                id: proxyLink
                objectName: "callProxyLink"
                visible: !root.browsing && root.mode === "link"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                placeholderText: root.canReuse ? qsTr("Leave blank to reuse the current link")
                    : qsTr("Paste a vless://, hysteria2:// or hy2:// link")
                Accessible.name: placeholderText
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                onTextEdited: root.resetCheck()
            }
            Note {
                text: {
                    switch (root.mode) {
                    case "default":
                        return qsTr("Signaling follows the system settings. Audio and video connect directly.")
                    case "system":
                        return qsTr("A compatible system proxy is required. There is no direct fallback.")
                    case "link":
                        return qsTr("VLESS + REALITY and Hysteria 2 are detected automatically. There is no direct fallback.")
                    case "socks5":
                        return qsTr("A SOCKS5 proxy with UDP support is recommended. There is no direct fallback.")
                    case "http":
                        return qsTr("HTTP CONNECT uses TCP only. There is no direct fallback.")
                    default:
                        return ""
                    }
                }
            }

            RowLayout {
                visible: !root.browsing && root.manual
                spacing: Theme.space8
                Layout.fillWidth: true
                DiscordTextField {
                    id: proxyHost
                    objectName: "callProxyHost"
                    placeholderText: qsTr("Host name or IP address")
                    Accessible.name: placeholderText
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    onTextEdited: root.resetCheck()
                }
                DiscordTextField {
                    id: proxyPort
                    objectName: "callProxyPort"
                    placeholderText: qsTr("Port")
                    Accessible.name: placeholderText
                    maximumLength: 5
                    inputMethodHints: Qt.ImhDigitsOnly
                    Layout.preferredWidth: Theme.dp(88)
                    onTextEdited: root.resetCheck()
                }
            }
            SettingRow {
                visible: !root.browsing && root.manual
                title: qsTr("Authentication")
                hint: {
                    if (!authSwitch.checked)
                        return "";
                    if (root.canReuse && root.selected.authenticate && proxyHost.text === root.selected.host
                            && proxyPort.text === root.selected.port)
                        return qsTr("Leave both fields blank to reuse the current credentials.");
                    return qsTr("Enter the username and password for this proxy.");
                }
                DiscordSwitch {
                    id: authSwitch
                    objectName: "callProxyAuth"
                    Accessible.name: qsTr("Authentication")
                    onToggled: {
                        root.resetCheck();
                        if (!checked) {
                            proxyUser.clear();
                            proxyPassword.clear();
                        }
                    }
                }
            }
            DiscordTextField {
                id: proxyUser
                objectName: "callProxyUsername"
                visible: !root.browsing && root.manual && authSwitch.checked
                placeholderText: qsTr("Username")
                Accessible.name: placeholderText
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                Layout.fillWidth: true
                onTextEdited: root.resetCheck()
            }
            DiscordTextField {
                id: proxyPassword
                objectName: "callProxyPassword"
                visible: !root.browsing && root.manual && authSwitch.checked
                placeholderText: qsTr("Password")
                Accessible.name: placeholderText
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                Layout.fillWidth: true
                onTextEdited: root.resetCheck()
            }
            Note {
                objectName: "proxyStorageNotice"
                visible: !root.browsing && (root.mode === "link" || (root.manual && authSwitch.checked))
                text: qsTr("Proxy links and passwords are saved on this device without encryption.")
            }
            Note {
                objectName: "callProxyError"
                visible: text.length > 0
                color: Theme.dangerText
                text: root.errorMessage
            }
            RowLayout {
                visible: scopeBox.visible && (!root.browsing || root.mode === "system")
                Layout.fillWidth: true
                spacing: Theme.space12
                DiscordButton {
                    objectName: "callProxyCheck"
                    text: qsTr("Check")
                    enabled: !!root.probe && !root.checking
                    onClicked: root.submit(false)
                }
                CheckResult {
                    statusName: "callProxyCheckResult"
                    latencyName: "callProxyCheckLatency"
                    surface: root.surfaceColor
                    status: root.probe?.status ?? "idle"
                    elapsed: root.probe?.elapsedMs ?? -1
                }
            }
            Note {
                text: (scopeBox.visible && scopeBox.currentIndex === 1) || root.activeProfile.allTraffic
                    ? qsTr("Saving reconnects Driscord, including sign-in, chats and files. Active calls may briefly disconnect.")
                    : qsTr("Changes apply to new call connections. Rejoin an active call to switch now.")
            }
        }
    }
}
