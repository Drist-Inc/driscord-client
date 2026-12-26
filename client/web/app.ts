import createClient, { type Client, type Account, type VoiceRoom, type Server, type Channel, type Writing, type Update, type PrivateCallState, type Message, type Member, type ExtraUpdate } from "./driscord_web.js";

import { mountAccount } from "./account.js";
import { outgoingRinging } from "./sounds.js";
import { avatarTint, failureText, loadVoice, mountSettings, overlaySettings, paintProfile, paintOrnament, paintRoleColor, paintTagColor,
    setAvatar, setAvatarMotion, setOverlaySettings, setServerIcon, preferences as uiStorage } from "./settings.js";
import { mountRooms } from "./rooms.js";
import { mountExtras } from "./extras.js";
import { clearServerPreference, clearTextChannelPreference, readNavigationPreference,
    readTextChannelPreference, saveHomePreference, saveServerPreference,
    saveTextChannelPreference, type NavigationPreference,
    projectVoiceRooms, updateJoinedRoom, type JoinedRoom, type RoomSnapshot, voiceBanner,
    appElement as byId, available, holdMenu, memberSections, memberState, memberStatus,
    renderGroupMembers, voiceChatResize } from "./conversation.js";
const input = byId<HTMLTextAreaElement>("message");
const send = byId<HTMLButtonElement>("send");
const sendTextOnly = byId<HTMLButtonElement>("send-text-only");
const historyPane = byId("history");
const log = byId("messages");
const older = byId<HTMLButtonElement>("older");
const app = byId("app");
const notice = byId("notice");
const clock = new Intl.DateTimeFormat("ru", { hour: "2-digit", minute: "2-digit" });

let client: Client;
let preferences: ReturnType<typeof mountSettings>;
let rooms: ReturnType<typeof mountRooms>;
let extras: ReturnType<typeof mountExtras>;
let serverId = "";
let startupNavigation: NavigationPreference | undefined;
let openingDefaultHome = false;
let restoreTextChannel = "";
let channelFold: HTMLButtonElement | undefined;
const collapsedSections = new Set<string>();
let textId = "";
let threadRootId = "";
let activeSpace = "";
let spaceServerId = "";
let spaceVoiceChannel = "";
function leaveSpace(){
    if(!activeSpace)return;
    activeSpace = "";
    spaceServerId = "";
    if (spaceVoiceChannel) byId("leave").click();
    rooms.resetSpace();
    showMemberActivity();
    client.action("rooms:space.leave","","");
}
let voiceId = "";
let voiceServerId = "";
let joiningVoice: {server:string; channel:Channel; location:string} | undefined;
let privateCall: PrivateCallState | undefined;
let voiceState: Extract<Update, ["voice", unknown]>[1]["state"] = "off";
function showCallState(newCall = false) {
    const banner = voiceBanner({state:voiceState, channel:voiceId}, privateCall, online);
    // Voice and directory events may arrive in either order. Never carry the previous
    // title into a new session or replace the current one with a late unrelated event.
    if (banner.title || (newCall && voiceId.startsWith("call:"))) {
        const title = banner.title || "Личный звонок";
        byId("call-title").textContent = title;
        byId("voice-name").textContent = title;
    }
    outgoingRinging(banner.outgoingUntil);
    // A gateway update can precede the first voice event while prepareCall is waiting.
    if (voiceState !== "off") byId("call-state").textContent = banner.status;
}
let callChannel: Channel | undefined;
let callVisible = false;
let previewChannel: Channel | undefined;

function focusCall(visible: boolean, chat = false) {
    previewChannel = undefined;
    byId("voice-preview").hidden = true;
    callVisible = visible;
    const broadcast = !!(visible && activeSpace && spaceVoiceChannel && spaceVoiceChannel === voiceId);
    const back = byId("back-to-space");
    if (!back.hidden && !broadcast) voiceUI?.closeSpaceBroadcast?.();
    back.hidden = !broadcast;
    rooms?.viewBroadcast(broadcast);
    rooms?.viewCall(visible, visible && chat);
    app.classList.toggle("show-call", visible);
    app.classList.toggle("voice-chat", visible && chat);
    if (visible && (chat || groupId) && narrow.matches) toggleMembers(false, false);
    byId("call").hidden = !visible;
    byId("expand").ariaExpanded = String(chat);
    byId("expand").ariaLabel = byId("expand").title = chat ? "Скрыть чат" : "Показать чат";
    if (visible && chat && callChannel && channels.some(row => row.id === callChannel?.id))
        selectText(callChannel);
    markChannels();
}
function previewVoice(channel: Channel, chat: boolean) {
    leaveSpace();
    focusCall(false);
    previewChannel = channel;
    const preview=byId("voice-preview");
    preview.hidden=false;
    preview.querySelector("h2")!.textContent=preview.querySelector("strong")!.textContent=channel.name;
    const toggle=byId("preview-chat");
    toggle.ariaExpanded=String(chat);
    toggle.ariaLabel=toggle.title=chat?"Скрыть чат":"Показать чат";
    toggle.onclick=()=>previewVoice(channel,!chat);
    const joinButton=byId<HTMLButtonElement>("preview-join");
    joinButton.disabled=channel.connect===false;
    joinButton.onclick=()=>void join(channel);
    app.classList.add("show-call");
    app.classList.toggle("voice-chat",chat);
    if (chat && narrow.matches) toggleMembers(false, false);
    if (chat) selectText(channel);
    markChannels();
}
let voiceAttempt = 0;
let voiceUI: typeof import("./voice.js") | undefined;
let overlayUI: typeof voiceUI;
function syncOverlay() {
    const ui = voiceUI ?? overlayUI;
    if (ui) ui.syncVoiceOverlay(voiceState, account ? participantProfile(account.id) : undefined);
    else if (account && overlaySettings().editing) {
        // Editing without a call must not initialize the media SDK or claim the microphone.
        void loadVoice().then(module => {
            overlayUI = module;
            syncOverlay();
        }).catch(() => {
            setOverlaySettings({editing:false});
            error("Не удалось загрузить модуль звонков.");
        });
    }
}
window.addEventListener("driscord-overlay-settings", syncOverlay);
let followLatest = true;
let hasOlder = false, loadingOlder = false, olderRequested = false;
const historyState = element("div","","history-state");
const olderStatus = element("span","","");
older.before(historyState);
historyState.append(olderStatus,older);
historyState.hidden = true;
function askForOlder() {
    if (!textId || !historyPane.clientHeight || !hasOlder || loadingOlder || olderRequested) return;
    if (historyPane.scrollTop > historyPane.clientHeight) return;
    olderRequested = true;
    client.older();
}
let channels: Channel[] = [];
let homeAccent = "";
let serverHomeSelected = false;
let serverRows: Server[] = [];
const drafts = new Map<string, string>();
let pending: { channel: string; text: string } | undefined;

function element(tag: string, text = "", className = "") {
    const node = document.createElement(tag);
    node.textContent = text;
    node.className = className;
    return node;
}

function icon(name: string) {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", "#i-" + name);
    svg.append(use);
    return svg;
}

const memberProfiles = new Map<string, Member>();
let membersLoading = false;
const voiceProfiles = new Map<string, Member>();
const mutedSoundboard = new Set<string>();
const participantActions: import("./voice.js").VoiceActions = {
    activityChanged: () => showMemberActivity(),
    returnToCall() { showCallChannel(true); },
    profile(id,anchor) {
        const member = memberProfiles.get(id) ?? voiceProfiles.get(id);
        if (member) extras.memberMenu(member,anchor);
    },
    canPoke:id => !!serverId && serverId === voiceServerId && voiceProfiles.has(id) && id!==account?.id,
    poke(id) {
        const member = voiceProfiles.get(id);
        if (member) extras.poke(member);
    },
    canKick:id => !!serverId && serverId === voiceServerId && id !== account?.id && !!memberProfiles.get(id)?.kick,
    kick(id) {
        const member = memberProfiles.get(id);
        if (member?.kick) extras.kick(member);
    },
    soundboard:host => extras.soundBoard(host),
    soundboardMuted:id => mutedSoundboard.has(id),
    muteSoundboard(id, muted) {
        if (muted) mutedSoundboard.add(id); else mutedSoundboard.delete(id);
        client.action("muteSoundboard",id,muted?"1":"0");
    }
};
function participantProfile(id: string) {
    if (account && id === account.id) return {name: account.displayName || account.name, avatar: account.avatarUrl};
    return voiceProfiles.get(id) ?? memberProfiles.get(id);
}
function decorateName(host:HTMLElement,profile:Member|Message,avatar:HTMLElement,compact=false){
    const label = profile.tag ? element("span",host.textContent || "","tagged-label") : host;
    paintProfile(avatar,label,profile,{compact});
    if(profile.tag){
        const tag=element("span",profile.tag,"tag");
        if(profile.tagIcon)tag.prepend(icon("server-tag-"+profile.tagIcon));
        paintTagColor(tag,profile.tagColor);
        host.classList.add("tagged-name");
        host.replaceChildren(label,tag);
    }
}
function error(text: string) {
    notice.querySelector("button")!.textContent = text === "offline" ? failureText("", "", 0, "offline") : text;
    notice.hidden = !text;
}

function sidebar(open: boolean) {
    app.classList.toggle("show-sidebar", open);
}

const narrow = matchMedia("(max-width: 820px)");
let membersOpen = !narrow.matches;
let groupOpen = true, groupId = "";
let membersDrawer: ReturnType<typeof import("./mobile.js").mountMembersDrawer> | undefined;
let mobile:import("./mobile.js").MobileView|undefined;
let mobileMode:import("./mobile.js").MobileState["mode"]="content";
let feed:import("./driscord_web.js").MobileFeed | undefined;
let feedFrame=0;
function requestFeed(){
    if (!narrow.matches || mobileMode==="content" || feedFrame) return;
    feedFrame=requestAnimationFrame(()=>{
        feedFrame=0;
        if (narrow.matches && account && mobileMode!=="content") client.action("mobileFeed","","");
    });
}
function showMobile(mode:typeof mobileMode){
    if (narrow.matches && mode !== mobileMode) toggleMembers(false, false);
    mobileMode=mode;
    requestFeed();
    mobile?.refresh();
}
async function prepareMobile(){
    if(!narrow.matches || mobile)return;
    const {mountMobile, mountMembersDrawer}=await import("./mobile.js");
    if(mobile || !narrow.matches)return;
    membersDrawer = mountMembersDrawer(app, byId("members-panel"), drawerAvailable, open => toggleMembers(open, false));
    if (membersOpen && drawerAvailable()) membersDrawer.setOpen(true);
    mobile=mountMobile(()=>({
        mode:mobileMode, serverId, serverName:byId("server-name").textContent??"", serverAccent:homeAccent,
        servers:serverRows, conversations:extras.conversations(), calls:extras.privateCalls(), channels, voiceId, feed,
        callShown: callVisible || rooms.activityPresented(), returnToCall: () => showCallChannel(false),
        memberCount:memberProfiles.size, memberLoading:membersLoading,
        voiceMemberCount:visibleRooms.reduce((n,r)=>n+r.members.length,0)
    }));
}
// Session::showCallChannel selects the call's original server without rejoining it.
function showCallChannel(minimizeActivity: boolean) {
    if (!voiceId) return;
    if (minimizeActivity) rooms.minimizeActivity();
    const space = voiceId === spaceVoiceChannel && !!activeSpace;
    const ownerId = space ? spaceServerId : voiceServerId;
    if (voiceId.startsWith("call:")) {
        extras.privateHome();
    } else if (ownerId && ownerId !== serverId) {
        const owner = serverRows.find(server => server.id === ownerId);
        if (!owner) return;
        selectServer(owner);
    }
    showMobile("content");
    sidebar(false);
    if (space) {
        serverHomeSelected = true;
        rooms.viewMap(true);
        focusCall(false);
        return;
    }
    serverHomeSelected = false;
    rooms.viewMap(false);
    focusCall(true, app.dataset.voiceChatOpen === "true");
}

