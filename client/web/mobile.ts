import type { Channel, Conversation, MobileFeed, Server } from "./driscord_web.js";
import { avatarTint, setAvatar } from "./settings.js";
import { mountMobileNavigation, navigationDepth } from "./chat/mobile-navigation.js";
export { mountMembersDrawer } from "./chat/members-drawer.js";

type MobileMode = "home" | "server" | "content";

export type MobileState = {
    mode: MobileMode;
    serverId: string;
    serverName: string;
    serverAccent: string;
    servers: Server[];
    channels: Channel[];
    conversations: Conversation[];
    calls: {id:string;name:string;accept:()=>void}[];
    voiceId: string;
    callShown: boolean;
    returnToCall(): void;
    feed?: MobileFeed;
    memberCount?: number;
    memberLoading?: boolean;
    voiceMemberCount?: number;
};

export type MobileView = {
    refresh(): void;
    destroy(): void;
};

const byId = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;

function node(tag: string, text = "", className = "") {
    const result = document.createElement(tag);
    result.textContent = text;
    result.className = className;
    return result;
}

function icon(name: string) {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", "#i-" + name);
    svg.append(use);
    return svg;
}

function actionButton(label: string, iconName: string, action: () => void, className = "") {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "mobile-action " + className;
    button.setAttribute("aria-label", label);
    button.title = label;
    button.append(icon(iconName));
    button.onclick = action;
    return button;
}

function menuButton(label: string, action: () => void) {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = label;
    button.className = "mobile-menu-action";
    button.setAttribute("role", "menuitem");
    button.onclick = action;
    return button;
}

// MobileChatRow.qml. Only the actions are shared with the desktop sidebar.
function chatRow(item:Server, activate:()=>void, kind:"direct"|"server"|"voice"|"text"|"space"|"call", symbol = "", accent = "") {
    const row = document.createElement("button");
    row.type = "button";
    row.className = "mobile-row";
    row.dataset.id = item.id;
    row.dataset.kind = kind;
    row.dataset.name = item.name;
    if (kind === "voice" && /^#[\da-f]{6}$/i.test(accent)) {
        row.dataset.accent = "";
        row.style.setProperty("--mobile-room-accent", accent);
    }
    row.onclick = activate;
    const topic = kind === "text";
    const face = node("span", "", "mobile-avatar");
    if (symbol || topic) {
        face.classList.add("mobile-symbol");
        if (symbol) face.append(icon(symbol));
        else {
            face.textContent = [...item.name][0]?.toUpperCase() ?? "";
            face.style.backgroundColor = "var(--avatar-" + (Math.abs(Number(item.id)) % 6) + ")";
        }
    } else {
        face.textContent = [...item.name][0]?.toUpperCase() ?? "";
        face.style.backgroundColor = avatarTint(item.name);
        setAvatar(face,item.avatar);
    }
    const body = node("span","","mobile-row-body");
    const title = node("span","","mobile-row-title");
    if (kind === "server") title.append(icon("users"));
    title.append(node("span",item.name));
    body.append(title);
    const author=item.own ? "Вы" : item.unknownAuthor ? "Неизвестный пользователь" : item.author || "";
    if (topic && author) body.append(node("span",author));
    const phrases = {call:"Голосовой звонок",gif:"Отправил GIF",join:"%1 присоединился к группе.",
        leave:"%1 покинул группу.",kick:"%1 удалён из группы.",other:"%1"};
    const message = item.notice ? phrases[item.notice].replace("%1",()=>author) :
        item.preview?.trim().replace(/\s+/g," ") || (item.hasAttachments?"Отправил вложение":"");
    const preview = !topic && author && message ? author + ": " + message : message;
    body.append(node("span",preview,"mobile-preview"));
    const end = node("span","","mobile-end");
    if (kind !== "voice" && item.timestamp) {
        const date = new Date(item.timestamp);
        const pad = (n:number)=>String(n).padStart(2,"0");
        if (!isNaN(date.getTime())) end.append(node("time",date.toDateString()===new Date().toDateString()
            ? pad(date.getHours()) + ":" + pad(date.getMinutes()) : pad(date.getDate()) + "." + pad(date.getMonth()+1)));
    }
    if (kind !== "voice" && item.unread) end.append(node("span","","mobile-unread"));
    row.setAttribute("aria-label",[item.name,author,message,item.unread?"непрочитано":""].filter(Boolean).join(", "));
    row.append(face,body,end);
    return row;
}


