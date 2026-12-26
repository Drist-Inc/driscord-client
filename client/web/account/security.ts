import type { AccountAction, Client } from "../driscord_web.js";
import { svg } from "../settings.js";

function node<T extends keyof HTMLElementTagNameMap>(tag: T, className = "", text = "") {
    const item = document.createElement(tag);
    item.className = className;
    item.textContent = text;
    return item;
}

function button(label: string, style = "neutral") {
    const item = node("button", style, label);
    item.type = "button";
    return item;
}

function field(title: string, type: string, maxLength: number, autocomplete: AutoFill) {
    const input = node("input");
    input.type = type;
    input.autocomplete = autocomplete;
    input.placeholder = input.ariaLabel = title;
    input.maxLength = maxLength;
    return input;
}

function popup(dialog: (title:string) => HTMLDialogElement, title: string) {
    const root = dialog(title);
    root.classList.add("recovery-dialog", "security-dialog");
    root.autofocus = true;
    const header = root.querySelector("header")!;
    const close = root.querySelector<HTMLButtonElement>(".account-close")!;
    close.ariaLabel = close.title = "Закрыть";
    close.replaceChildren(svg("close"));
    const form = node("form", "recovery-body recovery-fields");
    form.noValidate = true;
    const message = node("div", "recovery-notice error");
    message.setAttribute("role", "alert");
    root.append(form);
    const clear = () => {
        for (const input of form.querySelectorAll("input")) input.value = "";
        message.textContent = "";
    };
    root.addEventListener("close", clear);
    return {root, form, header, message, close, clear};
}

