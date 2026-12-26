import type { Account, Client } from "../driscord_web.js";
import type { SettingsPage } from "../settings.js";

// SettingsDialog.handleBack delegates to SettingsSearchSession before popping a page.
export function settingsBackTarget(query: string, resultsVisible: boolean, hasParent: boolean) {
    if (query.trim()) return resultsVisible ? "clear" : "results";
    return hasParent ? "home" : "close";
}

// MobileSlide only runs between distinct stack depths while the dialog is open.
export function settingsSlide(active: boolean, previous?: SettingsPage, next?: SettingsPage) {
    if (!active || !!previous === !!next) return;
    return next ? "forward" : "back";
}

type HomeUI = {
    icon: (name: string) => SVGSVGElement;
    avatarTint: (name: string) => string;
    setAvatar: (host: HTMLElement, url?: string) => void;
    label: (id: SettingsPage) => string;
    open: (id: SettingsPage) => void;
    status: HTMLElement;
};

function node<K extends keyof HTMLElementTagNameMap>(tag: K, text = "") {
    const item = document.createElement(tag);
    item.textContent = text;
    return item;
}

// MobileSettingsHome.qml. The native page keeps the profile and settings cards
// in the same scrolling area and reuses the dialog's sign-out action.
export function mobileSettingsHome(ui: HomeUI, client: Client) {
    const root = node("div");
    root.className = "mobile-settings-home";
    root.hidden = true;
    const profile = node("button");
    profile.type = "button";
    profile.className = "mobile-edit-profile";
    profile.ariaLabel = "Изменить профиль";
    profile.onclick = () => ui.open("profile");
    const avatar = node("span");
    avatar.className = "mobile-avatar";
    const name = node("strong");
    const handle = node("span");
    profile.append(avatar, name, handle, node("span", profile.ariaLabel));
    root.append(profile);

    function card(caption: string) {
        const container = node("div");
        container.className = "mobile-settings-card";
        container.append(node("strong", caption));
        root.append(container);
        return container;
    }
    function entry(parent: HTMLElement, page: SettingsPage, symbol: string, detail = "") {
        const button = node("button");
        button.className = "mobile-settings-entry";
        button.type = "button";
        button.dataset.page = page;
        const copy = node("span");
        copy.append(node("span", ui.label(page)));
        const description = node("small", detail);
        copy.append(description);
        button.append(ui.icon(symbol), copy, ui.icon("arrow-right"));
        button.onclick = () => ui.open(page);
        parent.append(button);
        return {button, description};
    }
    const identity = card("Мой профиль");
    const account = entry(identity, "account", "user");
    entry(identity, "profile", "space-effects");
    const status = node("div");
    status.className = "mobile-settings-status";
    status.append(node("span", "Статус"), ui.status);
    identity.append(status);

    const preferences = card("Настройки");
    entry(preferences, "general", "settings", "Оформление, язык и медиа");
    entry(preferences, "audio", "headphones");
    entry(preferences, "camera", "camera");
    entry(preferences, "advanced", "download", "Обновления и диагностика");
    const spaces = entry(preferences, "spaces", "space");
    spaces.button.hidden = true;
    entry(preferences, "appearance", "settings");
    return {
        root,
        spaces: spaces.button,
        update(user?: Account) {
            const label = user?.displayName || user?.name || "";
            name.textContent = label;
            handle.textContent = "@" + (user?.name || "");
            account.description.textContent = user?.email ? client.maskedEmail(user.email) : handle.textContent;
            avatar.textContent = [...label][0]?.toUpperCase() ?? "";
            avatar.style.backgroundColor = ui.avatarTint(label);
            ui.setAvatar(avatar, user?.avatarUrl);
        },
    };
}