export function mountMobile(getState: () => MobileState): MobileView {
    const app = byId("app");
    const channels = byId("channels");
    const servers = byId("servers");
    const row = byId("app-main-row");
    const navigation = mountMobileNavigation(app, row);
    const ongoing = document.createElement("button");
    ongoing.type = "button";
    ongoing.className = "mobile-ongoing-call";
    ongoing.hidden = true;
    ongoing.onclick = () => getState().returnToCall();
    row.before(ongoing);
    const screen = node("div", "", "mobile-screens");
    screen.hidden = true;

    const home = node("section", "", "mobile-home");
    home.setAttribute("aria-label", "Чаты и звонки");
    const homeHeader = node("header", "", "mobile-header");
    const homeTitle = node("h1", "Чаты");
    const createMenu = node("div", "", "mobile-popover");
    createMenu.popover = "auto";
    const createButton = actionButton("Новая переписка", "pencil", () => {
        if (createMenu.matches(":popover-open")) createMenu.hidePopover();
        else createMenu.showPopover();
    });
    createButton.setAttribute("aria-haspopup", "menu");
    const createItems = node("div", "", "mobile-popover-items");
    createMenu.append(createItems);
    homeHeader.append(homeTitle, createButton);

    const homeSearch = document.createElement("input");
    homeSearch.type = "search";
    homeSearch.className = "mobile-search";
    homeSearch.placeholder = "Поиск чатов";
    homeSearch.setAttribute("aria-label", "Поиск чатов");
    const homeList = node("div", "", "mobile-list mobile-home-list");
    const homeEmpty = node("p", "Переписок пока нет.", "mobile-empty");
    homeList.setAttribute("role", "list");
    const callsList = node("div", "", "mobile-list mobile-calls-list");
    const callsEmpty = node("p", "Активных звонков нет", "mobile-empty");
    callsList.hidden = true;
    callsEmpty.hidden = true;
    const homeBody = node("div", "", "mobile-home-body");
    homeBody.append(homeList, homeEmpty, callsList, callsEmpty);

    const tabs = node("nav", "", "mobile-tabs");
    tabs.setAttribute("aria-label", "Навигация");
    let activeTab: "chats" | "calls" = "chats";
    const tab = (label: string, iconName: string, selected: boolean, activate: () => void) => {
        const button = document.createElement("button");
        button.type = "button";
        button.className = "mobile-tab";
        button.setAttribute("aria-current", String(selected));
        button.append(icon(iconName), node("span", label));
        button.onclick = activate;
        return button;
    };
    function selectTab(next: typeof activeTab) {
        homeSearch.blur();
        if (next === activeTab) return;
        activeTab = next;
        homeBody.dataset.tab = next;
        refresh();
    }
    const chatsTab = tab("Чаты", "chat", true, () => selectTab("chats"));
    const callsTab = tab("Звонки", "phone", false, () => selectTab("calls"));
    const profileTab = tab("Профиль", "user", false, () => { homeSearch.blur(); window.dispatchEvent(new CustomEvent("driscord-settings", {detail:"home"})); });
    tabs.append(chatsTab, callsTab, profileTab);
    home.append(homeHeader, createMenu, homeSearch, homeBody, tabs);

    const server = node("section", "", "mobile-server");
    server.setAttribute("aria-label", "Сервер");
    const serverHeader = node("header", "", "mobile-header mobile-server-header");
    const back = actionButton("Назад к чатам", "arrow-left", () => { serverSearch.blur(); byId<HTMLButtonElement>("home").click(); });
    const serverHeading = node("div", "", "mobile-server-heading");
    const serverTitle = node("strong");
    const serverMembers = node("span", "", "mobile-server-members");
    serverHeading.append(serverTitle, serverMembers);
    const serverMore = actionButton("Действия с сервером", "more-horizontal", () => {
        if (serverMenu.matches(":popover-open")) serverMenu.hidePopover();
        else serverMenu.showPopover();
    });
    serverMore.setAttribute("aria-haspopup", "menu");
    const serverMenu = node("div", "", "mobile-popover");
    serverMenu.popover = "auto";
    const serverMenuItems = node("div", "", "mobile-popover-items");
    serverMenu.append(serverMenuItems);
    serverHeader.append(back, serverHeading, serverMore);

    const serverSearch = document.createElement("input");
    serverSearch.type = "search";
    serverSearch.className = "mobile-search";
    serverSearch.placeholder = "Поиск на сервере";
    serverSearch.setAttribute("aria-label", "Поиск на сервере");
    const voiceDialog = document.createElement("dialog");
    voiceDialog.className = "mobile-voice-dialog";
    voiceDialog.setAttribute("aria-labelledby", "mobile-voice-title");
    const voiceHeading = node("header", "", "mobile-dialog-header");
    voiceHeading.tabIndex = -1;
    voiceHeading.autofocus = true;
    const voiceTitle = node("h2", "Голосовые комнаты");
    voiceTitle.id = "mobile-voice-title";
    const closeVoice = actionButton("Закрыть", "close", () => voiceDialog.close());
    voiceHeading.append(voiceTitle, closeVoice);
    const voiceRows = node("div", "", "mobile-list mobile-voice-list");
    const voiceEmpty = node("p", "Голосовых комнат пока нет", "mobile-empty");
    voiceDialog.append(voiceHeading, voiceRows, voiceEmpty);
    const voiceRoomsButton = document.createElement("button");
    voiceRoomsButton.type = "button";
    voiceRoomsButton.className = "mobile-voice-rooms-button";
    voiceRoomsButton.onclick = () => { serverSearch.blur(); voiceDialog.showModal(); };
    const serverList = node("div", "", "mobile-list mobile-server-list");
    const serverEmpty = node("p", "Текстовых каналов пока нет", "mobile-empty");
    server.append(serverHeader, serverMenu, serverSearch, voiceRoomsButton, serverList);
    screen.append(home, server);
    row.append(screen);
    app.append(voiceDialog);
    const bannerSize = new ResizeObserver(() => {
        app.style.setProperty("--ongoing-height", ongoing.offsetHeight + "px");
    });
    bannerSize.observe(ongoing);

    function filtered(list: HTMLElement, query: string) {
        const needle = query.trim().toLocaleLowerCase();
        const rows = [...list.querySelectorAll<HTMLElement>(".mobile-row")];
        let visible = 0;
        for (const item of rows) {
            const matches = !needle || (item.dataset.name || "").toLocaleLowerCase().includes(needle);
            item.hidden = !matches;
            if (matches) visible++;
        }
        return visible;
    }

    function populateCreateMenu() {
        createItems.replaceChildren();
        const actions: [string, string][] = [
            ["Новая переписка", ".direct-heading button"],
            ["Создать сервер", "#create-server"],
            ["Присоединиться к серверу", "#join-server"],
        ];
        for (const [label, selector] of actions) {
            const source = app.querySelector<HTMLButtonElement>(selector);
            if (!source || source.hidden) continue;
            const item = menuButton(label, () => { createMenu.hidePopover(); homeSearch.blur(); source.click(); });
            createItems.append(item);
        }
    }

    function renderHome() {
        populateCreateMenu();
        homeTitle.textContent = activeTab === "chats" ? "Чаты" : "Звонки";
        homeSearch.hidden = activeTab !== "chats";
        homeList.hidden = activeTab !== "chats";
        homeEmpty.hidden = activeTab !== "chats";
        callsList.hidden = activeTab !== "calls";
        callsEmpty.hidden = activeTab !== "calls";
        chatsTab.setAttribute("aria-current", String(activeTab === "chats"));
        callsTab.setAttribute("aria-current", String(activeTab === "calls"));

        if (activeTab === "chats") {
            const chatScrollTop = homeList.scrollTop;
            homeList.replaceChildren();
            const state = getState();
            // ChatFeedModel.cpp puts Saved Messages first, then sorts by last message.
            const feed = [
                ...state.conversations.map(item=>({item, server:false, saved:!!item.savedMessages})),
                ...state.servers.map(item=>({item:{...item,...state.feed?.servers[item.id]}, server:true, saved:false}))
            ];
            feed.sort((a,b)=>{
                const savedOrder = Number(b.saved) - Number(a.saved);
                if (savedOrder) return savedOrder;
                const first = BigInt(a.item.lastMessageId || "0");
                const second = BigInt(b.item.lastMessageId || "0");
                return first === second ? 0 : first > second ? -1 : 1;
            });
            for (const {item,server,saved} of feed) {
                const source = (server ? servers : channels).querySelector<HTMLButtonElement>(
                    'button[data-id="' + CSS.escape(item.id) + '"]');
                if (source) homeList.append(chatRow(item,()=>{ homeSearch.blur(); source.click(); }, server?"server":"direct",saved?"star":""));
            }
            const visible = filtered(homeList, homeSearch.value);
            homeEmpty.textContent = homeSearch.value !== "" ? "Чаты не найдены" : "Переписок пока нет.";
            homeEmpty.hidden = visible > 0;
            homeList.scrollTop = chatScrollTop;
        }

        if (activeTab === "calls") {
            const callsScrollTop = callsList.scrollTop;
            callsList.replaceChildren();
            const state = getState();
            if (state.voiceId) {
                callsList.append(chatRow({id:"active",name:callTitle.textContent || state.serverName,preview:"Вернуться к звонку"},
                    state.returnToCall,"call","phone"));
            }
            for (const call of state.calls) {
                callsList.append(chatRow({id:call.id,name:call.name,preview:"Присоединиться к звонку"},
                    call.accept,"call","phone"));
            }
            callsEmpty.hidden = callsList.childElementCount > 0;
            callsList.scrollTop = callsScrollTop;
        }
    }

    function renderServer() {
        const state = getState();
        serverTitle.textContent = state.serverName;
        serverMembers.textContent = state.memberLoading ? "Загрузка…" : "Участников: %1".replace("%1",String(state.memberCount ?? 0));
        voiceRoomsButton.textContent = "Голосовые комнаты - участников: %1".replace("%1",String(state.voiceMemberCount || 0));
        const serverScrollTop = serverList.scrollTop;
        const voiceScrollTop = voiceDialog.scrollTop;
        serverList.replaceChildren();
        voiceRows.replaceChildren();
        const needle=serverSearch.value.trim().toLocaleLowerCase();
        const spaceRows: HTMLElement[] = [];
        for (const original of state.channels) {
            const channel={...original,...state.feed?.channels[original.id]};
            const source=channels.querySelector<HTMLButtonElement>('button[data-id="'+CSS.escape(channel.id)+'"]');
            if (!source) continue;
            const {kind}=channel;
            if (kind==="text" && !channel.name.toLocaleLowerCase().includes(needle)) continue;
            const preview = kind==="space" ? "Пространство" : kind==="voice"
                ? channel.id===state.voiceId ? "Вернуться к звонку" : source.querySelector(".voice-timer")?.textContent || "Войти в голосовую комнату"
                : channel.preview;
            const row = chatRow(kind === "voice" ? {...channel, author:"", preview, timestamp:"", unread:false} : {...channel,preview},
                ()=>{
                    serverSearch.blur();
                    if (kind === "voice") voiceDialog.close();
                    source.click();
                }, kind, kind==="voice"?"headphones":kind==="space"?"space":"",
                kind === "voice" ? channel.accent || state.serverAccent : "");
            const settings = source.querySelector<SVGElement>('.channel-gear.channel-settings');
            if (kind!=="space" && settings) row.oncontextmenu = event => {
                event.preventDefault();
                serverSearch.blur();
                if (voiceDialog.open) voiceDialog.close();
                settings.dispatchEvent(new MouseEvent("click",{bubbles:true}));
            };
            if (kind==="voice") {
                const container = node("div", "", "mobile-voice-room");
                const chatIcon = source.querySelector<SVGElement>('.channel-gear.channel-chat');
                container.append(row);
                if (chatIcon) container.append(actionButton("Открыть чат","chat",()=>{
                    serverSearch.blur();
                    voiceDialog.close();
                    chatIcon.dispatchEvent(new MouseEvent("click",{bubbles:true}));
                }, "mobile-voice-room-chat"));
                voiceRows.append(container);
            } else if (kind === "space") spaceRows.push(row);
            else serverList.append(row);
        }
        serverList.append(...spaceRows);
        serverEmpty.textContent = state.memberLoading ? "Загрузка…" : needle ? "Чаты не найдены" : "Текстовых каналов пока нет";
        serverEmpty.hidden = !!serverList.querySelector('[data-kind="text"]');
        serverList.prepend(serverEmpty);
        voiceEmpty.hidden = voiceRows.childElementCount > 0;
        serverList.scrollTop = serverScrollTop;
        voiceDialog.scrollTop = voiceScrollTop;
        renderServerMenu();
    }

    function renderServerMenu() {
        serverMenuItems.replaceChildren();
        const actions: [string, string][] = [
            ["Участники", "#members-toggle"],
            ["Настройки сервера", "#server-settings"],
            ["Пригласить участников", "#invite-users"],
            ["Создать канал", ".channel-add"],
        ];
        for (const [label, selector] of actions) {
            const source = app.querySelector<HTMLButtonElement>(selector);
            if (!source || source.hidden || source.disabled) continue;
            const item = menuButton(label, () => { serverMenu.hidePopover(); serverSearch.blur(); source.click(); });
            serverMenuItems.append(item);
        }
    }

    let previousMode: MobileMode | undefined;
    let previousServerId: string | undefined;
    const viewport = matchMedia("(max-width: 820px)");
    const callTitle = byId("call-title");
    // Selecting a server, its channel and chat can update in a single turn.
    // Sample the final depth before paint, never animate intermediate selections.
    let frame = 0;
    function syncNavigation() {
        const state = getState();
        const active = viewport.matches && !app.hidden;
        ongoing.hidden = !active || !state.voiceId || (state.mode === "content" && state.callShown);
        if (!ongoing.hidden) {
            const label = "Вернуться к звонку: %1".replace("%1", () => callTitle.textContent || state.serverName);
            if (ongoing.textContent !== label) ongoing.textContent = label;
        }
        if (!active) {
            cancelAnimationFrame(frame);
            frame = 0;
            navigation.update(-1);
        } else if (!frame) {
            frame = requestAnimationFrame(() => {
                frame = 0;
                const current = getState();
                navigation.update(navigationDepth(current.mode, current.serverId, app.classList.contains("voice-chat"),
                    current.callShown && current.voiceId.startsWith("call:")));
            });
        }
    }
    function refresh() {
        const state = getState();
        const narrow = viewport.matches;
        const visible = narrow && state.mode !== "content";
        const mode = narrow ? state.mode : undefined;
        if (mode !== previousMode) {
            delete homeBody.dataset.tab;
            previousMode = mode;
        }
        syncNavigation();
        screen.hidden = !visible;
        home.hidden = !narrow || state.mode !== "home";
        server.hidden = !narrow || state.mode !== "server";
        if (state.mode === "server" && state.serverId !== previousServerId) {
            serverSearch.value = "";
            serverList.scrollTop = 0;
            voiceDialog.scrollTop = 0;
            previousServerId = state.serverId;
        }
        if (state.mode !== "home") {
            homeSearch.blur();
            if (createMenu.matches(":popover-open")) createMenu.hidePopover();
        }
        if (state.mode !== "server") serverSearch.blur();
        if (!visible || state.mode !== "server") {
            if (voiceDialog.open) voiceDialog.close();
            if (serverMenu.matches(":popover-open")) serverMenu.hidePopover();
        }
        if (!visible && createMenu.matches(":popover-open")) createMenu.hidePopover();
        if (visible) {
            if (state.mode === "home") renderHome();
            else renderServer();
        }
    }

    homeSearch.oninput = () => {
        const visible = filtered(homeList, homeSearch.value);
        homeEmpty.textContent = homeSearch.value !== "" ? "Чаты не найдены" : "Переписок пока нет.";
        homeEmpty.hidden = visible > 0;
    };
    serverSearch.oninput = () => renderServer();
    voiceDialog.addEventListener("pointerdown", event => {
        if (event.target !== voiceDialog) return;
        const bounds = voiceDialog.getBoundingClientRect();
        if (event.clientX < bounds.left || event.clientX >= bounds.right ||
            event.clientY < bounds.top || event.clientY >= bounds.bottom) voiceDialog.close();
    });

    const sources = [channels, servers, byId("voice-status"), byId("server-name"),
        byId("incoming-call"), byId("members-list")].filter((item): item is HTMLElement => !!item);
    const observer = new MutationObserver(refresh);
    for (const source of sources) observer.observe(source, {
        subtree: true, childList: true, characterData: true, attributes: true,
        attributeFilter: ["aria-current", "hidden", "disabled", "class", "aria-pressed"],
    });
    const navigationObserver = new MutationObserver(syncNavigation);
    navigationObserver.observe(app, {attributes:true, attributeFilter:["hidden","class"]});
    navigationObserver.observe(callTitle, {childList:true});
    const activity = byId("rooms").querySelector(".activity-panel");
    if (activity) navigationObserver.observe(activity, {attributes:true, attributeFilter:["hidden"]});
    viewport.addEventListener("change", refresh);
    refresh();

    return {
        refresh,
        destroy() {
            observer.disconnect();
            navigationObserver.disconnect();
            bannerSize.disconnect();
            cancelAnimationFrame(frame);
            navigation.destroy();
            ongoing.remove();
            app.style.removeProperty("--ongoing-height");
            viewport.removeEventListener("change", refresh);
            voiceDialog.close();
            screen.remove();
            voiceDialog.remove();
        },
    };
}
