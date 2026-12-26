import type { Account, AccountAction, Client } from "../driscord_web.js";
import { mountRecovery } from "./recovery.js";

export function mountAuth(api: Client, recovery: HTMLDialogElement) {
    const login = document.querySelector<HTMLFormElement>("#login")!;
    const backdrop = login.parentElement!;
    const syncMotion = () => backdrop.classList.toggle("ambient-paused", document.hidden || !document.hasFocus());
    window.addEventListener("blur", syncMotion);
    window.addEventListener("focus", syncMotion);
    document.addEventListener("visibilitychange", syncMotion);
    syncMotion();
    const title = login.querySelector<HTMLElement>("#welcome")!;
    const panel = login.querySelector<HTMLFieldSetElement>("#login-panel")!;
    const tabs = Array.from(login.querySelectorAll<HTMLButtonElement>('[role="tab"]'));
    const username = panel.querySelector<HTMLInputElement>("#username")!;
    const invite = panel.querySelector<HTMLInputElement>("#register-invite")!;
    const email = panel.querySelector<HTMLInputElement>("#register-email")!;
    const password = panel.querySelector<HTMLInputElement>("#password")!;
    const hint = panel.querySelector<HTMLElement>("#auth-hint")!;
    const error = panel.querySelector<HTMLElement>("#login-error")!;
    const submit = panel.querySelector<HTMLButtonElement>("#submit")!;
    const forgot = panel.querySelector<HTMLButtonElement>("#reset-password")!;
    const limits = api.accountLimits();
    username.maxLength = limits.username;
    invite.maxLength = limits.invite;
    email.maxLength = limits.email;
    password.maxLength = limits.password;
    const hints = {
        "": "",
        blankUsername: "Имя пользователя не может быть пустым.",
        longUsername: "Слишком длинное имя пользователя: не более %1 символов.".replace("%1", String(limits.username)),
        invalidEmail: "Введите правильный адрес электронной почты.",
        longEmail: "Слишком длинный адрес электронной почты: не более %1 символов.".replace("%1", String(limits.email)),
        shortPassword: "Пароль должен содержать не менее %1 символов.".replace("%1", String(limits.minimum)),
        longPassword: "Слишком длинный пароль: не более %1 байт.".replace("%1", String(limits.password)),
    };
    let registering = false;
    let pending = true;
    let selecting = false;
    const inviteCode = () => invite.hidden ? "" : invite.value.trim();

    function refresh(message = "") {
        const code = inviteCode();
        const form = api.accountForm(registering, username.value, email.value, password.value, code);
        hint.hidden = !form.hint;
        hint.textContent = hints[form.hint];
        error.hidden = !message;
        error.textContent = message;
        const busy = pending || selecting;
        submit.disabled = busy || !form.ready || (!invite.hidden && !code);
        submit.textContent = busy ? "Подождите…" : registering ? "Зарегистрироваться" : "Войти";
        forgot.disabled = busy;
        for (const tab of tabs) tab.disabled = busy;
        login.ariaBusy = String(busy);
    }

    function changeMode(register: boolean) {
        registering = register;
        login.classList.toggle("registering", register);
        title.textContent = register ? "Создать аккаунт" : "Добро пожаловать. Снова.";
        for (const tab of tabs) {
            const active = (tab.id === "register-tab") === register;
            tab.ariaSelected = String(active);
            tab.tabIndex = active ? 0 : -1;
            if (active) panel.setAttribute("aria-labelledby", tab.id);
        }
        email.disabled = email.hidden = !register;
        if (!register) {
            invite.disabled = invite.hidden = true;
            invite.value = "";
            password.enterKeyHint = "go";
        }
        password.autocomplete = register ? "new-password" : "current-password";
        password.placeholder = register
            ? "Пароль (не менее %1 символов)".replace("%1", String(limits.minimum)) : "Пароль";
        password.setAttribute("aria-label", password.placeholder);
        forgot.hidden = register;
        if (matchMedia("(pointer: coarse)").matches) login.parentElement!.scrollTop = 0;
        refresh();
    }

    for (const tab of tabs) {
        tab.onclick = () => changeMode(tab.id === "register-tab");
        tab.onkeydown = event => {
            if (!["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return;
            event.preventDefault();
            const register = event.key === "Home" ? false : event.key === "End" ? true : !registering;
            changeMode(register);
            tabs[register ? 1 : 0].focus();
        };
    }
    const openRecovery = mountRecovery(api, recovery);
    forgot.onclick = openRecovery;
    login.oninput = () => refresh();
    login.onchange = () => refresh();
    login.onkeydown = event => {
        if (event.key !== "Enter" || event.isComposing || !(event.target instanceof HTMLInputElement)) return;
        event.preventDefault();
        const mobile = matchMedia("(pointer: coarse)").matches;
        if (event.target === password && !invite.hidden && (mobile || !inviteCode())) invite.focus();
        else if (event.target === password || event.target === invite) login.requestSubmit();
        else if (mobile) {
            const fields = registering ? [username, email, password] : [username, password];
            fields[fields.indexOf(event.target) + 1]?.focus();
        }
    };
    login.onsubmit = event => {
        event.preventDefault();
        refresh();
        if (submit.disabled) return;
        if (matchMedia("(pointer: coarse)").matches) (document.activeElement as HTMLElement)?.blur();
        if (registering) api.registerAccount(username.value.trim(), email.value.trim(), password.value, inviteCode());
        else api.login(username.value.trim(), password.value);
    };
    window.addEventListener("driscord-account", event => {
        const account = (event as CustomEvent<Account>).detail;
        pending = account.state === "pending";
        if (account.state === "ready") {
            if (recovery.open) recovery.close();
            login.reset();
            changeMode(false);
        } else {
            refresh(account.formError === false ? "" : account.error);
            if (account.error && account.formError !== false) password.select();
        }
    });
    window.addEventListener("driscord-account-action", event => {
        const action = (event as CustomEvent<AccountAction>).detail;
        if (!registering || action.action !== "register" || action.state !== "error") return;
        const askForInvite = action.value === "invite_required";
        if (askForInvite) {
            invite.disabled = invite.hidden = false;
            password.enterKeyHint = "next";
        }
        refresh(action.formError === false ? "" : action.message);
        if (askForInvite) invite.focus();
    });
    return (busy: boolean, message = "") => {
        selecting = busy;
        refresh(message);
    };
}