function returnToList(){
    if (!narrow.matches || !mobile) { sidebar(true);return; }
    if (mobileMode === "home") return;
    if (mobileMode === "server") return byId("home").click();
    if (extras.handleChatBack()) return;
    input.blur();
    if (app.classList.contains("voice-chat")) {
        if (previewChannel) previewVoice(previewChannel,false);
        else focusCall(true,false);
        return;
    }
    if (rooms.activityPresented() && voiceId === spaceVoiceChannel) return rooms.minimizeActivity();
    if (!byId("back-to-space").hidden) return focusCall(false);
    if (callVisible && !rooms.activityPresented() && voiceUI?.clearCallFocus?.()) return;
    if (callVisible && voiceId.startsWith("call:")) return byId("home").click();
    focusCall(false);
    rooms.viewMap(false);
    sidebar(false);
    showMobile(serverId?"server":"home");
}
function setSidebarCollapsed(collapsed: boolean, persist = false) {
    collapsed = collapsed && !!serverId && !narrow.matches;
    app.classList.toggle("nav-collapsed", collapsed);
    if (channelFold) {
        const label = collapsed ? "Показать список каналов" : "Скрыть список каналов";
        channelFold.hidden = !serverId;
        const holder = document.querySelector(collapsed ? ".collapsed-sidebar-dock-content" : "#sidebar .directory");
        if(holder && byId("self-panel").parentElement!==holder) holder.append(byId("voice-status"),byId("self-panel"));
        channelFold.title = label;
        channelFold.ariaLabel = label;
        channelFold.ariaExpanded = String(!collapsed);
        channelFold.querySelector("use")?.setAttribute("href", collapsed ? "#i-arrow-right" : "#i-arrow-left");
    }
    if (persist && serverId)
        uiStorage.setItem("driscord-layout-" + account?.id + "-sidebar-" + serverId + "-collapsed", String(collapsed));
}
narrow.onchange = () => {
    toggleMembers(!narrow.matches && (!groupId || groupOpen), false);
    if (narrow.matches) {
        setSidebarCollapsed(false);
        if (!textId && !callVisible && !previewChannel && !rooms?.mapSelected() && !rooms?.activityPresented())
            showMobile(serverId ? "server" : "home");
        void prepareMobile();
    } else {
        showMobile("content");
        restoreChannels();
        if (serverId && !textId && !rooms?.mapSelected() && !previewChannel && !callVisible) {
            const first = channels.find(row => row.kind === "text");
            if (first) selectText(first);
        }
    }
};

// MainScreen.qml keeps the channel width per server and one members width.
function panelResize(side: "sidebar" | "members", label: string) {
    const left = side === "sidebar";
    const panel = byId(left ? "sidebar" : "members-panel");
    const widthProperty = "--" + side + "-width";
    const theme = getComputedStyle(document.documentElement);
    const defaultWidth = parseInt(theme.getPropertyValue(widthProperty), 10);
    const min = parseInt(theme.getPropertyValue("--panel-min"), 10);
    const max = parseInt(theme.getPropertyValue("--panel-max"), 10);
    const handle = document.createElement("div");
    handle.className = "panel-resize";
    handle.tabIndex = 0;
    handle.setAttribute("role", "separator");
    handle.setAttribute("aria-label", label);
    handle.setAttribute("aria-controls", left ? "channels" : "members-panel");
    handle.setAttribute("aria-orientation", "vertical");
    handle.setAttribute("aria-valuemin", String(min));
    handle.setAttribute("aria-valuemax", String(max));
    panel.append(handle);

    let width = defaultWidth;
    let drag: { pointer: number; x: number; initial: number; scale: number } | undefined;
    const key = () => "driscord-layout-" + account?.id + "-" + (left ? "sidebar-" + (serverId || "home") : side);
    function apply(value: number) {
        width = Number.isFinite(value) ? Math.min(max, Math.max(min, Math.round(value))) : defaultWidth;
        app.style.setProperty(widthProperty, width + "px");
        handle.setAttribute("aria-valuenow", String(width));
    }
    function save() {
        if (width === defaultWidth) uiStorage.removeItem(key());
        else uiStorage.setItem(key(), String(width));
    }
    handle.onpointerdown = event => {
        if (event.button !== 0 || !event.isPrimary || drag) return;
        handle.setPointerCapture(event.pointerId);
        const scale = panel.getBoundingClientRect().width / panel.offsetWidth;
        drag = { pointer: event.pointerId, x: event.clientX, initial: width, scale };
        handle.classList.add("dragging");
    };
    handle.onpointermove = event => {
        if (drag?.pointer !== event.pointerId) return;
        const delta = (event.clientX - drag.x) / drag.scale;
        apply(drag.initial + (left ? delta : -delta));
    };
    handle.onlostpointercapture = event => {
        if (drag?.pointer !== event.pointerId) return;
        drag = undefined;
        handle.classList.remove("dragging");
        save();
    };
    handle.ondblclick = () => { apply(defaultWidth); save(); };
    handle.onkeydown = event => {
        if (event.key === "Home") apply(min);
        else if (event.key === "End") apply(max);
        else if (event.key === "Enter") apply(defaultWidth);
        else if (event.key === "ArrowLeft" || event.key === "ArrowRight")
            apply(width + ((event.key === "ArrowRight") === left ? 1 : -1) * (event.shiftKey ? 10 : 1));
        else return;
        event.preventDefault();
        save();
    };
    return () => {
        drag = undefined;
        handle.classList.remove("dragging");
        apply(Number(uiStorage.getItem(key()) ?? defaultWidth));
        if (!left) return;
        const savedCollapse = uiStorage.getItem("driscord-layout-" + account?.id + "-sidebar-" + serverId + "-collapsed");
        setSidebarCollapsed(savedCollapse === "true");
        if (serverId) {
            if (uiStorage.getItem("driscord-layout-" + account?.id + "-server-" + serverId + "-voice-collapsed") === "true")
                collapsedSections.add("voice");
            else
                collapsedSections.delete("voice");
            const savedMembersOpen = uiStorage.getItem("driscord-layout-" + account?.id + "-server-" + serverId + "-members-open");
            toggleMembers(!narrow.matches && savedMembersOpen !== "false", false);
        } else {
            collapsedSections.delete("voice");
        }
    };
}
const restoreChannels = panelResize("sidebar", "Изменить ширину списка каналов");
const restoreMembers = panelResize("members", "Изменить ширину списка участников");

voiceChatResize(app,narrow);

function drawerAvailable() {
    return narrow.matches && !app.hidden && mobileMode !== "home" && !!(serverId || (groupId && !callVisible)) && !app.classList.contains("voice-chat");
}

function toggleMembers(open = !membersOpen, persist = true) {
    if (narrow.matches && open && !drawerAvailable()) return;
    membersOpen = open;
    byId("members-panel").classList.toggle("collapsed", !open);
    byId("members-toggle").setAttribute("aria-expanded", String(open));
    const close = byId("members-toggle-panel");
    close.setAttribute("aria-expanded", String(open));
    close.querySelector("use")!.setAttribute("href", narrow.matches ? "#i-close" : "#i-users");
    membersDrawer?.setOpen(narrow.matches && open, !narrow.matches || !drawerAvailable());
    if (!persist || narrow.matches) return;
    if (groupId) groupOpen = open;
    else if (serverId)
        uiStorage.setItem("driscord-layout-" + account?.id + "-server-" + serverId + "-members-open", String(open));
}

function showMemberProfile(person: Member, row: HTMLElement) {
    extras.memberMenu(person, row, row.closest("dialog") ?? undefined);
}

function showGroupMembers(id: string, people: Parameters<typeof renderGroupMembers>[1]) {
    if (!groupId && !id) return;
    const list = byId("group-members-list");
    if (id !== groupId) {
        groupId = id;
        app.classList.toggle("group-mode", !!id);
        byId("members-list").hidden = !!id;
        list.hidden = !id;
        list.replaceChildren();
        if (narrow.matches || id) toggleMembers(!narrow.matches && groupOpen, false);
    }
    byId("member-count").textContent = String(id ? people.length : memberProfiles.size);
    if (id) renderGroupMembers(list, people, account?.id ?? "", showMemberProfile);
}

function welcomePage(canInvite: boolean, canCreate: boolean) {
    const title = "Добро пожаловать, %1".replace("%1", () => byId("server-name").textContent || "");
    const hint = "Выберите голосовой канал, чтобы присоединиться. Как только вы войдёте, вас услышат все.";
    resetChat(title, hint);
    historyPane.scrollTop = 0;
    const page = element("section", "", "welcome-page");
    byId("intro").hidden = true;
    historyPane.prepend(page);
    function card(name: string, label: string, description: string, run: () => void, green = false) {
        const action = document.createElement("button");
        const badge = element("span", "", "welcome-icon");
        if (green) badge.classList.add("positive");
        badge.append(icon(name));
        const copy = element("span");
        copy.append(element("strong", label), element("small", description));
        action.append(badge, copy, icon("chevron-down"));
        action.onclick = run;
        page.append(action);
    }
    page.append(element("h1", title), element("p", hint));
    const serverAccent = /^#[\da-f]{6}$/i.test(homeAccent) ? homeAccent : "";
    if (serverAccent) {
        const accent = element("div", "", "welcome-accent");
        accent.style.backgroundColor = serverAccent;
        page.append(accent);
    }
    page.append(element("h3", "Голосовые каналы"));
    const grid = element("div", "", "welcome-grid");
    const cards = channels.filter(channel => channel.kind === "voice").map(channel => {
        const action = document.createElement("button");
        action.className = "welcome-channel";
        const accent = /^#[\da-f]{6}$/i.test(channel.accent ?? "") ? channel.accent : serverAccent;
        if (accent) action.style.setProperty("--room-accent", accent);
        const head = element("span", "", "welcome-channel-head");
        const elapsed = element("small", "", "voice-timer");
        head.append(icon("voice"), element("strong", channel.name), elapsed);
        const faces = element("span", "", "welcome-faces");
        const empty = element("small", "", "welcome-empty");
        const hover = () => { empty.textContent = action.matches(":hover") ?
            "Нажмите, чтобы присоединиться" : "Пока никого нет"; };
        action.onpointerenter = action.onpointerleave = hover;
        action.append(head, faces);
        grid.append(action);
        action.onclick = () => {
            byId("channels").querySelector<HTMLButtonElement>(`button[data-id="${CSS.escape(channel.id)}"]`)?.click();
        };
        return () => {
            const room = visibleRooms.find(row => row.id === channel.id);
            const members = room?.members ?? [];
            action.classList.toggle("joined", channel.id === voiceId);
            elapsed.hidden = !members.length;
            if (room && members.length) {
                elapsed.dataset.start = String(presenceReceivedAt - room.elapsed);
            } else delete elapsed.dataset.start;
            faces.replaceChildren();
            if (!members.length) {
                hover();
                faces.append(empty);
            }
            for (const peer of members.slice(0, 6)) {
                const frame = element("span", "", "welcome-face");
                const avatar = element("span", [...peer.name][0]?.toUpperCase() ?? "?", "avatar");
                avatar.style.backgroundColor = avatarTint(peer.name);
                setAvatar(avatar, peer.avatar);
                frame.append(avatar);
                faces.append(frame);
            }
            if (members.length > 6) faces.append(element("small", "+" + (members.length - 6), "welcome-more"));
        };
    });
    if (cards.length) page.append(grid);
    else page.append(element("small", "Здесь пока нет голосовых каналов."));
    refreshWelcomeCards = () => {
        for (const refresh of cards) refresh();
        updateTimers();
    };
    refreshWelcomeCards();
    page.append(element("h3", "Начните общаться на сервере", "welcome-actions"));
    if (canInvite) card("user-plus", "Пригласите друзей", "С друзьями общаться на сервере интереснее.", extras.inviteUsers);
    if (canCreate) card("voice", "Создать голосовой канал", "Отдельная комната для каждой игры, команды или темы.",
        () => extras.createChannel("voice"), true);
}

function resetChat(title: string, hint: string) {
    refreshWelcomeCards = () => {};
    historyPane.querySelector(".welcome-page")?.remove();
    textId = "";
    syncCallChat();
    threadRootId = "";
    hasOlder = olderRequested = false;
    historyState.hidden = true;
    extras.reset();
    older.hidden = true;
    pending = undefined;
    log.replaceChildren();
    byId("composer").hidden = true;
    byId("hash").setAttribute("hidden","");
    byId("channel-name").textContent = "Driscord";
    byId("greeting").textContent = title;
    byId("hint").textContent = hint;
    byId("hint").hidden = false;
    byId("intro").hidden = false;
    input.value = "";
}

