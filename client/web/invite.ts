import type { InviteCardUpdate, InvitePreview } from "./driscord_web.js";
const isLanding = document.body.classList.contains("invite-page");
const landingCode = isLanding ? /^\/invites\/([A-Za-z0-9]{8})\/?$/.exec(location.pathname)?.[1] : undefined;
function fetchPreview(code: string) {
    return fetch("/invites/" + code + "/preview", {
        credentials:"omit", cache:"no-store", signal:AbortSignal.timeout(10000)
    }).catch(() => undefined);
}
// Start the public request alongside localization and the shared card module.
const initialPreview = landingCode ? fetchPreview(landingCode) : undefined;
if (isLanding) {
    let lang = navigator.language;
    try { lang = localStorage.getItem("driscord-language") || lang; } catch { /* Storage is optional here. */ }
    document.documentElement.lang = lang.startsWith("ru") ? "ru" : "en";
    Object.assign(window, {driscordText: (value: string) => value});
    if (document.documentElement.lang === "en") {
        const languagePack = "./english.js";
        await import(languagePack);
    }
}
const { avatarTint, loadCatalog, paintOrnament, paintProfile, setAvatar, setServerIcon, withContrast } = await import("./settings.js");

const production = ["https://web.driscord.org", "https://beta.web.driscord.org"].includes(location.origin);

export function inviteURL(code: string) {
    return new URL("/invites/" + encodeURIComponent(code), production ? "https://web.driscord.org" : location.origin);
}

function label<K extends keyof HTMLElementTagNameMap>(tag: K, value: string) {
    const node = document.createElement(tag);
    node.textContent = value;
    return node;
}

function inviteCover(data: Pick<InvitePreview, "cover">, alwaysVisible = false) {
    const cover = label("div", "");
    cover.className = "profile-cover";
    const templateCover = !isLanding && data.cover?.startsWith("blob:" + location.origin + "/");
    if (data.cover && (templateCover || /^\/invites\/[A-Za-z0-9]{8}\/cover\/[A-Za-z0-9]+$/.test(data.cover))) {
        const image = new Image();
        image.alt = "";
        image.onerror = () => { image.remove(); cover.hidden = !alwaysVisible && !cover.childElementCount; };
        image.src = data.cover;
        cover.append(image);
    }
    return cover;
}

function inviteCounts(data: Pick<InvitePreview, "online" | "members">) {
    const counts = label("div", "");
    counts.className = "invite-counts";
    counts.append(label("span", "В сети: %1".replace("%1", String(data.online ?? 0))),
        label("span", "Участников: %1".replace("%1", String(data.members ?? 0))));
    return counts;
}

// chat/InviteCard.qml is shared by messages and the read-only appearance preview.
export function renderInviteMessage(card: HTMLElement, data: InviteCardUpdate, open?: () => void) {
    const { state } = data;
    const ready = state === "ready";
    const invalid = state === "invalid" || state === "expired" || state === "exhausted";
    const showCover = ready && !open;
    const accent = ready && !document.body.classList.contains("simple-appearance") &&
        data.accent && /^#[\da-f]{6}$/i.test(data.accent) ? data.accent : "";
    const title = ready ? data.name || "" : invalid ? "Приглашение на сервер" :
        state === "unavailable" ? "Не удалось загрузить приглашение" : "Загрузка приглашения…";
    const description = state === "expired" ? "Срок действия приглашения истёк" :
        state === "exhausted" ? "Лимит использований приглашения исчерпан" :
        invalid ? "Приглашение недействительно" : data.description || "";

    card.className = "message-invite-card";
    card.dataset.state = state;
    card.ariaLabel = ready ? "Приглашение: %1".replace("%1", title) : "Приглашение на сервер";
    card.style.setProperty("--invite-accent", accent);
    const cover = inviteCover(ready ? data : {}, showCover);
    const heading = label("small", "Приглашение на сервер");
    if (accent) heading.style.color = withContrast(accent, getComputedStyle(document.documentElement).getPropertyValue("--selected").trim());
    const row = label("div", "");
    row.className = "invite-server";
    const icon = label("div", "");
    icon.className = "invite-server-icon";
    setServerIcon(icon,data.name||"",data.avatar,48);
    const details = label("div", "");
    const name = label("strong", title);
    const reason = label("span", description);
    reason.classList.toggle("invite-error", invalid);
    details.append(name, reason);
    row.append(icon, details);
    card.replaceChildren(cover, heading, row);
    if (!invalid) {
        const counts = inviteCounts(data);
        counts.style.visibility = ready ? "visible" : "hidden";
        card.append(counts);
        if (ready && data.greeting) {
            const greeting = label("p", data.greeting);
            paintProfile(null, greeting, { displayNameFont:data.displayNameFont });
            card.append(greeting);
        }
        const join = label("button", "Присоединиться");
        join.type = "button";
        join.className = "primary";
        join.disabled = !open;
        if (open) join.onclick = open;
        card.append(join);
    }
    if (ready) paintProfile(null, name, { displayNameFont:data.displayNameFont });
    paintOrnament(card, cover, ready ? data : {}, open ? "hover" : "always");
    cover.classList.toggle("invite-preview-cover",showCover);
    cover.hidden = !showCover && !cover.childElementCount;
}

