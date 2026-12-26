import type { Member } from "../driscord_web.js";
import { avatarTint, paintOrnament, paintProfile, removeAfterExit, setAvatar, setAvatarMotion, svg } from "../settings.js";
import { button, text } from "./controls.js";
import { mountMemberRoles } from "./member-roles.js";
import { available, memberState, memberStatus } from "./member-sections.js";

export type ProfileActivity = {
    name?: string; screen?: boolean; watching?: boolean; joinVisible?: boolean; join?: () => void;
};
export type ProfileInvite = {kind: "voice" | "space"; invite: () => void};
type Actions = {
    self: boolean;
    avatar(name: string, url: string): HTMLDialogElement;
    message(person: Member): void;
    block(value: boolean): void;
    kick(person: Member, done: () => void): void;
    assign?(role: string, value: boolean): void;
    activity?(): ProfileActivity | undefined;
    invite?(): ProfileInvite | undefined;
    blocked?(): boolean | undefined;
};


// Preserve selections and running decorations across presence updates.
function label(node: HTMLElement, value = "") {
    if (node.textContent !== value) node.textContent = value;
    node.hidden = !value;
}

function identity(dialog: HTMLDialogElement, actions: Actions) {
    const cover = text("div", "");
    cover.className = "member-profile-cover";
    const close = button("Закрыть профиль", () => dialog.close(), "close");
    const avatar = text("span", "");
    avatar.className = "member-profile-avatar";
    cover.append(close, avatar);

    const details = text("div", "");
    details.className = "member-profile-details";
    const row = text("div", "");
    row.className = "member-profile-identity";
    const display = text("strong", "");
    const tag = text("span", "");
    tag.className = "tag";
    row.append(display, tag);
    const username = text("span", "");
    username.className = "member-profile-username";
    const pronouns = text("span", "");
    const status = text("div", "");
    status.className = "member-profile-status";
    const presence = text("span", "");
    const owner = text("span", "Владелец сервера");
    status.append(presence, owner);
    details.append(row, username, pronouns, status);
    const bio = text("p", "");
    bio.className = "member-profile-bio";

    let previous: Member | undefined;
    let viewer: HTMLDialogElement | undefined;
    function openAvatar() {
        const source = avatar.querySelector<HTMLImageElement>("img")?.currentSrc;
        if (!source || !previous) return;
        viewer = actions.avatar(previous.name, previous.avatar || source);
        setAvatarMotion(avatar, false);
        viewer.addEventListener("close", () => {
            if (dialog.open) setAvatarMotion(avatar, true);
        }, {once:true});
    }
    avatar.onclick = openAvatar;
    avatar.onkeydown = event => {
        if (event.key === "Enter" || event.key === " ") { event.preventDefault(); openAvatar(); }
    };
    function update(person: Member, force = false) {
        const state = memberState(person);
        if (previous === person && !force) return state;
        dialog.ariaLabel = person.name;
        if (previous?.banner !== person.banner) {
            cover.querySelector(":scope > img")?.remove();
            if (person.banner) {
                try {
                    const address = new URL(person.banner, location.origin);
                    if (address.origin === location.origin && address.pathname.startsWith("/users/")) {
                        const banner = new Image();
                        banner.alt = "";
                        banner.src = address.href;
                        cover.prepend(banner);
                    }
                } catch { /* Keep the accent background. */ }
            }
        }
        const accent = person.accent || person.roleColor || "var(--brand)";
        cover.style.setProperty("--cover-tint", `color-mix(in srgb, ${accent} ${person.accent ? 55 : 20}%, var(--neutral))`);
        const changed = !previous || previous.name !== person.name || previous.avatar !== person.avatar;
        if (changed) {
            avatar.textContent = [...person.name][0]?.toUpperCase() || "?";
            avatar.style.backgroundColor = avatarTint(person.name);
            setAvatar(avatar, person.avatar);
            if (dialog.open && !viewer?.open) setAvatarMotion(avatar, true);
            const viewable = !!avatar.querySelector("img");
            avatar.classList.toggle("member-profile-avatar-viewable", viewable);
            avatar.tabIndex = viewable ? 0 : -1;
            avatar.role = viewable ? "button" : null;
            avatar.ariaLabel = viewable ? "Открыть аватар в просмотрщике" : null;
        }
        if (state === "unknown") delete avatar.dataset.status;
        else avatar.dataset.status = state;
        label(display, person.name);
        if (changed || force || previous?.avatarFrame !== person.avatarFrame ||
            previous?.displayNameStyle !== person.displayNameStyle || previous?.displayNameFont !== person.displayNameFont ||
            previous?.displayNameColor !== person.displayNameColor || previous?.color !== person.color ||
            previous?.roleColor !== person.roleColor) {
            paintProfile(avatar, display, person, {surface:"bgFloating"});
        }
        if (!previous || force || previous.profileFrame !== person.profileFrame || previous.profileEffect !== person.profileEffect)
            paintOrnament(dialog, cover, person);
        tag.hidden = !person.tag;
        if (person.tag) {
            if (previous?.tag !== person.tag || previous.tagIcon !== person.tagIcon)
                tag.replaceChildren(svg("server-tag-" + (person.tagIcon || "shield")), person.tag);
            tag.style.color = person.tagColor || "var(--brand)";
            tag.title = person.tagServerName || "";
        }
        label(username, person.username !== person.name ? person.username : "");
        label(pronouns, person.pronouns);
        label(presence, memberStatus[state]);
        owner.hidden = !person.owner;
        label(bio, person.about);
        previous = person;
        return state;
    }
    return {cover, avatar, details, bio, update};
}