type ChannelTarget = { server:string; channel:string; link?:import("./driscord_web.js").ChannelLink };
let notificationTarget: ChannelTarget | undefined;
function openChannelTarget(target:Channel,link?:ChannelTarget["link"]) {
    serverHomeSelected = false;
    if (target.kind==="space") {
        byId("channels").querySelector<HTMLButtonElement>(`[data-kind=space][data-id="${CSS.escape(target.id)}"]`)?.click();
        if (link?.roomId && activeSpace===target.id)
            roomAction("space.room",String(link.roomId),String(link.floor));
        return;
    }
    if (target.kind==="voice") {
        leaveSpace();
        if (link && target.connect!==false) void join(target);
        else if (target.id===voiceId) { callChannel=target;focusCall(true,true); }
        else previewVoice(target,true);
        return;
    }
    rooms.viewMap(false);
    focusCall(false);
    selectText(target);
}
function selectServer(server: Server, alreadySelected = false) {
    serverHomeSelected = false;
    startupNavigation = undefined;
    restoreTextChannel = "";
    byId("server-name").textContent = server.name;
    if (serverId === server.id) return;
    if (account) saveServerPreference(uiStorage,account.id,server.id);
    voiceUI?.closeParticipantMenu?.();
    focusCall(false);
    rooms.viewMap(false);
    serverId = server.id;
    restoreChannels();
    extras.server(serverId);
    voiceProfiles.clear();
    membersLoading = true;
    listedRooms = visibleRooms = [];
    showMembers([]);
    channels = [];
    byId("channels").replaceChildren();
    resetChat("Загрузка каналов…", "");
    for (const button of byId("servers").querySelectorAll("button"))
        button.setAttribute("aria-current", String(button.dataset.id === serverId));
    if (!alreadySelected) client.selectServer(serverId);
}

const serverList = byId("servers");
const serverRail = serverList.parentElement!;
if (document.documentElement.lang === "en") {
    byId("create-server").ariaLabel = "Create a server";
    byId("join-server").ariaLabel = "Join a server";
}
let railHover: { anchor: HTMLButtonElement; server?: string; tip?: HTMLElement } | undefined;
const railResize = new ResizeObserver(positionRailTip);

function positionRailTip() {
    if (!railHover?.tip) return;
    const { anchor, tip } = railHover;
    if (!anchor.isConnected || !anchor.getClientRects().length) return endServerPreview();
    const rect = anchor.getBoundingClientRect();
    const zoom = Number(document.documentElement.style.zoom) || 1;
    const left = rect.right / zoom + 12;
    tip.style.left = left + "px";
    tip.style.setProperty("--available", Math.max(0, innerWidth / zoom - left - 8) + "px");
    const center = (rect.top + rect.height / 2) / zoom;
    tip.style.top = Math.max(8, Math.min(innerHeight / zoom - tip.offsetHeight - 8, center - tip.offsetHeight / 2)) + "px";
}

function showRailTip(tip: HTMLElement) {
    if (!railHover) return;
    if (!tip.isConnected) {
        railHover.tip = tip;
        tip.setAttribute("role", "tooltip");
        document.body.append(tip);
        railResize.observe(serverRail);
        railResize.observe(railHover.anchor);
        railResize.observe(tip);
    }
    positionRailTip();
}

function endServerPreview() {
    if (!railHover) return;
    const { server, tip } = railHover;
    railHover = undefined;
    railResize.disconnect();
    if (tip) {
        tip.classList.add("closing");
        const transitions = tip.getAnimations();
        if (transitions.length) void Promise.allSettled(transitions.map(animation => animation.finished)).then(() => tip.remove());
        else tip.remove();
    }
    if (server) client.action("serverPreview", "", "");
}

function showServerPreview(data: import("./driscord_web.js").ServerPreview) {
    if (!railHover || railHover.server !== data.server || !railHover.anchor.isConnected) return;
    const previewAnchor = railHover.anchor;
    const serverTip = railHover.tip ?? element("aside", "", "rail-tip server-preview");
    serverTip.replaceChildren(element("strong",previewAnchor.ariaLabel ?? ""));
    // QML lists voice rooms before Spaces when occupancy ties.
    const sorted = data.channels.slice().sort((a,b) => b.count - a.count || Number(!!a.space) - Number(!!b.space));
    for (const channel of sorted.slice(0,3)) {
        const group=element("div");
        const title=element("div");
        title.append(icon(channel.space?"space":"voice"),element("span",channel.name));
        if (channel.space) title.append(element("small",String(channel.count)));
        group.append(title);
        const faces=element("div","","server-space-people");
        for (const person of channel.people.slice(0,3)) {
            const face=element("span",[...person.name][0]?.toUpperCase() ?? "","server-preview-face");
            face.style.backgroundColor=avatarTint(person.name);
            setAvatar(face,person.avatar);
            if (channel.space) { faces.append(face);continue; }
            const row=element("div");
            row.append(face,element("span",person.name));
            if (person.screen) row.append(icon("screen"));
            group.append(row);
        }
        if (faces.childElementCount) group.append(faces);
        if (!channel.space && channel.count>3) group.append(element("small","+"+(channel.count-3)));
        serverTip.append(group);
    }
    if (sorted.length>3) serverTip.append(element("small",sorted.length===4?"Ещё 1 канал":"Ещё каналов: %1".replace("%1",String(sorted.length-3))));
    showRailTip(serverTip);
}
function describeServer(button: HTMLButtonElement) {
    const en = document.documentElement.lang === "en";
    const activity = button.dataset.activity;
    button.ariaDescription = [
        button.classList.contains("unread") && (en ? "unread messages" : "непрочитанные сообщения"),
        activity === "stream" && (en ? "screen sharing" : "идёт трансляция экрана"),
        activity === "voice" && (en ? "voice channel active" : "активен голосовой канал"),
        activity === "space" && (en ? "Space occupied" : "в пространстве есть участники")
    ].filter(Boolean).join(", ");
}
function showBadges(badges:Record<string,string>) {
    for (const button of byId("servers").querySelectorAll<HTMLButtonElement>("button[data-id]")) {
        const badge=badges[button.dataset.id!];
        if (button.dataset.activity===badge) continue;
        button.querySelector(".server-activity")?.remove();
        if (badge) {
            const mark=element("span","","server-activity");
            mark.append(icon(badge==="stream"?"screen":badge));
            button.dataset.activity=badge;
            button.append(mark);
        } else delete button.dataset.activity;
        describeServer(button);
    }
}
// ServerColumn.qml requests a preview only for servers. The other rail tiles show their label immediately.
serverRail.addEventListener("pointerenter", event => {
    const anchor = event.target;
    if (event.pointerType === "touch" || !(anchor instanceof HTMLButtonElement)) return;
    endServerPreview();
    const server = anchor.parentElement === serverList ? anchor.dataset.id : undefined;
    railHover = { anchor, server };
    if (server) client.action("serverPreview", server, "");
    else showRailTip(element("aside", anchor.ariaLabel ?? "", "rail-tip"));
}, true);
serverRail.addEventListener("pointerleave", event => {
    if (event.target === railHover?.anchor) endServerPreview();
}, true);
serverRail.addEventListener("pointercancel", endServerPreview);
serverRail.addEventListener("scroll", endServerPreview);
serverRail.addEventListener("click", endServerPreview, true);
window.addEventListener("blur", endServerPreview);
window.addEventListener("resize", positionRailTip);

function showServers(servers: Server[]) {
    serverRows = servers;
    if (railHover?.server) endServerPreview();
    serverList.replaceChildren();
    for (const server of servers) {
        const button = document.createElement("button");
        button.dataset.id = server.id;
        setServerIcon(button,server.name,server.avatar);
        button.setAttribute("aria-label", server.name);
        button.setAttribute("aria-current", String(server.id === serverId));
        button.onclick = () => {
            if(narrow.matches)showMobile("server");
            selectServer(server);
        };
        serverList.append(button);
    }
    if (spaceServerId && !servers.some(server => server.id === spaceServerId)) leaveSpace();
    // Chat::start publishes an empty directory before the request returns.
    // The automatic Home fallback must not overwrite an explicit destination.
    if (!servers.length) {
        if (!extras.isHome()) {
            openingDefaultHome = true;
            try { byId("home").click(); } finally { openingDefaultHome = false; }
        }
        return;
    }
    const saved = startupNavigation;
    startupNavigation = undefined;
    if (saved && !notificationTarget && account) {
        if (saved.kind === "home") {
            if (!extras.isHome()) byId("home").click();
            return;
        }
        const restored = servers.find(row => row.id === saved.serverId);
        if (restored) {
            selectServer(restored);
            restoreTextChannel = readTextChannelPreference(uiStorage,account.id,restored.id);
            if (narrow.matches) showMobile(restoreTextChannel ? "content" : "server");
            return;
        }
        clearServerPreference(uiStorage,account.id);
        clearTextChannelPreference(uiStorage,account.id,saved.serverId);
    }
    if (extras.isHome() && !notificationTarget) return;
    if (narrow.matches && !serverId && !notificationTarget) {
        byId("home").click();
        return;
    }
    const selected = servers.find(server => server.id === serverId) ?? servers[0];
    if (selected.id === serverId) byId("server-name").textContent = selected.name;
    else selectServer(selected);
}

function fitMessage() {
    input.style.height = "auto";
    if (input.value && input.clientWidth) input.style.height = input.scrollHeight + "px";
}

// Reflow a draft when the members panel, phone layout or call window changes its width.
let messageWidth = 0;
new ResizeObserver(([entry]) => {
    if (entry.contentRect.width === messageWidth) return;
    messageWidth = entry.contentRect.width;
    fitMessage();
}).observe(input);

function updateWriting(state: Writing) {
    if (textId && state.channel === textId && extras.composition.writing(state)) updateComposer();
}

function updateComposer() {
    fitMessage();
    const edit = extras.composition.editing();
    const remaining = extras.composition.updateCounter();
    const busy = input.disabled || remaining < 0 || Boolean(pending) || extras.composition.sending();
    sendTextOnly.hidden = !!edit || !input.value.trim() || !extras.hasUploads();
    sendTextOnly.disabled = busy || extras.composition.cooling();
    send.disabled = busy || (!input.value.trim() && !(edit ? edit.files.length : extras.hasFiles())) ||
        (!edit && extras.waiting());
}

function selectText(channel: Channel) {
    serverHomeSelected = false;
    restoreTextChannel = "";
    if (account && serverId && textId !== channel.id && channel.kind === "text" && !channel.id.includes(":"))
        saveTextChannelPreference(uiStorage,account.id,serverId,channel.id);
    refreshWelcomeCards = () => {};
    historyPane.querySelector(".welcome-page")?.remove();
    const direct = channel.id.includes(":");
    if (textId !== channel.id) {
        textId = channel.id;
        threadRootId = "";
        followLatest = true;
        hasOlder = olderRequested = false;
        historyState.hidden = true;
        pending = undefined;
        log.replaceChildren();
        input.value = "";
        extras.reset();
        const draft = drafts.get(textId);
        if(draft) extras.mentions.load(draft);
        if (direct) client.action(textId.startsWith("dm:") ? "direct" : "group", textId.split(":")[1], "");
        else client.selectChannel(textId);
    }
    extras.chat(channel);
    byId("composer").hidden = false;
    input.placeholder = (direct && channel.id.startsWith("dm:") ? "Сообщение для @%1" :
        direct || channel.kind==="voice" ? "Сообщение для %1" : "Сообщение в #%1").replace("%1",()=>channel.name);
    updateComposer();
    markChannels();
}

function syncCallChat() {
    // The detached window must never adopt a preview, a DM or a different channel's messages.
    const available = !!voiceId && !!voiceServerId && voiceId !== spaceVoiceChannel && !voiceId.startsWith("call:");
    const open = available && callVisible && app.classList.contains("voice-chat") &&
        serverId === voiceServerId && textId === voiceId && channels.some(row=>row.kind==="voice" && row.id===voiceId);
    if (app.dataset.voiceChatAvailable !== String(available)) app.dataset.voiceChatAvailable = String(available);
    if (app.dataset.voiceChatOpen !== String(open)) app.dataset.voiceChatOpen = String(open);
}

function markChannels() {
    syncCallChat();
    const selected = (rooms?.mapSelected() && activeSpace && serverId === spaceServerId) || previewChannel?.id || (callVisible ? (callChannel?.id || voiceId) : textId);
    for (const button of byId("channels").querySelectorAll<HTMLButtonElement>("button[data-id]")) {
        const {id, kind} = button.dataset;
        const current = id === selected;
        button.setAttribute("aria-current", String(current));
        if (!kind) continue;
        const joined = kind === "space" ? serverId === spaceServerId && id === activeSpace && rooms.joinedSpace() === id : kind === "voice" && id === voiceId;
        button.classList.toggle("joined", joined);
        button.hidden = collapsedSections.has(kind) && !current && !joined;
        const details = button.nextElementSibling;
        if (kind === "voice" && details instanceof HTMLElement && details.classList.contains("voice-details"))
            details.hidden = button.hidden;
    }
}

