import type { ActivitySession, ExtraUpdate, Member, VoiceMember } from "../driscord_web.js";
import type { SpaceRoom, SpaceState } from "../space.js";

export type SpacePresence = Extract<ExtraUpdate, ["spacePresence", unknown]>[1];
export type SpacePeople = {
    members(server: string): Member[];
    member(id: string): Member | undefined;
    row(peer: VoiceMember, channel: string, entered: boolean): HTMLButtonElement;
    dismissPreview(): void;
    broadcast(id: string): void;
    showMember(id: string, anchor: HTMLElement, menu?: MouseEvent): void;
};
export type RoomPanelSource = SpacePeople & {
    selfId(): string;
    canStartActivity(channel: string): boolean;
    startActivity(): void;
    presence(): SpacePresence | undefined;
    activities(server: string, channel: string): ActivitySession[];
    chips(strip: HTMLElement, channel: string, sessions: ActivitySession[]): void;
};
export type RoomMedia = {
    speaking: boolean; screenSharing: boolean; camera?: boolean; voice?: string;
};

// Session.cpp uses the Space roster for remote rooms and the call for live media.
export function spaceRoster(state: SpaceState, channel: string, remote: SpacePresence | undefined,
                            media: Map<string, RoomMedia>, selfId: string) {
    const present = new Map((remote?.channel === state.channel && remote.server === state.server
        ? remote.members : []).map(member => [member.id, member]));
    const connected = state.rooms.find(room => channel && room.voiceChannel === channel);
    const global = state.rooms.find(room => room.global);
    const people = state.occupants.map(person => {
        const peer = person.id === selfId ? undefined : present.get(person.id);
        const remoteMember = peer && (peer.room === person.room || peer.room === global?.id) ? peer : undefined;
        const sameRoom = person.room === state.selfRoom && person.room === connected?.id &&
            (person.floor === state.floor || state.floor === undefined);
        const live = connected && (connected.global || sameRoom) ? media.get(person.id) : undefined;
        const voiceRoom = live ? connected?.id : remoteMember?.room;
        const voice = live?.voice ?? person.voice ?? "active";
        return { person, voiceRoom, voice, audible: !!live && voice === "active",
            screen: live?.screenSharing ?? remoteMember?.screen ?? false,
            camera: live?.camera ?? remoteMember?.camera ?? false };
    });
    return { connected, people };
}

function roomLabel(room: SpaceRoom, floors: number) {
    if (room.global) return "%1 - все этажи".replace("%1", () => room.name);
    if (floors > 1) return "%1 - этаж %2".replace("%2", String(room.floor)).replace("%1", () => room.name);
    return room.name;
}

