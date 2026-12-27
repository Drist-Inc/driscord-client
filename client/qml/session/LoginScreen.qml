pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Item {
    id: root

    required property App.AuthManager authManager
    required property App.Application application
    required property App.UpdateManager updateManager

    property bool isLogin: true
    property bool inviteRequired: false
    // Main keeps the proxy button available even while this screen is unloaded.
    property real proxyButtonWidth: 0
    readonly property real controlsRightMargin: Theme.space16 + root.SafeArea.margins.right
        + (root.proxyButtonWidth > 0 ? root.proxyButtonWidth + Theme.space8 : 0)
    property real unoccludedHeight: 0
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property real keyboardInset: Keyboard.bottomInset(root)

    onWidthChanged: root.unoccludedHeight = 0
    onIsLoginChanged: {
        root.inviteRequired = false;
        inviteField.clear();
        root.authManager.clearFormError();
        if (Platform.isMobile) {
            root.forceActiveFocus();
            InputMethod.hide();
            loginScroll.contentY = 0;
        }
    }

    readonly property bool updateGateActive: root.updateManager.startupPending || root.updateManager.updateRequired
    readonly property bool canSubmit: !root.updateGateActive && (root.isLogin
        ? root.authManager.canLogIn(usernameField.text, passwordField.text)
        : (!root.inviteRequired || inviteField.text.trim().length > 0)
            && root.authManager.canRegister(usernameField.text, emailField.text, passwordField.text, inviteField.text))
    readonly property string hint: root.isLogin
        ? root.authManager.loginHint(usernameField.text, passwordField.text)
        : root.authManager.registrationHint(usernameField.text, emailField.text, passwordField.text, inviteField.text)

    objectName: "loginScreen"

    onUpdateGateActiveChanged: {
        if (root.updateGateActive) {
            (passwordRecoveryLoader?.item as DiscordDialog)?.close();
            root.forceActiveFocus();
            if (Platform.isMobile)
                InputMethod.hide();
        }
    }

    function openUpdateSettings() {
        updateDialogLoader.active = true;
        (updateDialogLoader.item as DiscordDialog)?.open();
    }

    function submit() {
        if (!root.canSubmit || root.authManager.authPending)
            return;
        if (Platform.isMobile) {
            root.forceActiveFocus();
            InputMethod.hide();
        }
        if (root.isLogin)
            root.authManager.login(usernameField.text, passwordField.text);
        else
            root.authManager.registerUser(usernameField.text, emailField.text, passwordField.text, inviteField.text);
    }

    function ensureFieldVisible(field: Item) {
        if (!field.activeFocus || !loginScroll.overflowing)
            return;
        let top = field.mapToItem(loginScroll.contentItem, 0, 0).y - Theme.space16;
        let bottom = top + field.height + Theme.space32;
        if (field === passwordField || field === inviteField) {
            const submitBottom = submitBtn.mapToItem(loginScroll.contentItem, 0, submitBtn.height).y + Theme.space16;
            if (submitBottom - top <= loginScroll.height)
                bottom = submitBottom;
        }
        if (card.height + Theme.space32 <= loginScroll.height) {
            top = cardContainer.y - Theme.space16;
            bottom = cardContainer.y + card.height + Theme.space16;
        }
        let position = loginScroll.contentY;
        if (top < position)
            position = top;
        else if (bottom > position + loginScroll.height)
            position = bottom - loginScroll.height;
        loginScroll.contentY = Math.max(0, Math.min(position, loginScroll.contentHeight - loginScroll.height));
    }

    function ensureFocusedFieldVisible() {
        if (usernameField.activeFocus)
            root.ensureFieldVisible(usernameField);
        else if (inviteField.activeFocus)
            root.ensureFieldVisible(inviteField);
        else if (emailField.activeFocus)
            root.ensureFieldVisible(emailField);
        else if (passwordField.activeFocus)
            root.ensureFieldVisible(passwordField);
    }

    function updateViewport() {
        if (!Platform.isMobile)
            return;
        if (root.unoccludedHeight <= 0 || (!InputMethod.visible && !InputMethod.animating
                && !usernameField.activeFocus && !inviteField.activeFocus && !emailField.activeFocus && !passwordField.activeFocus))
            root.unoccludedHeight = root.height;
        else
            root.unoccludedHeight = Math.max(root.unoccludedHeight, root.height);
        root.ensureFocusedFieldVisible();
    }

    Connections {
        target: InputMethod
        function onKeyboardRectangleChanged() { root.updateViewport() }
        function onVisibleChanged() { root.updateViewport() }
        function onAnimatingChanged() { root.updateViewport() }
    }

    Connections {
        target: root.authManager
        function onRegistrationInviteRequired() {
            if (root.isLogin)
                return;
            root.inviteRequired = true;
            if (!root.updateGateActive)
                inviteField.forceActiveFocus();
        }
    }

    component ModeTab: TabButton {
        id: modeTab

        padding: Theme.space8
        font.pixelSize: Theme.fontMd

        contentItem: Text {
            textFormat: Text.PlainText
            text: modeTab.text
            font: modeTab.font
            color: modeTab.checked ? Theme.textStrong : modeTab.hovered ? Theme.textNormal : Theme.textMuted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Item {
            Rectangle {
                objectName: "tabUnderline"
                height: 2
                color: modeTab.checked ? Theme.brand : Theme.divider
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            }
        }

        HoverHandler { cursorShape: Qt.PointingHandCursor }
    }

    Rectangle {
        objectName: "loginBackdrop"
        anchors.fill: parent
        color: Theme.bgTertiary
        clip: true

        GlowBlob {
            tint: Theme.brand
            opacity: 0.35
            from: Qt.point(0.2, 0.25)
            to: Qt.point(0.28, 0.35)
            period: Theme.animAmbient
            running: root.Window.active
        }
        GlowBlob {
            tint: Theme.fuchsia
            opacity: 0.2
            from: Qt.point(0.82, 0.78)
            to: Qt.point(0.74, 0.66)
            period: Theme.animAmbientSlow
            running: root.Window.active
        }
    }

    Flickable {
        id: loginScroll
        objectName: "authScroll"
        visible: !root.updateGateActive
        readonly property bool overflowing: contentHeight > height
        anchors {
            fill: parent
            bottomMargin: root.keyboardInset
        }
        contentWidth: width
        contentHeight: Math.max(height, cardContainer.y + cardContainer.height + Theme.space16)
        boundsBehavior: Flickable.StopAtBounds
        interactive: Platform.isMobile || overflowing
        clip: true
        ScrollBar.vertical: DiscordScrollBar {
            policy: !Platform.isMobile && loginScroll.overflowing ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        }
        onHeightChanged: root.updateViewport()
        onContentHeightChanged: {
            if (!overflowing)
                contentY = 0;
            Qt.callLater(root.ensureFocusedFieldVisible);
        }

        Item {
            id: cardContainer
            x: (loginScroll.width - width) / 2
            y: Platform.isMobile
                ? Math.max(!Platform.isWeb || serverSelector.visible || updateButton.visible
                    ? serverSelector.y + serverSelector.height + Theme.space8 : Theme.space16,
                    (Math.max(loginScroll.height, root.unoccludedHeight) - height) / 2)
                : Math.max(Theme.space16, (loginScroll.height - height) / 2)
            width: card.width
            height: card.height

            OpacityAnimator on opacity {
                running: !Theme.reducedMotion
                from: Theme.reducedMotion ? 1 : 0
                to: 1
                duration: Theme.animNormal
                easing.type: Theme.easeStandard
            }
            transform: Translate {
                NumberAnimation on y {
                    running: !Theme.reducedMotion
                    from: Theme.reducedMotion ? 0 : 24
                    to: 0
                    duration: Theme.animNormal
                    easing.type: Theme.easeStandard
                }
            }

            Rectangle {
                id: card
                objectName: "authCard"
                width: Math.min(380, Math.max(0, loginScroll.width - Theme.space32))
                height: col.y + col.implicitHeight + Theme.space16
                radius: Theme.radiusSurface
                color: Theme.bgPrimary

                ColumnLayout {
                    id: col
                    spacing: Theme.space16
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.space24 }

                    ColumnLayout {
                        spacing: root.isLogin ? Theme.space8 : Theme.space16
                        Layout.fillWidth: true
                        Text {
                            text: root.isLogin ? qsTr("Welcome. Again.") : qsTr("Create an account")
                            color: Theme.textStrong
                            topPadding: Theme.space8
                            Layout.alignment: Qt.AlignHCenter
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.WordWrap
                            font { pixelSize: Theme.fontH1; weight: Font.DemiBold }
                        }
                        TabBar {
                            id: tabBar
                            objectName: "authModeTabs"
                            enabled: !root.authManager.authPending
                            background: Rectangle { color: "transparent" }
                            Layout.fillWidth: true
                            onCurrentIndexChanged: root.isLogin = (currentIndex === 0)
                            ModeTab { objectName: "loginTab"; text: qsTr("Log In") }
                            ModeTab { objectName: "registerTab"; text: qsTr("Register") }
                        }
                    }

                    DiscordTextField {
                        id: usernameField
                        Accessible.description: root.authManager.formError
                        objectName: "usernameField"
                        placeholderText: qsTr("Username")
                        maximumLength: root.authManager.usernameMaxLength
                        inputMethodHints: Platform.isMobile ? Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText : Qt.ImhNone
                        EnterKey.type: Platform.isMobile ? Qt.EnterKeyNext : Qt.EnterKeyDefault
                        Layout.fillWidth: true
                        Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight + Theme.space8 : implicitHeight
                        onTextEdited: root.authManager.clearFormError()
                        onActiveFocusChanged: root.ensureFieldVisible(usernameField)
                        onAccepted: {
                            if (Platform.isMobile) {
                                if (root.isLogin)
                                    passwordField.forceActiveFocus();
                                else
                                    emailField.forceActiveFocus();
                            }
                        }
                    }

                    DiscordTextField {
                        id: emailField
                        Accessible.description: root.authManager.formError
                        objectName: "emailField"
                        placeholderText: qsTr("Email (optional)")
                        visible: !root.isLogin
                        maximumLength: root.authManager.emailMaxLength
                        inputMethodHints: Platform.isMobile ? Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase : Qt.ImhNone
                        EnterKey.type: Platform.isMobile ? Qt.EnterKeyNext : Qt.EnterKeyDefault
                        Layout.fillWidth: true
                        Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight + Theme.space8 : implicitHeight
                        onTextEdited: root.authManager.clearFormError()
                        onActiveFocusChanged: root.ensureFieldVisible(emailField)
                        onAccepted: if (Platform.isMobile) passwordField.forceActiveFocus()
                    }

                    DiscordTextField {
                        id: passwordField
                        Accessible.description: root.authManager.formError
                        objectName: "passwordField"
                        placeholderText: root.isLogin
                            ? qsTr("Password")
                            : qsTr("Password (at least %1 characters)").arg(root.authManager.newPasswordMinLength)
                        echoMode: TextInput.Password
                        maximumLength: root.authManager.passwordMaxBytes
                        inputMethodHints: Platform.isMobile ? Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText : Qt.ImhNone
                        EnterKey.type: !Platform.isMobile ? Qt.EnterKeyDefault
                            : root.inviteRequired ? Qt.EnterKeyNext : Qt.EnterKeyGo
                        Layout.fillWidth: true
                        Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight + Theme.space8 : implicitHeight
                        onTextEdited: root.authManager.clearFormError()
                        onActiveFocusChanged: root.ensureFieldVisible(passwordField)
                        onAccepted: {
                            if (root.inviteRequired && (Platform.isMobile || inviteField.text.trim().length === 0))
                                inviteField.forceActiveFocus();
                            else
                                root.submit();
                        }
                    }

                    DiscordTextField {
                        id: inviteField
                        Accessible.description: root.authManager.formError
                        objectName: "inviteField"
                        placeholderText: qsTr("Invite code")
                        visible: root.inviteRequired
                        maximumLength: root.authManager.inviteMaxLength
                        inputMethodHints: Platform.isMobile ? Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText : Qt.ImhNone
                        EnterKey.type: Platform.isMobile ? Qt.EnterKeyGo : Qt.EnterKeyDefault
                        Layout.fillWidth: true
                        Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight + Theme.space8 : implicitHeight
                        onTextEdited: root.authManager.clearFormError()
                        onActiveFocusChanged: root.ensureFieldVisible(inviteField)
                        onAccepted: root.submit()
                    }

                    Text {
                        objectName: "authHint"
                        visible: text !== ""
                        text: root.hint
                        color: Theme.dangerText
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Text {
                        objectName: "authFormError"
                        text: root.authManager.formError
                        textFormat: Text.PlainText
                        visible: text.length > 0
                        color: Theme.dangerText
                        font.pixelSize: Theme.fontBody
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                        Accessible.role: Accessible.AlertMessage
                        Accessible.name: text
                    }

                    DiscordButton {
                        id: submitBtn
                        objectName: "authSubmitButton"
                        variant: "primary"
                        text: root.authManager.authPending ? qsTr("Please wait…")
                                                      : (root.isLogin ? qsTr("Log In") : qsTr("Register"))
                        font.pixelSize: Theme.fontLg
                        enabled: root.canSubmit && !root.authManager.authPending
                        Layout.fillWidth: true
                        Layout.preferredHeight: Platform.isMobile ? Theme.controlHeight + Theme.space8 : implicitHeight
                        onClicked: root.submit()
                    }

                    DiscordComboBox {
                        id: savedAccountSwitcher
                        visible: root.authManager.savedAccounts.length > 0
                        enabled: !root.authManager.authPending
                        model: root.authManager.savedAccounts
                        textRole: "name"
                        valueRole: "id"
                        currentIndex: -1
                        placeholderText: qsTr("Switch account")
                        Accessible.name: placeholderText
                        Layout.fillWidth: true
                        onActivated: index => {
                            const userId = Number(savedAccountSwitcher.valueAt(index))
                            savedAccountSwitcher.currentIndex = -1
                            root.authManager.switchAccount(userId)
                        }
                    }

                    DiscordButton {
                        objectName: "forgotPasswordButton"
                        visible: root.isLogin
                        variant: "neutral"
                        compact: true
                        text: qsTr("Forgot your password?")
                        Layout.alignment: Qt.AlignHCenter
                        onClicked: passwordRecoveryLoader.active = true
                    }
                }
            }
        }
    }

    Loader {
        id: passwordRecoveryLoader
        active: false
        onLoaded: (item as DiscordDialog)?.open()
        sourceComponent: DiscordDialog {
            id: passwordRecoveryDialog
            objectName: "passwordRecoveryDialog"
            title: qsTr("Reset your password")
            headerCloseText: qsTr("Close")
            preferredWidth: 440
            constrainHeightToOverlay: true
            property int methodIndex: 0

            onAboutToShow: {
                methodIndex = 0;
                emailResetEmail.text = "";
                emailResetCode.text = "";
                emailResetPassword.text = "";
                emailResetPasswordConfirm.text = "";
                recoveryUsername.text = "";
                recoveryCode.text = "";
                recoveryPassword.text = "";
                recoveryPasswordConfirm.text = "";
                root.authManager.cancelPasswordRecovery();
            }
            onClosed: {
                emailResetEmail.text = "";
                emailResetCode.text = "";
                emailResetPassword.text = "";
                emailResetPasswordConfirm.text = "";
                recoveryUsername.text = "";
                recoveryCode.text = "";
                recoveryPassword.text = "";
                recoveryPasswordConfirm.text = "";
                root.authManager.cancelPasswordRecovery();
                passwordRecoveryLoader.active = false;
            }
            Connections {
                target: root.authManager
                function onRecoveryChanged() {
                    if (!root.authManager.passwordResetComplete)
                        return;
                    emailResetCode.clear();
                    emailResetPassword.clear();
                    emailResetPasswordConfirm.clear();
                    recoveryCode.clear();
                    recoveryPassword.clear();
                    recoveryPasswordConfirm.clear();
                }
            }

            contentItem: ScrollView {
                id: resetPasswordScroll
                clip: true
                contentWidth: availableWidth
                contentHeight: resetPasswordContent.implicitHeight
                implicitHeight: contentHeight
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical: DiscordScrollBar {
                    parent: resetPasswordScroll
                    x: resetPasswordScroll.mirrored ? 0 : resetPasswordScroll.width - width
                    y: resetPasswordScroll.topPadding
                    height: resetPasswordScroll.availableHeight
                    policy: resetPasswordScroll.contentHeight > resetPasswordScroll.availableHeight
                        ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                }

                ColumnLayout {
                    id: resetPasswordContent
                    width: resetPasswordScroll.availableWidth
                    spacing: Theme.space12

                    Text {
                        text: qsTr("Choose an email code or a recovery code you saved earlier.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }

                    TabBar {
                        objectName: "passwordRecoveryMethods"
                        currentIndex: passwordRecoveryDialog.methodIndex
                        enabled: !root.authManager.passwordResetComplete
                        background: Rectangle { color: "transparent" }
                        Layout.fillWidth: true
                        onCurrentIndexChanged: passwordRecoveryDialog.methodIndex = currentIndex
                        ModeTab { text: qsTr("Email code") }
                        ModeTab { text: qsTr("Saved code") }
                    }

                    StackLayout {
                        currentIndex: passwordRecoveryDialog.methodIndex
                        Layout.fillWidth: true
                        Layout.preferredHeight: currentIndex === 0 ? emailResetForm.implicitHeight
                                                                   : savedRecoveryForm.implicitHeight

                        ColumnLayout {
                            id: emailResetForm
                            spacing: Theme.space8
                            Layout.fillWidth: true

                            DiscordTextField {
                                id: emailResetEmail
                                objectName: "emailResetEmailField"
                                placeholderText: qsTr("Email address")
                                maximumLength: root.authManager.emailMaxLength
                                inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                                enabled: !(root.authManager.recoveryPending
                                    && root.authManager.recoveryFeedbackScope === App.AuthManager.EmailRequest)
                                    && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "requestEmailResetCodeButton"
                                variant: "primary"
                                text: root.authManager.recoveryPending
                                        && root.authManager.recoveryFeedbackScope === App.AuthManager.EmailRequest
                                    ? qsTr("Please wait…")
                                    : root.authManager.emailResetCooldownSeconds > 0
                                        ? (root.authManager.emailResetCodeRequested
                                            ? qsTr("Send again in %1 s").arg(root.authManager.emailResetCooldownSeconds)
                                            : qsTr("Try again in %1 s").arg(root.authManager.emailResetCooldownSeconds))
                                        : (root.authManager.emailResetCodeRequested ? qsTr("Send another code") : qsTr("Send code"))
                                enabled: emailResetEmail.text.trim().length > 0 && !root.authManager.recoveryPending
                                    && !root.authManager.passwordResetComplete
                                    && root.authManager.emailResetCooldownSeconds === 0
                                Layout.fillWidth: true
                                onClicked: {
                                    root.authManager.requestEmailPasswordReset(emailResetEmail.text);
                                }
                            }
                            Text {
                                objectName: "emailResetRequestNotice"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.EmailRequest
                                    && root.authManager.recoveryNotice.length > 0
                                text: root.authManager.recoveryNotice
                                textFormat: Text.PlainText
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                            Text {
                                objectName: "emailResetRequestError"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.EmailRequest
                                    && root.authManager.recoveryError.length > 0
                                text: root.authManager.recoveryError
                                textFormat: Text.PlainText
                                color: Theme.dangerText
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                            DiscordTextField {
                                id: emailResetCode
                                objectName: "emailResetCodeField"
                                visible: root.authManager.emailResetCodeRequested
                                placeholderText: qsTr("8-digit email code")
                                maximumLength: 8
                                inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: emailResetPassword
                                objectName: "emailResetPasswordField"
                                visible: root.authManager.emailResetCodeRequested
                                placeholderText: qsTr("New password")
                                echoMode: TextInput.Password
                                maximumLength: root.authManager.passwordMaxBytes
                                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: emailResetPasswordConfirm
                                objectName: "emailResetPasswordConfirmField"
                                visible: root.authManager.emailResetCodeRequested
                                placeholderText: qsTr("Confirm new password")
                                echoMode: TextInput.Password
                                maximumLength: root.authManager.passwordMaxBytes
                                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "confirmEmailPasswordResetButton"
                                visible: root.authManager.emailResetCodeRequested
                                variant: "primary"
                                text: root.authManager.recoveryPending ? qsTr("Please wait…") : qsTr("Reset password")
                                enabled: emailResetEmail.text.trim().length > 0 && /^[0-9]{8}$/.test(emailResetCode.text)
                                    && root.authManager.canResetPassword(emailResetPassword.text)
                                    && emailResetPassword.text === emailResetPasswordConfirm.text
                                    && !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                                onClicked: root.authManager.confirmEmailPasswordReset(emailResetEmail.text,
                                    emailResetCode.text, emailResetPassword.text)
                            }
                            Text {
                                objectName: "passwordRecoveryNotice"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.EmailReset
                                    && root.authManager.recoveryNotice.length > 0
                                text: root.authManager.recoveryNotice
                                textFormat: Text.PlainText
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                            Text {
                                objectName: "passwordRecoveryError"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.EmailReset
                                    && root.authManager.recoveryError.length > 0
                                text: root.authManager.recoveryError
                                textFormat: Text.PlainText
                                color: Theme.dangerText
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                        }

                        ColumnLayout {
                            id: savedRecoveryForm
                            spacing: Theme.space8
                            Layout.fillWidth: true

                            DiscordTextField {
                                id: recoveryUsername
                                objectName: "recoveryUsernameField"
                                placeholderText: qsTr("Username")
                                maximumLength: root.authManager.usernameMaxLength
                                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: recoveryCode
                                objectName: "savedRecoveryCodeField"
                                placeholderText: qsTr("Recovery code")
                                maximumLength: 52
                                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            Text {
                                text: qsTr("32 characters")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: recoveryPassword
                                objectName: "recoveryPasswordField"
                                placeholderText: qsTr("New password")
                                echoMode: TextInput.Password
                                maximumLength: root.authManager.passwordMaxBytes
                                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: recoveryPasswordConfirm
                                objectName: "recoveryPasswordConfirmField"
                                placeholderText: qsTr("Confirm new password")
                                echoMode: TextInput.Password
                                maximumLength: root.authManager.passwordMaxBytes
                                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                enabled: !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                            }
                            DiscordButton {
                                objectName: "confirmRecoveryCodePasswordResetButton"
                                variant: "primary"
                                text: root.authManager.recoveryPending ? qsTr("Please wait…") : qsTr("Reset password")
                                readonly property string normalizedCode: recoveryCode.text.replace(/[ -]/g, "").toUpperCase()
                                enabled: recoveryUsername.text.trim().length > 0
                                    && /^(?:[A-Z2-7]{26}|[A-Z2-7]{32})$/.test(normalizedCode)
                                    && root.authManager.canResetPassword(recoveryPassword.text)
                                    && recoveryPassword.text === recoveryPasswordConfirm.text
                                    && !root.authManager.recoveryPending && !root.authManager.passwordResetComplete
                                Layout.fillWidth: true
                                onClicked: root.authManager.resetPasswordWithRecoveryCode(recoveryUsername.text,
                                    recoveryCode.text, recoveryPassword.text)
                            }
                            Text {
                                objectName: "recoveryCodeResetNotice"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.RecoveryCodeReset
                                    && root.authManager.recoveryNotice.length > 0
                                text: root.authManager.recoveryNotice
                                textFormat: Text.PlainText
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                            Text {
                                objectName: "recoveryCodeResetError"
                                visible: root.authManager.recoveryFeedbackScope === App.AuthManager.RecoveryCodeReset
                                    && root.authManager.recoveryError.length > 0
                                text: root.authManager.recoveryError
                                textFormat: Text.PlainText
                                color: Theme.dangerText
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                                Accessible.role: Accessible.AlertMessage
                            }
                        }
                    }
                }
            }
        }
    }

    Flickable {
        id: startupScroll
        objectName: "startupUpdateScreen"
        visible: root.updateGateActive
        anchors {
            fill: parent
            topMargin: width < Theme.dp(720) && (!Platform.isWeb || serverSelector.visible || updateButton.visible)
                ? serverSelector.y + serverSelector.height + Theme.space8 : 0
            bottomMargin: root.SafeArea.margins.bottom
        }
        contentWidth: width
        contentHeight: Math.max(height, startupCard.height + Theme.space32)
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        ScrollBar.vertical: DiscordScrollBar {
            policy: startupScroll.interactive ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        }

        Rectangle {
            id: startupCard
            objectName: "startupUpdateCard"
            width: Math.min(Theme.dp(512), Math.max(0, startupScroll.width - Theme.space32))
            height: startupContent.implicitHeight + 2 * Theme.space24
            x: (startupScroll.width - width) / 2
            y: Math.max(Theme.space16, (startupScroll.height - height) / 2)
            radius: Theme.radiusSurface
            color: Theme.bgPrimary

            readonly property int phase: root.updateManager.state
            readonly property bool required: root.updateManager.updateRequired
            readonly property bool checking: phase === App.UpdateState.Checking
                || phase === App.UpdateState.Idle && root.updateManager.startupPending
            readonly property bool retryPending: checking
                || phase === App.UpdateState.Error && root.updateManager.startupPending
            property bool retrying: false
            readonly property bool failed: phase === App.UpdateState.Error || retrying
            readonly property bool ready: phase === App.UpdateState.ReadyToApply
            readonly property bool manual: ready && !root.updateManager.canApply
            readonly property bool applying: phase === App.UpdateState.Applying
            readonly property bool downloading: phase === App.UpdateState.Downloading
            readonly property bool preparing: phase === App.UpdateState.Verifying || phase === App.UpdateState.Extracting
            readonly property bool showProgress: downloading || preparing || applying
            readonly property bool hasFolder: root.updateManager.downloadedUpdateDirectory.toString().startsWith("file:")
            readonly property bool hasManualDownload: root.updateManager.manualUpdateUrl.toString().startsWith("https://")
            readonly property bool showFallbackActions: required && (!root.updateManager.busy || retrying)
                && (failed || manual || phase === App.UpdateState.Disabled || phase === App.UpdateState.UpToDate
                    || phase === App.UpdateState.Idle && !checking)
            readonly property bool showManualLink: showFallbackActions && hasManualDownload
            readonly property bool canContinue: !required && !applying

            onRetryPendingChanged: {
                if (!retryPending)
                    retrying = false;
            }

            function primaryActionLabel(): string {
                if (ready) {
                    if (manual)
                        return hasFolder ? qsTr("Open folder")
                            : !required && hasManualDownload ? qsTr("Download manually") : "";
                    return Platform.isAndroid ? qsTranslate("UpdateSettingsPage", "Install update")
                                              : qsTranslate("UpdateSettingsPage", "Restart and install");
                }
                if (failed)
                    return qsTr("Retry");
                if (required && phase === App.UpdateState.UpdateAvailable)
                    return qsTr("Download and install");
                if (required && (phase === App.UpdateState.UpToDate || phase === App.UpdateState.Idle && !checking))
                    return qsTranslate("UpdateSettingsPage", "Check for updates");
                return "";
            }

            function runPrimaryAction() {
                if (phase === App.UpdateState.Error)
                    retrying = true;
                if (ready) {
                    if (manual && hasFolder)
                        Qt.openUrlExternally(root.updateManager.downloadedUpdateDirectory);
                    else if (manual && hasManualDownload && !required)
                        Qt.openUrlExternally(root.updateManager.manualUpdateUrl);
                    else if (!manual)
                        root.updateManager.applyAndRestart();
                } else if (required && (phase === App.UpdateState.UpdateAvailable
                           || failed && hasManualDownload && root.updateManager.latestVersion !== "")) {
                    root.updateManager.startRequiredUpdate();
                } else {
                    root.updateManager.retryStartup();
                }
                if (!retryPending)
                    retrying = false;
            }

            ColumnLayout {
                id: startupContent
                anchors {
                    left: parent.left
                    right: parent.right
                    top: parent.top
                    margins: Theme.space24
                }
                spacing: Theme.space16

                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: Theme.dp(48)
                    implicitHeight: implicitWidth
                    radius: Theme.radiusSurface
                    color: startupCard.failed ? Theme.dangerSoft
                        : startupCard.required || startupCard.manual ? Theme.yellowSoft : Theme.brandSoft
                    Accessible.ignored: true

                    Text {
                        anchors.centerIn: parent
                        visible: startupCard.failed || startupCard.required && !startupCard.checking && !startupCard.showProgress
                        text: "!"
                        color: startupCard.failed ? Theme.dangerText : Theme.yellow
                        font { pixelSize: Theme.fontXl; weight: Font.DemiBold }
                    }
                    IconBox {
                        anchors.centerIn: parent
                        visible: !startupCard.failed && !startupCard.checking
                                 && (!startupCard.required || startupCard.showProgress)
                        source: startupCard.applying || startupCard.preparing || startupCard.ready
                            ? "qrc:/icons/file.svg" : "qrc:/icons/download.svg"
                        size: Theme.space24
                        color: startupCard.manual ? Theme.yellow : Theme.linkText
                    }
                    BusyIndicator {
                        anchors.centerIn: parent
                        width: Theme.space24
                        height: width
                        visible: startupCard.checking && !startupCard.retrying
                        running: visible && root.windowVisible
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space8

                    Text {
                        objectName: "startupUpdateTitle"
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: Theme.textStrong
                        font { pixelSize: Theme.fontXl; weight: Font.DemiBold }
                        Accessible.role: Accessible.Heading
                        text: {
                            if (startupCard.applying)
                                return qsTr("Installing update");
                            if (startupCard.downloading)
                                return qsTr("Downloading update");
                            if (startupCard.preparing)
                                return qsTr("Preparing update");
                            if (startupCard.manual)
                                return qsTr("Install the update manually");
                            if (startupCard.ready)
                                return qsTr("Update ready to install");
                            if (startupCard.failed)
                                return qsTr("Could not update the client");
                            if (startupCard.required && !startupCard.checking)
                                return qsTr("Update the client to continue");
                            return qsTr("Checking for updates…");
                        }
                    }
                    Text {
                        objectName: "startupUpdateDescription"
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        text: {
                            if (startupCard.applying)
                                return qsTr("The package was verified. The client will restart automatically.");
                            if (startupCard.preparing)
                                return qsTr("Verifying and preparing the update package.");
                            if (startupCard.manual)
                                return qsTr("Install the downloaded package and open the client again.");
                            if (startupCard.failed && !startupCard.required)
                                return qsTr("You can sign in with your current version.");
                            if (startupCard.required && !startupCard.showProgress)
                                return qsTr("Sign-in requires version %1 or newer.").arg(root.updateManager.minimumVersion);
                            if (startupCard.ready)
                                return qsTr("Install the verified update to continue.");
                            if (startupCard.downloading)
                                return Platform.isAndroid ? qsTr("The update will be ready for the system installer.")
                                                          : qsTr("The client will restart after installation.");
                            return qsTr("Looking for a new version in the selected update channel.");
                        }
                    }
                }

                ColumnLayout {
                    visible: startupCard.showProgress
                    Layout.fillWidth: true
                    spacing: Theme.space8

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: Theme.textNormal
                            font.pixelSize: Theme.fontBody
                            text: root.updateManager.latestVersion === ""
                                ? root.updateManager.currentVersion
                                : qsTr("%1 → %2").arg(root.updateManager.currentVersion).arg(root.updateManager.latestVersion)
                        }
                        Text {
                            textFormat: Text.PlainText
                            visible: startupCard.downloading
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            text: qsTr("%1%").arg(Math.round(root.updateManager.downloadProgress * 100))
                        }
                    }
                    ProgressBar {
                        objectName: "startupUpdateProgress"
                        Layout.fillWidth: true
                        value: root.updateManager.downloadProgress
                        indeterminate: visible && !startupCard.downloading
                        palette.midlight: Theme.bgSelected
                        palette.dark: Theme.withContrast(Theme.brand, Theme.bgSelected)
                        Accessible.name: qsTr("Update progress")
                    }
                }

                ColumnLayout {
                    visible: startupCard.required && !startupCard.failed && !startupCard.showProgress
                             && !startupCard.manual && !root.updateManager.busy
                    Layout.fillWidth: true
                    spacing: Theme.space4
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        text: qsTr("Current version: %1").arg(root.updateManager.currentVersion)
                    }
                    Text {
                        visible: root.updateManager.latestVersion !== ""
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                        text: qsTr("Available version: %1").arg(root.updateManager.latestVersion)
                    }
                }

                GridLayout {
                    id: startupActions
                    readonly property real inlineWidth: startupPrimary.implicitWidth + startupSecondary.implicitWidth + columnSpacing
                    visible: startupPrimary.text !== "" || startupSecondary.text !== ""
                    columns: startupPrimary.text !== "" && startupSecondary.text !== ""
                        && inlineWidth <= startupContent.width ? 2 : 1
                    Layout.alignment: Qt.AlignHCenter
                    Layout.fillWidth: false
                    Layout.maximumWidth: startupContent.width
                    rowSpacing: Theme.space8
                    columnSpacing: Theme.space8

                    DiscordButton {
                        id: startupPrimary
                        objectName: "startupUpdatePrimaryButton"
                        visible: text !== ""
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        variant: startupCard.failed && startupCard.canContinue ? "neutral" : "primary"
                        text: startupCard.primaryActionLabel()
                        enabled: !startupCard.retrying
                        contentItem.opacity: startupCard.retrying ? 0 : 1
                        Accessible.description: startupCard.retrying ? qsTr("Checking for updates…") : ""
                        onClicked: startupCard.runPrimaryAction()

                        BusyIndicator {
                            objectName: "startupUpdateRetrySpinner"
                            anchors.centerIn: parent
                            width: Theme.space16
                            height: width
                            padding: 0
                            visible: startupCard.retrying
                            running: visible && root.windowVisible
                            palette.dark: Theme.textNormal
                            Accessible.ignored: true
                        }
                    }
                    DiscordButton {
                        id: startupSecondary
                        objectName: "startupUpdateContinueButton"
                        visible: text !== ""
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        variant: startupCard.failed && startupCard.canContinue ? "primary" : "neutral"
                        text: {
                            if (startupCard.showManualLink)
                                return qsTr("Download manually");
                            if (startupCard.showFallbackActions)
                                return qsTr("Update settings");
                            return startupCard.canContinue ? qsTr("Continue signing in") : "";
                        }
                        onClicked: {
                            if (startupCard.showManualLink)
                                Qt.openUrlExternally(root.updateManager.manualUpdateUrl);
                            else if (startupCard.showFallbackActions)
                                root.openUpdateSettings();
                            else
                                root.updateManager.continueStartup();
                        }
                    }
                }
            }
        }
    }

    Loader {
        id: updateDialogLoader
        active: false
        sourceComponent: DiscordDialog {
            objectName: "loginUpdateDialog"
            title: updateButton.updateTitle
            onClosed: updateDialogLoader.active = false
            headerCloseText: qsTr("Close")
            preferredWidth: Math.min(Theme.dp(640), Math.max(1, root.width - Theme.space32))
            constrainHeightToOverlay: true

            onAboutToShow: {
                if (root.updateManager.state === App.UpdateState.Idle && !root.updateManager.startupPending)
                    root.updateManager.checkForUpdates();
                root.updateManager.loadReleases();
            }

            contentItem: ScrollView {
                id: updateScroll
                clip: true
                contentWidth: availableWidth
                contentHeight: updatePanel.implicitHeight
                implicitHeight: contentHeight
                rightPadding: updateScrollBar.reservesSpace ? updateScrollBar.width + Theme.space8 : 0
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical: DiscordScrollBar {
                    id: updateScrollBar
                    parent: updateScroll
                    x: updateScroll.mirrored ? 0 : updateScroll.width - width
                    y: updateScroll.topPadding
                    height: updateScroll.availableHeight
                    policy: updateScroll.contentHeight > updateScroll.availableHeight
                        ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                }

                UpdatePanel {
                    id: updatePanel
                    updateManager: root.updateManager
                    showTitle: false
                    width: updateScroll.availableWidth
                }
            }
        }
    }

    IconButton {
        id: updateButton
        objectName: "loginUpdateButton"
        visible: root.updateManager.state !== App.UpdateState.Disabled
        width: height
        height: serverSelector.height
        restColor: Theme.bgTertiary
        icon.source: "qrc:/icons/download.svg"
        iconColor: (root.updateManager.state === App.UpdateState.UpdateAvailable
            || root.updateManager.state === App.UpdateState.ReadyToApply)
            ? Theme.link : Theme.textNormal
        readonly property string updateTitle: qsTranslate("UpdateSettingsPage", "Updates")
        Accessible.name: updateTitle
        Loader {
            active: updateButton.hovered && updateButton.updateTitle !== ""
            sourceComponent: PlainToolTip {
                parent: updateButton
                visible: true
                text: updateButton.updateTitle
            }
        }
        anchors {
            top: serverSelector.top
            right: serverSelector.visible ? serverSelector.left : root.right
            rightMargin: serverSelector.visible ? Theme.space8 : root.controlsRightMargin
        }
        onClicked: root.openUpdateSettings()
    }

    ConnectionServerSelector {
        id: serverSelector

        objectName: "loginConnectionServerBox"
        application: root.application
        visible: root.application?.serverSelectionAvailable ?? false
        compact: true
        width: height
        height: Platform.isMobile ? Theme.touchTarget : Theme.controlHeight
        anchors {
            top: root.top
            right: root.right
            topMargin: Theme.space16 + root.SafeArea.margins.top
            rightMargin: root.controlsRightMargin
        }
        popup.width: Math.min(Theme.dp(192), root.width - root.SafeArea.margins.left - anchors.rightMargin - Theme.space16)
        popup.x: serverSelector.width - serverSelector.popup.width
        ToolTip.text: qsTranslate("GeneralSettingsPage", "Connection server")
        ToolTip.visible: hovered && !popup.visible

        contentItem: Item {}
        indicator: RowLayout {
            anchors.centerIn: parent
            spacing: Theme.dp(3)

            Repeater {
                model: 3
                Rectangle {
                    required property int index
                    Layout.alignment: Qt.AlignBottom
                    implicitWidth: Theme.dp(3)
                    implicitHeight: Theme.dp(5 + 4 * index)
                    radius: Theme.dp(1)
                    color: Theme.textNormal
                }
            }
        }
    }
}