async function join(channel: Channel) {
    rooms.minimizeActivity();
    leaveSpace();
    if (channel.id === voiceId) {
        callChannel = channel;
        focusCall(true);
        byId("call").scrollIntoView({ block: "nearest" });
        return;
    }
    const server = serverId;
    const location = [byId("server-name").textContent, channel.name].filter(Boolean).join(" / ");
    await prepareCall(location, () => client.join(server, channel.id), {server, channel});
}

function roomAction(name: string, id = "", value = "", room = 0) {
    if (name === "space.back") return returnToList();
    if (name === "activity.present") return showCallChannel(false);
    if (name === "activity.preview") {
        client.action("activityPreview",id,value);
        return;
    }
    if (name === "space.monitor.preview") {
        client.action("monitorPreview",id,value);
        return;
    }
    if (name === "space.leaveVoice") {
        if (spaceVoiceChannel) byId("leave").click();
        return;
    }
    const automatic = name === "space.followVoice";
    if (automatic && voiceId && voiceId !== spaceVoiceChannel) return;
    if (!automatic && name !== "space.joinVoice") {
        client.action("rooms:" + name, id, value);
        return;
    }
    const parent = serverId === spaceServerId && channels.find(row => row.kind === "space" && row.id === activeSpace);
    if (!parent || parent.connect === false || !id || room <= 0) return;
    const server = serverId;
    spaceServerId = server;
    const channel: Channel = { id, name: value, kind: "voice", mediaLimits:parent.mediaLimits };
    const location = [byId("server-name").textContent, parent.name].filter(Boolean).join(" / ");
    void prepareCall(location, () => client.joinSpace(server, id, parent.id, room), {
        server, channel, space:true, transfer:!automatic,
        valid:() => activeSpace === parent.id && serverId === server
    });
}

async function prepareCall(name: string, action: () => void, target: {
    server?:string; channel?:Channel; space?:boolean; transfer?:boolean; valid?:()=>boolean;
} = {}) {
    const attempt = ++voiceAttempt;
    const {channel, server = serverId, space, transfer = true, valid} = target;
    // Keep the live call's title, controls and permissions until the replacement joins.
    // An invite can expire while the voice module loads or another tab owns the call.
    if (!voiceId) {
        byId("voice-name").textContent = name;
        byId("call-title").textContent = channel?.name ?? name;
        focusCall(!space);
        showVoice(true, false);
        byId("call-state").textContent = "Подключение…";
    }
    try {
        const ui = await loadVoice();
        await ui.prepareVoice();
        if (attempt !== voiceAttempt) return;
        voiceUI = ui;
        ui.mount(error, participantProfile, participantActions);
        const id = account?.id;
        if (!id) return;
        if (valid && !valid()) {
            if (!voiceId) showVoice(false, false);
            return;
        }
        // Only a user joining a channel or accepting a call may transfer ownership.
        // Reconnects stay inside the original session and never take over a tab.
        const claimed = await ui.claimTabCall(id, server, channel?.id ?? textId, transfer, () => {
            if (account?.id === id) byId("leave").click();
        });
        if (attempt !== voiceAttempt || account?.id !== id) return;
        if (!claimed || (valid && !valid())) {
            if (!voiceId) {
                if (claimed) ui.releaseTabCall();
                showVoice(false, false);
            }
            if (!claimed) error("Звонок открыт в другой вкладке");
            return;
        }
        if (channel) {
            joiningVoice = {server, channel, location:name};
            if (space) spaceVoiceChannel = channel.id;
        }
        action();
    } catch {
        if (attempt !== voiceAttempt) return;
        if (!voiceId) showVoice(false, false);
        error("Не удалось загрузить модуль звонков. Проверьте соединение и попробуйте ещё раз.");
    }
}

function updateTimers() {
    for (const timer of app.querySelectorAll<HTMLElement>(".voice-timer[data-start]")) {
        const elapsed = Math.max(0, Math.floor((performance.now() - Number(timer.dataset.start)) / 1000));
        const minutes = Math.floor(elapsed / 60);
        const pad = (n: number) => String(n).padStart(2, "0");
        timer.textContent = (minutes >= 60 ? Math.floor(minutes / 60) + ":" : "") + pad(minutes % 60) + ":" + pad(elapsed % 60);
    }
}
window.setInterval(updateTimers, 1000);

let hideStreamPreview: (() => void) | undefined;
let resumeStreamPreview: (() => void) | undefined;
let previewSequence = 0;
let receivePreview: ((access:{request:string; peer:string; token:string}) => void) | undefined;

function openSpaceBroadcast(identity: string) {
    if (!activeSpace || !voiceId || spaceVoiceChannel !== voiceId || !voiceUI?.hasParticipant(identity)) return;
    hideStreamPreview?.();
    rooms.minimizeActivity();
    focusCall(true);
    voiceUI.watchFromPreview?.(identity, true);
}

function attachStreamPreview(row: HTMLButtonElement, channel: Channel, identity: string) {
    let timer = 0;
    let popup: HTMLElement | undefined;
    let release: (() => void) | undefined;
    function hide() {
        clearTimeout(timer);
        release?.();
        release = undefined;
        popup?.remove();
        popup = undefined;
        if (hideStreamPreview === hide) {
            hideStreamPreview = undefined;
            receivePreview = undefined;
        }
    }
    const dismiss = () => { clearTimeout(timer); timer = window.setTimeout(hide, 200); };
    const hover = () => display(300);
    row.onpointerenter = event => {
        if (event.pointerType === "touch") return;
        resumeStreamPreview = hover;
        hover();
    };
    row.addEventListener("pointerleave", event => {
        if (event.pointerType === "touch") return;
        if (resumeStreamPreview === hover) resumeStreamPreview = undefined;
        dismiss();
    });
    row.addEventListener("click", event => {
        if ((event as PointerEvent).pointerType !== "touch") return;
        const pill = row.querySelector(".live-badge")!.getBoundingClientRect();
        const padding = Math.max(0, (44 - pill.width) / 2);
        if (event.clientX < pill.left - padding || event.clientX >= pill.right + padding) return;
        event.stopImmediatePropagation();
        display(0);
    }, {capture: true});
    function display(delay: number) {
        clearTimeout(timer);
        if (popup) return;
        hideStreamPreview?.();
        hideStreamPreview = hide;
        timer = window.setTimeout(() => {
            if (!row.isConnected || !row.getClientRects().length ||
                document.querySelector(".member-profile[open],.media-context-menu[open]")) return hide();
            const joined = channel.id === voiceId;
            const own = identity === account?.id;
            const panel = element("div", "", "stream-preview");
            popup = panel;
            const header = element("div", "Сейчас стримит");
            header.append(element("small", "В ЭФИРЕ", "live-badge"));
            const surface = element("div", "", "preview-surface");
            const status = element("span", "Загружаем превью…");
            const frame = document.createElement("canvas");
            frame.width = 512;
            frame.height = 288;
            frame.hidden = true;
            surface.append(frame, status);
            const view = document.createElement("button");
            view.append(icon("screen"), joined ? (own ? "Открыть свой стрим" : "Смотреть стрим") : "Войти в комнату");
            view.classList.toggle("primary", !joined);
            view.onclick = () => {
                hide();
                if (joined && channel.id === spaceVoiceChannel && activeSpace) return openSpaceBroadcast(identity);
                if (joined && channel.id === voiceId) voiceUI?.watchFromPreview?.(identity);
                void join(channel);
            };
            panel.append(header, surface, view);
            panel.onpointerenter = () => clearTimeout(timer);
            panel.onpointerleave = dismiss;
            document.body.append(panel);
            const origin = row.getBoundingClientRect();
            const zoom = Number(document.documentElement.style.zoom) || 1;
            panel.style.left = Math.max(0, Math.min(origin.right / zoom + 4, innerWidth / zoom - panel.offsetWidth - 8)) + "px";
            panel.style.top = Math.max(0, Math.min(origin.top / zoom, innerHeight / zoom - panel.offsetHeight - 8)) + "px";
            if (joined && voiceUI) {
                release = voiceUI.renderStreamPreview(identity, frame, status);
                return;
            }
            // Never claim a call, publish audio or interrupt another tab for a hover preview.
            const request = identity + ":" + (++previewSequence);
            const current = () => popup === panel && panel.isConnected && !document.hidden;
            const unavailable = () => {
                if (current()) status.textContent = "Превью недоступно";
            };
            const timeout = window.setTimeout(() => {
                if (popup !== panel) return;
                receivePreview = undefined;
                unavailable();
            }, 8000);
            release = () => window.clearTimeout(timeout);
            receivePreview = access => {
                if (!current() || access.request !== request) return;
                window.clearTimeout(timeout);
                receivePreview = undefined;
                if (!access.token) return unavailable();
                void loadVoice().then(async ui => {
                    if (!current()) return;
                    await ui.prepareVoice();
                    if (current()) release = ui.renderStreamPreview(identity,frame,status,access);
                }).catch(unavailable);
            };
            client.action("streamPreview",channel.id,request);
        }, delay);
    }
}
// A modeless profile can close while the pointer is still on the same row.
document.addEventListener("close", event => {
    if (event.target instanceof HTMLDialogElement && event.target.matches(".member-profile,.media-context-menu"))
        resumeStreamPreview?.();
}, true);
window.addEventListener("blur", () => {
    resumeStreamPreview = undefined;
    hideStreamPreview?.();
});
document.addEventListener("keydown", event => { if (event.key === "Escape") hideStreamPreview?.(); });
document.addEventListener("scroll", () => hideStreamPreview?.(), true);
document.addEventListener("pointerdown", event => {
    if (!(event.target instanceof Element && event.target.closest(".stream-preview"))) hideStreamPreview?.();
});