// SpaceEditor.qml keeps the room, member and activity delegates alive during movement.
export function roomPanel(panel: HTMLElement, source: RoomPanelSource, icon: (name: string) => SVGSVGElement,
                          select: (room: SpaceRoom, phone: boolean) => void) {
    const cards = new Map<number, HTMLElement>();
    const shade = document.createElement("div");
    shade.className = "space-room-shade";
    const drawer = document.createElement("section");
    drawer.className = "space-room-drawer";
    const heading = document.createElement("div");
    const title = document.createElement("strong");
    const close = document.createElement("button");
    close.ariaLabel = close.title = "Закрыть";
    close.append(icon("close"));
    heading.append(title, close);
    const list = document.createElement("div");
    list.className = "space-room-list";
    drawer.append(heading, list);

    const bar = document.createElement("div");
    bar.className = "space-room-bar";
    const toggle = document.createElement("button");
    const name = document.createElement("span");
    const avatars = document.createElement("span");
    avatars.className = "space-room-avatars";
    toggle.append(icon("voice"), name, avatars, icon("chevron-down"));
    function addActivityButton() {
        const button = document.createElement("button");
        button.className = "space-add-activity";
        button.ariaLabel = button.title = "Добавить активность";
        button.append(icon("server-tag-rocket"), icon("plus"));
        button.onclick = () => {
            showDrawer(null);
            source.startActivity();
        };
        return button;
    }
    const add = addActivityButton();
    const apps = document.createElement("button");
    apps.ariaLabel = apps.title = "Активности";
    apps.className = "space-quick-apps";
    bar.append(toggle, add, apps);
    let mode: "rooms" | "apps" | null = null;
    let spaceChannel = "";
    function showDrawer(next: typeof mode) {
        source.dismissPreview();
        mode = next;
        drawer.hidden = shade.hidden = !mode;
        drawer.classList.toggle("apps", mode === "apps");
        title.textContent = mode === "apps" ? "Активности" : "Комнаты";
        toggle.setAttribute("aria-expanded", String(mode === "rooms"));
        apps.setAttribute("aria-expanded", String(mode === "apps"));
        list.scrollTop = 0;
    }
    toggle.onclick = () => showDrawer(mode === "rooms" ? null : "rooms");
    apps.onclick = () => showDrawer(mode === "apps" ? null : "apps");
    close.onclick = shade.onclick = () => { showDrawer(null); toggle.focus({preventScroll: true}); };
    panel.onkeydown = event => {
        if (mode && event.key === "Escape") {
            event.stopPropagation();
            showDrawer(null);
            toggle.focus({preventScroll: true});
        }
    };
    let avatarKey = "";
    let appKey = "";
    function updateApps(sessions: ActivitySession[]) {
        if (!sessions.length && mode === "apps") showDrawer(null);
        apps.hidden = !sessions.length;
        const key = JSON.stringify(sessions.map(session => [session.name, session.icon]));
        if (key === appKey) return;
        appKey = key;
        apps.replaceChildren();
        for (const session of sessions.slice(0, 2)) {
            const badge = document.createElement("span");
            badge.title = session.name;
            badge.append(icon("server-tag-rocket"));
            if (session.icon) {
                const image = new Image(22, 22);
                image.alt = session.name;
                image.onload = () => badge.replaceChildren(image);
                image.src = session.icon;
            }
            apps.append(badge);
        }
        if (sessions.length > 2) apps.append("+" + (sessions.length - 2));
    }
    const rowStates = new WeakMap<HTMLElement, string>();
    const speakers = new Map<string, HTMLElement>();
    const divider = () => {
        const label = document.createElement("div");
        label.className = "space-room-divider";
        label.textContent = "В комнате, но не в голосовом чате";
        return label;
    };

    function syncMembers(list: HTMLElement, members: { peer: VoiceMember; inVoice: boolean }[],
                         room: SpaceRoom, sessions: ActivitySession[], joined: boolean) {
        const rows = new Map(Array.from(list.querySelectorAll<HTMLButtonElement>("button[data-peer]"),
            row => [row.dataset.peer!, row]));
        const participants = new Set(sessions.flatMap(item => item.participantIds));
        const items: HTMLElement[] = [];
        let divided = false;
        for (const { peer, inVoice } of members) {
            if (!inVoice && !divided) {
                items.push(list.querySelector<HTMLElement>(".space-room-divider") ?? divider());
                divided = true;
            }
            const activity = inVoice && participants.has(peer.id);
            const key = JSON.stringify([peer, inVoice, joined, activity, room.voiceChannel]);
            let row = rows.get(peer.id);
            if (!row || rowStates.get(row) !== key) {
                if (row?.matches(":hover")) source.dismissPreview();
                const button = source.row(peer, inVoice ? room.voiceChannel : "", !row);
                button.classList.add("space-person");
                button.classList.toggle("voice-disconnected", !inVoice);
                if (activity) {
                    const rocket = document.createElement("span");
                    rocket.title = "Присоединился к активности";
                    rocket.className = "space-room-activity";
                    rocket.append(icon("server-tag-rocket"));
                    button.append(rocket);
                }
                rowStates.set(button, key);
                row = button;
            }
            if (inVoice && joined && !peer.muted) speakers.set(peer.id, row);
            else row.classList.remove("speaking");
            items.push(row);
        }
        // Avoid restarting fade-in, stealing focus or cancelling a hover on each presence update.
        for (const [index, item] of items.entries())
            if (list.children[index] !== item) list.insertBefore(item, list.children[index] ?? null);
        while (list.children.length > items.length) {
            if (list.lastElementChild?.matches(":hover")) source.dismissPreview();
            list.lastElementChild!.remove();
        }
    }

    function update(state: SpaceState, {connected, people}: ReturnType<typeof spaceRoster>, media: Map<string, RoomMedia>) {
        speakers.clear();
        const available = state.rooms.filter(r => r.id === state.selfRoom || r.voice)
            .sort((a, b) => Number(b.global) - Number(a.global) || a.id - b.id);
        panel.hidden = !!state.editor?.enabled || !available.length;
        for (const [id, card] of cards) {
            if (!panel.hidden && available.some(r => r.id === id)) continue;
            if (card.matches(":hover")) source.dismissPreview();
            card.remove();
            cards.delete(id);
        }
        if (panel.hidden) {
            if (mode) showDrawer(null);
            return;
        }
        if (bar.parentElement !== panel) panel.append(shade, drawer, bar);
        const channel = state.server + ":" + state.channel;
        if (spaceChannel !== channel) {
            spaceChannel = channel;
            showDrawer(null);
        }
        const here = available.find(room => room.id === state.selfRoom) ?? available.find(room => room.global);
        name.textContent = here?.name ?? "Комнаты";
        toggle.ariaLabel = "Комнаты, " + name.textContent;
        toggle.classList.toggle("connected", !!here && here === connected);
        const membersHere = people.filter(entry => here &&
            (entry.person.room === here.id || entry.voiceRoom === here.id)).slice(0, 3)
            .map(({person}) => source.member(person.id));
        const key = JSON.stringify(membersHere.map(profile => [profile?.name, profile?.avatar]));
        if (key !== avatarKey) {
            avatarKey = key;
            avatars.replaceChildren();
            for (const profile of membersHere) {
                const avatar = document.createElement("span");
                avatar.title = profile?.name ?? "Участник";
                avatar.textContent = avatar.title.slice(0, 1).toLocaleUpperCase();
                if (profile?.avatar) {
                    const image = new Image(24, 24);
                    image.alt = avatar.title;
                    image.onload = () => avatar.replaceChildren(image);
                    image.src = profile.avatar;
                }
                avatars.append(avatar);
            }
        }
        const canStart = !!connected && source.canStartActivity(connected.voiceChannel);
        const currentApps = here?.voice ? source.activities(state.server, here.voiceChannel) : [];
        add.hidden = !canStart || connected !== here || currentApps.length > 0;
        updateApps(currentApps);

        for (const [index, room] of available.entries()) {
            const joined = room === connected;
            const label = roomLabel(room, state.editor?.floors.length ?? 1);
            const color = room.global ? "var(--normal)" : "#" + (room.color ?? 0x5865f2).toString(16).padStart(6, "0");
            let card = cards.get(room.id);
            if (!card || card.dataset.voice !== String(!!room.voice)) {
                card?.remove();
                card = document.createElement("div");
                card.className = "space-conversation";
                card.dataset.voice = String(!!room.voice);
                card.dataset.room = String(room.id);
                cards.set(room.id, card);
                if (room.voice) {
                    const header = document.createElement("div");
                    header.className = "space-room-header";
                    const entry = document.createElement("button");
                    entry.append(icon("voice"), document.createElement("span"), document.createElement("small"));
                    header.append(entry, addActivityButton(), document.createElement("button"));
                    const chips = document.createElement("div");
                    chips.className = "activity-chips";
                    const list = document.createElement("div");
                    list.className = "voice-roster";
                    card.append(header, chips, list);
                }
            }
            if (list.children[index] !== card) list.insertBefore(card, list.children[index] ?? null);
            card.classList.toggle("here", room === here);
            card.classList.toggle("connected", joined);
            card.style.setProperty("--room-color", color);
            if (!room.voice) {
                card.textContent = label;
                continue;
            }
            const members = people.filter(p => p.person.room === room.id || p.voiceRoom === room.id)
                .map(({ person, voice, screen, camera, voiceRoom }) => {
                    const inVoice = voiceRoom === room.id;
                    const profile = source.member(person.id) ?? { id: person.id, name: "Участник", online: true };
                    const mode = inVoice ? voice : "active";
                    return { inVoice, peer: { ...profile, camera: inVoice && camera, screen: inVoice && screen,
                        deafened: mode === "deafened", muted: mode === "deafened" || mode === "muted" } };
                }).sort((a, b) => Number(b.inVoice) - Number(a.inVoice));
            const [entry, launch, phone] = card.firstElementChild!.querySelectorAll("button");
            launch.hidden = !joined || !canStart;
            if (entry.getAttribute("aria-current") !== String(joined)) {
                entry.setAttribute("aria-current", String(joined));
                phone.title = joined ? "Выйти из голосового чата" : "Войти в голосовой чат";
                phone.ariaLabel = phone.title;
                phone.replaceChildren(icon(joined ? "end" : "phone"));
            }
            entry.title = label;
            entry.querySelector("span")!.textContent = label;
            entry.querySelector("small")!.textContent = String(members.length);
            entry.disabled = phone.disabled = !room.voiceChannel;
            entry.onclick = () => select(room, false);
            phone.onclick = () => select(room, true);
            const sessions = room === here ? currentApps : source.activities(state.server, room.voiceChannel);
            source.chips(card.querySelector(".activity-chips")!, room.voiceChannel, sessions);
            syncMembers(card.querySelector(".voice-roster")!, members, room, sessions, joined);
        }
        speaking(media);
    }
    function speaking(media: Map<string, RoomMedia>) {
        for (const [id, row] of speakers) row.classList.toggle("speaking", !!media.get(id)?.speaking);
    }
    function clear() {
        source.dismissPreview();
        speakers.clear();
        mode = null;
        spaceChannel = "";
        list.replaceChildren();
        cards.clear();
        panel.replaceChildren();
    }
    return { update, speaking, clear };
}
