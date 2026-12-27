import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Session"

    function test_homeDoesNotCreateDialogsOrMemberPanels() {
        const screen = load("MainScreen", {session: session, width: 1100, height: 700},
                            testCase.Window.contentItem);
        try {
            verify(waitForRendering(screen));
            verify(!screen.handleBack());
            for (const name of ["settingsDialog", "shareDialog", "serverMemberDialog", "inviteVoiceUnavailableDialog",
                                "clearGroupHistoryDialog", "groupConversationDialog", "serverMembersPanel", "groupMembersPanel"])
                compare(findChild(screen, name), null, name);
        } finally {
            screen.destroy();
        }
    }

    function test_inviteVoiceFailureUsesOneNeutralCloseModal() {
        const screen = load("MainScreen", {session: session, width: 1100, height: 700},
                            testCase.Window.contentItem);
        try {
            const message = "Could not connect to the voice channel. You joined the server and can choose another available channel.";
            session.inviteVoiceUnavailable(message);
            const dialog = child(screen, "inviteVoiceUnavailableDialog");
            verify(dialog !== null);
            tryCompare(dialog, "opened", true);
            compare(dialog.modal, true);
            compare(child(dialog, "inviteVoiceUnavailableMessage").text, message);
            compare(child(dialog, "inviteVoiceUnavailableMessage").textFormat, Text.PlainText);
            const close = child(dialog, "closeInviteVoiceUnavailableButton");
            compare(close.variant, "neutral");
            compare(dialog.rejectText, "");
            mouseClick(close);
            tryCompare(dialog, "opened", false);
            compare(session.joinVoiceChannelCalls, 0);
        } finally {
            screen.destroy();
        }
    }

    function test_directNicknameSelectionDoesNotOpenAConversation() {
        session.messages.fillConversations([
            { id: 7, displayName: "Bob " + "Long name ".repeat(8), status: "online", selected: false },
            { id: -9, groupId: 9, displayName: "Friends " + "Long group name ".repeat(8), status: "", selected: false }
        ]);
        const panel = load("DirectList", { width: 240, height: 300 }, testCase.Window.contentItem);
        const direct = signalSpy.createObject(testCase, { target: panel, signalName: "conversationRequested" });
        const groups = signalSpy.createObject(testCase, { target: panel, signalName: "groupRequested" });
        try {
            const list = child(panel, "directRows");
            tryVerify(() => list.itemAtIndex(1) !== null);
            const nickname = child(list.itemAtIndex(0), "directRowName");
            mousePress(nickname, 2, nickname.height / 2);
            mouseMove(nickname, Math.min(70, nickname.width - 2), nickname.height / 2, 30);
            mouseRelease(nickname, Math.min(70, nickname.width - 2), nickname.height / 2);
            verify(nickname.selectedText.length > 0);
            compare(direct.count, 0);
            nickname.deselect();
            mouseClick(nickname, 12, nickname.height / 2);
            compare(direct.count, 1);
            compare(direct.signalArguments[0][0], 7);
            mouseDoubleClickSequence(nickname, 24, nickname.height / 2);
            verify(direct.count >= 2);
            compare(nickname.selectedText, "");

            const groupName = child(list.itemAtIndex(1), "directRowName");
            mouseClick(groupName, 12, groupName.height / 2, Qt.RightButton);
            const menu = child(panel, "groupConversationMenu");
            tryCompare(menu, "opened", true);
            compare(menu.conversationId, 9);
            compare(groups.count, 0, "right-clicking a group name opens its menu without navigating");
        } finally {
            direct.destroy();
            groups.destroy();
            panel.destroy();
        }
    }

    function test_groupMemberNicknameOpensProfileOnFirstClickAndKeepsDragSelection() {
        session.messages.setGroupMembers([
            { id: 9, displayName: "Bob " + "Long name ".repeat(8), username: "bob", avatarUrl: "", mine: false }
        ]);
        const panel = load("GroupMembersPanel", {
            messages: session.messages, avatarTint: avatarTint, width: 240, height: 300
        }, testCase.Window.contentItem);
        const profiles = signalSpy.createObject(testCase, { target: panel, signalName: "memberProfileRequested" });
        try {
            const list = child(panel, "groupSidebarMembersList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const member = list.itemAtIndex(0);
            const nickname = child(member, "groupMemberName");
            mousePress(nickname, 2, nickname.height / 2);
            mouseMove(nickname, Math.min(70, nickname.width - 2), nickname.height / 2, 30);
            mouseRelease(nickname, Math.min(70, nickname.width - 2), nickname.height / 2);
            verify(nickname.selectedText.length > 0);
            compare(profiles.count, 0);
            nickname.deselect();
            mouseClick(nickname, 12, nickname.height / 2);
            compare(profiles.count, 1, "the first click release opens the profile");
            compare(profiles.signalArguments[0][0], 9);
            nickname.deselect();
            mouseDoubleClickSequence(nickname, 24, nickname.height / 2);
            verify(profiles.count >= 2, "a double click activates without waiting for the interval");
            compare(nickname.selectedText, "", "a double click does not select a word");
            const previousProfiles = profiles.count;
            mouseClick(member, Theme.space16 + Theme.space16, member.height / 2);
            compare(profiles.count, previousProfiles + 1, "the avatar keeps the original profile action");
        } finally {
            profiles.destroy();
            panel.destroy();
        }
    }

    function test_loginRejectsInvalidInputAndNormalizesUsername() {
        const screen = load("LoginScreen", {
            width: 700,
            height: 500
        });
        const username = child(screen, "usernameField");
        const password = child(screen, "passwordField");
        const submit = child(screen, "authSubmitButton");

        compare(submit.enabled, false);
        username.text = "   ";
        password.text = "secret";
        compare(submit.enabled, false);

        username.text = "  alice  ";
        password.text = "x";
        tryCompare(submit, "enabled", true);
        password.text = "secret";
        tryCompare(submit, "enabled", true);

        authManager.authPending = true;
        tryCompare(submit, "enabled", false);
        compare(submit.text, "Please wait…");
        authManager.authPending = false;
        tryCompare(submit, "enabled", true);
        submit.clicked();

        compare(authManager.loginCalls, 1);
        compare(authManager.lastUsername, "  alice  ");
        compare(authManager.lastPassword, "secret");
        compare(authManager.registrationCalls, 0);
        screen.destroy();
    }

    function test_loginCanDownloadAndInstallWithoutSigningIn() {
        updateManager.state = App.UpdateState.Disabled;
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        compare(findChild(screen, "loginUpdateDialog"), null);
        const entry = child(screen, "loginUpdateButton");
        verify(!entry.visible);
        updateManager.state = App.UpdateState.Idle;
        tryCompare(entry, "visible", true);
        mouseClick(entry);

        let dialog = child(screen, "loginUpdateDialog");
        let action = child(dialog, "updateActionButton");
        tryCompare(dialog, "opened", true);
        compare(updateManager.checkCount, 1);
        compare(updateManager.loadReleasesCount, 1);
        compare(updateManager.downloadCount, 0);
        compare(updateManager.applyCount, 0);
        updateManager.latestVersion = "1.2.0";
        updateManager.state = App.UpdateState.UpdateAvailable;
        compare(action.text, "Download 1.2.0");
        mouseClick(action);
        compare(updateManager.downloadCount, 1);

        updateManager.state = App.UpdateState.Downloading;
        updateManager.busy = true;
        updateManager.downloadProgress = 0.48;
        compare(action.text, "Downloading… 48%");
        verify(!action.enabled);
        mouseClick(child(dialog, "dialogHeaderCloseButton"));
        tryVerify(() => findChild(screen, "loginUpdateDialog") === null);
        mouseClick(entry);
        dialog = child(screen, "loginUpdateDialog");
        action = child(dialog, "updateActionButton");
        tryCompare(dialog, "opened", true);
        compare(action.text, "Downloading… 48%");
        compare(updateManager.checkCount, 1);
        compare(updateManager.loadReleasesCount, 2);

        updateManager.busy = false;
        updateManager.state = App.UpdateState.ReadyToApply;
        compare(action.text, "Downloaded");
        verify(!action.enabled);
        updateManager.canApply = true;
        compare(action.text, "Restart and install");
        mouseClick(action);
        compare(updateManager.applyCount, 1);
        compare(authManager.loginCalls, 0);
        screen.destroy();
    }

    function test_loginUpdatePickerSelectsBetaAndKeepsReleaseNotesVisible() {
        updateManager.releases = [
            { version: "1.2.0", channel: "stable", installed: false },
            { version: "1.2.1-rc.1", channel: "beta", installed: false }
        ];
        updateManager.releaseNotes = [
            { version: "1.2.0", channel: "stable", notes: "- Stable changes" },
            { version: "1.2.1-rc.1", channel: "beta", notes: "- Beta changes" }
        ];
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        try {
            mouseClick(child(screen, "loginUpdateButton"));
            const dialog = child(screen, "loginUpdateDialog");
            tryCompare(dialog, "opened", true);

            const track = child(dialog, "updateTrackBox");
            const releases = child(dialog, "releaseBox");
            const notesBox = child(dialog, "updateNotesBox");
            const notes = child(dialog, "releaseNotesList");
            verify(track.visible);
            verify(releases.visible);
            verify(notesBox.visible);
            compare(releases.count, 2);
            compare(notes.count, 1);
            compare(child(notes.itemAt(0), "updateNotes").text, "- Stable changes");

            track.currentIndex = 1;
            track.activated(1);
            compare(updateManager.track, "beta");
            compare(releases.count, 3);
            compare(notes.count, 2);
            compare(child(notes.itemAt(1), "updateNotes").text, "- Beta changes");

            releases.currentIndex = 2;
            releases.activated(2);
            compare(releases.currentText, "1.2.1-rc.1 (beta)");

            track.currentIndex = 0;
            track.activated(0);
            compare(updateManager.track, "stable");
            compare(releases.count, 2);
            compare(releases.currentIndex, 0);
            compare(notes.count, 1);

            track.currentIndex = 1;
            track.activated(1);
            compare(releases.count, 3);
            releases.currentIndex = 2;
            releases.activated(2);
            child(dialog, "updateActionButton").clicked();
            compare(updateManager.lastInstalled, "1.2.1-rc.1@beta");
        } finally {
            screen.destroy();
        }
    }

    function test_startupUpdateBlocksCredentialsOnlyWhileWaitingOrRequired() {
        updateManager.startupPending = true;
        updateManager.state = App.UpdateState.Downloading;
        updateManager.latestVersion = "1.2.0";
        updateManager.downloadProgress = 0.42;
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        try {
            const status = child(screen, "startupUpdateScreen");
            const form = child(screen, "authScroll");
            const continueButton = child(screen, "startupUpdateContinueButton");
            const primary = child(screen, "startupUpdatePrimaryButton");
            const submit = child(screen, "authSubmitButton");
            child(screen, "usernameField").text = "alice";
            child(screen, "passwordField").text = "secret";
            verify(status.visible);
            verify(!form.visible);
            verify(!submit.enabled);
            compare(child(screen, "startupUpdateProgress").value, 0.42);
            verify(continueButton.visible);

            updateManager.state = App.UpdateState.Error;
            compare(primary.text, "Retry");
            verify(waitForPolish(primary.parent.parent));
            mouseClick(primary);
            compare(updateManager.retryStartupCount, 1);
            mouseClick(continueButton);
            tryCompare(form, "visible", true);
            verify(submit.enabled);
            compare(updateManager.continueStartupCount, 1);

            updateManager.minimumVersion = "1.1.0";
            updateManager.updateRequired = true;
            updateManager.state = App.UpdateState.UpdateAvailable;
            verify(status.visible);
            verify(!form.visible);
            verify(!submit.enabled);
            verify(!continueButton.visible);
            compare(primary.text, "Download and install");
            verify(waitForPolish(primary.parent.parent));
            mouseClick(primary);
            compare(updateManager.requiredUpdateCount, 1);

            updateManager.manualUpdateUrl = "https://updates.example.test/driscord";
            updateManager.state = App.UpdateState.Error;
            verify(continueButton.visible);
            compare(continueButton.text, "Download manually");
            verify(waitForPolish(primary.parent.parent));
            mouseClick(primary);
            compare(updateManager.requiredUpdateCount, 2);
            compare(updateManager.retryStartupCount, 1);
            updateManager.latestVersion = "";
            mouseClick(primary);
            compare(updateManager.requiredUpdateCount, 2);
            compare(updateManager.retryStartupCount, 2);

            mouseClick(child(screen, "loginUpdateButton"));
            const dialog = child(screen, "loginUpdateDialog");
            tryCompare(dialog, "opened", true);
            const automatic = child(dialog, "automaticUpdatesCheckBox");
            verify(automatic.checked);
            mouseClick(automatic);
            tryCompare(updateManager, "automaticUpdates", false);
            verify(status.visible);
            verify(!submit.enabled);
            compare(authManager.loginCalls, 0);
        } finally {
            screen.destroy();
        }
    }

    function test_requiredUpdateActionsStayCenteredWhenTheCardResizes() {
        updateManager.updateRequired = true;
        updateManager.minimumVersion = "99.0.0";
        updateManager.state = App.UpdateState.Error;
        const previousLanguage = languageSettings.language;
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        try {
            languageSettings.language = "ru";
            const card = child(screen, "startupUpdateCard");
            const primary = child(card, "startupUpdatePrimaryButton");
            const secondary = child(card, "startupUpdateContinueButton");
            const actions = primary.parent;
            const centered = () => Math.abs(actions.mapToItem(card, actions.width / 2, 0).x - card.width / 2) < 1;
            const bottomPaddingFits = () =>
                Math.abs(card.height - actions.mapToItem(card, 0, actions.height).y - Theme.space24) < 1;

            compare(child(card, "startupUpdateDescription").text, "Для входа нужна версия 99.0.0 или новее.");
            compare(primary.text, "Повторить");
            compare(secondary.text, "Настройки обновлений");
            tryVerify(() => centered() && bottomPaddingFits() && primary.width > 0
                && secondary.x >= primary.x + primary.width && secondary.y === primary.y);
            mouseClick(secondary);
            const dialog = child(screen, "loginUpdateDialog");
            tryCompare(dialog, "opened", true);
            dialog.close();
            tryVerify(() => findChild(screen, "loginUpdateDialog") === null);

            screen.width = 320;
            tryVerify(() => centered() && bottomPaddingFits()
                && primary.x === secondary.x && secondary.y >= primary.y + primary.height
                && primary.width >= primary.implicitWidth - 1 && secondary.width >= secondary.implicitWidth - 1);

            screen.width = 700;
            updateManager.state = App.UpdateState.UpToDate;
            compare(primary.text, "Проверить обновления");
            tryVerify(() => centered() && bottomPaddingFits()
                && secondary.x >= primary.x + primary.width && secondary.y === primary.y);

            updateManager.state = App.UpdateState.UpdateAvailable;
            compare(primary.text, "Скачать и установить");
            verify(!secondary.visible);
            tryVerify(() => centered() && bottomPaddingFits()
                && Math.abs(primary.mapToItem(card, primary.width / 2, 0).x - card.width / 2) < 1
                && Math.abs(primary.width - primary.implicitWidth) < 1);
        } finally {
            screen.destroy();
            languageSettings.language = previousLanguage;
        }
    }

    function test_startupUpdateRetryKeepsTheCardAndActionInPlace_data() {
        return [{tag: "wide", width: 700}, {tag: "narrow", width: 320}];
    }

    function test_startupUpdateRetryKeepsTheCardAndActionInPlace(data) {
        updateManager.updateRequired = true;
        updateManager.minimumVersion = "99.0.0";
        updateManager.manualUpdateUrl = "https://example.invalid/download";
        updateManager.state = App.UpdateState.Error;
        const screen = load("LoginScreen", {width: data.width, height: 500}, testCase.Window.contentItem);
        const markCompatibilityPending = () => updateManager.startupPending = true;
        updateManager.requestsChanged.connect(markCompatibilityPending);
        try {
            const card = child(screen, "startupUpdateCard");
            const title = child(card, "startupUpdateTitle");
            const primary = child(card, "startupUpdatePrimaryButton");
            const secondary = child(card, "startupUpdateContinueButton");
            const geometry = () => [card.height, card.y, primary.width, primary.height,
                                   primary.mapToItem(card, 0, 0).y, secondary.mapToItem(card, 0, 0).y];
            tryVerify(() => primary.visible && primary.width > 0 && secondary.visible);
            waitForPolish(card);
            testCase.Window.window.update();
            verify(waitForRendering(card));
            const before = geometry();
            const errorTitle = title.text;
            const retryText = primary.text;

            mouseClick(primary);
            verify(updateManager.startupPending);
            updateManager.state = App.UpdateState.Checking;
            updateManager.busy = true;
            waitForPolish(card);
            testCase.Window.window.update();
            verify(waitForRendering(card));
            compare(geometry(), before, "the card and its buttons stay in place during retry");
            compare(title.text, errorTitle);
            compare(primary.text, retryText);
            verify(!primary.enabled);
            verify(secondary.visible);
            const spinner = child(primary, "startupUpdateRetrySpinner");
            verify(spinner.visible && spinner.running);

            updateManager.busy = false;
            updateManager.startupPending = false;
            updateManager.state = App.UpdateState.Error;
            tryCompare(primary, "enabled", true);
            verify(!spinner.visible);
            compare(geometry(), before);

            mouseClick(primary);
            updateManager.state = App.UpdateState.Downloading;
            updateManager.downloadProgress = 0.54;
            updateManager.busy = true;
            verify(!spinner.visible);
            const progress = child(card, "startupUpdateProgress");
            verify(progress.visible);
            compare(progress.value, 0.54);
            compare(progress.palette.dark, Theme.withContrast(Theme.brand, progress.palette.midlight));
            verify(!Qt.colorEqual(progress.palette.dark, progress.palette.midlight));
        } finally {
            updateManager.requestsChanged.disconnect(markCompatibilityPending);
            screen.destroy();
        }
    }

    function test_passwordRecoveryOffersEmailAndSavedCodePaths() {
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        try {
            compare(findChild(screen, "passwordRecoveryDialog"), null);
            const forgot = child(screen, "forgotPasswordButton");
            mouseClick(forgot);
            let dialog = child(screen, "passwordRecoveryDialog");
            tryCompare(dialog, "opened", true);
            const initialHeight = dialog.height;

            const email = child(dialog, "emailResetEmailField");
            email.text = "alice@example.test";
            child(dialog, "requestEmailResetCodeButton").clicked();
            tryCompare(authManager, "emailResetCodeRequested", true);
            const methods = child(dialog, "passwordRecoveryMethods");
            const requestButton = child(dialog, "requestEmailResetCodeButton");
            const requestNotice = child(dialog, "emailResetRequestNotice");
            const code = child(dialog, "emailResetCodeField");
            tryVerify(() => dialog.height > initialHeight);
            tryCompare(requestNotice, "visible", true);
            tryVerify(() => requestNotice.mapToItem(screen, 0, 0).y >= requestButton.mapToItem(screen, 0, requestButton.height).y,
                      5000, "email delivery feedback stays under its request button");
            compare(requestButton.enabled, false, "cooldown disables another email request");
            compare(requestButton.text.indexOf("60") >= 0, true, "cooldown shows remaining seconds");
            compare(code.visible, true, "the code field stays visible during cooldown");
            compare(code.enabled, true, "the code field stays editable during cooldown");
            methods.currentIndex = 1;
            tryCompare(requestNotice, "visible", false);
            verify(authManager.emailResetCodeRequested, "switching methods keeps the email code stage");
            methods.currentIndex = 0;
            tryCompare(requestNotice, "visible", true);
            const password = child(dialog, "emailResetPasswordField");
            const confirmPassword = child(dialog, "emailResetPasswordConfirmField");
            code.text = "12345678";
            password.text = "new-password";
            confirmPassword.text = "new-password";
            authManager.emailResetCooldownSeconds = 0;
            verify(requestButton.enabled, "resend becomes available when cooldown expires");
            verify(code.visible, "code entry stays available after cooldown expires");
            authManager.holdEmailResetRequest = true;
            requestButton.clicked();
            tryCompare(authManager, "recoveryPending", true);
            compare(code.text, "12345678", "resending keeps the entered code in place");
            verify(code.visible, "resending keeps the code stage visible");
            verify(code.enabled, "code entry remains available while a resend is pending");
            verify(requestNotice.visible, "email feedback stays with the request while pending");
            authManager.completeEmailResetRequest();
            tryCompare(authManager, "recoveryPending", false);
            compare(code.text, "12345678", "a resend response keeps the entered code in place");
            const emailReset = child(dialog, "confirmEmailPasswordResetButton");
            verify(emailReset.enabled);
            emailReset.clicked();
            tryCompare(authManager, "passwordResetComplete", true);
            verify(!methods.enabled, "the completed reset keeps its success notice visible");
            const emailResetNotice = child(dialog, "passwordRecoveryNotice");
            verify(emailResetNotice.visible);
            tryVerify(() => emailResetNotice.mapToItem(screen, 0, 0).y >= emailReset.mapToItem(screen, 0, emailReset.height).y,
                      5000, "reset result stays under the reset button");
            verify(emailResetNotice.text.indexOf("Sign in") >= 0);
            compare(authManager.loginCalls, 0, "reset does not sign in automatically");

            const closeRecovery = child(dialog, "dialogHeaderCloseButton");
            verify(closeRecovery.visible);
            compare(code.text, "", "successful recovery clears the email code");
            compare(password.text, "", "successful recovery clears the new password");
            mouseClick(closeRecovery);
            tryVerify(() => findChild(screen, "passwordRecoveryDialog") === null);
            mouseClick(forgot);
            dialog = child(screen, "passwordRecoveryDialog");
            tryCompare(dialog, "opened", true);
            child(dialog, "passwordRecoveryMethods").currentIndex = 1;
            verify(!child(dialog, "emailResetRequestNotice").visible,
                   "email delivery feedback is hidden on the saved-code tab");
            const username = child(dialog, "recoveryUsernameField");
            const recoveryCode = child(dialog, "savedRecoveryCodeField");
            const recoveryPassword = child(dialog, "recoveryPasswordField");
            const recoveryPasswordConfirm = child(dialog, "recoveryPasswordConfirmField");
            username.text = "alice";
            recoveryCode.text = "A".repeat(32);
            recoveryPassword.text = "new-password";
            recoveryPasswordConfirm.text = "new-password";
            const recoveryReset = child(dialog, "confirmRecoveryCodePasswordResetButton");
            verify(recoveryReset.enabled);
            recoveryCode.text = "A".repeat(26);
            verify(recoveryReset.enabled, "previously issued 26-character recovery codes remain accepted");
            recoveryCode.text = "A".repeat(32);
            recoveryReset.clicked();
            tryCompare(authManager, "passwordResetComplete", true);
            updateManager.updateRequired = true;
            tryVerify(() => findChild(screen, "passwordRecoveryDialog") === null);
            compare(authManager.passwordResetComplete, false);
        } finally {
            screen.destroy();
        }
    }

    function test_longErrorBannerWrapsWithoutClipping() {
        const banner = load("Banner", {width: 320, objectName: "testErrorBanner",
                            text: "Could not upload the file: the file is too large for this server. Choose a smaller file and try again.",
                            color: Theme.red}, testCase.Window.contentItem);
        waitForRendering(banner);
        const message = child(banner, "testErrorBannerText");
        verify(message.lineCount > 1);
        verify(banner.height >= message.height + Theme.space16);
        compare(message.textFormat, Text.PlainText);
        verify(message.x >= Theme.space16);
        verify(message.x + message.width <= banner.width - Theme.space16);
        banner.destroy();
    }

    function test_loginFailureStaysBesideTheFormAndKeepsInput() {
        const screen = load("LoginScreen", {width: 700, height: 500}, testCase.Window.contentItem);
        const username = child(screen, "usernameField");
        const password = child(screen, "passwordField");
        const scroll = child(screen, "authScroll");
        const card = child(screen, "authCard");
        const forgotPassword = child(screen, "forgotPasswordButton");
        username.text = "alice";
        password.text = "wrong";
        authManager.formError = "Wrong username or password.";
        const error = child(screen, "authFormError");
        tryCompare(error, "visible", true);
        waitForPolish(screen);
        compare(error.text, authManager.formError);
        compare(error.textFormat, Text.PlainText);
        compare(password.Accessible.description, error.text);
        compare(username.text, "alice");
        compare(password.text, "wrong");
        tryVerify(() => error.mapToItem(screen, 0, 0).y > password.mapToItem(screen, 0, password.height).y);
        verify(error.mapToItem(screen, 0, error.height).y <= child(screen, "authSubmitButton").mapToItem(screen, 0, 0).y);
        compare(card.height - forgotPassword.mapToItem(card, 0, forgotPassword.height).y, Theme.space16);
        compare(scroll.interactive, false);

        screen.height = card.height - Theme.space32;
        tryCompare(scroll, "interactive", true);
        tryVerify(() => card.mapToItem(scroll, 0, 0).y >= Theme.space16);
        mouseWheel(scroll, scroll.width / 2, scroll.height / 2, 0, -360);
        tryVerify(() => card.mapToItem(scroll, 0, card.height).y <= scroll.height);
        screen.height = 500;
        tryCompare(scroll, "contentY", 0);
        compare(scroll.interactive, false);

        password.forceActiveFocus();
        password.cursorPosition = password.text.length;
        keyClick(Qt.Key_Backspace);
        tryCompare(error, "visible", false);
        screen.destroy();
    }

    function test_registrationValidatesEmailAndBcryptByteLimit() {
        const screen = load("LoginScreen", {
            width: 700,
            height: 500
        });
        const tabs = child(screen, "authModeTabs");
        const username = child(screen, "usernameField");
        const email = child(screen, "emailField");
        const password = child(screen, "passwordField");
        const submit = child(screen, "authSubmitButton");

        tabs.currentIndex = 1;
        tryCompare(screen, "isLogin", false);

        username.text = "new-user";
        password.text = "secret";
        compare(submit.enabled, true, "registration works without an invite");
        email.text = "not-an-email";
        compare(submit.enabled, false);

        email.text = "  user@example.test  ";
        tryCompare(submit, "enabled", true);

        password.text = "😀".repeat(19);
        compare(submit.enabled, false);

        password.text = "secret";
        tryCompare(submit, "enabled", true);
        submit.clicked();

        compare(authManager.registrationCalls, 1);
        compare(authManager.lastUsername, "new-user");
        compare(authManager.lastEmail, "  user@example.test  ");
        compare(authManager.lastPassword, "secret");
        compare(authManager.lastInvite, "");
        screen.destroy();
    }

    function test_registrationPromptsForInviteOnlyAfterDailyLimit() {
        const screen = load("LoginScreen", {width: 360, height: 410}, testCase.Window.contentItem);
        const tabs = child(screen, "authModeTabs");
        const invite = child(screen, "inviteField");
        const submit = child(screen, "authSubmitButton");
        try {
            tabs.currentIndex = 1;
            child(screen, "usernameField").text = "new-user";
            child(screen, "emailField").text = "user@example.test";
            child(screen, "passwordField").text = "secret";
            verify(!invite.visible);
            submit.clicked();
            compare(authManager.lastInvite, "");
            authManager.formError = "Choose another username.";
            verify(!invite.visible);

            authManager.formError = "Daily limit reached. Enter an invite code.";
            authManager.registrationInviteRequired();
            tryCompare(invite, "visible", true);
            tryCompare(invite, "activeFocus", true);
            compare(invite.Accessible.description, authManager.formError);
            verify(!submit.enabled);
            invite.text = "  ";
            verify(!submit.enabled);
            invite.text = "INVITE";
            tryCompare(submit, "enabled", true);
            keyClick(Qt.Key_Return);
            tryCompare(authManager, "registrationCalls", 2);
            compare(authManager.lastUsername, "new-user");
            compare(authManager.lastEmail, "user@example.test");
            compare(authManager.lastPassword, "secret");
            compare(authManager.lastInvite, "INVITE");
            authManager.formError = "Invalid invite.";
            verify(invite.visible);
            compare(invite.text, "INVITE");

            tabs.currentIndex = 0;
            verify(!invite.visible);
            compare(invite.text, "");
            tabs.currentIndex = 1;
            verify(!invite.visible);
            verify(submit.enabled);
        } finally {
            screen.destroy();
        }
    }

    function test_registrationExplainsWhySubmitIsDisabled() {
        const screen = load("LoginScreen", {
            width: 700,
            height: 500
        }, testCase.Window.contentItem);
        const username = child(screen, "usernameField");
        const email = child(screen, "emailField");
        const password = child(screen, "passwordField");
        const hint = child(screen, "authHint");
        const submit = child(screen, "authSubmitButton");

        compare(hint.visible, false);

        password.text = "abc";
        compare(hint.visible, false, "a short password is fine for logging in");
        child(screen, "authModeTabs").currentIndex = 1;
        tryCompare(screen, "isLogin", false);
        verify(password.placeholderText.indexOf("6") !== -1);
        compare(hint.text, "The password must be at least 6 characters.");
        compare(hint.visible, true);

        username.text = "   ";
        compare(hint.text, "The username cannot be blank.");
        username.text = "alice";
        email.text = "alice@localhost";
        compare(hint.text, "Enter a valid email address.");
        email.text = "alice@example.test";
        password.text = "😀".repeat(19);
        compare(hint.text, "The password is too long: at most 72 bytes.");
        compare(submit.enabled, false);

        password.text = "secret";
        compare(hint.visible, false);
        compare(submit.enabled, true);
        screen.destroy();
    }

    function test_loginTabsAreThemed() {
        const screen = load("LoginScreen", { width: 700, height: 500 },
                            testCase.Window.contentItem)
        const login = child(screen, "loginTab")
        const register = child(screen, "registerTab")
        verify(Qt.colorEqual(login.contentItem.color, Theme.textStrong))
        verify(Qt.colorEqual(register.contentItem.color, Theme.textMuted))
        verify(Qt.colorEqual(child(login, "tabUnderline").color, Theme.brand))
        verify(Qt.colorEqual(child(register, "tabUnderline").color, Theme.divider))

        child(screen, "authModeTabs").currentIndex = 1
        verify(Qt.colorEqual(register.contentItem.color, Theme.textStrong))
        verify(Qt.colorEqual(child(register, "tabUnderline").color, Theme.brand))
        screen.destroy()
    }

    function test_leftClickWhileTileMenuIsOpenOnlyClosesTheMenu() {
        connectedCall([{ key: "p1", label: "Bob" }], ["p1"])
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        const panel = child(screen, "contentPanel")
        const grid = child(screen, "tileGrid")
        tryVerify(() => grid.itemAt(2) !== null)
        waitForRendering(screen)

        mouseClick(grid.itemAt(0), 20, 20, Qt.RightButton)
        const menu = child(panel, "participantMenu")
        tryCompare(menu, "opened", true)
        mouseClick(grid.itemAt(2), 20, 20, Qt.LeftButton)
        tryCompare(menu, "visible", false)
        compare(call.focusKey, "")
        verify(findChild(panel, "expandedTile") === null)
        mouseClick(grid.itemAt(2), 20, 20, Qt.LeftButton)
        tryVerify(() => findChild(panel, "expandedTile")?.kind === App.TileKind.Stream)
        screen.destroy()
    }

    function test_serverAndChannelAcceptClicks() {
        profile.displayName = "Alice"
        directory.servers = [{ id: 1, name: "Team" }, { id: 2, name: "Other" }]
        directory.selectedServerId = 1
        directory.voiceChannels = [{ id: 5, name: "General" }]
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        const channel = child(screen, "voiceChannelRow")
        const channelPoint = channel.mapToItem(screen, channel.width / 2, channel.height / 2)
        mouseClick(screen, channelPoint.x, channelPoint.y)
        compare(session.joinVoiceChannelCalls, 1)
        compare(session.lastJoinedServerId, 1)
        compare(session.lastJoinedChannelId, 5)
        compare(directory.selectedChannelId, 5)
        const server = child(screen, "serverRepeater").itemAt(1)
        const serverPoint = server.mapToItem(screen, server.width / 2, server.height / 2)
        mouseClick(screen, serverPoint.x, serverPoint.y)
        compare(directory.selectServerCalls, 1)
        compare(directory.selectedServerId, 2)
        compare(directory.selectedChannelId, -1)
        screen.destroy()
    }

    function test_serverColumnOpensCreateAndJoinDialogs() {
        profile.displayName = "Alice"
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)

        mouseClick(child(screen, "addServerButton"))
        tryVerify(() => findChild(screen, "createServerDialog") !== null)
        const create = child(screen, "createServerDialog")
        tryCompare(create, "opened", true)
        create.close()
        tryCompare(create, "visible", false)

        const joinButton = child(screen, "joinServerButton")
        mouseMove(joinButton)
        mouseClick(joinButton)
        tryVerify(() => findChild(screen, "joinByInviteDialog") !== null)
        tryCompare(child(screen, "joinByInviteDialog"), "opened", true)
        screen.destroy()
    }

    function test_mainScreenFollowsTheVoiceSession() {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/)
        profile.displayName = "Alice"
        directory.servers = [{ id: 1, name: "Team" }, { id: 2, name: "Other" }]
        directory.selectedServerId = 1
        directory.selectedServerName = "Team"
        directory.voiceChannels = [{ id: 5, name: "General" }]
        const started = session.startCall(1, 5)
        started.serverName = "Team"
        started.channelName = "General"
        started.state = App.Call.Connected
        started.setRow({ key: "me", label: "Alice", isYou: true })
        started.setRow({ key: "p1", label: "Bob", streaming: true })

        const screen = load("MainScreen", { session: session, width: 1100, height: 700 })
        const panel = child(screen, "contentPanel")
        const grid = child(screen, "tileGrid")
        const tileKeys = () => {
            const keys = []
            for (let i = 0; i < grid.count; ++i) {
                const tile = grid.itemAt(i)
                keys.push(tile ? (tile.kind === App.TileKind.Stream ? "stream:" : "peer:") + tile.label : "")
            }
            return keys.join(",")
        }
        tryVerify(() => tileKeys() === "peer:Alice,peer:Bob,stream:Bob", 1000, tileKeys())
        compare(child(screen, "voiceLocation").text, "Team / General")
        const settings = screen.ensureSettingsDialog()
        compare(settings.inCall, true)

        started.setRow({ key: "me", label: "Alice A" })
        tryVerify(() => grid.itemAt(0).label === "Alice A")

        directory.selectedServerId = 2
        directory.selectedServerName = "Other"
        directory.voiceChannels = [{ id: 7, name: "Lobby" }]
        compare(child(screen, "voiceLocation").text, "Team / General")
        compare(grid.count, 3)

        started.setStats({ rttHistory: [{ t: 1, rtt: 30 }, { t: 2, rtt: -1 }, { t: 3, rtt: 45 }] })
        child(screen, "voiceStatsButton").clicked(null)
        const stats = child(screen, "voiceStatsPopup")
        tryCompare(stats, "opened", true)
        stats.close()

        started.toggleFocus(App.TileKind.Stream, "p1")
        tryCompare(started, "joinStreamCalls", 1)
        compare(panel.view.enlarged, true)
        started.setRow({ key: "p1", streaming: false })
        tryCompare(started, "focusEnded", true)
        compare(panel.view.enlarged, true)
        compare(child(panel, "expandedTile").ended, true)
        started.clearFocus()
        compare(panel.view.enlarged, false)

        session.endCall()
        compare(panel.view, null)
        compare(settings.inCall, false)
        tryVerify(() => findChild(screen, "voiceStatusBanner") === null)
        tryVerify(() => findChild(screen, "tileGrid") === null)

        screen.openUpdateSettings()
        tryCompare(settings, "opened", true)
        compare(settings.currentPage, settings.advancedPage)
        settings.close()
        screen.destroy()
    }

    function test_selfPanelTogglesOurVoice() {
        const panel = load("SelfPanel", { profile: profile, inCall: false, width: 240, height: 52 },
                           testCase.Window.contentItem)
        const mute = child(panel, "selfMuteButton")
        const deafen = child(panel, "selfDeafenButton")
        compare(mute.visible, true)
        compare(deafen.visible, true)
        compare(mute.enabled, true)
        compare(deafen.enabled, true)
        compare(mute.muted, false)
        compare(deafen.deafened, false)

        mute.clicked()
        compare(audio.toggleMuteCalls, 1)
        compare(mute.muted, true)
        compare(deafen.deafened, false)
        deafen.clicked()
        compare(audio.toggleDeafenCalls, 1)
        compare(mute.muted, true)
        compare(deafen.deafened, true)
        deafen.clicked()
        compare(audio.voice, App.VoiceMode.Muted)
        panel.inCall = true
        compare(mute.visible, true)
        compare(mute.muted, true)
        panel.inCall = false
        compare(mute.visible, true)
        compare(deafen.visible, true)
        compare(mute.muted, true)

        audio.voice = App.VoiceMode.Active
        compare(mute.muted, false)
        compare(deafen.deafened, false)

        // The microphone test deafens us in the call, as the room shows.
        audio.startMicrophoneTest()
        tryVerify(() => deafen.deafened && mute.muted)
        verify(Qt.colorEqual(mute.iconColor, Theme.red))
        audio.stopMicrophoneTest()
        tryVerify(() => !deafen.deafened && !mute.muted)
        panel.destroy()
    }

    function test_selfPanelShowsTheProfile() {
        profile.displayName = "Alice"
        const panel = load("SelfPanel", { profile: profile, inCall: false, width: 240, height: 52 })
        compare(panel.selfName, "Alice")
        profile.displayName = "Al"
        profile.avatarUrl = avatar("red")
        compare(panel.selfName, "Al")
        compare(panel.selfAvatarUrl, profile.avatarUrl)
        panel.destroy()
    }

    function test_selfProfileMenuShowsCosmeticsAndOpensProfileAppearance() {
        const previousCatalog = Theme.catalog
        const catalog = application.appearance.catalog
        Theme.catalog = catalog
        profile.displayName = "Alice"
        profile.username = "alice"
        profile.avatarFrame = catalog.avatarFrames[0].id
        profile.displayNameStyle = catalog.displayNameStyles[0].id
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        try {
            const panel = child(screen, "selfPanel")
            const name = child(panel, "selfPanelName")
            compare(name.text, "Alice")
            compare(name.decoration.style, catalog.displayNameStyles[0].style)
            compare(name.decoration.font, catalog.displayNameStyles[0].font)
            verify(name.compactDecoration)
            compare(child(panel, "selfPanelAvatar").decoration, profile.avatarFrame)
            profile.displayNameColor = "#41CDA7"
            tryVerify(() => Qt.colorEqual(name.decoration.color, profile.displayNameColor))

            const opener = child(panel, "selfStatusButton")
            verify(waitForRendering(screen))
            tryVerify(() => opener.visible && opener.width > 0 && opener.height > 0)
            mouseClick(opener)
            const menu = child(panel, "selfProfileMenu")
            tryCompare(menu, "opened", true)
            compare(child(menu, "selfProfileUsername").text, "@alice")
            compare(child(menu, "selfProfileName").decoration.style, catalog.displayNameStyles[0].style)
            verify(child(menu, "selfProfileCopyIdButton").enabled)

            const settings = screen.ensureSettingsDialog()
            settings.currentPage = settings.sectionIds.indexOf("appearance")
            mouseClick(child(menu, "selfProfileEditButton"))
            tryCompare(menu, "visible", false)
            tryCompare(settings, "opened", true)
            compare(settings.currentPage, settings.profileAppearancePage)
            verify(child(settings, "profileChooseBannerButton").visible)
        } finally {
            screen.destroy()
            Theme.catalog = previousCatalog
        }
    }

    function openSelfStatusMenu(panel) {
        const profileMenu = child(panel, "selfProfileMenu")
        child(panel, "selfStatusButton").clicked()
        tryCompare(profileMenu, "opened", true)
        child(profileMenu, "selfProfileStatusButton").clicked()
        tryCompare(child(panel, "selfStatusMenu"), "opened", true)
    }

    function test_selfPanelChoosesAnAccountStatusAndShowsDisconnection() {
        profile.displayName = "Alice"
        const panel = load("SelfPanel", { profile: profile, inCall: false, width: 240, height: 52, y: 500 },
                           testCase.Window.contentItem)
        const label = child(panel, "selfStatusLabel")
        const menu = child(panel, "selfStatusMenu")
        const online = child(panel, "selfOnlineStatusChoice")
        const invisible = child(panel, "selfInvisibleStatusChoice")
        const dnd = child(panel, "selfDoNotDisturbStatusChoice")
        compare(label.text, "Online")
        openSelfStatusMenu(panel)
        compare(online.checked, true)
        invisible.clicked()
        compare(profile.lastStatus, "invisible")
        compare(label.text, "Invisible")
        compare(profile.statusPreference, "invisible")
        tryCompare(menu, "opened", false)

        profile.status = "offline"
        compare(label.text, "Offline")
        openSelfStatusMenu(panel)
        compare(invisible.checked, true, "the saved status preference survives disconnection")
        online.clicked()
        compare(profile.lastStatus, "online")
        compare(label.text, "Online")
        openSelfStatusMenu(panel)
        dnd.clicked()
        compare(profile.lastStatus, "dnd")
        compare(profile.doNotDisturb, true)
        compare(label.text, "Do not disturb")
        profile.statusSaving = true
        compare(child(panel, "selfProfileStatusButton").enabled, false)
        panel.destroy()
    }

    function test_legacyApiDoesNotOfferUnsupportedStatusChanges() {
        profile.statusAvailable = false
        profile.status = "unknown"
        const panel = load("SelfPanel", { profile: profile, inCall: false, width: 240, height: 52 })
        compare(child(panel, "selfStatusButton").enabled, true)
        compare(child(panel, "selfStatusLabel").text, "Status unavailable")
        compare(child(panel, "selfProfileStatusButton").enabled, false)
        compare(child(panel, "selfInvisibleStatusChoice").enabled, false)
        compare(child(panel, "selfDoNotDisturbStatusChoice").enabled, false)
        panel.destroy()
    }


    function test_shortcutsFollowTheKeybinds() {
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        keyClick(Qt.Key_M, Qt.ControlModifier | Qt.ShiftModifier)
        tryCompare(audio, "toggleMuteCalls", 1)
        keyClick(Qt.Key_D, Qt.ControlModifier | Qt.ShiftModifier)
        compare(audio.toggleDeafenCalls, 0)

        const deafenScanCode = keybinds.globalShortcutsSupported ? 0x20 : 0
        verify(keybinds.record(App.Keybinds.ToggleDeafen, Qt.Key_D,
                               Qt.ControlModifier | Qt.ShiftModifier, deafenScanCode))
        connectedCall([])
        keyClick(Qt.Key_M, Qt.ControlModifier | Qt.ShiftModifier)
        tryCompare(audio, "toggleMuteCalls", 2)
        keyClick(Qt.Key_D, Qt.ControlModifier | Qt.ShiftModifier)
        tryCompare(audio, "toggleDeafenCalls", 1)

        const f8ScanCode = keybinds.globalShortcutsSupported ? 0x42 : 0
        verify(keybinds.record(App.Keybinds.ToggleMute, Qt.Key_F8, Qt.NoModifier, f8ScanCode))
        keyClick(Qt.Key_M, Qt.ControlModifier | Qt.ShiftModifier)
        keyClick(Qt.Key_F8)
        tryCompare(audio, "toggleMuteCalls", 3)
        screen.destroy()
    }

    function test_mouseShortcutsFireOnceWithTheirModifiers() {
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        verify(keybinds.recordMouse(App.Keybinds.ToggleDeafen, Qt.ExtraButton4, Qt.ControlModifier))
        mouseClick(screen, 500, 500, Qt.ExtraButton4, Qt.ControlModifier)
        tryCompare(audio, "toggleDeafenCalls", 1)
        wait(50)
        compare(audio.toggleDeafenCalls, 1)
        mouseClick(screen, 500, 500, Qt.ExtraButton4)
        compare(audio.toggleDeafenCalls, 1)
        keybinds.recording = true
        mouseClick(screen, 500, 500, Qt.ExtraButton4, Qt.ControlModifier)
        compare(audio.toggleDeafenCalls, 1)
        keybinds.recording = false
        screen.destroy()
    }

    function test_pushToTalkUsesTheHeldShortcut() {
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        compare(audio.pushToTalkEnabled, false)
        verify(keybinds.record(App.Keybinds.PushToTalk, Qt.Key_F8, Qt.NoModifier))
        tryCompare(audio, "pushToTalkEnabled", true)
        compare(audio.pushToTalkHeld, false)
        keyPress(Qt.Key_F8)
        tryCompare(audio, "pushToTalkHeld", true)
        keyRelease(Qt.Key_F8)
        tryCompare(audio, "pushToTalkHeld", false)
        keybinds.unbind(App.Keybinds.PushToTalk)
        tryCompare(audio, "pushToTalkEnabled", false)
        screen.destroy()
    }

    function test_escapeClosesTheSettingsAndShowKeybindsOpensTheirPage() {
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        compare(findChild(screen, "settingsDialog"), null)
        keyClick(Qt.Key_Slash, Qt.ControlModifier)
        const settings = child(screen, "settingsDialog")
        tryCompare(settings, "opened", true)
        compare(settings.currentPage, settings.keybindsPage)

        keyClick(Qt.Key_Escape)
        tryCompare(settings, "visible", false)

        keyClick(Qt.Key_Comma, Qt.ControlModifier)
        compare(settings.opened, false)
        const commaScanCode = keybinds.globalShortcutsSupported ? 0x33 : 0
        verify(keybinds.record(App.Keybinds.OpenSettings, Qt.Key_Comma, Qt.ControlModifier, commaScanCode))
        keyClick(Qt.Key_Comma, Qt.ControlModifier)
        tryCompare(settings, "opened", true)
        keyClick(Qt.Key_Escape)
        tryCompare(settings, "visible", false)
        screen.destroy()
    }

    function test_theSidebarBorderDragsWithinItsLimits() {
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        verify(findChild(screen, "sidebarResizeHandle") !== null)
        compare(screen.sidebarWidth, screen.sidebarDefaultWidth)
        // The border moves with the drag, so the drag is in the screen's
        // coordinates: from the border (after the 72 px server column) by dx.
        const drag = (dx) => {
            const x = 72 + screen.sidebarWidth
            mousePress(screen, x, 200)
            mouseMove(screen, x + Math.sign(dx) * 20, 200)
            mouseMove(screen, x + dx, 200)
            mouseRelease(screen, x + dx, 200)
            // Apart enough that the next press is not a double click.
            wait(Qt.styleHints.mouseDoubleClickInterval + 50)
        }

        drag(60)
        tryCompare(screen, "sidebarWidth", screen.sidebarDefaultWidth + 60)
        drag(400)
        tryCompare(screen, "sidebarWidth", screen.sidebarMaximumWidth)
        drag(-400)
        tryCompare(screen, "sidebarWidth", screen.sidebarMinimumWidth)

        mouseDoubleClickSequence(screen, 72 + screen.sidebarWidth, 200)
        tryCompare(screen, "sidebarWidth", screen.sidebarDefaultWidth)
        screen.destroy()
    }

    function test_theMembersBorderDragsWithinItsLimits() {
        directory.selectedServerId = 1
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        waitForRendering(screen)
        const handle = child(screen, "membersResizeHandle")
        const members = child(screen, "serverMembersPanel")
        const content = child(screen, "contentPanel")
        verify(handle !== null)
        verify(handle.visible)
        compare(screen.membersWidth, screen.membersDefaultWidth)
        compare(screen.membersMaximumWidth, screen.sidebarMaximumWidth)
        compare(members.width, screen.membersDefaultWidth)
        const initialContentWidth = content.width
        const drag = (dx) => {
            const point = handle.mapToItem(screen, handle.width / 2, 200)
            mousePress(screen, point.x, point.y)
            mouseMove(screen, point.x + Math.sign(dx) * 20, point.y)
            mouseMove(screen, point.x + dx, point.y)
            mouseRelease(screen, point.x + dx, point.y)
            wait(Qt.styleHints.mouseDoubleClickInterval + 50)
        }

        drag(-60)
        tryCompare(screen, "membersWidth", screen.membersDefaultWidth + 60)
        tryCompare(members, "width", screen.membersWidth)
        tryCompare(content, "width", initialContentWidth - 60)
        drag(-400)
        tryCompare(screen, "membersWidth", screen.membersMaximumWidth)
        tryCompare(members, "width", screen.membersMaximumWidth)
        tryCompare(content, "width", initialContentWidth - screen.membersMaximumWidth + screen.membersDefaultWidth)
        drag(400)
        tryCompare(screen, "membersWidth", screen.membersMinimumWidth)
        tryCompare(members, "width", screen.membersMinimumWidth)
        tryCompare(content, "width", initialContentWidth + screen.membersDefaultWidth - screen.membersMinimumWidth)

        const point = handle.mapToItem(screen, handle.width / 2, 200)
        mouseDoubleClickSequence(screen, point.x, point.y)
        tryCompare(screen, "membersWidth", screen.membersDefaultWidth)
        screen.destroy()
    }

    function test_welcomePageIsHomeWithoutAServer() {
        directory.selectedServerId = -1
        const page = load("WelcomePage", { session: session, width: 900, height: 600 },
                          testCase.Window.contentItem)
        compare(page.contentItem.boundsBehavior, Flickable.DragAndOvershootBounds)
        compare(child(page, "welcomeTitle").text, "Welcome to Driscord")
        const created = signalSpy.createObject(page, { target: page, signalName: "createServerRequested" })
        const joined = signalSpy.createObject(page, { target: page, signalName: "joinServerRequested" })
        mouseClick(child(page, "welcomeCreateServer"))
        mouseClick(child(page, "welcomeJoinServer"))
        compare(created.count, 1)
        compare(joined.count, 1)
        page.destroy()
    }

    function test_mobileWelcomeUsesEqualInsets_data() {
        return [{ tag: "home", serverId: -1, pageWidth: 390 },
                { tag: "server", serverId: 1, pageWidth: 390 },
                { tag: "narrow", serverId: -1, pageWidth: 320 }]
    }

    function test_mobileWelcomeUsesEqualInsets(data) {
        directory.selectedServerId = data.serverId
        const page = load("WelcomePage", {
            session: session, mobile: true, width: data.pageWidth, height: 400
        }, testCase.Window.contentItem)
        try {
            waitForRendering(page)
            const content = child(page, "welcomeContent")
            compare(content.x, Theme.space16)
            compare(content.y, Theme.space16)
            compare(page.width - content.x - content.width, Theme.space16)
            compare(page.contentHeight - content.height - content.y, Theme.space16)
        } finally {
            page.destroy()
        }
    }

    function test_welcomePageJoinsAServersVoiceChannel() {
        directory.selectedServerId = 1
        directory.selectedServerName = "Team"
        directory.canManageSelectedServer = true
        directory.voiceChannels = [{ id: 5, name: "General" }, { id: 6, name: "Games" }]
        session.setRooms({ "5": { startedAtMs: Date.now(), members: [
            { id: "p9", label: "Carol", avatarUrl: "", voice: App.VoiceMode.Active }
        ] } })
        const page = load("WelcomePage", { session: session, width: 900, height: 600 },
                          testCase.Window.contentItem)
        compare(child(page, "welcomeTitle").text, "Welcome to Team")
        verify(!child(page, "welcomeCreateServer").visible)
        verify(child(page, "welcomeInvite").visible)
        const cards = []
        const collect = (item) => {
            if (item.objectName === "welcomeChannelCard")
                cards.push(item)
            for (let i = 0; i < item.children.length; ++i)
                collect(item.children[i])
        }
        collect(page)
        compare(cards.length, 2)
        mouseClick(cards.find(card => card.name === "General"))
        compare(session.joinVoiceChannelCalls, 1)
        compare(session.lastJoinedServerId, 1)
        compare(session.lastJoinedChannelId, 5)
        page.destroy()
    }

    function test_welcomeChannelColumnsStayStableOnHover_data() {
        return [
            { tag: "below-two-columns", pageWidth: 555, pageHeight: 500 },
            { tag: "at-two-columns", pageWidth: 556, pageHeight: 500 },
            { tag: "above-two-columns", pageWidth: 557, pageHeight: 500 },
            { tag: "scrolling", pageWidth: 600, pageHeight: 220 }
        ]
    }

    function test_welcomeChannelColumnsStayStableOnHover(data) {
        failOnWarning(/.*(Binding loop|Polish loop).*/)
        directory.selectedServerId = 1
        directory.selectedServerName = "Team"
        directory.voiceChannels = [{ id: 5, name: "General" }, { id: 6, name: "Games" }]
        const page = load("WelcomePage", { session: session, width: data.pageWidth, height: data.pageHeight },
                          testCase.Window.contentItem)
        const cards = []
        const collect = (item) => {
            if (item.objectName === "welcomeChannelCard")
                cards.push(item)
            for (const nested of item.children)
                collect(nested)
        }
        collect(page)
        compare(cards.length, 2)
        waitForRendering(page)
        const grid = cards[0].parent
        const columns = grid.columns
        const cardWidth = cards[0].width
        const secondY = cards[1].y
        for (let iteration = 0; iteration < 4; ++iteration) {
            mouseMove(cards[0], Theme.space16, Theme.space16)
            tryCompare(cards[0], "hovered", true)
            waitForRendering(page)
            compare(grid.columns, columns)
            compare(cards[0].width, cardWidth)
            compare(cards[1].y, secondY)
            mouseMove(page, 2, 2)
            tryCompare(cards[0], "hovered", false)
            waitForRendering(page)
            compare(grid.columns, columns)
            compare(cards[0].width, cardWidth)
            compare(cards[1].y, secondY)
        }
        page.destroy()
    }

    function test_theContentPanelShowsChatsOutsideACall() {
        const panel = load("ContentPanel", { session: session, width: 900, height: 600 },
                           testCase.Window.contentItem)
        verify(child(panel, "homeChatsLoader").active)
        verify(findChild(panel, "callBackdrop") === null)
        connectedCall([])
        tryCompare(child(panel, "homeChatsLoader"), "active", false)
        verify(child(panel, "callBackdrop").visible)
        verify(Qt.colorEqual(panel.color, Theme.callBackground))
        verify(Qt.colorEqual(child(panel, "callHeader").color, Theme.callBackground),
               "the header is solid, without the drifting colour")
        panel.destroy()
    }

    function test_serverMembersToggleReclaimsWidthAndKeepsItsState() {
        directory.selectedServerId = 1
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        const content = child(screen, "contentPanel")
        const members = child(screen, "serverMembersPanel")
        const toggle = child(screen, "membersToggleButton")
        waitForRendering(screen)
        verify(members.visible)
        compare(toggle.checked, true)
        compare(members.width, Theme.membersPanelWidth)
        const expandedWidth = content.width
        const corner = toggle.mapToItem(screen, 0, 0)
        compare(corner.x + toggle.width, screen.width - Theme.space16)
        mouseClick(toggle)
        tryVerify(() => findChild(screen, "serverMembersPanel") === null)
        compare(toggle.checked, false)
        tryCompare(content, "width", expandedWidth + Theme.membersPanelWidth)
        compare(toggle.mapToItem(screen, 0, 0), corner)

        directory.selectedServerId = 2
        compare(findChild(screen, "serverMembersPanel"), null)
        directory.selectedServerId = -1
        compare(findChild(screen, "serverMembersPanel"), null)
        compare(toggle.visible, false)
        directory.selectedServerId = 1
        compare(toggle.visible, true)
        compare(findChild(screen, "serverMembersPanel"), null)
        mouseClick(toggle)
        tryCompare(child(screen, "serverMembersPanel"), "visible", true)
        compare(toggle.checked, true)
        tryCompare(content, "width", expandedWidth)
        screen.destroy()
    }

    function test_groupSettingsLoadOnlyForAnOpenGroup() {
        const panel = load("ContentPanel", {session: session, width: 900, height: 600},
                           testCase.Window.contentItem);
        try {
            panel.openGroupSettings();
            compare(findChild(panel, "groupConversationDialog"), null);
            session.messages.openGroup(9);
            panel.openGroupSettings();
            const dialog = child(panel, "groupConversationDialog");
            tryCompare(dialog, "opened", true);
            compare(dialog.conversationId, 9);
            dialog.close();
            tryVerify(() => findChild(panel, "groupConversationDialog") === null);
        } finally {
            panel.destroy();
        }
    }

    function test_groupMembersPanelIsSeparateAndGroupGearOpensOverview() {
        session.openGroup(9)
        session.messages.title = "Friends"
        session.messages.setGroupMembers([
            { id: 2, displayName: "<b>Anna</b>", username: "anna", avatarUrl: "", mine: false },
            { id: 42, displayName: "Alice", username: "alice", avatarUrl: "", mine: true }
        ])
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        const content = child(screen, "contentPanel")
        const panel = child(screen, "groupMembersPanel")
        const toggle = child(screen, "membersToggleButton")
        waitForRendering(screen)
        verify(panel.visible)
        compare(findChild(screen, "serverMembersPanel"), null)
        const members = child(panel, "groupSidebarMembersList")
        tryVerify(() => members.itemAtIndex(0) !== null)
        compare(child(members.itemAtIndex(0), "groupMemberName").text, "<b>Anna</b>")
        compare(child(members.itemAtIndex(0), "groupMemberName").textFormat, Text.PlainText)
        tryVerify(() => members.itemAtIndex(1) !== null)
        const ownRow = members.itemAtIndex(1)
        const ownAvatar = child(ownRow, "groupMemberAvatar")
        const avatarCenter = ownAvatar.mapToItem(ownRow, 0, ownAvatar.height / 2).y
        const highlightCenter = ownRow.background.mapToItem(ownRow, 0, ownRow.background.height / 2).y
        compare(Math.round(avatarCenter), Math.round(highlightCenter), "hover highlight centers on the avatar")

        mouseClick(toggle)
        tryVerify(() => findChild(screen, "groupMembersPanel") === null)
        verify(content.width > 0)
        compare(screen.membersOpen, true, "group panel state is separate from server member state")
        mouseClick(toggle)
        tryCompare(child(screen, "groupMembersPanel"), "visible", true)

        const gear = child(content, "groupSettingsButton")
        verify(gear.visible)
        mouseClick(gear)
        const dialog = child(content, "groupConversationDialog")
        tryCompare(dialog, "opened", true)
        compare(dialog.page, "overview")
        screen.destroy()
    }

    function test_groupContextClearHistoryKeepsPendingErrorAndRetryState() {
        directory.selectedServerId = -1
        session.content = App.Session.Content.Home
        session.messages.fillConversations([
            { id: -9, groupId: 9, displayName: "Friends", status: "", selected: false },
            { id: -10, groupId: 10, displayName: "Weekend", status: "", selected: false }
        ])
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        const list = child(screen, "directRows")
        tryVerify(() => list.itemAtIndex(1) !== null)
        const menu = child(screen, "groupConversationMenu")
        mouseClick(list.itemAtIndex(0), 30, 20, Qt.RightButton)
        tryCompare(menu, "opened", true)
        compare(menu.conversationId, 9)
        mouseClick(child(menu, "groupContextClearHistoryAction"))
        tryCompare(menu, "visible", false)

        const dialog = child(screen, "clearGroupHistoryDialog")
        tryCompare(dialog, "opened", true)
        compare(dialog.conversationId, 9)
        compare(session.messages.callsTo("clearGroupHistory").length, 0)
        dialog.reject()
        tryCompare(dialog, "visible", false)
        compare(session.messages.callsTo("clearGroupHistory").length, 0, "cancel leaves history untouched")
        mouseClick(list.itemAtIndex(0), 30, 20, Qt.RightButton)
        tryCompare(menu, "opened", true)
        mouseClick(child(menu, "groupContextClearHistoryAction"))
        tryCompare(menu, "visible", false)
        tryCompare(dialog, "opened", true)
        mouseClick(child(dialog, "confirmClearGroupHistoryButton"))
        compare(session.messages.callsTo("clearGroupHistory").slice(-1)[0], [9])
        compare(dialog.visible, true, "the confirmation stays open while clearing")
        compare(dialog.acceptEnabled, false)

        session.messages.finishClearGroupHistory("Could not clear the history. Try again.")
        tryCompare(child(dialog, "clearGroupHistoryError"), "visible", true)
        compare(child(dialog, "clearGroupHistoryError").text, session.messages.groupHistoryError)
        compare(dialog.visible, true, "a failed clear leaves the retry available")
        mouseClick(child(dialog, "confirmClearGroupHistoryButton"))
        compare(session.messages.callsTo("clearGroupHistory").length, 2)
        session.messages.finishClearGroupHistory()
        tryCompare(dialog, "visible", false)
        screen.destroy()
    }

    function test_eachServerKeepsItsOwnLayout() {
        directory.selectedServerId = 1
        const open = () => load("MainScreen", { session: session, application: application, width: 1100, height: 700 },
                                testCase.Window.contentItem)
        let screen = open()
        let dock = child(screen, "sidebarDock")
        waitForRendering(screen)
        compare(screen.sidebarWidth, screen.sidebarDefaultWidth)
        screen.resizeSidebar(300)
        mouseClick(child(screen, "membersToggleButton"))
        tryCompare(screen, "membersOpen", false)
        screen.voiceCollapsed = true
        const content = child(screen, "contentPanel")
        const expandedWidth = content.width
        mouseClick(child(screen, "hideChannelList"))
        tryCompare(screen, "sidebarCollapsed", true)
        tryVerify(() => content.width > expandedWidth)
        compare(dock.parent.parent, child(screen, "collapsedSidebarDock"))
        verify(child(dock, "selfMuteButton").visible)

        directory.selectedServerId = 2
        compare(screen.sidebarWidth, screen.sidebarDefaultWidth)
        compare(screen.sidebarCollapsed, false)
        compare(screen.membersOpen, true)
        compare(screen.voiceCollapsed, false)
        screen.resizeSidebar(200)

        directory.selectedServerId = 1
        compare(screen.sidebarWidth, 300)
        compare(screen.sidebarCollapsed, true)
        compare(screen.membersOpen, false)
        compare(screen.voiceCollapsed, true)
        screen.destroy()

        // A new screen, as after a restart, opens the way each server was left.
        screen = open()
        dock = child(screen, "sidebarDock")
        waitForRendering(screen)
        compare(screen.sidebarWidth, 300)
        verify(child(screen, "showChannelList").visible)
        verify(child(dock, "selfMuteButton").visible)
        compare(findChild(screen, "serverMembersPanel"), null)
        compare(screen.voiceCollapsed, true)
        mouseClick(child(screen, "showChannelList"))
        tryCompare(screen, "sidebarCollapsed", false)
        compare(screen.sidebarWidth, 300)
        verify(child(screen, "sidebarResizeHandle").visible)
        directory.selectedServerId = 2
        compare(screen.sidebarWidth, 200)
        compare(screen.membersOpen, true)
        compare(screen.voiceCollapsed, false)
        screen.destroy()
    }

    function test_membersWidthIsGlobalAcrossServersAndScreens() {
        application.membersWidth = 0
        directory.selectedServerId = 1
        const open = () => load("MainScreen", { session: session, application: application, width: 1100, height: 700 },
                                testCase.Window.contentItem)
        let screen = open()
        waitForRendering(screen)
        compare(screen.membersWidth, screen.membersDefaultWidth)
        screen.resizeMembers(320)
        compare(application.membersWidth, 320)

        directory.selectedServerId = 2
        compare(screen.membersWidth, 320)
        directory.selectedServerId = -1
        compare(screen.membersWidth, 320)
        directory.selectedServerId = 1
        compare(screen.membersWidth, 320)
        screen.destroy()

        screen = open()
        compare(screen.membersWidth, 320)
        screen.destroy()
        application.membersWidth = 0
    }

    function test_serverMembersStayHiddenOnHomeWithAnActiveCall() {
        directory.selectedServerId = 1
        directory.selectedChannelId = 10
        connectedCall([])
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem)
        const members = child(screen, "serverMembersPanel")
        const toggle = child(screen, "membersToggleButton")
        verify(members.visible)
        verify(toggle.visible)
        verify(child(screen, "callHeader").visible)
        directory.selectedServerId = -1
        tryVerify(() => findChild(screen, "serverMembersPanel") === null)
        compare(toggle.visible, false)
        compare(child(screen, "activeCallViewLoader").visible, false)
        directory.selectedServerId = 1
        directory.selectedChannelId = 10
        compare(child(screen, "serverMembersPanel").visible, true)
        verify(child(screen, "callHeader").visible)
        screen.destroy()
    }

    function test_messageNotificationsStackFromTheChosenCorner() {
        const popups = load("MessageNotifications", {}, null)
        const opened = signalSpy.createObject(testCase, { target: tray, signalName: "directRequested" })
        const groups = signalSpy.createObject(testCase, { target: tray, signalName: "groupRequested" })
        try {
            const list = child(popups, "messageNotificationList")
            verify(!popups.visible)

            tray.directShown(7, "Bob", "first", "")
            tray.directShown(8, "Carol", "second", "")
            tryCompare(popups, "visible", true)
            const area = popups.area
            verify(area.width > 0 && area.height > 0)
            compare(list.count, 2)
            compare(list.verticalLayoutDirection, ListView.BottomToTop)
            tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(1) !== null)
            tryVerify(() => list.itemAtIndex(0).y > list.itemAtIndex(1).y)
            compare(popups.x + popups.width, area.x + area.width - Theme.space16)
            compare(popups.y + popups.height, area.y + area.height - Theme.space16)

            tray.corner = App.Tray.TopLeft
            compare(list.verticalLayoutDirection, ListView.TopToBottom)
            tryVerify(() => list.itemAtIndex(0).y < list.itemAtIndex(1).y)
            compare(popups.x, area.x + Theme.space16)
            compare(popups.y, area.y + Theme.space16)

            mouseClick(list.itemAtIndex(0))
            compare(opened.count, 1)
            compare(opened.signalArguments[0][0], 8)
            compare(list.count, 1)

            tray.groupShown(9, "Friends", "Bob: group message", "")
            compare(list.count, 2)
            tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(0).groupId === 9)
            mouseClick(list.itemAtIndex(0))
            compare(groups.count, 1)
            compare(groups.signalArguments[0][0], 9)
            compare(opened.count, 1)
            compare(list.count, 1)

            for (let user = 1; user <= 5; ++user)
                tray.directShown(user, "User", "text", "")
            compare(list.count, popups.maxShown)
            tray.notifications = true
            tray.notifications = false
            compare(list.count, 0)
            tryCompare(popups, "visible", false)
        } finally {
            opened.destroy()
            groups.destroy()
            popups.destroy()
            testCase.Window.window.requestActivate()
            tryVerify(() => testCase.Window.window.active)
        }
    }

    function test_pokeNotificationWorksWithMessageNotificationsDisabled() {
        tray.notifications = false
        const popups = load("MessageNotifications", {}, null)
        const opened = signalSpy.createObject(testCase, { target: tray, signalName: "directRequested" })
        try {
            const list = child(popups, "messageNotificationList")
            tray.pokeShown(7, "<b>Bob</b> poked you", "Come back <img src='https://example.test/image'>", "")
            tryCompare(popups, "visible", true)
            compare(list.count, 1)
            tryVerify(() => list.itemAtIndex(0) !== null)
            compare(list.itemAtIndex(0).title, "<b>Bob</b> poked you")
            compare(list.itemAtIndex(0).body, "Come back <img src='https://example.test/image'>")
            tray.notifications = true
            tray.directShown(8, "Carol", "message", "")
            compare(list.count, 2)
            tray.notifications = false
            compare(list.count, 1)
            tryVerify(() => list.itemAtIndex(0) !== null)
            mouseClick(list.itemAtIndex(0))
            compare(opened.count, 1)
            compare(opened.signalArguments[0][0], 7)
            compare(list.count, 0)
        } finally {
            opened.destroy()
            popups.destroy()
            testCase.Window.window.requestActivate()
            tryVerify(() => testCase.Window.window.active)
        }
    }

    function test_callNotificationsStayUntilStoppedAndOpenWithoutJoining() {
        tray.doNotDisturb = false
        tray.notifications = false
        const popups = load("MessageNotifications", {}, null)
        const opened = signalSpy.createObject(testCase, { target: tray, signalName: "showRequested" })
        const directs = signalSpy.createObject(testCase, { target: tray, signalName: "directRequested" })
        try {
            const list = child(popups, "messageNotificationList")
            tray.callShown(41, "Riley", 7000)
            tryCompare(list, "count", 1)
            tryVerify(() => list.itemAtIndex(0) !== null)
            compare(list.itemAtIndex(0).callId, 41)
            compare(list.itemAtIndex(0).body, "Incoming call")
            compare(list.itemAtIndex(0).timeoutMs, 7000)

            tray.notifications = true
            tray.callShown(41, "Riley updated", 9000)
            compare(list.count, 1)
            tryVerify(() => list.itemAtIndex(0) !== null
                            && list.itemAtIndex(0).title === "Riley updated"
                            && list.itemAtIndex(0).timeoutMs === 9000
                            && list.itemAtIndex(0).callId === 41)
            compare(list.itemAtIndex(0).title, "Riley updated")
            compare(list.itemAtIndex(0).timeoutMs, 9000)
            tray.notifications = false
            compare(list.count, 1)

            tray.callShown(42, "Jordan", 8000)
            compare(list.count, 2)
            tray.callStopped(42)
            compare(list.count, 1)
            tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(0).callId === 41)
            compare(list.itemAtIndex(0).callId, 41)

            tray.callStopped(41)
            compare(list.count, 0)

            tray.callShown(41, "Riley", 7000)
            tryCompare(list, "count", 1)
            tryVerify(() => list.itemAtIndex(0) !== null
                            && list.itemAtIndex(0).callId === 41
                            && list.itemAtIndex(0).title === "Riley"
                            && list.itemAtIndex(0).timeoutMs === 7000)
            mouseClick(list.itemAtIndex(0))
            compare(opened.count, 1)
            compare(directs.count, 0)
            compare(list.count, 0)
        } finally {
            opened.destroy()
            directs.destroy()
            popups.destroy()
            tray.notifications = true
            testCase.Window.window.requestActivate()
            tryVerify(() => testCase.Window.window.active)
        }
    }

    function test_doNotDisturbClearsVisibleMessageAndPokeToasts() {
        tray.doNotDisturb = false
        tray.notifications = true
        const popups = load("MessageNotifications", {}, null)
        try {
            const list = child(popups, "messageNotificationList")
            tray.directShown(7, "Bob", "message", "")
            tray.pokeShown(8, "Carol poked you", "Poke", "")
            tray.callShown(9, "Riley", 10000)
            tryCompare(list, "count", 3)
            tryCompare(popups, "visible", true)

            tray.doNotDisturb = true
            tryCompare(list, "count", 0)
            tryCompare(popups, "visible", false)
        } finally {
            tray.doNotDisturb = false
            popups.destroy()
        }
    }

    function test_inlineParentKeepsSeparateNotificationWindowHidden() {
        const host = Qt.createQmlObject(
            'import QtQuick; Item { width: 640; height: 480 }',
            testCase.Window.contentItem)
        const popups = load("MessageNotifications", { inlineParent: host }, null)
        const opened = signalSpy.createObject(testCase, { target: tray, signalName: "directRequested" })
        try {
            const list = child(popups, "messageNotificationList")
            compare(list.parent, host)
            verify(!popups.visible)
            verify(!list.visible)

            tray.directShown(7, "Bob", "Inline fallback", "")
            tray.callShown(41, "Riley", 8000)
            tryCompare(list, "count", 2)
            verify(list.visible)
            verify(!popups.visible, "inline notifications must never show a separate desktop window")

            tray.callStopped(41)
            compare(list.count, 1)
            tryVerify(() => list.itemAtIndex(0) !== null)
            mouseClick(list.itemAtIndex(0))
            compare(opened.count, 1)
            compare(opened.signalArguments[0][0], 7)
            compare(list.count, 0)
            verify(!list.visible)
            verify(!popups.visible)

            tray.directShown(8, "Carol", "Session notification", "")
            tryCompare(list, "count", 1)
            tray.notificationsCleared()
            compare(list.count, 0)
            verify(!list.visible)
            verify(!popups.visible)
        } finally {
            opened.destroy()
            popups.destroy()
            host.destroy()
        }
    }

    function test_narrowIncomingCallKeepsBothActionsInsideTheCard() {
        profile.updateStatus("online")
        session.privateCalls = [{id: 91, incoming: true, current: false, title: "Long caller name for a narrow screen"}]
        const screen = load("MainScreen", {session: session, width: 320, height: 640},
                            testCase.Window.contentItem)
        try {
            const row = child(screen, "incomingPrivateCall")
            const accept = child(row, "acceptPrivateCallButton")
            const decline = child(row, "declinePrivateCallButton")
            tryCompare(row, "width", 320)
            tryVerify(() => accept.width > 0 && decline.width > 0
                      && decline.mapToItem(row, decline.width, 0).x <= row.width - 2 * Theme.space8)
            verify(accept.mapToItem(row, accept.width, 0).x < decline.mapToItem(row, 0, 0).x)
        } finally {
            screen.destroy()
            session.privateCalls = []
        }
    }

    function test_doNotDisturbHidesAnIncomingPrivateCallCard() {
        profile.updateStatus("online")
        session.privateCalls = [{id: 91, incoming: true, current: false, title: "Riley"}]
        const screen = load("MainScreen", {session: session, width: 1100, height: 700},
                            testCase.Window.contentItem)
        try {
            const incoming = child(screen, "incomingPrivateCall")
            tryCompare(incoming, "visible", true)
            profile.updateStatus("dnd")
            tryCompare(incoming, "visible", false)
            profile.updateStatus("online")
            tryCompare(incoming, "visible", true)
        } finally {
            screen.destroy()
            session.privateCalls = []
        }
    }

    Component {
        id: signalSpy
        SignalSpy { }
    }
}