let listedRooms: VoiceRoom[] = [];
let joinedRoom: JoinedRoom | undefined;
let visibleRooms: VoiceRoom[] = [];
let presenceReceivedAt = 0;
let refreshWelcomeCards: () => void = () => {};
// Presence refreshes rebuild the roster independently of audio events.
const speakingPeers = new Set<string>();
function voiceMemberRow(peer: VoiceRoom["members"][number], channelId: string, entered: boolean, inSpace = false) {
    const row = document.createElement("button");
    row.dataset.peer = peer.id;
    row.classList.toggle("voice-member-new", entered);
    row.classList.toggle("speaking", !!channelId && channelId === voiceId && speakingPeers.has(peer.id));
    const profile = () => extras.memberMenu(memberProfiles.get(peer.id) ?? peer, row);
    row.onclick = profile;
    holdMenu(row, () => true, event => {
        if (channelId && channelId === voiceId && voiceUI?.openParticipantMenu?.(event, peer.id, row)) return;
        profile();
    }, true);
    const avatar = element("span", [...peer.name][0]?.toUpperCase() ?? "?", "avatar");
    avatar.style.backgroundColor = avatarTint(peer.name);
    setAvatar(avatar, peer.avatar);
    setAvatarMotion(avatar, row.classList.contains("speaking"));
    const label = element("span", peer.name);
    if (inSpace) paintProfile(avatar, label, peer, {compact:true});
    else decorateName(label, peer, avatar, true);
    row.append(avatar, label);
    if (peer.camera) row.append(icon("camera"));
    if (peer.screen) {
        row.append(element("small", "В ЭФИРЕ", "live-badge"));
        const channel = inSpace ? (channelId && channelId === voiceId ? callChannel : undefined) : channels.find(item => item.id === channelId);
        if (channel && channel.connect !== false) attachStreamPreview(row, channel, peer.id);
    }
    if (peer.deafened || peer.muted) {
        for (const name of peer.deafened ? ["headphones-off", "mic-off"] : ["mic-off"]) {
            const status = icon(name);
            status.classList.add("voice-muted");
            row.append(status);
        }
    }
    return row;
}
function syncVoiceRosterActivities() {
    const label = document.documentElement.lang === "en"
        ? "Joined the activity" : "Присоединился к активности";
    const byChannel = rooms.activityParticipants(serverId);
    for (const details of byId("channels").querySelectorAll<HTMLElement>(".voice-details")) {
        const participants = byChannel.get(details.dataset.channel ?? "");
        for (const row of details.querySelectorAll<HTMLButtonElement>(".voice-roster button[data-peer]")) {
            const joined = participants?.has(row.dataset.peer ?? "");
            const existing = row.querySelector<HTMLElement>(".voice-activity");
            if (joined && !existing) {
                const badge = element("span", "", "voice-activity");
                badge.title = label;
                badge.setAttribute("aria-label", label);
                badge.setAttribute("role", "img");
                badge.append(icon("server-tag-rocket"));
                row.append(badge);
            } else if (!joined && existing) {
                existing.remove();
            }
        }
    }
}
function showPresence(data: VoiceRoom[]) {
    listedRooms = data;
    presenceReceivedAt = performance.now();
    refreshRoster();
}
function refreshRoster() {
    // All room timers are relative to the last directory snapshot, including
    // a newly connected room that has not appeared in the directory yet.
    const live = voiceServerId === serverId && voiceId !== spaceVoiceChannel ? joinedRoom : undefined;
    visibleRooms = projectVoiceRooms(listedRooms, live, memberProfiles,
        performance.timeOrigin + presenceReceivedAt);
    hideStreamPreview?.();
    voiceProfiles.clear();
    for (const room of visibleRooms) for (const peer of room.members) voiceProfiles.set(peer.id, peer);
    renderVoiceRosters(true);
    refreshWelcomeCards();
    showMemberActivity();
    if (activeSpace && serverId === spaceServerId) rooms.refreshSpacePeople();
    voiceUI?.refreshParticipants?.();
}
function renderVoiceRosters(animate: boolean) {
    resumeStreamPreview = undefined;
    for (const details of byId("channels").querySelectorAll<HTMLElement>(".voice-details")) {
        const room = visibleRooms.find(item => item.id === details.dataset.channel);
        const timer = details.previousElementSibling!.querySelector<HTMLElement>(".voice-timer")!;
        timer.hidden = !room?.members.length;
        const roster = details.querySelector<HTMLElement>(".voice-roster")!;
        const previous = new Set(Array.from(roster.querySelectorAll<HTMLButtonElement>("button"), row => row.dataset.peer));
        roster.replaceChildren();
        if (!room?.members.length) {
            delete timer.dataset.start;
            continue;
        }
        timer.dataset.start = String(presenceReceivedAt - room.elapsed);
        for (const peer of room.members.slice(0, 10)) {
            roster.append(voiceMemberRow(peer, room.id, animate && !previous.has(peer.id)));
        }
        if (room.members.length > 10) roster.append(element("small", "+" + (room.members.length - 10)));
    }
    syncVoiceRosterActivities();
    updateTimers();
}
window.addEventListener("driscord-media-state", event => {
    const snapshot = (event as CustomEvent<RoomSnapshot>).detail;
    const { participants } = snapshot;
    if (voiceServerId && voiceId !== spaceVoiceChannel && account) {
        const next = updateJoinedRoom(joinedRoom, snapshot, voiceId, account.id, Date.now());
        if (next !== joinedRoom) {
            joinedRoom = next;
            if (serverId === voiceServerId) refreshRoster();
        }
    }
    speakingPeers.clear();
    for (const peer of participants ?? []) if (peer.speaking) speakingPeers.add(peer.identity);
    for (const row of byId("channels").querySelectorAll<HTMLElement>(".voice-roster button")) {
        const joined = row.closest<HTMLElement>(".voice-details")?.dataset.channel === voiceId;
        const talking = joined && speakingPeers.has(row.dataset.peer || "");
        row.classList.toggle("speaking", talking);
        const avatar = row.querySelector<HTMLElement>(".has-avatar-reel");
        if (avatar) setAvatarMotion(avatar, talking);
    }
    for (const avatar of byId("channels").querySelectorAll<HTMLElement>(".space-roster .avatar")) {
        const talking = !!spaceVoiceChannel && !!avatar.closest(".space-roster")?.previousElementSibling?.classList.contains("joined") && speakingPeers.has(avatar.dataset.peer!);
        avatar.classList.toggle("speaking", talking);
        setAvatarMotion(avatar, talking);
    }
});

function applySpaceSettings() {
    if (!activeSpace) return;
    client.action("rooms:space.wallMode", uiStorage.getItem("driscord-space-wall-mode") ?? "1", "");
    client.action("rooms:space.movementMode", uiStorage.getItem("driscord-space-movement") ?? "1", "");
    rooms.refreshMonitors();
}
window.addEventListener("driscord-space-settings", applySpaceSettings);

let spaceRosters: import("./driscord_web.js").SpaceRosters | undefined;
function showSpaceRosters() {
    if (!spaceRosters || spaceRosters.server !== serverId) return;
    for (const list of byId("channels").querySelectorAll<HTMLElement>(".space-roster")) {
        const channel = list.previousElementSibling as HTMLButtonElement;
        const roster = spaceRosters.channels.find(entry => entry.channel === channel.dataset.id);
        list.replaceChildren();
        if (!roster) continue;
        for (const room of roster.rooms) {
            const row = document.createElement("button");
            row.title = "Войти в эту комнату";
            const name = room.id ? room.name : "За пределами комнат";
            row.append(element("span", name + (room.floor ? " - Этаж %1".replace("%1",String(room.floor)) : "")));
            for (const id of room.previews) {
                const profile = participantProfile(id);
                const avatar = element("span", [...(profile?.name || "")][0]?.toUpperCase() ?? "", "avatar");
                avatar.dataset.peer = id;
                avatar.classList.toggle("speaking", !!spaceVoiceChannel && channel.classList.contains("joined") && speakingPeers.has(id));
                avatar.style.backgroundColor = avatarTint(profile?.name ?? "");
                setAvatar(avatar, profile?.avatar);
                setAvatarMotion(avatar, avatar.classList.contains("speaking"));
                row.append(avatar);
            }
            row.append(element("span", String(room.count)));
            row.onclick = () => {
                channel.click();
                if (activeSpace === channel.dataset.id) roomAction("space.room", String(room.id), String(room.floor));
            };
            list.append(row);
        }
        if (roster.otherCount > 0) list.append(element("small", "и ещё %1".replace("%1", String(roster.otherCount))));
    }
}

function showChannels(rows: Channel[], canInvite: boolean, canCreate: boolean) {
    const selected = serverId;
    byId("server-name").onclick = () => {
        if (!serverId || serverId !== selected) return;
        serverHomeSelected = true;
        sidebar(false);
        rooms.viewMap(false);
        focusCall(false);
        welcomePage(canInvite, canCreate);
        markChannels();
    };
    preferences.spacesEnabled(rows.some(channel => channel.kind === "space"));
    channels = rows;
    const source = rows.find(row=>row.id===(spaceVoiceChannel && spaceVoiceChannel===voiceId && serverId===spaceServerId ? activeSpace : voiceId));
    if (source?.mediaLimits) voiceUI?.mediaLimits(source.mediaLimits, source.speak);
    const list = byId("channels");
    list.replaceChildren();
    for (const kind of ["text", "space", "voice"] as const) {
        const matching = rows.filter(channel => channel.kind === kind);
        if (!matching.length && kind !== "voice") continue;

        const section = element("h3", "", "channel-section");
        section.dataset.section = kind;
        if (kind === "space") {
            section.textContent = "Пространства";
        } else {
            const heading = document.createElement("button");
            heading.type = "button";
            heading.ariaExpanded = String(!collapsedSections.has(kind));
            heading.append(icon("chevron-down"), element("span", kind === "text" ? "Текстовые каналы" : "Голосовые каналы"));
            heading.onclick = () => {
                if (!collapsedSections.delete(kind)) collapsedSections.add(kind);
                heading.ariaExpanded = String(!collapsedSections.has(kind));
                if (kind === "voice" && serverId)
                    uiStorage.setItem("driscord-layout-" + account?.id + "-server-" + serverId + "-voice-collapsed",
                        String(collapsedSections.has(kind)));
                markChannels();
            };
            section.append(heading);
        }
        list.append(section);

        for (const channel of matching) {
            const button = document.createElement("button");
            button.dataset.id = channel.id;
            button.dataset.kind = kind;

            button.append(icon(kind === "text" ? "hash" : kind==="space"?"space":"voice"), element("span", channel.name));
            button.onclick = () => {
                serverHomeSelected = false;
                showMobile("content");
                sidebar(false);
                if (kind === "voice") {
                    if (channel.connect !== false) void join(channel);
                    else previewVoice(channel,false);
                }
                else if (kind === "space") {
                    if (activeSpace && (activeSpace !== channel.id || spaceServerId !== serverId)) leaveSpace();
                    focusCall(false);
                    const resume = activeSpace === channel.id && rooms.joinedSpace() === channel.id;
                    activeSpace = channel.id;
                    spaceServerId = serverId;
                    rooms.viewMap(true);
                    markChannels();
                    if (!resume) client.action("rooms:space.open", serverId, channel.id);
                    applySpaceSettings();
                }
                else {
                    rooms.viewMap(false);
                    focusCall(false);
                    selectText(channel);
                    if (!narrow.matches) input.focus();
                }
            };
            if (kind === "voice") {
                const timer = element("small", "", "voice-timer");
                timer.hidden = true;
                button.append(timer);
            }
            function channelAction(name:string,label:string,run:()=>void){
                const action=icon(name);
                action.classList.add("channel-gear", "channel-" + name);
                action.setAttribute("aria-label",label);
                const title=document.createElementNS("http://www.w3.org/2000/svg","title");
                title.textContent=label;
                action.append(title);
                action.addEventListener("click",event=>{event.stopPropagation();run();});
                action.setAttribute("role","button");
                action.setAttribute("tabindex","0");
                action.addEventListener("keydown",event=>{
                    if (event.key !== "Enter" && event.key !== " ") return;
                    event.preventDefault();
                    event.stopPropagation();
                    if (!event.repeat) run();
                });
                button.append(action);
            }
            if(kind!=="text" && canInvite)
                channelAction("user-plus","Пригласить людей",extras.inviteUsers);
            if (kind === "space")
                channelAction("end", "Покинуть пространство", () => {
                    if (activeSpace !== channel.id) return;
                    const open = rooms.mapSelected();
                    leaveSpace();
                    if (open) byId("server-name").click();
                    markChannels();
                });
            if(channel.manage)
                channelAction("settings","Изменить канал",()=>void extras.manage("channelGeneral",channel.id));
            if(kind==="voice"){
                channelAction("chat", "Открыть чат", () => {
                    showMobile("content");
                    leaveSpace();
                    const joined = channel.id === voiceId;
                    if (joined) {
                        callChannel = channel;
                        focusCall(true, true);
                    } else previewVoice(channel,true);
                    if (!narrow.matches) input.focus();
                });
            }
            list.append(button);
            if (kind === "space") list.append(element("div", "", "space-roster"));
            if (kind === "voice") {
                const details = element("div", "", "voice-details");
                details.dataset.channel = channel.id;
                details.dataset.connect = String(channel.connect !== false);
                details.append(element("div", "", "activity-chips"),element("div", "", "voice-roster"));
                list.append(details);
            }
        }
    }
    showSpaceRosters();
    if (activeSpace && serverId === spaceServerId) rooms.refreshSpacePeople();
    rooms.renderChips(serverId);
    renderVoiceRosters(false);
    const add=document.createElement("button");
    add.className="channel-add";add.textContent="+ Добавить канал";
    add.onclick=() => extras.createChannel();
    list.append(add);

    if (notificationTarget?.server===serverId && rows.length) {
        restoreTextChannel = "";
        const {channel,link}=notificationTarget;
        notificationTarget=undefined;
        const dest=rows.find(row=>row.id===channel);
        if (dest) return openChannelTarget(dest,link);
    }
    if (serverHomeSelected) {
        if (!(activeSpace && serverId === spaceServerId && rooms.mapSelected()))
            welcomePage(canInvite, canCreate);
        markChannels();
        return;
    }
    if (restoreTextChannel && rows.length) {
        const restoredText = rows.find(row => row.kind === "text" && row.id === restoreTextChannel);
        if (restoredText) {
            restoreTextChannel = "";
            return selectText(restoredText);
        }
        if (account?.id) clearTextChannelPreference(uiStorage,account.id,serverId);
        restoreTextChannel = "";
    }
    const text = rows.find(row => row.kind !== "space" && row.id === textId) ?? rows.find(row => row.kind === "text");
    const preview = previewChannel && rows.find(row=>row.kind==="voice" && row.id===previewChannel?.id);
    if (preview) return previewVoice(preview,app.classList.contains("voice-chat"));
    if (previewChannel) focusCall(false);
    if (text && (!narrow.matches || mobileMode==="content")) selectText(text);
    else if (!text) welcomePage(canInvite, canCreate);
    markChannels();
}

