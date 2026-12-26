import type { AccountAction, Client } from "../driscord_web.js";

function node<K extends keyof HTMLElementTagNameMap>(tag: K, className = "", text = "") {
    const element = document.createElement(tag);
    element.className = className;
    element.textContent = text;
    return element;
}

function field(id: string, label: string, maximum: number, type = "text", autocomplete: AutoFill = "off") {
    const input = node("input");
    input.id = id;
    input.type = type;
    input.autocomplete = autocomplete;
    input.placeholder = label;
    input.setAttribute("aria-label", label);
    input.maxLength = maximum;
    input.autocapitalize = "none";
    input.spellcheck = false;
    return input;
}

function notice() {
    const text = node("p", "recovery-notice");
    text.setAttribute("role", "status");
    text.hidden = true;
    return text;
}

export function mountRecovery(api: Client, dialog: HTMLDialogElement) {
    dialog.classList.add("recovery-dialog");
    dialog.setAttribute("aria-labelledby", "reset-title");
    dialog.querySelector("h2")!.id = "reset-title";
    const limits = api.accountLimits();
    const body = node("div", "recovery-body");
    const intro = node("p", "recovery-info", "Выберите код из письма или код восстановления, сохранённый ранее.");
    const tabs = node("div", "account-auth-tabs");
    tabs.setAttribute("role", "tablist");
    const methods = ["Код из письма", "Сохранённый код"].map((label, index) => {
        const tab = node("button", "", label);
        const panel = node("div", "recovery-fields");
        tab.type = "button";
        tab.id = "recovery-tab-" + index;
        panel.id = "recovery-panel-" + index;
        tab.setAttribute("role", "tab");
        tab.setAttribute("aria-controls", panel.id);
        panel.setAttribute("role", "tabpanel");
        panel.setAttribute("aria-labelledby", tab.id);
        tab.onclick = () => select(index);
        tab.onkeydown = event => {
            if (!["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return;
            event.preventDefault();
            const next = event.key === "Home" ? 0 : event.key === "End" ? 1 : 1 - index;
            select(next);
            methods[next].tab.focus();
        };
        tabs.append(tab);
        return { tab, panel };
    });
    function select(index: number) {
        methods.forEach(({ tab, panel }, i) => {
            tab.ariaSelected = String(index === i);
            tab.tabIndex = index === i ? 0 : -1;
            panel.hidden = index !== i;
        });
    }

    const email = field("recovery-email", "Адрес электронной почты", limits.email, "email", "email");
    const request = node("button", "recovery-action");
    const emailCode = field("recovery-email-code", "8-значный код из письма", 8, "text", "one-time-code");
    emailCode.inputMode = "numeric";
    const username = field("recovery-username", "Имя пользователя", limits.username, "text", "username");
    const savedCode = field("recovery-saved-code", "Код восстановления", 52);
    const requestNotice = notice();
    methods[0].panel.append(email, request, requestNotice, emailCode);
    methods[1].panel.append(username, savedCode, node("p", "recovery-caption", "32 символа"));

    function passwordFields(index: number, prefix: string, submit: (password: string) => void) {
        const password = field(prefix + "-password", "Новый пароль", limits.password, "password", "new-password");
        const confirm = field(prefix + "-password-confirm", "Подтвердите новый пароль", limits.password, "password", "new-password");
        const button = node("button", "recovery-action");
        const feedback = notice();
        methods[index].panel.append(password, confirm, button, feedback);
        button.onclick = () => submit(password.value);
        const valid = () => password.value === confirm.value && api.canResetPassword(password.value);
        return { password, confirm, button, feedback, valid };
    }
    const mail = passwordFields(0, "recovery-email", password =>
        api.confirmPasswordReset(email.value.trim(), emailCode.value, password));
    const saved = passwordFields(1, "recovery-saved", password =>
        api.resetPasswordWithRecoveryCode(username.value.trim(), savedCode.value, password));
    const feedback = new Map([
        ["requestPasswordReset", requestNotice],
        ["confirmPasswordReset", mail.feedback],
        ["resetPasswordWithRecoveryCode", saved.feedback],
    ]);
    body.append(intro, tabs, ...methods.map(method => method.panel));
    dialog.append(body);

    let requested = false;
    let complete = false;
    let deadline = 0;
    let timer = 0;
    // The bridge reports the operation name, without a request ID. Keep one
    // request in flight until it settles, even if the user reopens the dialog.
    let pending = "";
    let discarded = false;
    function refresh() {
        const busy = Boolean(pending);
        const sending = pending === "requestPasswordReset" && !discarded;
        const seconds = Math.max(0, Math.ceil((deadline - performance.now()) / 1000));
        window.clearTimeout(timer);
        if (seconds && dialog.open && !complete)
            timer = window.setTimeout(refresh, deadline - performance.now() - (seconds - 1) * 1000 + 1);
        for (const { tab } of methods) tab.disabled = complete;
        email.disabled = sending || complete;
        request.disabled = !email.value.trim() || busy || seconds > 0 || complete;
        request.textContent = sending ? "Подождите…" : seconds > 0
            ? (requested ? "Отправить ещё раз через %1 с" : "Повторить через %1 с").replace("%1", String(seconds))
            : requested ? "Отправить код ещё раз" : "Отправить код";
        for (const field of [emailCode, mail.password, mail.confirm, mail.button]) field.hidden = !requested;
        for (const field of [emailCode, mail.password, mail.confirm]) field.disabled = complete;
        for (const field of [username, savedCode, saved.password, saved.confirm]) field.disabled = busy || complete;
        mail.button.textContent = saved.button.textContent = busy && !discarded ? "Подождите…" : "Сбросить пароль";
        mail.button.disabled = busy || complete || !requested || !email.value.trim() || !/^[0-9]{8}$/.test(emailCode.value) || !mail.valid();
        const code = savedCode.value.replace(/[ -]/g, "").toUpperCase();
        saved.button.disabled = busy || complete || !username.value.trim() || !/^(?:[A-Z2-7]{26}|[A-Z2-7]{32})$/.test(code) || !saved.valid();
    }

    function clearMessages() {
        for (const element of feedback.values()) {
            element.textContent = "";
            element.hidden = true;
        }
    }
    function clearForm() {
        window.clearTimeout(timer);
        if (pending) discarded = true;
        complete = false;
        for (const input of body.querySelectorAll("input")) input.value = "";
        clearMessages();
    }
    request.onclick = () => api.requestPasswordReset(email.value.trim());
    body.oninput = refresh;
    window.addEventListener("driscord-account-action", event => {
        const result = (event as CustomEvent<AccountAction>).detail;
        const target = feedback.get(result.action);
        if (!target) return;
        if (result.state === "pending") {
            pending = result.action;
            discarded = !dialog.open;
            clearMessages();
        } else {
            if (pending !== result.action) return;
            pending = "";
            if (discarded || !dialog.open) {
                discarded = false;
                if (dialog.open) refresh();
                return;
            }
            if (target === requestNotice) {
                if (result.state === "done") requested = true;
                deadline = performance.now() + (result.retryAfter ?? 0) * 1000;
            } else if (result.state === "done") {
                complete = true;
                for (const input of [emailCode, savedCode, mail.password, mail.confirm, saved.password, saved.confirm])
                    input.value = "";
                select(target === mail.feedback ? 0 : 1);
            }
            target.classList.toggle("error", result.state === "error");
            const translate = (window as Window & { driscordText?: (key: string) => string }).driscordText;
            target.textContent = result.message ? translate?.(result.message) ?? result.message : "";
            target.hidden = !result.message;
        }
        refresh();
    });
    dialog.addEventListener("close", () => { if (!dialog.open) clearForm(); });
    return () => {
        clearForm();
        select(0);
        dialog.showModal();
        body.scrollTop = 0;
        refresh();
    };
}
