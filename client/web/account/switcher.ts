import type { Account, Client } from "../driscord_web.js";
import { comboBox, type SettingsOption } from "../settings.js";

interface BrowserSession {
    persistent(): boolean;
    accounts(): Promise<string>;
    select(user: string): Promise<boolean>;
}

// LoginScreen.qml and AccountSettingsPage.qml use the same remembered sessions.
// Only the vault sees refresh tokens. Selecting an account restores it via TokenSession.
export function accountSwitcher(api: Client, showError: (message: string) => void,
                                onSelecting: (busy: boolean, message?: string) => void) {
    const vault = (window as Window & {driscordBrowserSession?: BrowserSession}).driscordBrowserSession;
    const row = document.createElement("div");
    row.className = "account-switcher";
    row.hidden = true;
    const add = document.createElement("button");
    add.type = "button";
    add.textContent = "Добавить аккаунт";
    const title = "Сменить аккаунт";
    const login = comboBox(title, "", [], select, title);
    const settings = comboBox(title, "", [], select, title);
    login.element.hidden = settings.element.hidden = true;
    document.getElementById("reset-password")!.before(login.element);
    row.append(settings.element, add);
    let account = "", selecting = false, pending = true, revision = 0;
    let saved: SettingsOption[] = [];
    function render() {
        const others = saved.filter(item => item.id !== account);
        row.hidden = !account || others.length === saved.length;
        settings.element.hidden = !others.length;
        login.element.hidden = !saved.length || !!account;
        settings.setOptions(others, "");
        login.setOptions(saved, "");
        add.disabled = pending || selecting;
        for (const control of [login, settings])
            control.element.querySelector("button")!.disabled = pending || selecting;
    }
    async function refresh() {
        const current = ++revision;
        try {
            const list: SettingsOption[] = vault?.persistent() ? JSON.parse(await vault.accounts()) : [];
            if (current !== revision) return;
            saved = list.filter(item => typeof item.id === "string" && /^[1-9]\d*$/.test(item.id) && typeof item.name === "string");
        } catch {
            if (current !== revision) return;
            saved = [];
        }
        render();
    }

    function suspend() {
        if (api.suspendAccount()) return true;
        showError("Сессия обновляется. Повторите попытку через секунду.");
        return false;
    }
    add.onclick = () => { if (!pending && !selecting && account) suspend(); };
    async function select(id: string) {
        if (!vault || pending || selecting || id === account) return;
        selecting = true;
        onSelecting(true);
        let message = "";
        try {
            if (account && !suspend()) return;
            render();
            if (await vault.select(id)) api.restore();
            else message = "Не удалось сменить аккаунт.";
        } catch {
            message = "Не удалось сменить аккаунт.";
        } finally {
            selecting = false;
            onSelecting(false, message);
            if (message) void refresh();
            render();
        }
    }

    window.addEventListener("driscord-account", event => {
        const state = (event as CustomEvent<Account>).detail;
        pending = state.state === "pending";
        const id = state.state === "ready" ? state.id : "";
        if (!pending && !account && id && saved.length) saved = [];
        const changed = id !== account || !id;
        account = id;
        if (changed) {
            // Avoid showing stale entries while logout clears the active credential.
            if (!pending && !id && !selecting) saved = [];
            render();
            if (!pending) void refresh();
        }
    });
    return {row, refresh};
}