const rendered = new WeakMap<Element, string>();
function showMessages(messages: Message[]) {
    const atBottom = !log.childElementCount || followLatest;
    const top = historyPane.getBoundingClientRect().top;
    const anchor = atBottom ? undefined : [...log.querySelectorAll("article")].find(row =>
        row.getBoundingClientRect().bottom > top);
    const anchorId = anchor?.id;
    const previousTop = anchor?.getBoundingClientRect().top;
    const existing = new Map([...log.children].map(node => [node.id, node]));
    let cursor = log.firstElementChild;
    function place(node: Element) {
        if (node !== cursor) log.insertBefore(node, cursor);
        else cursor = node.nextElementSibling;
        existing.delete(node.id);
    }

    let previousDay = "";
    let previousAuthor = "";
    let previousTime = 0;
    for (const message of messages) {
        const date = new Date(message.time);
        const day = Number.isNaN(date.getTime()) ? "" : date.toLocaleDateString(document.documentElement.lang === "en" ? "en-US" : "ru",
            { year:"numeric", month:"long", day:"numeric" }).replace(/\s+г\.$/,"");
        const newDay = !!day && day !== previousDay && (!!previousDay || !hasOlder);
        if (newDay || message.firstUnread) {
            const id = (newDay ? "date-" : "") + (message.firstUnread ? "unread-" : "") + message.id;
            let divider = existing.get(id);
            if (!divider) {
                divider = element("div", newDay ? day : "", "date-divider");
                divider.id = id;
                if (message.firstUnread) {
                    divider.classList.add("first-unread");
                    if (newDay) divider.append(element("span","","short-line"));
                    divider.append(element("span","НОВОЕ","unread-label"));
                }
            }
            place(divider);
            previousAuthor = "";
        }
        previousDay = day;

        const id = "msg-" + message.id;
        const grouped = !message.special && !message.reply && message.authorId === previousAuthor &&
            !!message.time && !!previousTime && Math.abs(message.time-previousTime)<=7*60*1000;
        previousAuthor = message.special ? "" : message.authorId;
        previousTime = message.time;
        const old = existing.get(id);
        const key = JSON.stringify([grouped, message]);
        if (old && rendered.get(old) === key) {
            place(old);
            continue;
        }
        const row = element("article");
        row.classList.toggle("own",!!message.own&&!message.system);
        row.classList.toggle("read",!!message.own&&!!message.read);
        row.classList.toggle("system",!!message.system);
        row.id = id;
        rendered.set(row, key);
        if (grouped) row.classList.add("grouped");
        const avatar = element("div", "", "avatar");
        avatar.textContent = [...message.author][0]?.toUpperCase() ?? "?";
        avatar.style.backgroundColor = message.system ? "" : avatarTint(message.author);
        const body = element("div");
        const time = element("time", message.time ? clock.format(date) : "");
        if (message.time) time.title = date.toLocaleString("ru");
        body.append(element("b", message.author), time, element("p", message.text));
        if (message.system) {
            const icons = {
                join: message.groupEvent ? "arrow-right" : "user-plus",
                leave: message.groupEvent ? "arrow-left" : "user-minus",
                kick: "user-x", call: message.missed ? "end" : "phone"
            };
            row.dataset.event = message.system;
            row.classList.toggle("missed", !!message.missed);
            avatar.replaceChildren(icon(icons[message.system]));
        } else {
            setAvatar(avatar,message.avatar);
            const author=body.querySelector("b")!;
            decorateName(author,message,avatar);
            author.dataset.roleAuthor=message.authorId;
        }
        row.append(avatar, body);
        extras.decorate(row, body, message);
        paintRoleNames(row);
        if (old) {
            if (cursor === old) cursor = row;
            extras.messageSelection.beforeRemove(old);
            old.replaceWith(row);
        }
        place(row);
    }
    for (const removed of existing.values()) {
        extras.messageSelection.beforeRemove(removed);
        removed.remove();
    }

    if (atBottom) {
        followLatest = true;
        historyPane.scrollTop = historyPane.scrollHeight;
    } else if (anchorId && previousTop !== undefined) {
        const nextAnchor = byId(anchorId);
        if (nextAnchor?.isConnected)
            historyPane.scrollTop += (nextAnchor.getBoundingClientRect().top - previousTop) /
                (Number(document.documentElement.style.zoom) || 1);
    }
}

function paintRoleNames(root:HTMLElement) {
    for (const label of root.querySelectorAll<HTMLElement>("[data-role-author]")) {
        const color=memberProfiles.get(label.dataset.roleAuthor!)?.roleColor;
        paintRoleColor(label,color);
    }
}

function showMemberActivity(rosterChanged = false) {
    const activity = new Map<string,{screen:boolean; channel:string}>();
    for (const room of visibleRooms) {
        const channel = channels.find(item=>item.id === room.id)?.name;
        if (!channel) continue;
        for (const member of room.members) activity.set(member.id,{screen:member.screen,channel});
    }
    if (activeSpace && serverId === spaceServerId) {
        const channel = "Голосовой чат пространства";
        for (const member of rooms.spaceParticipants())
            activity.set(member.id, { screen: member.screen, channel });
        if (voiceId && voiceId === spaceVoiceChannel && account)
            activity.set(account.id, { screen: byId("screen").ariaPressed === "true", channel });
    }
    for (const row of byId("members-list").querySelectorAll<HTMLButtonElement>(".member-row")) {
        const detail = row.querySelector<HTMLElement>(".member-activity")!;
        const id = row.dataset.id!;
        const member = memberProfiles.get(id);
        if (!member) continue;
        const current = activity.get(id);
        const live = voiceId && row.classList.contains("online") ? voiceUI?.participantActivity(id) : undefined;
        const streaming = live?.screen ?? current?.screen;
        const labels = [];
        if (streaming) labels.push("Ведёт трансляцию");
        if (live?.watching) labels.push("Смотрит");
        const description = row.classList.contains("online") ? labels.join(", ") || current?.channel || "" : "";
        detail.hidden = !description;
        detail.title = description && current?.channel || "";
        if (detail.textContent !== description) {
            detail.replaceChildren();
            if (description) detail.append(icon(streaming ? "screen" : live?.watching ? "eye" : "voice"), element("span",description));
        }
        row.ariaLabel = [member.name, member.id === account?.id && "вы", member.roleLabel,
            memberStatus[memberState(member)], description].filter(Boolean).join(", ");
    }
    showSpaceRosters();
    extras?.refreshMemberProfile(rosterChanged);
}

function showMembers(members: Member[]) {
    const colorsChanged=members.some(m=>(memberProfiles.get(m.id)?.roleColor || "")!==(m.roleColor || ""));
    const previous=colorsChanged ? [] : [...memberProfiles.values()].filter(m=>m.roleColor);
    const list = byId("members-list");
    const rows = new Map(Array.from(list.querySelectorAll<HTMLButtonElement>(".member-row"), row => [row.dataset.id!, row]));
    const nodes: HTMLElement[] = [];
    const next = new Map<string, Member>();
    byId("member-count").textContent = String(members.length);
    if (!members.length && serverId) {
        const empty = element("div", "", "member-empty");
        empty.role = "status";
        if (membersLoading) empty.append(element("span", "", "member-loading"));
        empty.append(element("span", membersLoading ? "Загрузка участников…" : "Нет участников для отображения."));
        nodes.push(empty);
    }
    for (const section of memberSections(members)) {
        const title = section.name + " (" + section.members.length + ")";
        nodes.push(element("h3", title, "member-section"));
        for (const member of section.members) {
            next.set(member.id, member);
            const state = memberState(member);
            const online = available(state);
            const old = memberProfiles.get(member.id);
            const row = rows.get(member.id) ?? element("button", "", "member-row");
            row.dataset.id = member.id;
            row.classList.toggle("online", online);
            row.classList.toggle("is-self", member.id === account?.id);
            row.onclick = () => showMemberProfile(member, row);
            if (!old || !row.firstChild || old.name !== member.name || old.avatar !== member.avatar ||
                old.avatarFrame !== member.avatarFrame || old.displayNameStyle !== member.displayNameStyle ||
                old.displayNameFont !== member.displayNameFont || old.displayNameColor !== member.displayNameColor || old.color !== member.color ||
                old.roleColor !== member.roleColor || old.tag !== member.tag || old.tagIcon !== member.tagIcon ||
                old.tagColor !== member.tagColor || old.tagServerName !== member.tagServerName) {
                const avatar = element("span", [...member.name][0]?.toUpperCase() || "?", "member-avatar");
                avatar.style.backgroundColor = avatarTint(member.name);
                setAvatar(avatar,member.avatar);
                const name = element("span", member.name, "member-name");
                const {roleColor, ...profile} = member;
                paintProfile(avatar, name, profile, {hover:true, surface:member.id === account?.id ? "bgCard" : "bgSecondary"});
                if (roleColor) paintRoleColor(name,roleColor);
                const identity = element("span","","member-identity");
                identity.append(name,element("span","","member-activity"));
                row.replaceChildren(avatar,identity);
                if (member.tag) {
                    const tag = element("span", member.tag, "tag");
                    tag.prepend(icon("server-tag-" + (member.tagIcon || "shield")));
                    paintTagColor(tag,member.tagColor);
                    tag.title = member.tagServerName || "";
                    row.append(tag);
                }
            }
            row.querySelector<HTMLElement>(".member-avatar")!.dataset.status = state === "dnd" ? "do_not_disturb" : state;
            nodes.push(row);
        }
    }
    memberProfiles.clear();
    for (const [id, member] of next) memberProfiles.set(id, member);
    extras?.mentions.refresh();
    if (colorsChanged || previous.some(m=>!memberProfiles.has(m.id))) paintRoleNames(byId("chat-pane"));
    // Keep an open profile's anchor and the focused row alive on presence changes.
    const focused = list.contains(document.activeElement) ? document.activeElement as HTMLElement : null;
    for (const old of list.querySelectorAll(".member-section,.member-empty")) old.remove();
    for (const [id, row] of rows) if (!next.has(id)) row.remove();
    for (const [index, node] of nodes.entries()) {
        if (list.children[index] !== node) list.insertBefore(node, list.children[index] ?? null);
    }
    if (focused?.isConnected && document.activeElement !== focused) focused.focus({preventScroll:true});
    showMemberActivity(!membersLoading);
    if (activeSpace && serverId === spaceServerId) rooms.refreshSpacePeople();
    voiceUI?.refreshParticipants?.();
}

let account: Account | undefined;
let online = false;
const statuses = [
    ["online", "В сети", ""],
    ["invisible", "Невидимый", "Другие видят вас не в сети"],
    ["do_not_disturb", "Не беспокоить", "Отключить все уведомления"],
] as const;

function paintSelf() {
    if (!account) return;
    const name = byId("name");
    paintProfile(byId("avatar"), name, account, {compact:true, hover:true, surface:"bgFloating"});
    paintProfile(byId("self-face"),byId("self-display"),account,{surface:"popup"});
    paintOrnament(byId("self-profile"),byId("self-banner"),account);
}
window.addEventListener("driscord-decorations", paintSelf);

function reflectStatus() {
    const value = account?.visibility || "online";
    const label = statuses.find(([key]) => key === value)?.[1] ?? "Статус недоступен";
    byId("gateway").textContent = online ? label : "Подключение…";
    byId("selected-status").textContent = label;
    byId("avatar").dataset.status = online ? value : "offline";
    byId("self-profile").dataset.status = value;
    for (const choice of byId("status-menu").querySelectorAll<HTMLButtonElement>("button"))
        choice.ariaChecked = String(choice.dataset.status === value);
}

function showVoice(visible: boolean, connected: boolean) {
    const panel = byId("voice-status");
    panel.hidden = !visible;
    if (!visible) {
        callChannel = undefined;
        focusCall(false);
        if (channels.some(c => c.kind === "voice" && c.id === textId)) {
            const fallback = channels.find(c => c.kind === "text");
            if (fallback) selectText(fallback);
        }
    }
    panel.classList.toggle("connected", visible && connected);
    panel.querySelector<HTMLElement>(".controls")!.hidden = !connected;
    if (voiceUI?.setCallConnected) voiceUI.setCallConnected(connected);
    else byId<HTMLButtonElement>("voice-stats").disabled = !connected;
    if (visible) setSidebarCollapsed(false);
}

