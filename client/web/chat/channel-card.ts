import type { ChannelCardUpdate, ChannelLink } from "../driscord_web.js";
import { setServerIcon, svg } from "../settings.js";
import { button, text } from "./controls.js";

function format(template:string, ...values:string[]) {
    return template.replace(/%([123])/g, (_, n) => values[Number(n) - 1]);
}

function memberText({faces, count}:ChannelCardUpdate) {
    if (!count) return "Пока никого нет";
    const first = faces[0].name;
    if (count === 1) return format("Здесь: %1", first);
    const second = faces[1].name;
    if (count === 2) return format("Здесь: %1 и %2", first, second);
    const more = count - 2;
    const few = new Intl.PluralRules("ru").select(more) === "few";
    return format(few ? "%1, %2 и ещё %3 человека здесь" : "%1, %2 и ещё %3 человек здесь",
        first, second, String(more));
}

// ChannelCard.qml keeps the navigation target even while its server document loads.
export function mountChannelCards(pane:HTMLElement, face:(name:string, avatar?:string)=>HTMLElement,
                                  open:(server:string, channel:string, link:ChannelLink)=>void) {
    const key = (link:ChannelLink | ChannelCardUpdate) => link.serverId + "/" + link.channelId;
    const snapshots = new Map<string, ChannelCardUpdate>();
    const mounted = new WeakMap<HTMLElement, {link:ChannelLink; previous?:string}>();
    let voiceId = "";

    function refresh(card:HTMLElement) {
        const entry = mounted.get(card)!;
        const {link} = entry;
        const data = snapshots.get(key(link));
        const room = link.roomId > 0;
        const voice = data?.kind !== "text";
        const joined = !room && voice && voiceId === link.channelId;
        const snapshot = JSON.stringify(data) ?? "";
        let action = card.querySelector("button");
        if (entry.previous === snapshot && (!action || action.disabled === joined)) return;
        if (entry.previous !== snapshot) {
            entry.previous = snapshot;
            card.dataset.member = String(!!data);
            const channel = data?.channelName || (voice ? "Голосовой канал" : "Канал");
            card.ariaLabel = data ? format("Приглашение в %1 на сервере «%2»", channel, data.serverName) : "Приглашение в канал";
            const heading = text("small", room ? "Приглашение в комнату Пространства" :
                voice ? "Приглашение в голосовой канал" : "Ссылка на канал");
            const row = text("div", "");
            row.className = "invite-server";
            const icon = text("div", "");
            icon.className = "invite-server-icon";
            setServerIcon(icon, data?.serverName ?? "", data?.avatar, 48);
            const details = text("div", "");
            const line = text("div", "");
            line.className = "channel-card-name";
            line.append(svg(room ? "space" : voice ? "voice" : "hash"), text("span", channel));
            details.append(text("strong", data ? data.serverName : "Сервер, в котором вас нет"), line);
            row.append(icon, details);
            // Keep keyboard focus on Join when another participant arrives.
            if (!data) {
                card.replaceChildren(heading, row);
                return;
            }
            if (!action) {
                action = button("", () => open(link.serverId, link.channelId, link));
                card.replaceChildren(action);
            }
            while (card.firstChild !== action) card.firstChild!.remove();
            card.prepend(heading, row);
            if (voice && !room) {
                const members = text("div", "");
                members.className = "channel-card-members";
                for (const person of data.faces) members.append(face(person.name, person.avatar));
                members.append(text("span", memberText(data)));
                card.insertBefore(members, action);
            }
        }
        if (!action) return;
        action.textContent = action.title = action.ariaLabel = room ? "Войти в голосовой чат комнаты" :
            joined ? "Уже в канале" : voice ? "Присоединиться" : "Открыть";
        action.disabled = joined;
        action.className = joined ? "neutral" : "primary";
    }

    function update() {
        pane.querySelectorAll<HTMLElement>(".message-channel-card").forEach(refresh);
    }

    return {
        create(link:ChannelLink) {
            const card = text("section", "");
            card.className = "message-channel-card";
            card.inert = pane.classList.contains("selecting");
            mounted.set(card, {link});
            refresh(card);
            return card;
        },
        replace(cards:ChannelCardUpdate[]) {
            snapshots.clear();
            for (const data of cards) snapshots.set(key(data), data);
            update();
        },
        voice(id:string) {
            if (voiceId === id) return;
            voiceId = id;
            if (snapshots.size) update();
        }
    };
}