export function securitySettings(api: Client, dialog: (title:string) => HTMLDialogElement,
                                 getEmail: () => string, confirmed: (email:string) => void) {
    const limits = api.accountLimits();
    const card = node("div", "settings-block account-security");
    const hint = node("p");
    const actions = node("div", "security-actions");
    const emailButton = button("Добавить");
    const issueButton = button("Создать код восстановления");
    const passwordButton = button("Изменить пароль");
    passwordButton.dataset.searchTitle = passwordButton.textContent!;
    passwordButton.dataset.setting = "user.account.password";
    actions.append(emailButton, issueButton, passwordButton);
    card.append(node("strong", "", "Пароль и восстановление"), hint, actions);
    const check = svg("check");
    check.classList.add("email-verified");
    check.setAttribute("role", "img");
    check.setAttribute("aria-label", "Почта подтверждена");
    const email = popup(dialog, "Добавить адрес электронной почты");
    const recovery = popup(dialog, "Офлайн-код восстановления");
    const password = popup(dialog, "Изменить пароль");
    const dialogs = [email, recovery, password];
    let verified = false;
    let emailStatus = "";
    let accountEmail = "";
    function refreshStatus() {
        const address = getEmail();
        if (accountEmail !== address) {
            accountEmail = address;
            verified = false;
            emailStatus = "";
        }
        check.toggleAttribute("hidden", !verified || !address);
        emailButton.textContent = verified ? "Изменить почту" : "Добавить";
        hint.textContent = !address ?
            "К аккаунту не привязана почта. Добавьте и подтвердите адрес для восстановления пароля по почте или создайте офлайн-код восстановления." :
            emailStatus === "error" ? "Не удалось проверить статус почты. Откройте настройки аккаунта снова, чтобы повторить попытку." :
            emailStatus !== "done" ? "Проверяем подтверждение адреса…" :
            verified ? "На подтверждённый адрес можно получать коды для сброса пароля." :
            "Этот адрес не подтверждён и пока не может получать коды для сброса пароля.";
    }

    // Only the active dialog may consume an answer. Closing invalidates late replies.
    let pending = "";
    let discarded = false;
    function begin(action:string) {
        if (pending) return false;
        pending = action;
        discarded = false;
        render();
        return true;
    }
    const currentPassword = () => field("Текущий пароль", "password", limits.password, "current-password");
    const mail = field("Адрес электронной почты", "email", limits.email, "email");
    const mailPassword = currentPassword();
    const digits = field("8-значный код из письма", "text", 8, "one-time-code");
    digits.inputMode = "numeric";
    const note = node("p");
    const back = button("", "account-close security-back");
    back.ariaLabel = back.title = "Назад";
    back.append(svg("arrow-left"));
    email.header.prepend(back);
    const send = button("", "recovery-action");
    const confirm = button("Подтвердить адрес", "recovery-action");
    email.form.append(note, mail, mailPassword, digits, email.message, send, confirm);
    let step: "address" | "code" | "complete" = "address";
    let sentTo = "";
    let cooldown = 0, tick = 0;
    const resume = () => step === "address" && !!sentTo && sentTo.toLowerCase() === mail.value.trim().toLowerCase();
    function renderEmail() {
        window.clearTimeout(tick);
        const seconds = Math.max(0, Math.ceil((cooldown - Date.now()) / 1000));
        const address = mail.value.trim();
        const same = verified && !!address && address.toLowerCase() === getEmail().toLowerCase();
        note.textContent = step === "complete" ?
            "Адрес электронной почты подтверждён. Теперь его можно использовать для сброса пароля." :
            same ? "Этот адрес уже подтверждён." :
            "Введите адрес электронной почты и текущий пароль. После подтверждения кодом этот адрес можно будет использовать для восстановления пароля.";
        note.hidden = step === "code";
        mail.hidden = mailPassword.hidden = step !== "address";
        digits.hidden = back.hidden = confirm.hidden = step !== "code";
        mail.disabled = mailPassword.disabled = back.disabled = !!pending;
        send.hidden = step === "complete";
        send.disabled = !!pending || same || (!resume() && (!address || !mailPassword.value || seconds > 0));
        confirm.disabled = !!pending || !/^[0-9]{8}$/.test(digits.value);
        confirm.textContent = pending ? "Подождите…" : "Подтвердить адрес";
        send.textContent = pending ? "Подождите…" : resume() ? "Ввести код" : seconds ?
            (step === "code" ? "Отправить ещё раз через %1 с" : "Повторить через %1 с").replace("%1",String(seconds)) :
            step === "code" ? "Отправить код ещё раз" : "Отправить код";
        if (seconds && email.root.open && !send.hidden)
            tick = window.setTimeout(renderEmail, Math.max(50, cooldown - Date.now() - (seconds-1)*1000));
    }
    function showCode() {
        step = "code";
        email.message.textContent = "";
        renderEmail();
        digits.focus();
    }
    emailButton.onclick = () => {
        email.clear();
        step = "address";
        sentTo = "";
        email.header.querySelector("h2")!.textContent = verified ? "Изменить адрес электронной почты" : "Добавить адрес электронной почты";
        mail.value = getEmail();
        email.root.showModal();
        renderEmail();
        api.emailVerificationStatus();
    };
    email.form.oninput = renderEmail;
    back.onclick = () => {
        step = "address";
        email.message.textContent = "";
        renderEmail();
        mail.focus();
    };
    send.onclick = () => {
        if (resume()) return showCode();
        if (!send.disabled && begin("requestEmailChange")) api.requestEmailChange(mail.value.trim(), mailPassword.value);
    };
    confirm.onclick = () => {
        if (!confirm.disabled && begin("confirmEmailChange")) api.confirmEmailChange(sentTo, digits.value);
    };
    email.form.onsubmit = event => event.preventDefault();
    email.form.onkeydown = event => {
        if (event.key !== "Enter" || event.isComposing || !(event.target instanceof HTMLInputElement)) return;
        event.preventDefault();
        if (event.target === mail) mailPassword.focus();
        else (step === "code" ? confirm : send).click();
    };
    email.root.addEventListener("close", () => { window.clearTimeout(tick); sentTo = ""; });

    const issuePassword = currentPassword();
    const offline = node("p");
    const output = node("div", "issued-code");
    const code = node("code", "account-recovery-code");
    code.tabIndex = 0;
    const copy = button("Скопировать");
    const issue = button("", "recovery-action");
    issue.type = "submit";
    output.append(code, copy);
    recovery.form.append(offline, issuePassword, output, recovery.message, issue);
    let feedback = 0;
    function renderRecovery() {
        const issued = !!code.textContent;
        offline.textContent = issued ?
            "Сохраните этот код в надёжном месте. Он будет показан только один раз. При создании нового кода старый перестанет действовать." :
            "Введите текущий пароль, чтобы создать одноразовый код восстановления. Храните его в надёжном месте офлайн.";
        issue.hidden = issuePassword.hidden = issued;
        output.hidden = !issued;
        issuePassword.disabled = !!pending;
        issue.disabled = !!pending || !issuePassword.value;
        issue.textContent = pending ? "Подождите…" : "Создать код восстановления";
    }
    issueButton.onclick = () => {
        recovery.clear();
        renderRecovery();
        recovery.root.showModal();
    };
    recovery.form.oninput = renderRecovery;
    recovery.form.onsubmit = event => {
        event.preventDefault();
        if (!issue.disabled && begin("issueRecoveryCode")) api.issueRecoveryCode(issuePassword.value);
    };
    copy.onclick = code.onclick = async () => {
        if (!code.textContent) return;
        try {
            await navigator.clipboard.writeText(code.textContent);
            if (!recovery.root.open || !code.textContent) return;
            window.clearTimeout(feedback);
            copy.textContent = "Скопировано";
            feedback = window.setTimeout(() => { copy.textContent = "Скопировать"; }, 2000);
        } catch {
            window.getSelection()?.selectAllChildren(code);
        }
    };
    recovery.root.addEventListener("close", () => {
        code.textContent = "";
        copy.textContent = "Скопировать";
        window.clearTimeout(feedback);
    });

    const current = currentPassword();
    const next = field("Новый пароль", "password", limits.password, "new-password");
    const repeat = field("Подтвердите новый пароль", "password", limits.password, "new-password");
    password.root.classList.add("change-password");
    password.close.hidden = true;
    for (const input of [current, next, repeat]) {
        const label = node("label", "", input.placeholder);
        input.placeholder = "";
        input.id = "change-password-" + password.form.childElementCount;
        label.htmlFor = input.id;
        password.form.append(label, input);
    }
    const footer = node("footer");
    const cancel = button("Отмена");
    const save = button("Сохранить", "recovery-action");
    footer.append(save, cancel);
    password.form.append(node("p", "", "Смена пароля завершит все остальные сеансы и отвяжет Telegram."), password.message);
    password.root.append(footer);
    let requestError = "";
    function renderPassword() {
        const problem = api.passwordChangeHint(current.value, next.value);
        const mismatch = next.value !== repeat.value;
        const why = problem === "longPassword" ? "Слишком длинный пароль: не более %1 байт.".replace("%1",String(limits.password)) :
            problem === "shortPassword" ? "Пароль должен содержать не менее %1 символов.".replace("%1",String(limits.minimum)) : "";
        password.message.textContent = requestError ||
            (repeat.value && mismatch ? "Пароли не совпадают." : current.value && next.value ? why : "");
        const saving = pending === "changePassword";
        passwordButton.disabled = cancel.disabled = current.disabled = next.disabled = repeat.disabled = saving;
        save.textContent = saving ? "Сохранение…" : "Сохранить";
        save.disabled = !!pending || !!problem || mismatch;
    }
    passwordButton.onclick = () => {
        requestError = "";
        password.clear();
        renderPassword();
        password.root.showModal();
        current.focus();
    };
    password.form.oninput = () => { requestError = ""; renderPassword(); };
    password.form.onsubmit = event => event.preventDefault();
    password.form.onkeydown = event => {
        if (event.key !== "Enter" || event.isComposing) return;
        event.preventDefault();
        if (event.target === current) next.focus();
        else if (event.target === next) repeat.focus();
        else save.click();
    };
    save.onclick = () => {
        if (!save.disabled && begin("changePassword")) api.changePassword(current.value, next.value);
    };
    cancel.onclick = () => password.root.close();
    password.root.oncancel = event => { if (cancel.disabled) event.preventDefault(); };

    function render() {
        renderEmail();
        renderRecovery();
        renderPassword();
    }
    for (const view of dialogs) view.root.addEventListener("close", () => {
        if (pending) discarded = true;
    });
    window.addEventListener("driscord-account-action", event => {
        const result = (event as CustomEvent<AccountAction>).detail;
        if (result.action === "emailVerificationStatus") {
            if (result.state === "done") verified = result.value === "verified";
            emailStatus = result.state;
            refreshStatus();
            if (email.root.open) renderEmail();
            return;
        }
        if (result.action !== pending || result.state === "pending") return;
        pending = "";
        const view = result.action === "issueRecoveryCode" ? recovery : result.action === "changePassword" ? password : email;
        if (!discarded && view.root.open) {
            const translate = (window as Window & {driscordText?: (key: string) => string}).driscordText;
            const reason = result.message || "";
            view.message.textContent = result.state === "error" ? translate?.(reason) ?? reason : "";
            if (result.action === "requestEmailChange") {
                cooldown = Date.now() + (result.retryAfter || 0) * 1000;
                if (result.state === "done") {
                    if (sentTo !== mail.value.trim()) digits.value = "";
                    sentTo = mail.value.trim();
                    showCode();
                }
            } else if (result.action === "confirmEmailChange" && result.state === "done") {
                step = "complete";
                confirmed(sentTo);
                accountEmail = sentTo;
                verified = true;
                emailStatus = "done";
                refreshStatus();
                sentTo = mailPassword.value = digits.value = "";
            } else if (result.action === "issueRecoveryCode" && result.state === "done") {
                code.textContent = result.value || "";
                issuePassword.value = "";
            } else if (result.action === "changePassword") {
                requestError = view.message.textContent;
                if (result.state === "done") {
                    password.root.close();
                    api.action("accountSettings", "open", "");
                }
            }
        }
        render();
    });
    function close() {
        for (const view of dialogs) view.root.close();
    }
    function reset() {
        close();
        pending = "";
        discarded = false;
        verified = false;
        cooldown = 0;
        accountEmail = emailStatus = "";
    }
    return {card, check, refreshStatus, close, reset};
}