function mountSidebar() {
    const menu = byId("self-profile");
    const choices = byId("status-menu");
    for (const [value, label, description] of statuses) {
        const button = document.createElement("button");
        button.dataset.status = value;
        button.setAttribute("role", "menuitemradio");
        const caption = element("span", label);
        if (description) caption.append(element("small", description));
        button.append(element("span", "", "presence"), caption, icon("check"));
        button.onclick = () => {
            choices.hidePopover();
            if (account && value !== account.visibility) client.updateProfile(account.displayName || "", value);
        };
        choices.append(button);
    }
    byId("choose-status").onclick = () => {
        menu.hidePopover();
        choices.showPopover();
        choices.querySelector<HTMLButtonElement>('[aria-checked="true"]')?.focus();
    };
    byId("edit-self").onclick = () => {
        menu.hidePopover();
        window.dispatchEvent(new CustomEvent("driscord-settings", {detail: "profile"}));
    };
    byId("copy-self-id").onclick = async () => {
        if (!account) return;
        try {
            await navigator.clipboard.writeText(account.id);
            menu.hidePopover();
        } catch { error("Не удалось скопировать ID пользователя"); }
    };

    const voice = byId("voice-status");
    const reflectMedia = () => {
        const mic = byId("mic").ariaPressed !== "false";
        const deaf = byId("deafen").ariaPressed === "true";
        rooms.suppressActivityAudio(deaf || !!voiceUI?.silentOutput());
        const sharing = byId("screen").ariaPressed === "true";
        byId("mic").querySelector("use")?.setAttribute("href", mic && !deaf ? "#i-mic" : "#i-mic-off");
        byId("deafen").querySelector("use")?.setAttribute("href", deaf ? "#i-headphones-off" : "#i-headphones");
        byId("camera").querySelector("use")?.setAttribute("href",
            byId("camera").ariaPressed === "true" ? "#i-video-off" : "#i-camera");
        byId("stream-row").hidden = !sharing;
    };
    const observer = new MutationObserver(reflectMedia);
    window.addEventListener("driscord-output-volume",reflectMedia);
    for (const id of ["camera", "screen", "mic", "deafen"])
        observer.observe(byId(id), { attributes: true, attributeFilter: ["aria-pressed"] });
    new ResizeObserver(() => {
        byId("sidebar").style.setProperty("--voice-height", voice.hidden ? "0px" : (voice.offsetHeight + 8) + "px");
    }).observe(voice);
    byId("stream-settings").onclick = () => window.dispatchEvent(new CustomEvent("driscord-settings", {detail:"camera"}));
    byId("stop-stream").onclick = () => byId("screen").click();
    byId("voice-name").onclick = () => showCallChannel(true);
    for (const id of ["mic", "deafen"]) {
        const button = byId<HTMLButtonElement>(id);
        button.onclick = async () => {
            try {
                const ui = await loadVoice();
                await ui.prepareVoice();
                ui.mount(error, participantProfile, participantActions);
                voiceUI = ui;
                button.click();
            } catch { error("Не удалось загрузить модуль звонков."); }
        };
    }
}

function update(...[type, data]: Update) {
    if (type === "accountAction") {
        if (data.action === "register" && data.state === "error" && data.message) error(data.message);
        if (data.action === "updateProfile") {
            byId<HTMLButtonElement>("choose-status").disabled = data.state === "pending";
            if (data.state === "error" && data.message) error(data.message);
        }
        window.dispatchEvent(new CustomEvent("driscord-account-action", { detail: data }));
        return;
    }
    if (type === "account") {
        const ready = data.state === "ready";
        const previousAccountId = account?.id;
        if (account?.id !== (ready ? data.id : undefined)) notice.hidden = true;
        if (data.error) error(data.error);
        account = ready ? {...(account?.id === data.id ? account : {}), ...data} : undefined;
        if (previousAccountId !== account?.id) {
            startupNavigation = account ? readNavigationPreference(uiStorage,account.id) : undefined;
            restoreTextChannel = "";
        }
        // The first pending notifications come from loading and rotating the stored session.
        // Keep the login form visible during a later manual login.
        if (data.state !== "pending") {
            byId("session-restore").hidden = true;
            byId("auth").hidden = ready;
        }
        app.hidden = !ready;
        if (!ready) endServerPreview();
        window.dispatchEvent(new CustomEvent("driscord-account", { detail: account ?? data }));
        extras.account(account ?? data);
        if (ready) {
            restoreMembers();
            byId("name").textContent = data.displayName || data.name;
            const initial = [...(data.displayName || data.name)][0]?.toUpperCase() || "?";
            byId("avatar").textContent = initial;
            byId("avatar").style.backgroundColor = byId("self-face").style.backgroundColor =
                avatarTint(data.displayName || data.name);
            setAvatar(byId("avatar"), account?.avatarUrl);
            byId("self-display").textContent = data.displayName || data.name;
            byId("self-username").textContent = "@" + data.name;
            byId("self-face").textContent = initial;
            setAvatar(byId("self-face"), account?.avatarUrl);
            byId("self-banner").style.setProperty("--cover-tint", account?.profileAccent || "var(--brand)");
            setAvatar(byId("self-banner"), account?.profileBannerUrl);
            paintSelf();
            voiceUI?.refreshParticipants?.();
            syncOverlay();
            reflectStatus();
        } else if (data.state !== "pending") {
            activeSpace = spaceVoiceChannel = "";
            spaceServerId = "";
            spaceRosters = undefined;
            preferences.spacesEnabled(false);
            preferences.reset();
            rooms.close();
            ++voiceAttempt;
            voiceUI?.resetCall();
            voiceUI?.releaseTabCall();
            notificationTarget = undefined;
            serverId = voiceId = voiceServerId = "";
            groupOpen = true;
            if (narrow.matches) toggleMembers(false, false);
            joiningVoice = undefined;
            syncCallChat();
            mutedSoundboard.clear();
            privateCall = undefined;
            outgoingRinging("");
            voiceState = "off";
            if (overlaySettings().editing) setOverlaySettings({editing:false});
            else syncOverlay();
            memberProfiles.clear();
            voiceProfiles.clear();
            listedRooms = visibleRooms = [];
            joinedRoom = undefined;
            membersLoading = false;
            channels = [];
            drafts.clear();
            sidebar(false);
            serverRows = [];
            feed = undefined;
            byId("servers").replaceChildren();
            byId("channels").replaceChildren();
            online = false;
            byId("self-profile").hidePopover();
            byId("status-menu").hidePopover();
            showVoice(false, false);
            resetChat("Загрузка…", "");
        }
        return;
    }
    if (app.hidden) return;
    if (type==="unreadServers" || type==="servers" || type==="channels") requestFeed();
    switch (type) {
        case "mobileFeed":
            feed=data;
            mobile?.refresh();
            break;
        case "activityPopup":
            rooms.activityPopup(data);
            break;
        case "activity":
            rooms.updateActivity(data as Parameters<typeof rooms.updateActivity>[0]);
            rooms.renderChips(serverId);
            syncVoiceRosterActivities();
            break;
        case "spaceRosters":
            spaceRosters = data;
            showSpaceRosters();
            break;
        case "spacePresence":
            if (data.server === spaceServerId && data.channel === activeSpace) {
                rooms.spacePresence(data);
                showMemberActivity();
            }
            break;
        case "spaceRoomGrid":
            if (data.channel === activeSpace) rooms.roomGrid(data);
            break;
        case "space":
            const space = data as Parameters<typeof rooms.updateSpace>[0];
            if (activeSpace && space.server === spaceServerId && space.channel === activeSpace) {
                const previous = rooms.joinedSpace();
                void rooms.updateSpace(space);
                if (previous !== rooms.joinedSpace()) markChannels();
            }
            break;
        case "accountSettings": preferences.connections.update(data); break;
        case "telegram": preferences.connections.showTelegram(data); break;
        case "servers": showServers(data); break;
        case "serverPreview": showServerPreview(data); break;
        case "streamPreview":
            if(data.request.includes(":monitor:")) rooms.monitorAccess(data);
            else if(data.request.includes(":activity:")) rooms.activityAccess(data);
            else receivePreview?.(data);
            break;
        case "spaceMonitors":
            if(data.channel===activeSpace) rooms.monitors(data.assignments);
            break;
        case "unreadServers":
            for (const button of serverList.querySelectorAll("button")) {
                const unread = data.includes(button.dataset.id!);
                if (button.classList.contains("unread") === unread) continue;
                button.classList.toggle("unread", unread);
                describeServer(button);
            }
            break;
        case "serverActivity": showBadges(data); break;
        case "channels":
            // Only a confirmed join or creation can move the user away from their current server or DM.
            if (data.joined) {
                const dest = serverRows.find(row => row.id === data.server);
                if (!dest) break;
                notificationTarget = undefined;
                if (narrow.matches) showMobile(data.inviteVoice ? "content" : "server");
                selectServer(dest, true);
            }
            if (serverId && data.server === serverId) {
                homeAccent = data.accent ?? "";
                showChannels(data.channels,data.invite,data.create || data.manage);
                extras.channels(data);
                if (data.joined && data.inviteVoice) {
                    const target = channels.find(row => row.id === data.inviteVoice);
                    if (target?.kind === "voice" && target.connect !== false) void join(target);
                    else error("Не удалось подключиться к голосовому каналу. Вы присоединились к серверу и можете выбрать другой доступный канал");
                }
            }
            break;
        case "presence":
            if (serverId && data.server === serverId) showPresence(data.channels);
            break;
        case "members":
            if (serverId && data.server === serverId) {
                membersLoading = data.loading;
                showMembers(data.members);
            }
            break;
        case "messages":
            if (data.channel !== textId || !textId) return;
            // ChatView.placeKey changes even when moving between two threads in one channel.
            if (threadRootId !== (data.root?.id ?? "")) {
                threadRootId = data.root?.id ?? "";
                followLatest = true;
                olderRequested = false;
                pending = undefined;
                input.value = "";
                log.replaceChildren();
                extras.resetScope();
                updateComposer();
            }
            if (data.writing) updateWriting(data.writing);
            hasOlder = data.more;
            loadingOlder = data.loading || data.failed;
            const empty = !data.messages.length;
            historyState.hidden = !(data.failed || data.loading || data.more);
            historyState.classList.toggle("initial",empty);
            historyState.classList.toggle("loading",data.loading);
            olderStatus.textContent = data.failed ? (empty ? "Не удалось загрузить сообщения." : "Не удалось загрузить старые сообщения.")
                : data.loading && empty ? "Загрузка сообщений…" : "";
            byId("intro").hidden = !historyState.hidden;
            older.hidden = !data.failed;
            older.textContent = "Повторить";
            const last = data.messages.at(-1)?.id ?? (!loadingOlder ? data.root?.id : undefined);
            extras.messages(data.thread, data.context, last, data.unreadThreads, data.peer, data.root);
            showMessages(data.messages);
            extras.messageSelection.resume();
            extras.scroll(followLatest);
            if (!loadingOlder) requestAnimationFrame(askForOlder);
            break;
        case "gateway":
            preferences.gateway(data);
            online = data;
            showCallState();
            reflectStatus();
            break;
        case "sent":
            if (textId === data) extras.composition.refused(false);
            if (pending?.channel === data) {
                if (input.value === pending.text) {
                    if (!threadRootId) drafts.delete(textId);
                    input.value = "";
                    extras.mentions.reset();
                }
                pending = undefined;
                updateComposer();
                historyPane.scrollTop = historyPane.scrollHeight;
            }
            break;
        case "writing":
            updateWriting(data);
            break;
        case "refused":
            if (textId === data) extras.composition.refused(true);
            break;
        case "privateCall":
            extras.privateCall(data);
            privateCall = data;
            showCallState();
            break;
        case "voice":
            voiceState = data.state;
            preferences.voice(data);
            const newCall = data.state !== "off" && voiceId !== data.channel;
            if (newCall || data.state === "off") {
                speakingPeers.clear();
                if (joinedRoom) {
                    joinedRoom = undefined;
                    if (serverId === voiceServerId) refreshRoster();
                }
            }
            voiceId = data.state === "off" ? "" : data.channel;
            if (!voiceId) voiceServerId = "";
            else if (newCall) {
                const target = joiningVoice?.channel.id === voiceId ? joiningVoice : undefined;
                callChannel = target?.channel ?? channels.find(row=>row.kind==="voice" && row.id===voiceId);
                voiceServerId = target?.server ?? (callChannel ? serverId : "");
                if (target) {
                    byId("voice-name").textContent = target.location;
                    byId("call-title").textContent = target.channel.name;
                }
                voiceUI?.mediaLimits(callChannel?.mediaLimits ?? {canVideo:true,canStream:true,maxHeight:0,maxFps:0}, callChannel?.speak);
                joiningVoice = undefined;
            }
            extras.voice(voiceId);
            rooms.spaceVoice(voiceId);
            if (activeSpace) showMemberActivity();
            if (voiceId && voiceId !== spaceVoiceChannel) spaceVoiceChannel = "";
            if (!voiceId && spaceVoiceChannel)
                queueMicrotask(() => { if (!voiceId) spaceVoiceChannel = ""; });
            if (!voiceId) {
                voiceUI?.resetCall();
                // A channel switch emits off and joining in the same turn.
                queueMicrotask(() => { if (!voiceId) voiceUI?.releaseTabCall(); });
            }
            showVoice(!!voiceId, data.state === "connected");
            syncOverlay();
            refreshWelcomeCards();
            const isPrivate = voiceId.startsWith("call:");
            byId("soundboard").hidden = isPrivate;
            byId("expand").hidden = byId("call-members").hidden = isPrivate;
            byId("private-call-chat").hidden = !isPrivate;
            if (newCall && isPrivate) {
                extras.privateHome();
                showMobile("content");
                sidebar(false);
            }
            showCallState(newCall);
            const channel = channels.find(item => item.kind === "voice" && item.id === voiceId);
            if (channel) callChannel = channel;
            if (newCall && voiceId !== spaceVoiceChannel) focusCall(true);
            if (channel) {
                byId("call-title").textContent = channel.name;
                byId("voice-name").textContent = [byId("server-name").textContent, channel.name].filter(Boolean).join(" / ");
            }
            markChannels();
            break;
        case "sendFailed":
            pending = undefined;
            updateComposer();
            error(data);
            break;
        case "error":
            if (!voiceId) { voiceUI?.releaseTabCall(); showVoice(false, false); }
            error(data);
            break;
        default:
            extras.update(...[type, data] as ExtraUpdate);
            if (type === "incomingCalls") mobile?.refresh();
    }
}