// JoinByInviteDialog.qml uses the same preview for a pasted code and a link.
export function inviteCard(data: InvitePreview) {
    const title = data.name ?? "";
    const card = label("div", "");
    card.className = "server-invite-card";
    const cover = inviteCover(data);
    card.append(cover);
    if (data.accent && /^#[\da-f]{6}$/i.test(data.accent) && !document.body.classList.contains("simple-appearance")) {
        const accent = label("div", "");
        accent.className = "invite-accent";
        accent.style.backgroundColor = data.accent;
        card.append(accent);
    }
    const avatar = label("span", [...title][0]?.toUpperCase() ?? "?");
    avatar.className = "avatar";
    avatar.style.backgroundColor = avatarTint(title);
    setAvatar(avatar, data.avatar);
    const name = label("strong", title);
    const details = label("div", "");
    details.className = "invite-details";
    details.append(label("span", "Вас пригласили на сервер"), name);
    if (data.description) details.append(label("p", data.description));
    if (data.greeting) {
        const greeting = label("p", data.greeting);
        greeting.className = "invite-greeting";
        paintProfile(null, greeting, {displayNameFont:data.displayNameFont});
        details.append(greeting);
    }
    card.append(avatar, details);
    card.append(inviteCounts(data));
    paintProfile(avatar, name, data);
    paintOrnament(card, cover, data);
    cover.hidden = !cover.childElementCount;
    return card;
}

async function landing(request = initialPreview) {
    const get = (id: string) => document.getElementById(id)!;
    const preview = get("invite-preview");
    const code = landingCode;
    if (!code) { preview.textContent = "Приглашение не найдено"; return; }
    try {
        const response = await request;
        if (!response) throw new Error();
        if (response.status === 404) { preview.textContent = "Приглашение не найдено"; return; }
        if (!response.ok) throw new Error();
        const data = await response.json();
        if (!data.server_name) throw new Error();
        document.title = data.server_name + " - Driscord";
        const details = {
            loading: false, name: data.server_name, description: data.server_description,
            avatar: data.avatar_url, online: data.online_count, members: data.member_count,
            greeting: data.greeting, cover: data.cover_url, accent: data.appearance_accent,
            profileEffect: data.appearance_effect, profileFrame: data.appearance_frame,
            displayNameFont: data.appearance_font,
        };
        if (details.profileEffect || details.profileFrame) await loadCatalog();
        const card = inviteCard(details);
        // A hidden lazy image never starts loading. Decode offscreen before the
        // first visible layout so the avatar, banner and actions appear together.
        await Promise.all([...card.querySelectorAll("img")].map(image => {
            image.loading = "eager";
            return image.decode().catch(() => {});
        }));
        preview.replaceChildren(card);
    } catch {
        const retry = label("button", "Повторить");
        retry.onclick = () => {
            retry.disabled = true;
            void landing(fetchPreview(code));
        };
        preview.replaceChildren(label("p", "Не удалось загрузить приглашение."), retry);
        return;
    }
    const web = get("open-web") as HTMLAnchorElement;
    web.href = "/?invite=" + code;
    web.textContent = "Открыть в браузере";
    const app = get("open-app") as HTMLAnchorElement;
    const testing = location.origin === "https://testing.web.driscord.org";
    const api = testing ? "https://api-testing.driscord.org" : production ? "https://api.driscord.org" : location.origin;
    app.href = (testing ? "driscord-testing" : "driscord") + "://invite?code=" + code + "&api=" + encodeURIComponent(api);
    app.textContent = "Открыть в приложении";
    const field = get("invite-code") as HTMLInputElement;
    field.value = code;
    field.ariaLabel = "Код приглашения";
    field.onfocus = () => field.select();
    const copy = get("copy-code");
    copy.textContent = "Копировать";
    copy.onclick = async () => {
        try {
            await navigator.clipboard.writeText(code);
            copy.textContent = "Скопировано";
        } catch { field.focus(); field.select(); }
    };
    get("invite-options").hidden = false;
}

if (isLanding) {
    await landing();
    document.querySelector("main")!.hidden = false;
}