function activity(actions: Actions, close: () => void) {
    const card = text("section", "");
    card.className = "member-voice";
    const heading = text("b", "");
    const row = text("b", "");
    const name = text("span", "");
    row.append(svg("voice"), name);
    const stream = text("span", "Ведёт трансляцию");
    stream.prepend(svg("screen"));
    const watching = text("span", "Смотрит трансляцию");
    watching.className = "member-watching";
    watching.prepend(svg("eye"));
    const join = button("Войти в голосовой канал", () => {
        const connect = actions.activity?.()?.join;
        if (connect) { close(); connect(); }
    });
    card.append(heading, row, stream, watching);
    function update(available: boolean) {
        const voice = available ? actions.activity?.() : undefined;
        card.hidden = !voice?.name && !voice?.screen && !voice?.watching;
        if (card.hidden) { join.remove(); return; }
        label(heading, voice?.name ? "В голосовом чате" : "Активность");
        row.hidden = !voice?.name;
        label(name, voice?.name);
        stream.hidden = !voice?.screen;
        watching.hidden = !voice?.watching;
        if (!actions.self && voice?.name && voice.joinVisible) {
            if (!join.parentElement) card.append(join);
            join.disabled = !voice.join;
        } else join.remove();
    }
    return {card, update};
}

// ServerMemberDialog.qml keeps the initial layout live for two frames, then
// grows for new information without jumping back when rows disappear.
export function openMemberProfile(initial: Member, anchor: HTMLElement, parent: HTMLDialogElement | undefined, actions: Actions) {
    let member = initial;
    const doc = anchor.ownerDocument;
    const view = doc.defaultView!;
    const parentDialog = parent?.ownerDocument === doc ? parent : undefined;
    const dialog = doc.createElement("dialog");
    dialog.className = "web-panel member-profile";
    const scroll = text("div", "");
    scroll.className = "member-profile-scroll";
    const content = text("div", "");
    const body = text("div", "");
    body.className = "member-profile-body";
    const profile = identity(dialog, actions);
    const close = () => { dialog.close(); parentDialog?.close(); };
    const voice = activity(actions, close);
    body.append(profile.details, profile.bio, voice.card);
    content.append(profile.cover, body);
    scroll.append(content);
    dialog.append(scroll);

    const roles = actions.assign && mountMemberRoles(dialog, actions.assign, {
        body,
        onToggle(expanded) {
            dialog.style.height = "";
            if (!expanded) scroll.scrollTop = 0;
        }
    });
    const buttons = text("div", "");
    buttons.className = "member-actions";
    const message = button("Сообщение", () => { close(); actions.message(member); });
    const blocked = () => actions.blocked?.() ?? !!member.blocked;
    const block = button("", () => actions.block(!blocked()));
    const invite = button("", () => {
        const call = !blocked() && actions.invite?.();
        if (call) { close(); call.invite(); }
    });
    const kick = button("Исключить с сервера", () => actions.kick(member, () => dialog.close()));
    kick.className = "danger";
    if (!actions.self) {
        buttons.append(message, block);
        body.append(buttons, invite, kick);
    }

    function refresh(person = member, force = false) {
        member = person;
        const state = profile.update(member, force);
        voice.update(available(state));
        if (actions.self) return;
        const restricted = blocked();
        const title = restricted ? "Разблокировать" : "Заблокировать";
        label(block, title);
        block.title = block.ariaLabel = title;
        block.classList.toggle("danger", !restricted);
        const call = restricted ? undefined : actions.invite?.();
        invite.hidden = !call;
        if (call) {
            const title = call.kind === "space" ? "Пригласить в комнату Пространства" : "Пригласить в голосовой канал";
            label(invite, title);
            invite.title = invite.ariaLabel = title;
        }
        kick.hidden = !member.kick || !!member.owner;
    }

    let rect = anchor.getBoundingClientRect();
    let settled = false;
    function position() {
        if (!dialog.open) return;
        if (!anchor.isConnected || anchor.ownerDocument !== doc) {
            dialog.close();
            return;
        }
        rect = anchor.getBoundingClientRect();
        if (settled) {
            const height = Math.min(560, content.offsetHeight + dialog.offsetHeight - dialog.clientHeight);
            if (height > parseFloat(dialog.style.height || "0")) dialog.style.height = height + "px";
        }
        const zoom = Number(doc.documentElement.style.zoom) || 1;
        const width = dialog.offsetWidth, height = dialog.offsetHeight;
        const right = rect.right / zoom + 8;
        const maxLeft = view.innerWidth / zoom - width - 16;
        const left = right <= maxLeft ? right : rect.left / zoom - width - 8;
        dialog.style.left = Math.max(16, Math.min(left, maxLeft)) + "px";
        dialog.style.top = Math.max(16, Math.min(rect.top / zoom, view.innerHeight / zoom - height - 16)) + "px";
        roles?.positionPicker();
    }
    const resize = new view.ResizeObserver(position);
    const redecorate = () => refresh(member, true);
    const dismiss = () => dialog.close();
    const chatPane = anchor.closest("#chat-pane");
    dialog.onclose = () => {
        setAvatarMotion(profile.avatar, false);
        resize.disconnect();
        view.removeEventListener("resize", position);
        view.removeEventListener("driscord-decorations", redecorate);
        if (view !== window) window.removeEventListener("driscord-decorations", redecorate);
        chatPane?.removeEventListener("driscord-chat-host", dismiss);
        parentDialog?.removeEventListener("close", dismiss);
        removeAfterExit(dialog);
    };
    dialog.addEventListener("keydown", event => {
        if (event.key === "Escape" && !dialog.querySelector(":popover-open")) {
            event.preventDefault();
            dialog.close();
        }
    });
    if (parentDialog) parentDialog.append(dialog);
    else doc.body.append(dialog);
    parentDialog?.addEventListener("close", dismiss);
    chatPane?.addEventListener("driscord-chat-host", dismiss);
    refresh();
    dialog.show();
    setAvatarMotion(profile.avatar, true);
    position();
    resize.observe(dialog);
    resize.observe(content);
    view.addEventListener("resize", position);
    view.addEventListener("driscord-decorations", redecorate);
    if (view !== window) window.addEventListener("driscord-decorations", redecorate);
    view.requestAnimationFrame(() => view.requestAnimationFrame(() => {
        settled = true;
        position();
    }));
    return {id:initial.id, dialog, roles, refresh};
}
