import type { AccountSettings, Client, TelegramAccount } from "../driscord_web.js";
import { avatarTint, comboBox, setAvatar, svg } from "../settings.js";

function node<T extends keyof HTMLElementTagNameMap>(tag: T, text = "") {
    const item = document.createElement(tag);
    item.textContent = text;
    return item;
}

function card(name: string, description: string, aliases: string, setting: string) {
    const root = node("div");
    root.className = "settings-block account-connection";
    root.dataset.setting = setting;
    root.dataset.searchTitle = name;
    root.dataset.searchHint = description;
    root.dataset.aliases = aliases;
    const caption = node("strong", name);
    caption.className = "setting-title";
    const hint = node("small", description);
    root.append(caption, hint);
    return {root, hint};
}

function compactButton(name: string, run: () => void) {
    const action = node("button", name);
    action.className = "neutral";
    action.type = "button";
    action.onclick = run;
    return action;
}

// AccountSettingsPage.qml. Only subscribe while the page is visible.
export function accountConnections(client: Client) {
    const tag = card("Тег сервера",
        "Выберите тег сервера, который будет отображаться рядом с вашим именем. Его можно изменить или удалить в любое время.",
        "сервер тег значок участник", "user.account.server-tag");
    tag.root.classList.add("account-tag");
    const noTag = {id: "0", name: "Без тега сервера"};
    const choice = comboBox("Тег сервера", "0", [noTag], id => {
        if (id !== selected) client.action("accountTag", id, "");
    });
    const badge = node("span");
    badge.className = "tag";
    badge.hidden = true;
    const row = node("div");
    row.className = "connection-row";
    row.append(choice.element, badge);
    tag.root.append(row);
    const blocked = card("Заблокированные пользователи", "Вы пока никого не заблокировали.",
        "приватность блокировка заблокированные пользователи разблокировать", "user.account.blocked-users");
    const list = node("div");
    list.className = "blocked-list";
    blocked.root.append(list);

    const telegram = card("Telegram", "Напишите боту в личные сообщения: /login username password",
        "телеграм привязка бот аккаунт", "user.account.telegram");
    const linked = node("div");
    linked.className = "connection-row";
    const status = node("span");
    linked.append(status, compactButton("Отвязать", () => client.action("unlinkTelegram", "", "")));
    linked.hidden = true;
    telegram.root.append(linked);

    function showTelegram(data: TelegramAccount | null) {
        telegram.hint.hidden = !!data;
        linked.hidden = !data;
        status.textContent = "";
        if (!data) return;
        const date = new Date(data.linkedAt);
        const when = Number.isFinite(date.getTime()) ?
            date.toLocaleDateString(document.documentElement.lang || undefined, {dateStyle:"short"}) : "";
        status.textContent = (data.username ? "@" + data.username : "Привязан") + " - " +
            "подключён: %1".replace("%1", when);
    }

    function blockedUser(person: AccountSettings["blocked"][number]) {
        const name = person.name || "Неизвестный пользователь";
        const line = node("div");
        line.className = "connection-row";
        const avatar = node("span", [...name][0]?.toUpperCase());
        avatar.className = "blocked-avatar";
        avatar.style.backgroundColor = avatarTint(name);
        setAvatar(avatar, person.avatar);
        const names = node("div");
        names.append(node("strong", name), node("span", "@" + (person.username || "")));
        line.append(avatar, names, compactButton("Разблокировать", () => client.action("unblock", person.id, "")));
        return line;
    }

    let selected = "0", tagKey = "", blockKey = "";
    function update(data: AccountSettings) {
        // Unrelated presence notifications must not dismiss a popup or steal focus.
        const nextTag = JSON.stringify([data.tags, data.selected]);
        if (nextTag !== tagKey || (!data.saving && selected !== choice.value())) {
            tagKey = nextTag;
            const value = data.selected;
            selected = value?.id ?? "0";
            choice.setOptions([noTag, ...data.tags], selected);
            badge.hidden = !value;
            badge.textContent = value?.text || "";
            badge.title = value?.server || "";
            badge.style.color = value?.color && /^#[0-9a-f]{6}$/i.test(value.color) ? value.color : "";
            if (value?.icon) badge.prepend(svg("server-tag-" + value.icon));
        }
        choice.element.querySelector("button")!.disabled = data.saving;
        const nextBlocked = JSON.stringify(data.blocked);
        if (blockKey === nextBlocked) return;
        blockKey = nextBlocked;
        blocked.hint.hidden = data.blocked.length > 0;
        list.hidden = !data.blocked.length;
        const sorted = [...data.blocked].sort((a,b) => {
            const x = (a.name || "").toLowerCase(), y = (b.name || "").toLowerCase();
            return x < y ? -1 : x > y ? 1 : Number(a.id) - Number(b.id);
        });
        list.replaceChildren(...sorted.map(blockedUser));
    }

    return {
        cards: [tag.root, blocked.root, telegram.root],
        update, showTelegram,
        show() {
            client.action("accountSettings", "open", "");
            client.emailVerificationStatus();
            return () => client.action("accountSettings", "close", "");
        },
        clear() {
            showTelegram(null);
            update({blocked: [], tags: [], saving: false});
        },
    };
}