// A video tile can reduce the chat height without a scroll event.
historyPane.onscroll = () => {
    followLatest = historyPane.scrollHeight - historyPane.scrollTop - historyPane.clientHeight < 2;
    if (historyPane.scrollTop > historyPane.clientHeight) olderRequested=false;
    else askForOlder();
    extras?.scroll(followLatest);
};
const historySize = new ResizeObserver(() => {
    if (textId && followLatest) {
        historyPane.scrollTop = historyPane.scrollHeight;
        extras?.scroll(true);
    }
    askForOlder();
});
historySize.observe(historyPane);
historySize.observe(log);

byId("logout").onclick = () => client.logout();
older.onclick = () => client.older();
byId("leave").onclick = () => {
    spaceVoiceChannel = "";
    ++voiceAttempt;
    client.leave();
    voiceUI?.releaseTabCall();
    showVoice(false, false);
};
const directoryHeading = byId("server-name");
directoryHeading.setAttribute("role", "button");
directoryHeading.tabIndex = 0;
directoryHeading.onkeydown = event => {
    if (event.key !== "Enter" && event.key !== " ") return;
    event.preventDefault();
    directoryHeading.click();
};
byId("menu").onclick = returnToList;
byId("call-back").onclick = returnToList;
byId("back-to-space").onclick = () => focusCall(false);
byId("preview-back").onclick = returnToList;
byId("call-members").onclick = () => toggleMembers(true);
byId("private-call-chat").onclick = () => extras.showCallChat();
byId("expand").onclick = () => {
    if (app.dataset.voiceChatOpen === "true") return focusCall(true);
    if (voiceServerId && voiceServerId !== serverId && voiceId !== spaceVoiceChannel) {
        const owner=serverRows.find(server=>server.id===voiceServerId);
        if (!owner) return;
        notificationTarget={server:owner.id,channel:voiceId};
        selectServer(owner);
        return;
    }
    const joined=channels.find(channel=>channel.kind==="voice" && channel.id===voiceId);
    if (joined) callChannel=joined;
    focusCall(true,!!joined);
};
byId("close-voice-chat").onclick = () => previewChannel ? previewVoice(previewChannel,false) : focusCall(true);
byId("shade").onclick = () => sidebar(false);
byId("members-toggle").onclick = () => toggleMembers();
byId("members-toggle-panel").onclick = () => toggleMembers(false);
// Chat and modal handlers get first refusal, including in an adopted PiP chat.
window.addEventListener("keydown", event => {
    if ((event.key !== "Escape" && event.key !== "BrowserBack") || event.defaultPrevented ||
        event.isComposing || app.hidden || document.fullscreenElement ||
        document.querySelector("dialog[open], :popover-open, [role=menu]:not([popover],[hidden])")) return;
    if (app.classList.contains("show-sidebar")) {
        sidebar(false);
    } else if (narrow.matches && mobile && mobileMode !== "home") {
        returnToList();
    } else if (!byId("back-to-space").hidden) {
        focusCall(false);
    } else if (!callVisible || rooms.activityPresented() || app.classList.contains("voice-chat") ||
               !voiceUI?.clearCallFocus?.()) return;
    event.preventDefault();
});
notice.querySelector("button")!.onclick = () => { notice.hidden = true; };
input.oninput = () => {
    if (!threadRootId && !extras.composition.editing()) drafts.set(textId, extras.mentions.serialize());
    updateComposer();
};
input.onkeydown = event => {
    if (event.defaultPrevented) return;
    if (event.key==="ArrowUp" && !input.value && !event.isComposing && !event.shiftKey && !event.altKey && !event.ctrlKey && !event.metaKey) {
        event.preventDefault();
        client.action("editLast","","");
        return;
    }
    if (event.key === "Enter" && !event.shiftKey && !event.isComposing) {
        event.preventDefault();
        if (!send.disabled) send.click();
    }
};
byId("composer").onsubmit = event => {
    event.preventDefault();
    if (send.disabled || !textId) return;
    if (extras.composition.save() || extras.composition.holdDuringCooldown()) return;
    submitMessage(true);
};
sendTextOnly.onclick = () => {
    if (!sendTextOnly.hidden && !sendTextOnly.disabled && textId) submitMessage(false);
};
function submitMessage(withFiles: boolean) {
    pending = { channel: textId, text: input.value };
    sendTextOnly.disabled = send.disabled = true;
    client.send(extras.mentions.serialize(), withFiles);
    input.focus();
}

{
    // Native output may contain server replies or connection details. Report
    // runtime failures without forwarding their contents to the page console.
    client = await createClient({
        failureText,
        print: () => {},
        printErr: () => console.error("Driscord runtime error"),
        // Defer projections until the service has finished the current transition.
        onUpdate: (...args) => queueMicrotask(() => update(...args)),
    });
    toggleMembers(membersOpen);
    const fold = document.createElement("button");fold.className="channel-fold";
    fold.append(icon("arrow-left"));
    channelFold = fold;
    byId("sidebar").append(fold);
    fold.setAttribute("aria-controls", "channels");
    fold.onclick = () => setSidebarCollapsed(!app.classList.contains("nav-collapsed"), true);
    const row = document.createElement("div");
    row.id = "app-main-row";
    const dock = document.createElement("div");
    dock.id = "collapsed-sidebar-dock";
    const dockContents = document.createElement("div");
    dockContents.className = "collapsed-sidebar-dock-content";
    dock.append(dockContents);
    const sidebarElement = byId("sidebar");
    const mainElement = document.querySelector("#app > main")!;
    const membersElement = byId("members-panel");
    byId("shade").after(row);
    row.append(sidebarElement, mainElement, membersElement);
    app.append(dock);
    setSidebarCollapsed(false);
    mountSidebar();
    preferences=mountSettings(mountAccount(client,error),error,client);
    rooms=mountRooms(byId("rooms"),roomAction,error,
        id => {
            const channel = channels.find(row => row.kind === "voice" && row.id === id);
            if (channel && channel.connect !== false) void join(channel);
        },()=>account?.id || "", {
            member: id => memberProfiles.get(id) ?? voiceProfiles.get(id) ?? (account?.id === id
                ? {id, name: account.displayName || account.name, avatar: account.avatarUrl, online: true} : undefined),
            members: server => serverId === server ? [...memberProfiles.values()] : [],
            row: (peer, channel, entered) => voiceMemberRow(peer, channel, entered, true),
            dismissPreview: () => hideStreamPreview?.(),
            broadcast: openSpaceBroadcast,
            showMember(id, anchor, menu) {
                if (menu && voiceId === spaceVoiceChannel && voiceUI?.openParticipantMenu?.(menu, id)) return;
                participantActions.profile?.(id, anchor);
            },
        });
    extras = mountExtras(client, {
        soundPlayed(user, durationMs) {
            if (activeSpace && spaceVoiceChannel && spaceVoiceChannel === voiceId)
                rooms.soundPlayed(user, durationMs);
        },
        error, changed: updateComposer, selected: () => textId, sending: () => extras.composition.sending() || extras.composition.cooling() || !!pending,
        member: id => memberProfiles.get(id) ?? voiceProfiles.get(id),
        members:()=>[...memberProfiles.values()],
        groupMembers: showGroupMembers,
        voiceOf(user) {
            const local = voiceId ? voiceUI?.participantActivity(user) : undefined;
            const room = visibleRooms.find(item => item.members.some(person => person.id === user));
            const channel = channels.find(item => item.id === (room?.id ?? (local ? voiceId : "")));
            const inCall = !!local || !!room && room.id === voiceId;
            if (channel) {
                const person = room?.members.find(peer => peer.id === user);
                return {
                    name:channel.name, screen:local?.screen ?? person?.screen,
                    watching:local?.watching, joinVisible:!inCall,
                    join:!inCall && channel.connect !== false ? () => void join(channel) : undefined
                };
            }
            if (activeSpace && spaceServerId === serverId) {
                const member = rooms.spaceParticipants().find(person => person.id === user);
                if (member || (spaceVoiceChannel && spaceVoiceChannel === voiceId && local))
                    return {name:"Голосовой чат пространства", screen:local?.screen ?? member?.screen, watching:local?.watching};
            }
            return local;
        },
        callInvite(user) {
            if (!voiceId || user === account?.id || voiceUI?.hasParticipant(user)) return;
            return {
                kind:spaceVoiceChannel && spaceVoiceChannel === voiceId ? "space" : "voice",
                invite:() => client.action("inviteToCall", user, "")
            };
        },
        call: (name, action, valid) => {
            if (narrow.matches) showMobile("content");
            return prepareCall(name,action,{valid});
        },
        returnToCall: () => showCallChannel(false),
        home(keepContent) {
            if(narrow.matches && !keepContent)showMobile("home");
            focusCall(false);
            rooms.viewMap(false);
            serverHomeSelected = false;
            if (account && !openingDefaultHome) {
                startupNavigation = undefined;
                saveHomePreference(uiStorage,account.id);
            }
            restoreTextChannel = "";
            voiceUI?.closeParticipantMenu?.();
            serverId = "";
            membersLoading = false;
            app.classList.remove("nav-collapsed");
            restoreChannels();
            channels = [];
            showMembers([]);
            resetChat("Личные сообщения", "Выберите переписку или начните новую.");
            directoryHeading.textContent = "Главная";
            directoryHeading.onclick = () => byId("home").click();
            for (const button of byId("servers").querySelectorAll("button"))
                button.setAttribute("aria-current", "false");
        },
        openChannel(server,channel,link) {
            showMobile("content");
            const row = byId("servers").querySelector<HTMLButtonElement>(`[data-id="${CSS.escape(server)}"]`);
            if (!row) return;
            if(server!==serverId) {
                const owner = serverRows.find(item=>item.id===server);
                if (owner) { notificationTarget={server,channel,link}; selectServer(owner); }
                return;
            }
            const target = channels.find(item=>item.id===channel);
            if(target) openChannelTarget(target,link);
        },
        open(id, name) {
            showMobile("content");
            focusCall(false);
            sidebar(false);
            selectText({id, name, kind: "text"});
        }
    });
    void prepareMobile();
    client.restore();
}
