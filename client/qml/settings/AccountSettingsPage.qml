pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property AccountSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.AvatarTint avatarTint
    required property App.AuthManager authManager

    required property App.Profile profile
    required property App.Messages messages
    required property App.Directory directory
    readonly property var serverTagOptions: {
        const options = [{ id: 0, label: qsTr("No server tag") }]
        for (const server of root.directory.serverTagOptions)
            options.push({ id: server.id, label: server.name + " - " + server.serverTag })
        return options
    }

    spacing: Theme.space16

    Connections {
        target: root.profile
        function onAccountSecurityChanged() {
            if (root.profile.issuedRecoveryCode.length > 0)
                recoveryCurrentPassword.clear();
        }
    }

    onVisibleChanged: {
        if (root.visible) {
            root.profile.refreshTelegram();
            root.profile.refreshEmailVerification();
        }
    }
    Component.onCompleted: {
        if (root.visible) {
            root.profile.refreshTelegram()
            root.profile.refreshEmailVerification()
        }
    }
    component LabeledValueRow: ColumnLayout {
        id: labeledRow

        property string label: ""
        property string value: ""
        property string valueStatus: ""
        property bool valueVisible: true
        default property alias trailing: valueRow.data

        spacing: Theme.space2

        Layout.fillWidth: true

        SettingCaption { text: labeledRow.label }
        RowLayout {
            id: valueRow
            spacing: Theme.space8
            Layout.fillWidth: true
            Text {
                visible: labeledRow.valueVisible
                text: labeledRow.value
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                Layout.fillWidth: true
                Layout.maximumWidth: Math.ceil(implicitWidth) + 1
                elide: Text.ElideRight
            }
            IconBox {
                id: valueStatusIcon
                objectName: "valueStatusIcon"
                visible: labeledRow.valueStatus !== ""
                source: "qrc:/icons/check.svg"
                color: Theme.green
                Layout.preferredWidth: size
                Layout.preferredHeight: size
                Accessible.role: Accessible.Graphic
                Accessible.name: labeledRow.valueStatus
                HoverHandler { id: statusHover }
                Loader {
                    active: statusHover.hovered && labeledRow.valueStatus !== ""
                    sourceComponent: PlainToolTip {
                        parent: valueStatusIcon
                        visible: true
                        text: labeledRow.valueStatus
                    }
                }
            }
            Item { Layout.fillWidth: true }
        }
    }

    RowLayout {
        visible: root.authManager.accountSwitchingAvailable
        spacing: Theme.space8

        DiscordComboBox {
            id: accountSwitcher
            objectName: "accountSwitcher"
            readonly property var otherAccounts: root.authManager.savedAccounts.filter(
                account => Number(account.id) !== root.profile.id)
            visible: otherAccounts.length > 0
            enabled: !root.authManager.authPending
            model: otherAccounts
            textRole: "name"
            valueRole: "id"
            currentIndex: -1
            placeholderText: qsTr("Switch account")
            Accessible.name: placeholderText
            Layout.fillWidth: true
            onActivated: index => {
                const userId = Number(accountSwitcher.valueAt(index))
                accountSwitcher.currentIndex = -1
                root.authManager.switchAccount(userId)
            }
        }

        DiscordButton {
            objectName: "addAccountButton"
            text: qsTr("Add account")
            variant: "neutral"
            enabled: !root.authManager.authPending
            Layout.fillWidth: !accountSwitcher.visible
            onClicked: root.authManager.addAccount()
        }
    }

    AvatarCropDialog {
        id: avatarCropDialog
        objectName: "avatarCropDialog"
        avatarTint: root.avatarTint
        onCropped: (image, scale, offsetX, offsetY) => root.profile.uploadAvatarCropped(image, scale, offsetX, offsetY)
    }

    DiscordDialog {
        id: recoveryCodeDialog
        objectName: "recoveryCodeDialog"
        title: qsTr("Offline recovery code")
        headerCloseText: qsTr("Close")
        preferredWidth: 440
        constrainHeightToOverlay: true

        function copyRecoveryCode() {
            recoveryCodeDisplay.selectAll();
            recoveryCodeDisplay.copy();
            recoveryCodeDisplay.deselect();
            recoveryCodeDisplay.cursorPosition = 0;
            copyFeedback.restart();
        }
        onAboutToShow: {
            recoveryCurrentPassword.text = "";
            root.profile.clearAccountSecurityMessage();
        }
        onClosed: {
            copyFeedback.stop();
            recoveryCurrentPassword.text = "";
            root.profile.clearIssuedRecoveryCode();
            root.profile.cancelAccountSecurity();
        }

        Timer {
            id: copyFeedback
            interval: 2000
        }

        contentItem: ScrollView {
            id: recoveryCodeScroll
            clip: true
            contentWidth: availableWidth
            contentHeight: recoveryCodeContent.implicitHeight
            implicitHeight: contentHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: DiscordScrollBar {
                parent: recoveryCodeScroll
                x: recoveryCodeScroll.mirrored ? 0 : recoveryCodeScroll.width - width
                y: recoveryCodeScroll.topPadding
                height: recoveryCodeScroll.availableHeight
                policy: recoveryCodeScroll.contentHeight > recoveryCodeScroll.availableHeight
                    ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
            }

            ColumnLayout {
                id: recoveryCodeContent
                width: recoveryCodeScroll.availableWidth
                spacing: Theme.space12

            Text {
                text: root.profile.issuedRecoveryCode.length > 0
                    ? qsTr("Save this code somewhere private. It will only be shown once; issuing another code replaces it.")
                    : qsTr("Enter your current password to create a one-time recovery code. Keep it somewhere private and offline.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            DiscordTextField {
                id: recoveryCurrentPassword
                objectName: "recoveryCurrentPasswordField"
                visible: root.profile.issuedRecoveryCode.length === 0
                placeholderText: qsTr("Current password")
                echoMode: TextInput.Password
                maximumLength: root.authManager.passwordMaxBytes
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                enabled: !root.profile.accountSecurityPending
                Layout.fillWidth: true
            }
            RowLayout {
                visible: root.profile.issuedRecoveryCode.length > 0
                spacing: Theme.space8
                Layout.fillWidth: true
                DiscordTextField {
                    id: recoveryCodeDisplay
                    objectName: "issuedRecoveryCodeDisplay"
                    text: root.profile.issuedRecoveryCode
                    readOnly: true
                    selectByMouse: true
                    Layout.fillWidth: true

                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: recoveryCodeDialog.copyRecoveryCode() }
                }
                DiscordButton {
                    id: copyRecoveryCodeButton
                    objectName: "copyRecoveryCodeButton"
                    readonly property string copyLabel: qsTr("Copy")
                    readonly property string copiedLabel: qsTr("Copied")
                    text: copyFeedback.running ? copiedLabel : copyLabel
                    variant: "neutral"
                    compact: true
                    Layout.preferredHeight: recoveryCodeDisplay.implicitHeight
                    Layout.preferredWidth: Math.ceil(Math.max(copyFont.advanceWidth(copyLabel),
                        copyFont.advanceWidth(copiedLabel))) + leftPadding + rightPadding
                    onClicked: recoveryCodeDialog.copyRecoveryCode()

                    FontMetrics {
                        id: copyFont
                        font: copyRecoveryCodeButton.font
                    }
                }
            }
            Text {
                visible: root.profile.accountSecurityError.length > 0
                text: root.profile.accountSecurityError
                textFormat: Text.PlainText
                color: Theme.dangerText
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                Accessible.role: Accessible.AlertMessage
            }
            DiscordButton {
                objectName: "issueRecoveryCodeButton"
                visible: root.profile.issuedRecoveryCode.length === 0
                variant: "primary"
                text: root.profile.accountSecurityPending ? qsTr("Please wait…") : qsTr("Create recovery code")
                enabled: recoveryCurrentPassword.text.length > 0 && !root.profile.accountSecurityPending
                Layout.fillWidth: true
                onClicked: root.profile.issueRecoveryCode(recoveryCurrentPassword.text)
            }
            }
        }
    }

    DiscordDialog {
        id: emailChangeDialog
        objectName: "emailChangeDialog"
        title: changingAddress ? qsTr("Change email address") : qsTr("Add an email address")
        headerCloseText: qsTr("Close")
        preferredWidth: 440
        constrainHeightToOverlay: true
        headerLeading: step === "code" ? emailVerificationBack : null

        property string step: "address"
        property bool changingAddress: false
        property string pendingEmailAddress: ""
        property string codeAddress: ""
        readonly property string address: emailAddressField.text.trim()
        readonly property bool canResumeCode: step === "address" && address.length > 0
            && address.toLowerCase() === codeAddress.toLowerCase()
        readonly property bool alreadyConfirmed: root.profile.emailVerified
            && address.toLowerCase() === root.profile.email.toLowerCase()

        onAboutToShow: {
            step = "address";
            changingAddress = root.profile.emailVerified;
            emailAddressField.text = root.profile.email;
            root.profile.clearAccountSecurityMessage();
            root.profile.refreshEmailVerification();
        }
        onClosed: {
            pendingEmailAddress = "";
            codeAddress = "";
            emailAddressField.clear();
            emailCurrentPassword.clear();
            emailVerificationCode.clear();
            root.profile.cancelAccountSecurity();
        }
        onStepChanged: {
            if (step === "code")
                emailVerificationCode.forceActiveFocus();
        }

        Connections {
            target: root.profile
            function onAccountSecurityChanged() {
                if (!emailChangeDialog.visible || root.profile.accountSecurityPending)
                    return;

                if (emailChangeDialog.pendingEmailAddress !== "") {
                    const sentAddress = emailChangeDialog.pendingEmailAddress;
                    emailChangeDialog.pendingEmailAddress = "";
                    if (root.profile.emailVerificationCodeRequested && root.profile.accountSecurityError === "") {
                        if (emailChangeDialog.codeAddress !== sentAddress)
                            emailVerificationCode.clear();
                        emailChangeDialog.codeAddress = sentAddress;
                        emailChangeDialog.step = "code";
                    }
                } else if (emailChangeDialog.step === "code" && !root.profile.emailVerificationCodeRequested
                           && root.profile.emailVerified) {
                    emailChangeDialog.step = "complete";
                    emailChangeDialog.codeAddress = "";
                    emailCurrentPassword.clear();
                    emailVerificationCode.clear();
                }
            }
        }

        Component {
            id: emailVerificationBack
            IconButton {
                objectName: "emailVerificationBackButton"
                icon.source: "qrc:/icons/arrow-left.svg"
                iconColor: Theme.classicChrome ? Theme.textStrong : Theme.textNormal
                restColor: Theme.classicChrome ? Theme.neutral : "transparent"
                hoverColor: Theme.classicChrome ? Theme.neutralHover : Theme.bgHover
                implicitWidth: Theme.classicChrome ? Theme.space24 : Theme.controlHeightCompact
                implicitHeight: Theme.classicChrome ? Theme.space24 : Theme.controlHeightCompact
                iconSize: Theme.classicChrome ? Theme.space12 + Theme.space2 : Theme.dp(18)
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Back")
                Accessible.name: ToolTip.text
                enabled: !root.profile.accountSecurityPending
                onClicked: {
                    emailChangeDialog.step = "address";
                    root.profile.clearAccountSecurityMessage();
                    emailAddressField.forceActiveFocus();
                }
            }
        }

        contentItem: ScrollView {
            id: emailChangeScroll
            clip: true
            contentWidth: availableWidth
            contentHeight: emailChangeContent.implicitHeight
            implicitHeight: contentHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: DiscordScrollBar {
                parent: emailChangeScroll
                x: emailChangeScroll.mirrored ? 0 : emailChangeScroll.width - width
                y: emailChangeScroll.topPadding
                height: emailChangeScroll.availableHeight
                policy: emailChangeScroll.contentHeight > emailChangeScroll.availableHeight
                    ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
            }

            ColumnLayout {
                id: emailChangeContent
                width: emailChangeScroll.availableWidth
                spacing: Theme.space12

                Text {
                    visible: emailChangeDialog.step === "address"
                    text: emailChangeDialog.alreadyConfirmed
                        ? qsTr("This email address is already confirmed.")
                        : qsTr("Enter an email address and your current password. The address can be used for password recovery after you confirm the code.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                DiscordTextField {
                    id: emailAddressField
                    objectName: "accountEmailAddressField"
                    visible: emailChangeDialog.step === "address"
                    placeholderText: qsTr("Email address")
                    maximumLength: root.authManager.emailMaxLength
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                    enabled: !root.profile.accountSecurityPending
                    Layout.fillWidth: true
                }
                DiscordTextField {
                    id: emailCurrentPassword
                    objectName: "accountEmailCurrentPasswordField"
                    visible: emailChangeDialog.step === "address"
                    placeholderText: qsTr("Current password")
                    echoMode: TextInput.Password
                    maximumLength: root.authManager.passwordMaxBytes
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    enabled: !root.profile.accountSecurityPending
                    Layout.fillWidth: true
                }
                DiscordTextField {
                    id: emailVerificationCode
                    objectName: "accountEmailVerificationCodeField"
                    visible: emailChangeDialog.step === "code"
                    placeholderText: qsTr("8-digit email code")
                    maximumLength: 8
                    inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhNoPredictiveText
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "accountEmailVerificationComplete"
                    visible: emailChangeDialog.step === "complete"
                    text: root.profile.accountSecurityNotice
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Accessible.role: Accessible.AlertMessage
                }
                Text {
                    visible: root.profile.accountSecurityError.length > 0
                    text: root.profile.accountSecurityError
                    textFormat: Text.PlainText
                    color: Theme.dangerText
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Accessible.role: Accessible.AlertMessage
                }
                DiscordButton {
                    objectName: "requestAccountEmailVerificationButton"
                    visible: emailChangeDialog.step !== "complete"
                    variant: "primary"
                    text: root.profile.accountSecurityPending
                        ? qsTr("Please wait…")
                        : emailChangeDialog.canResumeCode ? qsTr("Enter code")
                        : root.profile.emailVerificationCooldownSeconds > 0
                            ? (emailChangeDialog.step === "code"
                                ? qsTr("Send again in %1 s").arg(root.profile.emailVerificationCooldownSeconds)
                                : qsTr("Try again in %1 s").arg(root.profile.emailVerificationCooldownSeconds))
                            : (emailChangeDialog.step === "code" ? qsTr("Send another code") : qsTr("Send code"))
                    enabled: !root.profile.accountSecurityPending && !emailChangeDialog.alreadyConfirmed
                        && (emailChangeDialog.canResumeCode || (emailChangeDialog.address.length > 0
                            && emailCurrentPassword.text.length > 0
                            && root.profile.emailVerificationCooldownSeconds === 0))
                    Layout.fillWidth: true
                    onClicked: {
                        if (emailChangeDialog.canResumeCode) {
                            root.profile.clearAccountSecurityMessage();
                            emailChangeDialog.step = "code";
                            return;
                        }
                        emailChangeDialog.pendingEmailAddress = emailChangeDialog.address;
                        root.profile.requestEmailVerification(emailChangeDialog.address, emailCurrentPassword.text);
                    }
                }
                DiscordButton {
                    objectName: "confirmAccountEmailVerificationButton"
                    visible: emailChangeDialog.step === "code"
                    variant: "primary"
                    text: root.profile.accountSecurityPending ? qsTr("Please wait…") : qsTr("Confirm email")
                    enabled: /^[0-9]{8}$/.test(emailVerificationCode.text) && !root.profile.accountSecurityPending
                    Layout.fillWidth: true
                    onClicked: root.profile.confirmEmailVerification(emailChangeDialog.codeAddress, emailVerificationCode.text)
                }
            }
        }
    }

    DiscordDialog {
        id: passwordDialog
        objectName: "changePasswordDialog"
        title: root.entryTitle(root.searchDefinition.password)
        preferredWidth: Theme.dp(440)
        acceptText: root.profile.passwordChangePending ? savingPasswordLabel.text : savePasswordLabel.text
        acceptMinimumWidth: Math.max((width - 2 * Theme.space24 - Theme.space8) / 2,
                                     Math.ceil(savePasswordLabel.width) + 2 * Theme.space16,
                                     Math.ceil(savingPasswordLabel.width) + 2 * Theme.space16)
        rejectText: qsTr("Cancel")
        acceptObjectName: "savePassword"
        acceptKeepsOpen: true
        acceptEnabled: !root.profile.passwordChangePending && confirmation.text === replacement.text
            && passwordHint === ""
        rejectEnabled: !root.profile.passwordChangePending
        closePolicy: rejectEnabled ? Popup.CloseOnEscape : Popup.NoAutoClose
        readonly property string passwordHint: root.profile.passwordChangeHint(currentPassword.text, replacement.text)
        property string requestError: ""

        function submit() {
            if (acceptEnabled)
                root.profile.changePassword(currentPassword.text, replacement.text)
        }

        onOpened: currentPassword.forceActiveFocus()
        onAcceptAction: submit()
        onClosed: {
            currentPassword.clear()
            replacement.clear()
            confirmation.clear()
            requestError = ""
        }

        TextMetrics {
            id: savePasswordLabel
            text: qsTr("Save")
            font.pixelSize: Theme.fontMd
            font.weight: Font.DemiBold
        }

        TextMetrics {
            id: savingPasswordLabel
            text: qsTr("Saving…")
            font.pixelSize: Theme.fontMd
            font.weight: Font.DemiBold
        }

        Connections {
            target: root.profile
            function onPasswordChangeFailed(message: string) {
                passwordDialog.requestError = message
            }
            function onPasswordChangeSucceeded() {
                passwordDialog.close()
            }
        }

        component PasswordField: DiscordTextField {
            echoMode: TextInput.Password
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
            enabled: !root.profile.passwordChangePending
            Layout.fillWidth: true
            onTextEdited: passwordDialog.requestError = ""
        }

        contentItem: ColumnLayout {
            spacing: Theme.space8

            SettingCaption { text: currentPassword.Accessible.name }
            PasswordField {
                id: currentPassword
                objectName: "currentPassword"
                Accessible.name: qsTr("Current password")
                onAccepted: replacement.forceActiveFocus()
            }
            SettingCaption { text: replacement.Accessible.name }
            PasswordField {
                id: replacement
                objectName: "newPassword"
                Accessible.name: qsTr("New password")
                onAccepted: confirmation.forceActiveFocus()
            }
            SettingCaption { text: confirmation.Accessible.name }
            PasswordField {
                id: confirmation
                objectName: "confirmPassword"
                Accessible.name: qsTr("Confirm new password")
                onAccepted: passwordDialog.submit()
            }
            Text {
                text: qsTr("Changing your password signs you out of other sessions and unlinks Telegram.")
                font.pixelSize: Theme.fontBody
                color: Theme.textMuted
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Text {
                objectName: "passwordChangeError"
                visible: text !== ""
                text: passwordDialog.requestError !== "" ? passwordDialog.requestError
                    : confirmation.text !== "" && replacement.text !== confirmation.text ? qsTr("The passwords do not match.")
                    : currentPassword.text !== "" && replacement.text !== "" ? passwordDialog.passwordHint : ""
                color: Theme.dangerText
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                Layout.fillWidth: true
            }
        }
    }

    Rectangle {
        radius: Theme.radiusSurface
        color: Theme.bgTertiary
        implicitHeight: cardColumn.implicitHeight
        Layout.fillWidth: true

        ColumnLayout {
            id: cardColumn
            anchors.fill: parent
            spacing: 0

            GridLayout {
                id: accountHeader
                readonly property bool stacked: root.mobile && width < avatarHolder.implicitWidth + Theme.space16 + Theme.dp(160)
                columns: stacked ? 1 : 2
                Layout.fillWidth: true
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: Theme.space16
                Layout.topMargin: Theme.space16
                columnSpacing: Theme.space16
                rowSpacing: Theme.space8

                Item {
                    id: avatarHolder
                    objectName: "accountAvatarHolder"
                    Layout.alignment: Qt.AlignCenter
                    implicitWidth: Math.ceil(accountAvatar.decoratedSize)
                    implicitHeight: implicitWidth
                    property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                        session: root.searchSession
                        entry: root.searchDefinition.avatar
                        targetItem: avatarHolder
                        viewport: root.contentItem
                    }

                    AvatarBox {
                        id: accountAvatar
                        avatarTint: root.avatarTint
                        anchors.centerIn: parent
                        size: Theme.dp(80)
                        displayName: root.profile.displayName
                        avatarUrl: root.profile.avatarUrl
                        decoration: root.profile.avatarFrame
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: avatarCropDialog.openFor(root.profile.avatarUrl)
                    }
                }

                ColumnLayout {
                    spacing: Theme.space2
                    Layout.fillWidth: true
                    DisplayNameText {
                        text: root.profile.displayName
                        horizontalAlignment: accountHeader.stacked ? Text.AlignHCenter : Text.AlignLeft
                        baseColor: Theme.textStrong
                        surfaceColor: Theme.bgTertiary
                        decoration: Theme.displayNameDecoration(root.profile.displayNameStyle, root.profile.displayNameFont, root.profile.displayNameColor)
                        font { pixelSize: Theme.fontTitle; bold: true }
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        text: "@" + root.profile.username
                        horizontalAlignment: accountHeader.stacked ? Text.AlignHCenter : Text.AlignLeft
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        visible: root.profile.displayName !== root.profile.username
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            SettingsCard {
                objectName: "accountDetailsCard"
                spacing: Theme.space12
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: Theme.space16
                Layout.bottomMargin: Theme.space16
                Layout.topMargin: Theme.space8

                GridLayout {
                    columns: root.mobile ? 1 : 2
                    columnSpacing: Theme.space12
                    rowSpacing: Theme.space8
                    Layout.fillWidth: true

                    LabeledValueRow {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.displayName
            targetItem: searchDisplayNameTarget
            viewport: root.contentItem
        }

        id: searchDisplayNameTarget
                        label: root.entryTitle(root.searchDefinition.displayName)
                        value: root.profile.customDisplayName !== ""
                               ? root.profile.customDisplayName
                               : qsTr("You haven't set a display name yet.")
                        valueVisible: !displayNameEditor.editing

                        GridLayout {
                            id: displayNameEditor
                            property bool editing: false
                            columns: root.mobile ? 1 : 3
                            columnSpacing: Theme.space8
                            rowSpacing: Theme.space8
                            visible: editing
                            Layout.fillWidth: true

                            DiscordTextField {
                                id: displayNameField
                                objectName: "displayNameField"
                                placeholderText: qsTr("Display name")
                                maximumLength: root.profile.displayNameMaxLength
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "displayNameSaveButton"
                                variant: "primary"
                                compact: true
                                enabled: root.profile.canSaveDisplayName(displayNameField.text)
                                text: qsTr("Save")
                                onClicked: {
                                    root.profile.updateDisplayName(displayNameField.text)
                                    displayNameEditor.editing = false
                                }
                            }
                            DiscordButton {
                                compact: true
                                variant: "neutral"
                                text: qsTr("Cancel")
                                onClicked: displayNameEditor.editing = false
                            }
                        }
                    }

                    DiscordButton {
                        objectName: "displayNameChangeButton"
                        visible: !displayNameEditor.editing
                        compact: true
                        variant: "neutral"
                        text: qsTr("Change")
                        Layout.alignment: Qt.AlignRight
                        onClicked: {
                            displayNameField.text = root.profile.displayName
                            displayNameEditor.editing = true
                            displayNameField.forceActiveFocus()
                        }
                    }
                }

                Divider { Layout.fillWidth: true }

                LabeledValueRow {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.username
            targetItem: searchUsernameTarget
            viewport: root.contentItem
        }

        id: searchUsernameTarget
                    label: root.entryTitle(root.searchDefinition.username)
                    value: root.profile.username
                }

                Divider { Layout.fillWidth: true }

                LabeledValueRow {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.email
            targetItem: emailRow
            viewport: root.contentItem
        }

                    id: emailRow
                    objectName: "accountEmailRow"
                    property string email: root.profile.email
                    property bool revealed: false
                    label: root.entryTitle(root.searchDefinition.email)
                    value: email.length === 0 ? qsTr("No email on file.")
                                              : revealed ? email : root.profile.maskedEmail
                    valueStatus: email.length > 0 && root.profile.emailVerified ? qsTr("Email confirmed") : ""

                    Text {
                        visible: emailRow.email.length > 0
                        text: emailRow.revealed ? qsTr("Hide") : qsTr("Show")
                        color: emailRevealArea.containsMouse ? Theme.linkHover : Theme.linkText
                        font { pixelSize: Theme.fontBody; underline: emailRevealArea.containsMouse }
                        MouseArea {
                            id: emailRevealArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: emailRow.revealed = !emailRow.revealed
                        }
                    }
                }
            }
        }
    }

    SettingsCard {
        objectName: "accountSecuritySettings"
        spacing: Theme.space8

        SettingCaption { text: qsTr("Password and recovery") }
        Text {
            text: root.profile.email.length === 0
                ? qsTr("No email is linked. Add and confirm one for email password resets, or create an offline recovery code.")
                : !root.profile.emailVerificationStatusLoaded
                    ? root.profile.emailVerificationStatusLoading
                        ? qsTr("Checking email verification status…")
                        : qsTr("Email verification status could not be checked. Reopen Account settings to retry.")
                    : root.profile.emailVerified
                        ? qsTr("A verified email can receive password reset codes.")
                        : qsTr("This email is not verified and cannot receive password reset codes yet.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        GridLayout {
            columns: width >= Theme.dp(620) ? 3 : 1
            uniformCellWidths: true
            columnSpacing: Theme.space8
            rowSpacing: Theme.space8
            Layout.fillWidth: true
            DiscordButton {
                objectName: "changeAccountEmailButton"
                text: root.profile.emailVerified ? qsTr("Change email") : qsTr("Add")
                variant: "neutral"
                Layout.fillWidth: true
                onClicked: emailChangeDialog.open()
            }
            DiscordButton {
                objectName: "createAccountRecoveryCodeButton"
                text: qsTr("Create recovery code")
                variant: "neutral"
                Layout.fillWidth: true
                onClicked: recoveryCodeDialog.open()
            }
            DiscordButton {
                id: changePasswordButton
                objectName: "changePassword"
                text: root.entryTitle(root.searchDefinition.password)
                variant: "neutral"
                enabled: !root.profile.passwordChangePending
                Layout.fillWidth: true
                onClicked: passwordDialog.open()
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.password
                    focusItem: changePasswordButton
                    targetItem: changePasswordButton
                    viewport: root.contentItem
                }
            }
        }
    }

    SettingsCard {
        objectName: "profileDetailsSettings"
        spacing: Theme.space8

        SettingCaption { text: qsTr("Pronouns") }
        DiscordTextField {
            id: pronounsField
            objectName: "profilePronounsField"
            Layout.fillWidth: true
            enabled: !root.profile.detailsSaving
            text: root.profile.pronouns
            Accessible.name: qsTr("Pronouns")
        }

        SettingCaption { text: qsTr("About me") }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 2 * Theme.controlHeight
            color: Theme.bgTertiary
            radius: Theme.radiusControl
            border.color: bioField.activeFocus ? Theme.focusRing : Theme.popupBorder

            Flickable {
                anchors.fill: parent
                anchors.margins: Theme.space8
                contentWidth: width
                contentHeight: bioField.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: DiscordScrollBar { policy: ScrollBar.AlwaysOff }

                TextArea.flickable: TextArea {
                    id: bioField
                    objectName: "profileBioField"
                    enabled: !root.profile.detailsSaving
                    text: root.profile.bio
                    textFormat: TextEdit.PlainText
                    Accessible.name: qsTr("About me")
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    color: Theme.textNormal
                    selectionColor: Theme.brand
                    selectedTextColor: Theme.textOnAccent
                    font.pixelSize: Theme.fontBody
                    padding: Theme.space4
                    background: null
                }
            }
        }
        DiscordButton {
            objectName: "profileDetailsSave"
            text: qsTr("Save")
            variant: "primary"
            Layout.alignment: Qt.AlignRight
            enabled: !root.profile.detailsSaving && (pronounsField.text.trim() !== root.profile.pronouns || bioField.text.trim() !== root.profile.bio)
            onClicked: root.profile.updateDetails(pronounsField.text, bioField.text)
        }
    }

    SettingsCard {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.tag
            focusItem: serverTagChoice
            targetItem: searchTagTarget
            viewport: root.contentItem
        }

        id: searchTagTarget
        objectName: "serverTagSettingsCard"
        spacing: Theme.space12

        SettingCaption { text: root.entryTitle(root.searchDefinition.tag) }
        Text {
            textFormat: Text.PlainText
            text: root.entryHint(root.searchDefinition.tag)
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordComboBox {
                id: serverTagChoice
                objectName: "serverTagChoice"
                enabled: root.searchDefinition.tag.availability === App.SettingsSearchEntry.Available
                model: root.serverTagOptions
                textRole: "label"
                valueRole: "id"
                currentIndex: root.serverTagOptions.findIndex(option => option.id === root.profile.selectedServerTagId)
                Layout.fillWidth: true
                onActivated: index => root.profile.selectServerTag(serverTagChoice.valueAt(index))
            }
            ServerTagBadge {
                objectName: "accountServerTagPreview"
                visible: root.profile.serverTag !== ""
                tagText: root.profile.serverTag
                icon: root.profile.serverTagIcon
                tagColor: root.profile.serverTagColor
                serverName: root.profile.serverTagServerName
            }
        }
    }

    SettingsCard {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.blocked
            targetItem: searchBlockedTarget
            viewport: root.contentItem
        }

        id: searchBlockedTarget
        objectName: "blockedUsersCard"
        spacing: Theme.space8

        SettingCaption { text: root.entryTitle(root.searchDefinition.blocked) }

        Text {
            objectName: "blockedUsersEmpty"
            textFormat: Text.PlainText
            visible: blockedList.count === 0
            text: root.entryHint(root.searchDefinition.blocked)
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        Repeater {
            id: blockedList
            objectName: "blockedUsersList"
            model: root.messages.blockedUsers
            delegate: RowLayout {
                id: blockedRow
                required property int id
                required property string displayName
                required property string username
                required property string avatarUrl
                spacing: Theme.space12
                Layout.fillWidth: true

                AvatarBox {
                    avatarTint: root.avatarTint
                    size: Theme.space32
                    displayName: blockedRow.displayName
                    avatarUrl: blockedRow.avatarUrl
                }
                ColumnLayout {
                    spacing: Theme.space2
                    Layout.fillWidth: true
                    Text {
                        text: blockedRow.displayName
                        textFormat: Text.PlainText
                        color: Theme.textStrong
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                    }
                    Text {
                        text: "@" + blockedRow.username
                        textFormat: Text.PlainText
                        color: Theme.textFaint
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        font.pixelSize: Theme.fontCaption
                    }
                }
                DiscordButton {
                    objectName: "unblockUserButton"
                    text: qsTr("Unblock")
                    variant: "neutral"
                    compact: true
                    onClicked: root.messages.unblock(blockedRow.id)
                }
            }
        }
    }

    SettingsCard {
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.telegram
            targetItem: searchTelegramTarget
            viewport: root.contentItem
        }

        id: searchTelegramTarget
        objectName: "telegramCard"
        spacing: Theme.space8

        SettingCaption { text: root.entryTitle(root.searchDefinition.telegram) }

        RowLayout {
            visible: root.profile.telegramLinked
            spacing: Theme.space12
            Layout.fillWidth: true

            Text {
                objectName: "telegramLinkedText"
                text: (root.profile.telegramUsername !== "" ? "@" + root.profile.telegramUsername : qsTr("Linked")) + " - " + qsTr("connected %1").arg(root.profile.telegramLinkedAt)
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            DiscordButton {
                objectName: "telegramUnlinkButton"
                text: qsTr("Disconnect")
                variant: "neutral"
                compact: true
                onClicked: root.profile.unlinkTelegram()
            }
        }

        Text {
            objectName: "telegramHint"
            textFormat: Text.PlainText
            visible: !root.profile.telegramLinked
            text: root.entryHint(root.searchDefinition.telegram)
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }

}
