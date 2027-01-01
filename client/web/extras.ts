import { avatarTint, comboBox, confirmDialog, paintProfile, paintTagColor, removeAfterExit, setAvatar, setAvatarMotion, setServerIcon, styleSlider, preferences } from "./settings.js";
import { incomingRinging, playAlert } from "./sounds.js";
import { inviteCard, inviteURL, renderInviteMessage } from "./invite.js";
import type { ChannelLink, IncomingMessage, InviteCardUpdate, InvitePreview, InviteUsers, LinkedMedia, PublicServers, UserSummary } from "./driscord_web.js";
import type { Account, Attachment, Channel, Client, Conversation, ExtraUpdate, Member, Message, PrivateCall, PrivateCallState, Server, Upload } from "./driscord_web.js";
import type { InviteCreateCommand, InviteCreateDraft, InviteCreateEditor, InviteCreateSnapshot } from "./admin.js";

import { appElement as get, messageMenu, reactionMenu, mountMessageGestures, mountChannelCards, type MessageWord, mountMediaMotion, confirmLink, confirmMessageDeletion, confirmSelectionDeletion, mountDirectList, openForwardDialog, openDirectPicker, openGroupSettings, privateCallChats, button, face, field, fitLightboxName, formatAttachmentSize, lightboxPictures, messageTime, mobileChat, clipboardAttachment, mountBrowse, mountComposition, openMemberProfile, type ProfileActivity, type ProfileInvite, flashTiming, messageNotificationsForTabs, notificationCopy, replyLine, summary, svg, systemParts, text, threadLabel } from "./conversation.js";
import { AttachmentPlayer, mediaStreams, playback } from "./playback.js";
import { mountMentions } from "./mentions.js";
function panel(title:string, headerClose = true, host = document) {
    const dialog = document.createElement("dialog");
    dialog.className = "web-panel";
    dialog.ariaLabel = title;
    const head = text("header","");
    head.append(text("h2", title));
    if (headerClose) head.append(button("Закрыть",()=>dialog.close(),"close"));
    dialog.append(head);
    dialog.onclose = () => removeAfterExit(dialog);
    host.body.append(dialog);
    dialog.showModal();
    return dialog;
}

type View = {
    soundPlayed(user: string, durationMs: number): void;
    error(message: string): void;
    open(id:string,name:string): void;
    home(keepContent?:boolean):void;
    returnToCall():void;
    selected():string;
    sending():boolean;
    member?(id:string):Member | undefined;
    members?():Member[];
    groupMembers(id: string, people: NonNullable<Conversation["members"]>): void;
    voiceOf?(user:string): ProfileActivity | undefined;
    callInvite?(user:string): ProfileInvite | undefined;
    openChannel(server:string,channel:string,link?:ChannelLink):void;
    changed():void;
    call(name:string, action:()=>void, valid?:()=>boolean):Promise<void>;
};

type InviteData = Extract<ExtraUpdate,["invites",unknown]>[1];
type InviteUsersSession = {
    dialog:HTMLDialogElement;
    server:string;
    focus:()=>void;
    receiveUsers:(data:InviteUsers)=>void;
    receiveInvites:(data:InviteData)=>void;
    refreshInviteData:()=>void;
};

export function mountExtras(client: Client, view: View) {
    const action = (name: string,id="",value="") => client.action(name,id,value);
    const input = get("message") as HTMLTextAreaElement;
    const composer = get("composer");
    const above = text("div","");
    above.id = "compose-tools";
    const context = text("div","");
    context.className="jump-latest";
    let contextual = false;
    let latest = true;
    let newest:string|undefined;
    let seenFrame = 0;
    let seen: string | undefined;
    const jumpLatest = button("Перейти к последним",()=>{
        if (contextual) action("latest");
        const pane = get("history");
        pane.scrollTop = pane.scrollHeight;
    });
    function updateLatest() {
        jumpLatest.hidden=!contextual && (latest || !newest || emptyThread);
        if (!seenFrame && newest && newest !== seen && latest && !contextual)
            seenFrame = (input.ownerDocument.defaultView ?? window).requestAnimationFrame(reportSeen);
    }
    function reportSeen() {
        seenFrame = 0;
        if (!newest || newest === seen || contextual || !latest || !input.ownerDocument.hasFocus() || input.ownerDocument.hidden) return;
        const pane = get("history");
        if (!pane.clientHeight || pane.scrollHeight - pane.scrollTop - pane.clientHeight >= 2) return;
        // Match ChatView.reportSeen after layout. An empty, loaded thread acknowledges the root.
        if (emptyThread) {
            if (!browse.rootCard.offsetHeight) return;
        } else {
            const row = get("msg-"+newest);
            if (!row) return;
            const bottom = row.getBoundingClientRect(), viewport = pane.getBoundingClientRect();
            if (bottom.bottom <= viewport.top || bottom.top >= viewport.bottom) return;
        }
        seen = newest;
        action("seen",newest);
    }
    context.append(jumpLatest);
    jumpLatest.hidden=true;
    window.addEventListener("focus",updateLatest);
    document.addEventListener("visibilitychange",updateLatest);
    const typists = text("small","");
    const browse = mountBrowse(action);
    let mentionRoles: {id:string; username:string; color:string}[] = [];
    const mentions=mountMentions(input,()=>{
        if (directMode) {
            const peer=activePeer();
            if (peer?.members) return peer.members;
            return peer?.id.startsWith("dm:") ? [{...peer,id:peer.id.slice(3)}] : [];
        }
        return [...(view.members?.() ?? []), ...mentionRoles.map(role=>({...role, role:true, name:"Роль"}))];
    });
    above.append(context, typists);
    composer.before(above);
    let emojiUi: typeof import("./emoji.js")|undefined;
    const composition = mountComposition(action,input,mentions,()=>emojiUi?.activeGifs?.updateUpload());
    let account: Account | undefined;
    let admin: typeof import("./admin.js")|undefined;
    async function manage(page="overview", code=""){
        const server=currentServer;
        try{
            admin??=await import("./admin.js");
            if(server!==currentServer || !server)return;
            const channel = currentChannels.find(item=>item.id===code);
            admin.settings(client,server,page,code,{
                serverName:get("server-name").innerText,owner:isOwner,rolesEnabled:canRoles,
                notificationCard:()=>notificationCard("server:"+server),
                canInvite,canViewInvites,canManageInvites,channelName:channel?.name,
                canDeleteChannel:channel?.manage,action,
                profile:(person,anchor,parent)=>memberMenu(view.member?.(person.id)??{...person,online:false,status:"unknown"},anchor,parent),
            });
        } catch {
            view.error("Не удалось открыть настройки сервера.");
        }
    }
    let conversations: Conversation[] = [];
    let directMode = false;
    let currentServer = "";
    let currentChannels:Channel[] = [];
    let canManage = false;
    let canCreate=false, canInvite=false, canRoles=false;
    let canViewInvites=false, canManageInvites=false;
    let isOwner = false;
    let found: HTMLElement | undefined;
    let inviteUsersSession:InviteUsersSession|undefined;
    let latestInviteData:InviteData|undefined;
    let showPublic: ((data:PublicServers)=>void) | undefined;
    let showInvite: ((data:InvitePreview)=>void) | undefined;
    let attached: Upload[] = [];
    let notify = false;
    let newFiles = 0;
    let availableCalls:PrivateCall[] = [];
    let privateCall:PrivateCallState | undefined;
    let voiceId = "";
    const callChats = () => privateCallChats(privateCall,voiceId,conversations);
    const incomingCards = new Map<string, ReturnType<typeof incomingCard>>();
    let accepting = false;
    let timer: number | undefined;
    let unread = new Set<string>();
    const incoming = text("div","");
    incoming.id = "incoming-call";
    get("app-main-row").before(incoming);
    new ResizeObserver(() => {
        get("app").style.setProperty("--incoming-height",incoming.offsetHeight+"px");
    }).observe(incoming);
    const callButton = button("Позвонить", () => {
        if (callChats().includes(view.selected())) return view.returnToCall();
        const [type,id] = view.selected().split(":");
        void view.call(get("channel-name").innerText,()=>action(type === "dm" ? "callDirect":"callGroup",id));
    }, "phone");
    const chatHeader = get("channel-name").parentElement!;
    const actions = get("alerts").parentElement!;
    const options = button("Действия с перепиской", conversationOptions, "more-horizontal");
    const back = button("Назад к переписке",()=>action("closeThread"),"reply");
    const nextThread = button("Следующая непрочитанная ветка",()=>action("nextThread"),"reply");
    const groupButton = button("Настройки группы",()=>{
        const group = conversations.find(c=>c.id === view.selected());
        if (group) groupSettings(group);
    },"settings");
    const mute = button("",()=>setMuted(!isMuted()),"voice");
    const block = button("",()=>action(activePeer()?.blocked ? "unblock" : "block",view.selected().slice(3)),"user-x");
    const alertButton = get("alerts") as HTMLButtonElement;
    const searchButton = get("search") as HTMLButtonElement;
    const pinsButton = get("pins") as HTMLButtonElement;
    const expandedActions = [alertButton,searchButton,nextThread,pinsButton,groupButton,mute,block];
    get("hash").before(back);
    alertButton.before(callButton);
    pinsButton.before(nextThread);
    pinsButton.after(groupButton,mute,block,options);
    for (const control of [back,callButton,nextThread,groupButton,mute,block,options]) control.className = "icon";
    back.classList.add("thread-back");
    nextThread.classList.add("next-unread-thread");
    callButton.classList.add("conversation-call");
    options.classList.add("conversation-options");
    const actionPopup = text("div","");
    actionPopup.className = "conversation-menu";
    actionPopup.popover = "auto";
    actions.append(actionPopup);
    client.files = new Map<string,File>();

    let chat:Channel|undefined;
    let openedPeer:Conversation|undefined;
    let thread = false, unreadThreads = false, emptyThread = false;
    const activePeer = () => conversations.find(c=>c.id===view.selected()) ?? openedPeer;
    const notificationKey = (id:string) => "driscord-notification-" + account?.id + "-" + id;
    const isMuted = () => !!activePeer()?.muted || preferences.getItem(notificationKey(view.selected())) === "none";
    function setMuted(muted:boolean) {
        const id = view.selected();
        if (!id.startsWith("dm:")) return;
        const key = notificationKey(id);
        if (muted) preferences.setItem(key,"none");
        else preferences.removeItem(key);
        action("muteDirect",id.slice(3),muted?"1":"0");
        updateActions();
    }
    function layoutActions() {
        const width = chatHeader.clientWidth;
        if (!width) return;
        const tag = get("peer-tag");
        const identity = 168 + (thread ? 32 : 24) + (tag.hidden ? 0 : tag.offsetWidth + 8);
        const count = expandedActions.filter(item=>!item.hidden).length + Number(!callButton.hidden)
            + Number(get("close-voice-chat").offsetWidth>0);
        const compact = mobileChat.matches
            ? width - 8 < identity + (1 + count + Number(!get("members-toggle").hidden)) * 52
            : width - 32 < identity + count * 40;
        chatHeader.classList.toggle("compact",compact);
        options.hidden = !compact || !count;
        if (options.hidden && actionPopup.matches(":popover-open")) actionPopup.hidePopover();
    }
    new ResizeObserver(layoutActions).observe(chatHeader);

    function paintChatIdentity(person:Conversation|undefined, personal:boolean, saved:boolean) {
        const face = get("peer-face"), intro = get("peer-intro") as HTMLButtonElement;
        const tag = get("peer-tag"), subtitle = get("chat-subtitle");
        face.hidden = intro.hidden = !personal;
        tag.hidden = !personal || !person?.tag;
        tag.textContent = person?.tag ?? "";
        if (person?.tagIcon) tag.prepend(svg("server-tag-"+person.tagIcon));
        if (!tag.hidden) paintTagColor(tag,person?.tagColor);
        subtitle.textContent = thread ? (chat?.kind==="voice" ? "" : "#")+(chat?.name ?? "")
            : saved ? "Личные заметки и файлы" : personal && person?.username ? "@"+person.username : "";
        subtitle.hidden = !subtitle.textContent;
        if (!personal) {
            face.removeAttribute("data-profile");
            face.replaceChildren();
            intro.replaceChildren();
            return;
        }
        const name = person?.name || chat?.name || "";
        const key = JSON.stringify([view.selected(),name,person?.avatar,person?.status]);
        if (face.dataset.profile === key) return;
        face.dataset.profile = key;
        for (const avatar of [face,intro]) {
            avatar.textContent = [...name][0]?.toUpperCase() ?? "?";
            avatar.style.backgroundColor = avatarTint(name);
            setAvatar(avatar,person?.avatar);
        }
        face.dataset.status = person?.status ?? "unknown";
        intro.disabled = !person?.avatar;
        intro.onclick = () => {
            const source = intro.querySelector("img") && person?.avatar;
            if (source) showAttachmentViewer({id:"",kind:"avatar",name,size:0,width:256,height:256,source},source);
        };
    }

    function updateCallButton() {
        callButton.disabled = !!privateCall?.pending || !!activePeer()?.blocked;
        callButton.title = callButton.ariaLabel = callChats().includes(view.selected()) ? "Вернуться к звонку" : "Позвонить";
    }

    function updateActions() {
        if (activeGroup && activeGroup.id !== view.selected()) activeGroup.close();
        const selected = view.selected();
        const person = activePeer();
        const saved = selected === "dm:"+account?.id || !!person?.savedMessages;
        const personal = selected.startsWith("dm:") && !saved;
        const group = selected.startsWith("group:");
        get("server-settings").hidden = !currentServer || directMode;
        get("invite-users").hidden = !currentServer || !canInvite || directMode;
        const add=document.querySelector<HTMLElement>(".channel-add");
        if(add)add.hidden=!currentServer || !canCreate || directMode;
        const showGroup = directMode && group;
        view.groupMembers(showGroup ? selected : "", showGroup && person?.id === selected ? person.members ?? [] : []);
        get("members-toggle").hidden = !showGroup && (directMode || !currentServer);
        get("app").classList.toggle("direct-mode", directMode);
        searchButton.hidden = pinsButton.hidden = !selected;
        alertButton.hidden = !selected || saved;
        groupButton.hidden = !group;
        mute.hidden = block.hidden = !personal;
        const muted = personal && isMuted();
        mute.title = mute.ariaLabel = muted ? "Включить уведомления переписки" : "Отключить уведомления переписки";
        mute.querySelector("use")!.setAttribute("href",muted ? "#i-volume-x" : "#i-voice");
        mute.ariaPressed = String(muted);
        block.title = block.ariaLabel = person?.blocked ? "Разблокировать пользователя" : "Заблокировать пользователя";
        block.ariaPressed = String(!!person?.blocked);
        nextThread.hidden = !unreadThreads || personal || group || saved;
        back.hidden = !thread;
        callButton.hidden = !personal && !group;
        updateCallButton();
        paintChatIdentity(person,personal,saved);
        const hash = get("hash");
        hash.toggleAttribute("hidden",!selected || personal || thread);
        hash.classList.toggle("saved",saved);
        const voiceChat = chat?.kind === "voice";
        const symbol = saved ? "star" : group ? "users" : voiceChat ? "chat" : "hash";
        hash.querySelector("use")!.setAttribute("href","#i-"+symbol);
        if (chat && chat.id === selected) {
            const title = person?.name || chat.name;
            get("channel-name").textContent = thread ? "Ветка" : title;
            get("greeting").textContent = thread ? "Ветка" : directMode || voiceChat ? title
                : "Добро пожаловать в #%1".replace("%1",()=>title);
            get("hint").hidden = voiceChat && !thread;
            get("hint").textContent = saved ? "Храните здесь заметки, ссылки и файлы - они будут доступны на всех ваших устройствах."
                : thread ? emptyThread ? "Ответов пока нет. Начните обсуждение ниже." : "Это начало ветки."
                : group ? "Это начало групповой переписки."
                : personal ? "Это начало вашей личной переписки с %1.".replace("%1",()=>title)
                : "Это начало канала #%1.".replace("%1",()=>title);
        }
        layoutActions();
        get("home").setAttribute("aria-current",String(directMode));
        syncDirectHome();
        if (!directMode) {
            for (const row of get("channels").querySelectorAll<HTMLButtonElement>("button[data-kind][data-id]"))
                row.classList.toggle("unread",unread.has(row.dataset.id!));
        }
    }
    function renderUnreadDirects() {
        const rail = get("unread-directs");
        const visible = conversations.filter(item => item.unread && !item.muted && !item.savedMessages &&
            preferences.getItem(notificationKey(item.id)) !== "none");
        get("home").classList.toggle("has-unread", visible.length > 0);
        const old = new Map(Array.from(rail.querySelectorAll("button"), tile => [tile.dataset.id,tile]));
        const tiles = visible.map(item => {
            const previous = old.get(item.id);
            if (previous && previous.ariaLabel === item.name && previous.dataset.avatar === (item.avatar || ""))
                return previous;
            const tile = button(item.name, () => {
                home();
                view.open(item.id,item.name);
            });
            tile.removeAttribute("title");
            tile.dataset.id = item.id;
            tile.dataset.avatar = item.avatar || "";
            tile.textContent = [...item.name][0]?.toUpperCase() ?? "";
            tile.style.backgroundColor = avatarTint(item.name, "#ffffff");
            setAvatar(tile,item.avatar);
            return tile;
        });
        if (rail.childElementCount !== tiles.length || tiles.some((tile,i)=>rail.children[i]!==tile))
            rail.replaceChildren(...tiles);
    }
    // ChannelList and ContentPanel each host a DirectList on desktop Home.
    const directHome = document.createElement("section");
    directHome.id = "direct-home";
    directHome.hidden = true;
    const homeRows = document.createElement("nav");
    homeRows.id = "home-conversations";
    homeRows.ariaLabel = "Переписки";
    directHome.append(homeRows);
    get("chat-pane").before(directHome);
    const directActions = {
        search: () => groupEditor(),
        open: view.open,
        selected: view.selected,
        groupMenu: openGroupMenu
    };
    const sidebarDirects = mountDirectList(get("channels"),directActions);
    const homeDirects = mountDirectList(homeRows,directActions);
    function syncDirectHome() {
        const show = directMode && !view.selected() && !mobileChat.matches;
        if (show === !directHome.hidden) return;
        directHome.hidden = !show;
        if (show) homeDirects(conversations);
        else homeRows.replaceChildren();
    }
    mobileChat.addEventListener("change",syncDirectHome);
    let groupHistoryClearing = false;
    let groupHistoryDialog: { id:string; dialog:HTMLDialogElement; update(clearing:boolean,failed:boolean,message?:string):void } | undefined;
    let groupHistoryMenu: { id:string; dialog:HTMLDialogElement; update():void } | undefined;
    const listedGroup = (id:string) => conversations.find(item => item.id === id && !item.savedMessages && /^group:[1-9]\d*$/.test(item.id));
    function clearGroupHistory(id:string) {
        if (!listedGroup(id) || groupHistoryClearing) return;
        groupHistoryDialog?.dialog.close();
        const dialog = document.createElement("dialog");
        dialog.className = "web-panel confirm-dialog";
        dialog.ariaLabel = "Очистить историю чата";
        const header = text("header","");
        header.append(text("h2","Очистить историю чата"));
        const explanation = text("p","Очистить историю этого группового чата только у вас на этом устройстве? У остальных участников сообщения останутся.");
        explanation.style.color = "var(--normal)";
        const error = text("p","");
        error.hidden = true;
        error.style.cssText = "color:var(--danger-text);padding-top:0";
        error.setAttribute("role","alert");
        const cancel = button("Отмена",()=>dialog.close());
        const commit = button("Очистить историю",()=>{
            if (!listedGroup(id) || groupHistoryClearing) return;
            submitted = true;
            error.hidden = true;
            action("clearGroupHistory",id.slice(6));
        });
        commit.className = "danger";
        commit.style.background = "var(--danger)";
        const footer = text("footer","");
        footer.append(cancel,commit);
        dialog.append(header,explanation,error,footer);
        let submitted = false;
        const current = { id, dialog, update(clearing:boolean,failed:boolean,message?:string) {
            commit.disabled = clearing;
            commit.textContent = clearing ? "Очистка…" : "Очистить историю";
            error.hidden = !submitted || !failed;
            if (failed) error.textContent = message || "Не удалось очистить историю. Попробуйте ещё раз.";
            if (submitted && !clearing && !failed) dialog.close();
        }};
        groupHistoryDialog = current;
        dialog.onclose = () => {
            if (groupHistoryDialog === current) groupHistoryDialog = undefined;
            removeAfterExit(dialog);
        };
        document.body.append(dialog);
        dialog.showModal();
        cancel.focus();
    }
    function openGroupMenu(row:HTMLButtonElement,id:string,x:number,y:number) {
        if (!listedGroup(id)) return;
        groupHistoryMenu?.dialog.close();
        const dialog = panel("Настройки");
        dialog.querySelector("header")?.remove();
        dialog.classList.add("message-context");
        dialog.setAttribute("role","menu");
        dialog.style.cssText = "width:var(--members-width);padding:4px;gap:0;border:var(--popup-outline,1px) solid var(--popup-border);border-radius:var(--control-radius)";
        let nextAction: (()=>void) | undefined;
        function option(label:string,danger:boolean,run:()=>void) {
            const item = button(label,()=>{ nextAction = run; dialog.close(); });
            item.setAttribute("role","menuitem");
            item.style.cssText = "height:var(--control-compact);min-height:var(--control-compact);padding:0 12px;font-weight:400;font-size:var(--font-md);border-radius:var(--control-radius)";
            const paint = () => {
                const lit = !item.disabled && item.matches(":hover,:focus-visible");
                item.style.background = lit ? danger ? "var(--danger)" : "var(--brand)" : "transparent";
                item.style.color = item.disabled ? "var(--faint)" : lit ? "var(--text-on-accent)"
                    : danger ? "var(--danger-text)" : "var(--normal)";
            };
            item.onmouseenter = item.onmouseleave = item.onfocus = item.onblur = paint;
            dialog.append(item);
            return { item, paint };
        }
        const settings = option("Настройки",false,()=>{
            const group = listedGroup(id);
            if (!group) return;
            view.open(group.id,group.name);
            groupSettings(group);
        });
        const separator = document.createElement("hr");
        separator.setAttribute("role","separator");
        separator.style.cssText = "width:100%;height:1px;flex:none;margin:4px 0;border:0;background:var(--popup-border)";
        dialog.append(separator);
        const clear = option("Очистить историю",true,()=>clearGroupHistory(id));
        const current = { id, dialog, update() {
            clear.item.disabled = groupHistoryClearing;
            settings.paint();
            clear.paint();
        }};
        groupHistoryMenu = current;
        current.update();
        dialog.onclose = () => {
            if (groupHistoryMenu === current) groupHistoryMenu = undefined;
            removeAfterExit(dialog);
            if (nextAction) nextAction();
            else if (row.isConnected) row.focus();
        };
        dialog.onclick = event => {
            const bounds = dialog.getBoundingClientRect();
            if (event.clientX < bounds.left || event.clientX > bounds.right || event.clientY < bounds.top || event.clientY > bounds.bottom)
                dialog.close();
        };
        dialog.onkeydown = event => {
            const items = [settings.item,clear.item].filter(item=>!item.disabled);
            const index = items.indexOf(document.activeElement as HTMLButtonElement);
            if (["ArrowDown","ArrowUp","Home","End"].includes(event.key)) {
                event.preventDefault();
                const next = event.key === "Home" ? 0 : event.key === "End" ? items.length-1
                    : (index + (event.key === "ArrowUp" ? -1 : 1) + items.length) % items.length;
                items[next]?.focus();
            } else if (event.key === "Tab") dialog.close();
        };
        const scale = Number(document.documentElement.style.zoom) || 1;
        const bounds = dialog.getBoundingClientRect();
        dialog.style.left = Math.max(8,Math.min(x,innerWidth-bounds.width-8))/scale+"px";
        dialog.style.top = Math.max(8,Math.min(y,innerHeight-bounds.height-8))/scale+"px";
        settings.item.focus();
    }
    function renderDirects() {
        if (!directMode) return;
        sidebarDirects(conversations);
        if (!directHome.hidden) homeDirects(conversations);
    }
    function home(keepContent = false) {
        activeProfile?.dialog.close();
        inviteUsersSession?.dialog.close();
        admin?.closeSettings();
        if (!directMode) get("channels").replaceChildren();
        directMode = true;
        currentServer = "";
        latestInviteData=undefined;
        view.home(keepContent);
        action("home");
        sidebarDirects(conversations);
        updateActions();
    }
    function openPeer(item: Server) {
        home();
        view.open("dm:"+item.id,item.name);
    }
    function userSummary(person: UserSummary) {
        const row = text("div", "");
        row.className = "direct-user";
        const avatar = text("span", [...person.name][0]?.toUpperCase() || "?");
        avatar.style.backgroundColor = avatarTint(person.name);
        avatar.className = "direct-avatar";
        setAvatar(avatar, person.avatar);
        const info = text("div", "");
        info.append(text("strong", person.name));
        if (person.username) info.append(text("small", "@" + person.username));
        row.append(avatar, info);
        return row;
    }
    function directPanel(title:string) {
        return panel(title, false);
    }
    function groupEditor(group?:Conversation) {
        let list:HTMLElement;
        const picker = openDirectPicker({
            panel:directPanel, summary:userSummary, selected:() => view.selected(), self:account!.id, action, openPeer,
            results(users) { found = list = users; }
        }, group);
        picker.dialog.addEventListener("close", () => { if (found === list) found = undefined; }, {once:true});
        return picker;
    }
    let activeGroup:ReturnType<typeof openGroupSettings> | undefined;
    function groupSettings(group:Conversation) {
        activeGroup?.close();
        const current = openGroupSettings({
            panel:directPanel, summary:userSummary, selected:() => view.selected(), self:account!.id, action,
            picker:groupEditor, notifications:notificationCard, profile:memberMenu
        }, group);
        activeGroup = current;
        current.dialog.addEventListener("close", () => {
            if (activeGroup === current) activeGroup = undefined;
        }, {once:true});
    }
    function conversationOptions() {
        if (actionPopup.matches(":popover-open")) return actionPopup.hidePopover();
        actionPopup.replaceChildren();
        const memberToggle = get("members-toggle") as HTMLButtonElement;
        for (const control of [...expandedActions,memberToggle]) {
            if (control.hidden || (control === memberToggle &&
                (control.ariaExpanded === "true" || control.ownerDocument !== document))) continue;
            const label = control === searchButton ? "Поиск сообщений" : control === pinsButton ? "Закреплённые" : control.title;
            const item = button(label,() => {
                actionPopup.hidePopover();
                control.click();
            });
            item.disabled = control.disabled;
            actionPopup.append(item);
        }
        actionPopup.showPopover();
        const scale = Number(options.ownerDocument.documentElement.style.zoom) || 1;
        const rect = options.getBoundingClientRect();
        actionPopup.style.left = Math.max(8,rect.right/scale-actionPopup.offsetWidth)+"px";
        actionPopup.style.top = rect.bottom/scale+"px";
        actionPopup.querySelector<HTMLButtonElement>("button")?.focus();
    }

    function notificationCard(id:string) {
        const card = text("section","");
        card.className = "notification-card";
        const key = notificationKey(id);
        const title = "Уведомления о сообщениях";
        const choice = comboBox(title,preferences.getItem(key) || "inherit",[
            {id:"inherit",name:id.includes(":") ? "Использовать общую настройку" : "Использовать настройку сервера"},
            {id:"all",name:"Все сообщения"},{id:"mentions",name:"Только упоминания"},{id:"none",name:"Ничего"}
        ],value=>{
            if (value === "inherit") preferences.removeItem(key);
            else preferences.setItem(key,value);
            if (id.startsWith("group:") || id.startsWith("dm:")) renderUnreadDirects();
            if (id.startsWith("dm:")) {
                action("muteDirect",id.slice(3),value==="none"?"1":"0");
                updateActions();
            }
        });
        const line = text("div",""), caption = text("div","");
        caption.append(text("strong",title),text("p","Выберите, для каких сообщений показывать уведомления."));
        line.append(caption,choice.element);
        card.append(text("h3","Уведомления"),line);
        return card;
    }
    // ServerMemberDialog.toggleAt remembers the user from the outside press.
    // The click handler runs after that press has already closed the popup.
    let activeProfile: (ReturnType<typeof openMemberProfile> & {listed:boolean}) | undefined;
    let pressedProfile: string | undefined;
    function dismissProfile(event: PointerEvent) {
        pressedProfile = undefined;
        const current = activeProfile;
        if (!current?.dialog.open || current.dialog.contains(event.target as Node)) return;
        if ((event.target as Element | null)?.closest?.(".attachment-viewer:modal, .confirm-dialog:modal")) return;
        if (event.button === 0) pressedProfile = current.id;
        current.dialog.close();
    }
    function resetPress() { pressedProfile = undefined; }
    window.addEventListener("pointerdown", dismissProfile, true);
    window.addEventListener("click", resetPress);
    window.addEventListener("keydown", resetPress, true);

    function refreshMemberProfile(rosterChanged = false) {
        if (rosterChanged) forwardDialog?.refresh();
        const profile = activeProfile;
        if (!profile?.dialog.open) return;
        const person = view.member?.(profile.id);
        if (rosterChanged && profile.listed && !person) {
            profile.dialog.close();
            return;
        }
        profile.refresh(person ?? (!currentServer ? chatMember(profile.id) : undefined));
    }

    function memberMenu(item: Member, anchor: HTMLElement, parent?: HTMLDialogElement) {
        const toggleClosed = pressedProfile === item.id ||
            (activeProfile?.id === item.id && activeProfile.dialog.open);
        pressedProfile = undefined;
        activeProfile?.dialog.close();
        if (toggleClosed) return;
        const server = currentServer, user = item.id;
        const profile = openMemberProfile(item, anchor, parent, {
            self: user === account?.id,
            avatar: (name, source) => showAttachmentViewer({id:"",kind:"avatar",name,size:0,width:256,height:256,source}, source, [], anchor.ownerDocument),
            message: openPeer,
            blocked: () => conversations.find(peer => peer.id === "dm:" + user)?.blocked,
            block: value => action(value ? "block" : "unblock", user),
            kick,
            activity: () => view.voiceOf?.(user),
            invite: () => view.callInvite?.(user),
            assign: server ? (role, value) => {
                if (server !== currentServer || !profile.dialog.open) return;
                action("admin", "assign", JSON.stringify({server, user, role, channel:"", value}));
            } : undefined,
        });
        activeProfile = {...profile, listed:!!server && !!view.member?.(user)};
        profile.dialog.addEventListener("close", () => {
            if (activeProfile?.dialog === profile.dialog) activeProfile = undefined;
        }, {once:true});
        if (profile.roles) action("memberRoles", user, server);
    }

    get("home").onclick = () => home();
    function creation(title:string,accept:string,width:number,host = document){
        const dialog=panel(title,true,host);
        dialog.classList.add("creation-dialog");
        dialog.style.setProperty("--dialog-width",width+"px");
        dialog.querySelector("header button")?.remove();
        const body=document.createElement("form");
        const footer=text("footer","");
        const save=button(accept,()=>body.requestSubmit());
        save.className="primary";
        footer.append(button("Отмена",()=>dialog.close()),save);
        dialog.append(body,footer);
        return {dialog,body,save};
    }
    get("create-server").onclick = ()=>{
        const {dialog,body,save}=creation("Создать сервер","Создать",380);
        dialog.classList.add("directory-dialog","server-create");
        dialog.querySelector("footer")!.prepend(save);
        const limits=client.accountLimits();
        const name=field("Название сервера");
        name.required=true;
        name.maxLength=limits.name;
        const address=field("@имя_пользователя (необязательно)");
        address.maxLength=33;
        const description=field("Описание (необязательно)");
        description.maxLength=limits.description;
        body.append(name,address,text("p","Имя пользователя сделает сервер общедоступным: его смогут найти и присоединиться к нему. Оставьте поле пустым, чтобы входить только по приглашению. Используйте от 3 до 32 символов: латинские буквы a–z, цифры или подчёркивания."),description);
        name.focus();save.disabled=true;
        const valid = () => client.canCreateServer(name.value,description.value,address.value);
        body.oninput=()=>{save.disabled=!valid();};
        body.onsubmit=event=>{
            event.preventDefault();
            if(!valid())return;
            dialog.close();
            action("createServer",JSON.stringify({username:address.value.trim(),description:description.value.trim()}),name.value.trim());
        };
    };
    function directorySpinner() {
        const spinner = text("span","");
        spinner.className = "directory-spinner";
        spinner.setAttribute("role","progressbar");
        spinner.ariaLabel = "Загрузка…";
        return spinner;
    }
    function findServer() {
        const {dialog,body,save} = creation("Найти сервер","Закрыть",480);
        dialog.classList.add("directory-dialog","public-servers");
        dialog.querySelector("footer button")?.remove();
        save.className = "neutral";
        save.onclick = () => dialog.close();
        const query = field("@имя_пользователя");
        query.maxLength = 33;
        query.pattern = "@?[a-zA-Z0-9_]{1,32}";
        query.required = true;
        const search = button("Поиск",()=>body.requestSubmit());
        search.className = "neutral";
        search.disabled = true;
        const row = text("div","");
        row.append(query,search);
        const results = text("section","");
        const busy = directorySpinner();
        const message = text("p","");
        message.setAttribute("role","status");
        busy.hidden = true;
        body.append(text("p","Поиск по @имени_пользователя. Серверы без имени пользователя закрыты, присоединиться к ним можно только по приглашению."), row, busy, message, results);
        let joining = false;
        let searched = false;
        query.oninput = () => {
            joining = searched = false;
            busy.hidden = true;
            message.textContent = "";
            action("findServer","","");
            search.disabled = !query.validity.valid;
            results.replaceChildren();
        };
        body.onsubmit = event=>{
            event.preventDefault();
            if (search.disabled) return;
            searched = true;
            action("findServer","",query.value);
        };
        function show(data:PublicServers) {
            if (!dialog.open || !searched) return;
            if (joining && !data.busy && !data.problem) { dialog.close(); return; }
            if (!data.busy) joining = false;
            search.disabled = data.busy || !query.validity.valid;
            busy.hidden = !data.busy;
            message.classList.toggle("directory-error",!!data.problem);
            const errors = {
                unavailable:"Этот сервер стал закрытым или больше не существует.",
                limit:"Сервер заполнен или достигнут лимит серверов, к которым можно присоединиться.",
                search:"Не удалось найти серверы. Попробуйте ещё раз.",
                join:"Не удалось присоединиться к серверу. Попробуйте ещё раз."
            };
            message.textContent = data.problem ? errors[data.problem]
                : !data.busy && !data.servers.length ? "Общедоступные серверы не найдены." : "";
            const offset = results.scrollTop;
            results.replaceChildren();
            for (const server of data.servers) {
                const entry = text("div", "");
                const image = text("span","");
                image.className = "public-server-icon";
                setServerIcon(image,server.name,server.avatar);
                const name = text("div","");
                name.append(text("span",server.name),text("small","@"+server.username+" - "+"Участников: %1".replace("%1",String(server.members))));
                if (server.description) name.append(text("p",server.description));
                const join = button("Присоединиться",()=>{
                    joining = true;
                    action("publicServer",server.id);
                });
                join.className = "primary";
                join.disabled = data.busy;
                entry.append(image,name,join);
                results.append(entry);
            }
            results.scrollTop = offset;
        }
        showPublic = show;
        dialog.addEventListener("close",()=>{
            if (showPublic!==show) return;
            showPublic=undefined;
            action("findServer","","");
        },{once:true});
        query.focus();
    }

    function joinServer(fromLink="") {
        const {dialog,body,save}=creation("Приглашение на сервер","Принять приглашение",420);
        dialog.classList.add("directory-dialog","join-invite-dialog");
        // JoinByInviteDialog uses the platform button box with the accept action first.
        dialog.querySelector("footer")!.prepend(save);
        dialog.querySelector("header")?.remove();
        const code=field("Код приглашения или ссылка",fromLink);
        const fields=text("section","");
        fields.className="invite-fields";
        fields.hidden=!!fromLink;
        const preview=text("section","");
        const discover=button("Найти общедоступный сервер по @имени",()=>{dialog.close();findServer();});
        fields.append(text("h2","Присоединиться к серверу"),
            text("p","Вставьте код приглашения или ссылку, чтобы узнать, куда вас пригласили."),code,discover);
        body.append(fields,preview);
        const problems = {
            invalid:"Приглашение недействительно",
            expired:"Срок действия приглашения истёк",
            exhausted:"Лимит использований приглашения исчерпан",
            unavailable:"Не удалось загрузить приглашение. Попробуйте ещё раз."
        };
        let previewed = "";
        save.disabled=true;
        function requestPreview(force = true) {
            const value=code.value.trim();
            previewed=force || client.canAcceptInvite(value) ? value : "";
            // The core emits a reset for a new code, but coalesces equivalent links.
            if (!previewed) {
                preview.ariaBusy="false";
                save.disabled=true;
                preview.replaceChildren();
            }
            action("previewInvite","",previewed);
        }
        function show(data:InvitePreview) {
            if (!dialog.open || !previewed || code.value.trim()!==previewed) return;
            preview.ariaBusy=String(data.loading);
            save.disabled=data.loading || !data.name;
            fields.hidden=!!fromLink || !save.disabled;
            preview.replaceChildren();
            if(data.loading) return preview.append(directorySpinner(),text("p","Загрузка приглашения…"));
            if (data.problem) {
                const error=text("p",problems[data.problem]);
                error.className="directory-error";
                error.role="alert";
                const retry=text("div","");
                retry.className="invite-retry-actions";
                retry.append(button("Повторить",()=>requestPreview()));
                if (fromLink) retry.append(button("Другая ссылка",()=>{
                    fromLink="";code.value="";fields.hidden=false;requestPreview(false);code.focus();
                }));
                preview.append(error,retry);
            } else if (data.name) preview.append(inviteCard(data));
        }
        showInvite=show;
        code.oninput=()=>requestPreview(false);
        code.onkeydown=event=>{
            if (event.key!=="Enter" || event.isComposing) return;
            event.preventDefault();
            requestPreview();
        };
        body.onsubmit=event=>{
            event.preventDefault();
            if(save.disabled){requestPreview();return;}
            if(previewed && code.value.trim()===previewed){dialog.close();action("acceptInvite","",previewed);}
        };
        dialog.addEventListener("close",()=>{
            if(showInvite!==show)return;
            showInvite=undefined;
            action("previewInvite","","");
        },{once:true});
        if(fromLink) requestPreview(); else code.focus();
    }
    get("join-server").onclick = ()=>joinServer();
    function createChannel(initial = "text"){
        if(!canCreate)return;
        const server = currentServer;
        const {dialog,body,save}=creation("Создать канал","Создать",360);
        dialog.classList.add("directory-dialog","channel-create");
        dialog.querySelector("footer")!.prepend(save);
        const name=field("Название канала");
        name.maxLength=client.accountLimits().name;
        name.required=true;
        const kind = comboBox("Тип канала", initial, [
            {id:"text", name:"Текстовый"}, {id:"voice", name:"Голосовой"}, {id:"space", name:"Пространство"}
        ], () => {});
        body.append(name,kind.element);
        dialog.focus();
        const valid = () => currentServer === server && canCreate && client.validName(name.value);
        save.disabled=true;
        name.oninput=()=>{save.disabled=!valid();};
        body.onsubmit=event=>{
            event.preventDefault();
            if(!valid())return;
            dialog.close();action("createChannel",kind.value(),name.value.trim());
        };
    }
    let forwardDialog: ReturnType<typeof openForwardDialog> | undefined;
    let finishForward: ((ok:boolean) => void) | undefined;
    function forwardMessages(items: Message[]) {
        if (!items.length || finishForward || forwardDialog?.dialog.open) return;
        const ids = items.map(message => message.id);
        const source = view.selected();
        const current = openForwardDialog(ids.length, {
            create: (title,accept,width) => creation(title,accept,width,input.ownerDocument),
            conversations: () => conversations,
            channels: () => currentServer ? currentChannels : [],
            members: () => new Set(view.members?.().map(member => member.id)),
            search: prefix => action("findUser","",prefix),
            submit(destination) {
                if (source !== view.selected()) return current.dialog.close();
                // One untagged reply can still arrive after a chat change.
                finishForward = ok => {
                    finishForward = undefined;
                    if (!current.dialog.open) return;
                    if (!ok) return current.failed();
                    clearSelection();
                    current.dialog.close();
                };
                action("forward",ids.join(","),destination);
            }
        });
        forwardDialog = current;
        found = current.list;
        current.dialog.addEventListener("close", () => {
            if (found === current.list) found = undefined;
            if (forwardDialog === current) forwardDialog = undefined;
        }, {once:true});
    }
    // The core reports one untagged result. Like Session.pokePending, keep the
    // request alive even if the dialog has been dismissed or reopened.
    type PokeTarget = {server:string; user:string};
    let pendingPoke:PokeTarget | undefined;
    let pokeResult:((target:PokeTarget, ok:boolean)=>void) | undefined;
    function poke(user:Member) {
        const server = currentServer;
        const {dialog,body,save} = creation("Подтолкнуть пользователя","Подтолкнуть",420);
        const message = document.createElement("textarea");
        message.placeholder = message.ariaLabel = "Сообщение (необязательно)";
        const summary = text("div","");
        const length = text("small","");
        const error = text("small","");
        dialog.classList.add("chat-dialog", "poke-dialog");
        dialog.querySelector("footer")!.prepend(save);
        summary.append(error,length);
        body.append(text("p","Отправьте пользователю %1 толчок. Можно добавить сообщение.".replace("%1",user.name)),message,summary);
        function refresh() {
            const size = Array.from(message.value).length;
            length.textContent = size + "/256";
            save.disabled = !!pendingPoke || size > 256;
            save.textContent = pendingPoke ? "Отправка…" : "Подтолкнуть";
        }
        const result = (target:PokeTarget, ok:boolean) => {
            if (!dialog.open) return;
            refresh();
            if (server !== target.server || user.id !== target.user) return;
            if (ok) dialog.close();
            else error.textContent = "Не удалось отправить толчок.";
        };
        pokeResult = result;
        dialog.addEventListener("close",()=>{ if (pokeResult === result) pokeResult = undefined; },{once:true});
        message.oninput = refresh;
        body.onsubmit = event=>{
            event.preventDefault();
            if (save.disabled || server !== currentServer || !dialog.open) return;
            pendingPoke = {server, user:user.id};
            error.textContent = "";
            refresh();
            action("poke",user.id,message.value.trim() ? message.value : "");
        };
        refresh();
        dialog.focus();
    }
    function kick(item:Member, finish?:()=>void) {
        if (!item.kick) return;
        const server = currentServer;
        confirmDialog("Исключить участника", "Исключить %1 с сервера? Он сможет вернуться по приглашению.".replace("%1",item.name), "Исключить",
            () => { finish?.(); if (currentServer===server) action("kick", item.id); });
    }
    function inviteUsers(){
        if(!canInvite || directMode || !currentServer)return;
        if (inviteUsersSession?.dialog.open) {
            inviteUsersSession.focus();
            return;
        }
        const server=currentServer;
        const {dialog,body,save}=creation("Пригласить людей","Готово",540);
        dialog.classList.add("directory-dialog","invite-users-dialog");
        save.className="neutral";
        save.onclick=()=>dialog.close();save.previousElementSibling?.remove();
        const actions=text("div","");
        actions.className="server-invite-actions";
        const createInvite=button("Создать приглашение",()=>void toggleCreation());
        createInvite.className="primary";
        const refreshInvites=button("Обновить",()=>loadInvites());
        refreshInvites.className="neutral";
        actions.append(createInvite,refreshInvites);
        const createPanel=text("div","");
        createPanel.className="invite-create-editor-host";
        createPanel.hidden=true;
        const createdDetails=text("div","");
        createdDetails.className="server-invite-created-details";
        createdDetails.hidden=true;
        const people=text("div","");
        people.className="invite-users-search";
        people.append(text("p","Отправьте приглашение на сервер в личном сообщении. Получатель сам решит, присоединяться ли."));
        const query=field("Поиск по имени или имени пользователя");
        query.ariaLabel="Поиск пользователей по имени или имени пользователя";
        const list=text("div","Введите имя для поиска");
        list.className="result-list";
        const results=text("div","");
        results.className="invite-results";
        results.append(list);
        people.append(query,results);
        body.append(actions,createPanel,createdDetails,people);
        let session!:InviteUsersSession;
        let editor:InviteCreateEditor|undefined;
        let expanded=false;
        let createdCode="", dismissedCreatedCode="";
        let renderedCreatedCode="";
        let refreshing=false;
        let inviteData=latestInviteData;
        let draft:InviteCreateDraft={target:"",lifetime:"30d",limit:""};
        let delay:number|undefined;
        function current():boolean {
            return dialog.open && inviteUsersSession===session && session.server===currentServer && canInvite && !directMode;
        }
        function snapshot():InviteCreateSnapshot {
            return {
                channels:currentChannels.filter(channel=>channel.kind==="voice"&&channel.connect!==false)
                    .map(channel=>({id:channel.id,name:channel.name})),
                busy:refreshing || !inviteData || inviteData.busy,
                error:inviteData?.inviteError??"",
            };
        }
        function renderCreatedDetails() {
            createdDetails.hidden=expanded || createdCode==="";
            if (createdDetails.hidden || renderedCreatedCode===createdCode) return;
            renderedCreatedCode=createdCode;
            createdDetails.replaceChildren();
            function copyField(label:string,value:string,copyLabel:string,variant:string) {
                const fieldElement=field("",value);
                fieldElement.readOnly=true;
                fieldElement.ariaLabel=label;
                const copy=button(copyLabel,()=>{
                    void navigator.clipboard.writeText(value).catch(()=>{fieldElement.focus();fieldElement.select();});
                });
                copy.className=variant;
                const row=text("div","");
                row.className="server-invite-copy";
                row.append(fieldElement,copy);
                createdDetails.append(row);
            }
            copyField("Ссылка-приглашение",inviteURL(createdCode).href,"Скопировать ссылку","primary");
            copyField("Код приглашения",createdCode,"Скопировать код","neutral");
        }
        function updateLayout() {
            createInvite.textContent=expanded?"Отмена":"Создать приглашение";
            createInvite.className=expanded?"neutral":"primary";
            createInvite.disabled=!canInvite || refreshing || !inviteData || inviteData.busy;
            refreshInvites.hidden=expanded;
            refreshInvites.disabled=refreshing || !inviteData || inviteData.busy;
            createPanel.hidden=!expanded;
            people.hidden=expanded;
            renderCreatedDetails();
        }
        function loadInvites() {
            if (!dialog.open || server!==currentServer || refreshing || inviteData?.busy) return;
            refreshing=true;
            updateLayout();
            action("loadOwnInvite");
        }
        function renderUsers(data:InviteUsers) {
            const previousOffset = list.scrollTop;
            list.replaceChildren();
            for(const user of data.users){
                const row=userSummary(user);
                row.classList.add("item-actions");
                const invite=button(user.inviteSent?"Отправлено":user.invitePending?"Отправка…":"Пригласить",()=>{
                    if (!current() || user.inviteSent || user.invitePending) return;
                    action("invite",user.id);
                });
                invite.disabled=user.inviteSent||user.invitePending;
                row.append(invite);
                list.append(row);
            }
            if(!data.users.length)
                list.textContent=data.searched?"Пользователи не найдены":"Введите имя для поиска";
            list.scrollTop=previousOffset;
        }
        function search(value:string) {
            clearTimeout(delay);
            delay=undefined;
            if (!current()) return;
            action("searchInviteUsers","",value);
        }
        async function toggleCreation() {
            if (!current() || !inviteData || inviteData.busy) return;
            if (expanded) {
                expanded=false;
                editor?.dispose();editor=undefined;
                createPanel.replaceChildren();
                updateLayout();
                return;
            }
            dismissedCreatedCode=inviteData.created;
            createdCode="";
            draft={target:"",lifetime:"30d",limit:""};
            expanded=true;
            updateLayout();
            const module=admin??=await import("./admin.js");
            if (!current() || !expanded) return;
            editor=module.mountInviteCreateEditor(createPanel,draft,snapshot(),(command:InviteCreateCommand)=>{
                if (!current() || !canInvite) return;
                dismissedCreatedCode=inviteData?.created??dismissedCreatedCode;
                client.action("admin","invite",JSON.stringify({
                    server,role:"",user:"",channel:command.channel,
                    value:{lifetime:command.lifetime,max_uses:command.max_uses},
                }));
            });
        }
        session={
            dialog,
            server,
            focus:()=>query.focus(),
            receiveUsers(data) {
                if (current()) renderUsers(data);
            },
            refreshInviteData() {
                if (!current()) return;
                inviteData=latestInviteData;
                editor?.update(snapshot());
                updateLayout();
            },
            receiveInvites(data) {
                if (!current()) return;
                refreshing=false;
                inviteData=data;
                editor?.update(snapshot());
                const followResult=data.created!=="" && data.created!==dismissedCreatedCode
                    && createdCode!==data.created;
                if (!data.busy && followResult) {
                    expanded=false;
                    editor?.dispose();editor=undefined;
                    createdCode=data.created;
                }
                if (createdCode!==data.created) createdCode="";
                updateLayout();
            },
        };
        inviteUsersSession=session;
        dialog.addEventListener("close",()=>{
            clearTimeout(delay);
            editor?.dispose();editor=undefined;
            if (inviteUsersSession===session) {
                action("cancelUserInvites");
                inviteUsersSession=undefined;
            }
        },{once:true});
        query.oninput=()=>{
            clearTimeout(delay);
            const value=query.value.trim();
            list.scrollTop=0;
            if (!value) { search(""); return; }
            delay=window.setTimeout(()=>search(value),250);
        };
        body.onsubmit=event=>{event.preventDefault();search(query.value.trim());};
        updateLayout();
        action("searchInviteUsers","","");
        loadInvites();
        query.focus();
    }
    get("invite-users").onclick=inviteUsers;
    get("server-settings").onclick = ()=>void manage();
    alertButton.onclick = () => {
        if (!view.selected()) return;
        const dialog = panel("Уведомления о сообщениях");
        dialog.classList.add("conversation-notifications");
        const footer = text("footer","");
        footer.append(button("Закрыть",()=>dialog.close()));
        dialog.append(notificationCard(view.selected()),footer);
    };
    window.addEventListener("driscord-system-notifications",async()=>{
        if (!("Notification" in window)) return view.error("Уведомления в этом браузере недоступны.");
        if(!notify && await Notification.requestPermission()!=="granted")
            return view.error("Включите уведомления в разрешениях сайта.");
        notify=!notify;
        preferences.setItem("driscord-notify", String(notify));
        reflectAlerts();
    });
    function reflectAlerts(){
        const system = get("system-notifications");
        if (system) system.textContent = notify ? "Отключить уведомления":"Включить уведомления";
    }
    let uploadingGif: string | undefined;
    let gifUpload: import("./driscord_web.js").GifUploadUpdate | undefined;
    function releaseGifFile() {
        if (uploadingGif) client.files.delete(uploadingGif);
        uploadingGif = undefined;
    }
    function clearAttachments() {
        for (const key of client.files.keys())
            if (key !== uploadingGif) client.files.delete(key);
    }
    function uploadGif(file: File) {
        if (uploadingGif || !view.selected()) return;
        const key = "file:gif:" + ++newFiles;
        uploadingGif = key;
        client.files.set(key,file);
        if (!client.uploadGif(key,file.name,file.size)) releaseGifFile();
    }
    const savedGifIds = new Map<string,string>();
    let savedGifsLoaded = false;
    let savedGifsRequested = false;
    let savedGifsData:import("./driscord_web.js").SavedGifsUpdate|undefined;
    function paintGifStar(star:HTMLButtonElement) {
        const saved = savedGifIds.get(star.dataset.attachmentId ?? "");
        const label = saved ? "Удалить из сохранённых GIF" : "Сохранить GIF";
        star.title = star.ariaLabel = label;
        star.setAttribute("aria-pressed", String(Boolean(saved)));
        star.dataset.saved = String(Boolean(saved));
        star.querySelector("svg")?.replaceWith(svg(saved ? "star-filled" : "star"));
    }
    function refreshGifStars(items:import("./driscord_web.js").SavedGifsUpdate) {
        savedGifsData = items;
        savedGifsLoaded = items.loaded;
        savedGifsRequested = true;
        savedGifIds.clear();
        for (const item of items.items)
            if (item.attachmentId) savedGifIds.set(item.attachmentId, item.id);
        for (const star of input.ownerDocument.querySelectorAll<HTMLButtonElement>(".gif-star-button")) paintGifStar(star);
    }
    const containsEmoji=/[\p{Extended_Pictographic}\p{Regional_Indicator}\u20E3]/u;
    const loadEmoji=()=>import("./emoji.js").then(module=>emojiUi=module);
    function paintEmoji(host:HTMLElement,value?:string) {
        const draw=(ui:typeof import("./emoji.js"))=>{
            if (value) ui.drawEmoji(host,value);
            else ui.drawMessageEmoji(host);
        };
        if (emojiUi) draw(emojiUi);
        else void loadEmoji().then(ui=>{if(host.isConnected) draw(ui);}).catch(()=>{ /* Keep the Unicode text offline. */ });
    }
    function appendMessageText(paragraph:HTMLElement,part:string) {
        if (!containsEmoji.test(part)) return paragraph.append(part);
        const run=text("span",part);
        paragraph.append(run);
        paintEmoji(run);
    }
    async function openEmojiPicker(anchor: import("./emoji.js").PickerAnchor, pick:(emoji:string)=>void, allowGifs=false) {
        const channel = view.selected();
        const ui = emojiUi ?? await loadEmoji();
        if (!channel || view.selected() !== channel) return;
        ui.openPicker(anchor, pick, allowGifs ? {
            action, upload:uploadGif, progress:()=>gifUpload, saved:()=>savedGifsData,
            writable:()=>!input.disabled && composition.canAttach() && view.selected()===channel,
            idle:()=>!view.sending(),
        } : undefined);
    }
    get("emoji").onclick=()=>void openEmojiPicker(get("emoji"),emoji=>{
        input.setRangeText(emoji,input.selectionStart,input.selectionEnd,"end");
        input.dispatchEvent(new Event("input"));input.focus();
    },composition.canAttach());
    function attach(files:FileList | readonly File[], allowEditing=false){
        if(!view.selected()) return false;
        const accepted = composition.accept(files,allowEditing);
        for(const file of accepted) {
            const key="file:"+ ++newFiles;
            client.files.set(key,file);
            client.attach(key,file.name,file.size);
        }
        return accepted.length > 0;
    }
    let pastedImageCount = 0;
    let chatGeneration = 0;
    const canAcceptFiles=()=>Boolean(view.selected()) && !composer.hidden && !input.disabled && composition.canDrop();
    async function pasteImage(image:File) {
        const generation = chatGeneration;
        const name = `image-${++pastedImageCount}.png`;
        try {
            const png = image.type === "image/png" ? image : await imagePng(image);
            if (generation === chatGeneration && canAcceptFiles())
                attach([new File([png],name,{type:"image/png"})],true);
        } catch {
            if (generation === chatGeneration) view.error("Не удалось прикрепить вставленное изображение.");
        }
    }
    const picker=document.createElement("input");
    picker.type="file"; picker.multiple=true;
    picker.onchange=()=>{ if(picker.files) attach(picker.files);picker.value=""; };
    get("attach").onclick=()=>picker.click();
    const chatPane=get("chat-pane");
    chatPane.addEventListener("paste",event=>{
        if (event.defaultPrevented || !event.clipboardData || !canAcceptFiles()) return;
        const target = event.target as Element;
        if (target !== input && target.closest("input,textarea,select,[contenteditable],dialog,[popover]")) return;
        const clip = clipboardAttachment(event.clipboardData);
        if (!clip) return;
        event.preventDefault();
        if (clip.kind === "files") attach(clip.files,true);
        else void pasteImage(clip.image);
        input.focus({preventScroll:true});
    });
    const channelCards = mountChannelCards(chatPane, face, view.openChannel);
    const dropHint=text("div","Перетащите файлы сюда, чтобы прикрепить их");
    dropHint.className="chat-drop-hint";
    dropHint.hidden=true;
    dropHint.setAttribute("aria-hidden","true");
    chatPane.append(dropHint);
    const hasFileDrag=(event:DragEvent)=>event.dataTransfer?.types.includes("Files");
    const clearFileDrag=()=>{dropHint.hidden=true;};
    chatPane.addEventListener("dragenter",event=>{
        if(!hasFileDrag(event)) return;
        event.preventDefault();
        dropHint.hidden=!canAcceptFiles();
    });
    chatPane.addEventListener("dragover",event=>{
        if(!hasFileDrag(event)) return;
        event.preventDefault();
        if(event.dataTransfer) event.dataTransfer.dropEffect="copy";
        dropHint.hidden=!canAcceptFiles();
    });
    chatPane.addEventListener("dragleave",event=>{
        if(event.relatedTarget instanceof Node && chatPane.contains(event.relatedTarget)) return;
        clearFileDrag();
    });
    chatPane.addEventListener("drop",event=>{
        if(hasFileDrag(event)){
            event.preventDefault();
            const files=event.dataTransfer?.files;
            if(files?.length && canAcceptFiles()) attach(files,true);
        }
        clearFileDrag();
    });
    window.addEventListener("blur",clearFileDrag);
    document.addEventListener("visibilitychange",()=>{if(document.hidden) clearFileDrag();});
    const streams = mediaStreams(client);
    const chatPlayer = new AttachmentPlayer();
    // AttachmentFrame and VideoAttachment only run for visible chat rows.
    const inline = new Map<HTMLElement, {item: Attachment; visible: boolean; src?: string; channel:string; videoState?:"loading"|"failed"; opening?:symbol; loadTimer?:number; gifState?:"loading"|"failed"; manual?:boolean}>();
    const messageInviteCards=new Map<string,HTMLElement[]>();
    // Keep correlation IDs for bounded negative caching too. An unavailable
    // thumbnail must not cause another request on every chat update.
    const requestedThumbnails=new Map<string,string>();
    const thumbnailCache=new Map<string,Blob>();
    const thumbnailUrls=new Map<HTMLElement,string>();
    let thumbnailCacheBytes=0;
    const thumbnailCacheLimit=8*1024*1024;
    const previewCache = new Map<string, Blob>();
    const pendingPreviews = new Map<string, {nonce: number; timer: number}>();
    const pendingCopyMedia = new Map<string, Array<{resolve: (blob: Blob) => void; reject: (reason?: unknown) => void}>>();
    let previewRequest = 0;
    let previewCacheBytes = 0;
    const previewCacheLimit = 32 * 1024 * 1024;
    const previewCacheEntryLimit = 8 * 1024 * 1024;
    function cachedPreview(id: string) {
        const key = account?.id + ":" + id;
        const blob = previewCache.get(key);
        if (!blob) return undefined;
        previewCache.delete(key);
        previewCache.set(key, blob);
        return blob;
    }
    function rememberPreview(id: string, blob: Blob) {
        if (!account || blob.size > previewCacheEntryLimit) return;
        const key = account.id + ":" + id;
        const previous = previewCache.get(key);
        if (previous) previewCacheBytes -= previous.size;
        previewCache.delete(key);
        previewCache.set(key, blob);
        previewCacheBytes += blob.size;
        while (previewCacheBytes > previewCacheLimit) {
            const oldest = previewCache.keys().next().value;
            if (!oldest) break;
            previewCacheBytes -= previewCache.get(oldest)!.size;
            previewCache.delete(oldest);
        }
    }
    function requestPreview(id: string) {
        if (!account || pendingPreviews.has(id)) return;
        const nonce = ++previewRequest;
        const timer = window.setTimeout(() => {
            pendingPreviews.delete(id);
            if (pendingAudio?.item.id === id) chatPlayer.close();
            const copies=pendingCopyMedia.get(id);
            if(copies) {
                pendingCopyMedia.delete(id);
                for (const copy of copies) copy.reject(new Error());
            }
            for(const [frame,entry] of inline)if(entry.item.id===id && !entry.src){
                if(entry.videoState==="loading"){
                    if (chatPlayer.owns(frame)) chatPlayer.close();
                    entry.videoState="failed";
                    renderInlineVideo(frame);
                }else if (isGif(entry.item)) {
                    entry.gifState="failed";
                    renderGifLoadButton(frame);
                }
            }
        }, 30000);
        pendingPreviews.set(id, {nonce, timer});
        action("preview", id, String(nonce));
    }
    function requestThumbnail(id:string, frame?:HTMLElement){
        if(!account||requestedThumbnails.has(id)||thumbnailCache.has(id)||(frame&&thumbnailUrls.has(frame)))return;
        const nonce=String(++previewRequest);
        requestedThumbnails.set(id,nonce);
        if(requestedThumbnails.size>256)requestedThumbnails.delete(requestedThumbnails.keys().next().value!);
        action("previewThumbnail",id,nonce);
    }
    function releaseThumbnail(frame:HTMLElement) {
        const url=thumbnailUrls.get(frame);
        if (!url) return;
        frame.querySelector("img.attachment-preview,img.video-poster")?.remove();
        URL.revokeObjectURL(url);
        thumbnailUrls.delete(frame);
    }
    function showThumbnail(frame:HTMLElement,item:Attachment,blob=thumbnailCache.get(item.id)){
        if(!blob || !frame.isConnected || !inline.get(frame)?.visible || frame.ownerDocument.hidden || thumbnailUrls.has(frame))return;
        const video = item.kind==="video" && !isGif(item);
        const image=document.createElement("img");image.className=video?"video-poster":"attachment-preview";image.alt="";
        const url=URL.createObjectURL(blob);thumbnailUrls.set(frame,url);image.src=url;
        if(video){
            frame.prepend(image);
            return;
        }
        const toggle = frame.querySelector(".gif-inline-toggle");
        frame.replaceChildren(image,...(toggle?[toggle]:[]));
    }
    const autoplay = () => !document.body.classList.contains("reduced-motion") && preferences.getItem("driscord-autoplay") === "true" &&
        !matchMedia("(prefers-reduced-motion: reduce)").matches;
    // Both GIF images and short, silent video animations use AttachmentFrame.qml.
    const isGif = (item: Attachment) => item.autoPlayLimit !== undefined ||
        (item.kind === "image" && /\.gif$/i.test(item.name));
    const autoGif = (item: Attachment) => autoplay() && item.size <= (item.autoPlayLimit ?? 0);
    // Reserve AttachmentFrame.qml / VideoAttachment.qml geometry before the download.
    function mediaAttachment(item: Attachment, attachments: Attachment[]) {
        const box = text("div", "");
        box.className = "attachment-box";
        const gif = isGif(item);
        const video = item.kind === "video" && !gif;
        const frame = video || gif ? text("div", "") : button(item.name, () => preview(item, attachments));
        frame.className = "attachment-frame";
        if (gif) {
            frame.classList.add("gif-attachment-frame");
            frame.setAttribute("role", "button");
            frame.tabIndex = 0;
            frame.setAttribute("aria-label", item.name);
        }
        if (video) {
            box.classList.add("video-attachment-box");
            frame.setAttribute("role", "group");
            frame.setAttribute("aria-label", item.name);
            frame.dataset.attachment = item.id;
            box.style.width = "400px";
            box.style.aspectRatio = "16 / 9";
        } else if (item.width && item.height) {
            const fit = Math.min(1, 400 / item.width, 300 / item.height);
            box.style.width = Math.max(1, Math.round(item.width * fit)) + "px";
            box.style.aspectRatio = item.width + " / " + item.height;
        } else box.style.height = "180px";
        frame.replaceChildren();
        if(video){
            const toggle=button("Воспроизвести видео",()=>toggleInlineVideo(frame),"play");
            toggle.className="video-inline-toggle";
            const error=text("span","Не удалось воспроизвести это видео. Попробуйте ещё раз или скачайте файл.");
            error.className="video-inline-error";
            error.hidden=true;
            const progress=document.createElement("progress");
            progress.className="video-inline-progress";
            progress.hidden=true;
            // The desktop inline player already has a fullscreen button. Only
            // offer the separate viewer where fullscreen is unavailable.
            if (!input.ownerDocument.fullscreenEnabled) {
                const viewer=button("Открыть видео в просмотрщике",()=>preview(item,attachments),"maximize");
                viewer.className="video-open-viewer";
                frame.append(viewer);
            }
            const details=text("div","");
            details.className="video-control-panel";
            const name=text("span",item.name);
            name.className="video-name";
            name.title=item.name;
            const size=text("span",formatAttachmentSize(item.size));
            size.className="video-size";
            details.append(name,size);
            frame.append(toggle,error,progress,details);
        }
        const actions = text("div", "");
        actions.className = "attachment-actions";
        if (gif) {
            if (!savedGifsLoaded && !savedGifsRequested) {
                savedGifsRequested = true;
                action("gifs");
            }
            const star = button("Сохранить GIF", () => {
                const saved = savedGifIds.get(item.id);
                if (saved) action("removeGif", saved);
                else action("saveGif", item.id);
            }, "star");
            star.className = "gif-star-button";
            star.dataset.attachmentId = item.id;
            paintGifStar(star);
            actions.append(star);
        }
        actions.append(button("Скачать", () => action("download", item.id), "download"));
        box.append(frame, actions);
        inline.set(frame, {item, visible: false, channel:view.selected(), manual:false});
        if (gif) {
            frame.onclick = () => {
                const entry = inline.get(frame);
                if (entry?.src || (entry?.gifState !== "failed" && (autoGif(item) || entry?.gifState === "loading")))
                    preview(item, attachments);
                else
                    loadInlineGif(frame);
            };
            frame.onkeydown = event => {
                if (event.target !== frame || (event.key !== "Enter" && event.key !== " ")) return;
                event.preventDefault();
                frame.click();
            };
            const toggle = text("span", "");
            toggle.className = "gif-inline-toggle";
            toggle.append(text("span", ""));
            frame.append(toggle);
            renderGifLoadButton(frame);
        }
        inView.observe(frame);
        return box;
    }
    function renderGifLoadButton(frame: HTMLElement) {
        const entry = inline.get(frame);
        const toggle = frame.querySelector<HTMLElement>(".gif-inline-toggle");
        if (!entry || !toggle) return;
        const failed = entry.gifState === "failed";
        const requested = !failed && (autoGif(entry.item) || entry.gifState === "loading");
        frame.classList.toggle("gif-pending", !entry.src && requested);
        toggle.hidden = !!entry.src || (!failed && autoGif(entry.item));
        frame.ariaDescription = failed ? "Повторить загрузку GIF" :
            requested || entry.src ? "Открыть GIF" : "Загрузить и воспроизвести GIF";
        const progress = transfers.get(entry.item.id);
        const size = progress === undefined ? formatAttachmentSize(entry.item.size) : Math.round(progress * 100) + "%";
        toggle.querySelector("span")!.textContent = failed ? "Повторить загрузку GIF" : "GIF - " + size;
    }
    function loadInlineGif(frame: HTMLElement) {
        const entry = inline.get(frame);
        if (!entry || entry.src || entry.gifState === "loading") return;
        const blob = cachedPreview(entry.item.id);
        entry.gifState = "loading";
        renderGifLoadButton(frame);
        if (blob) {
            showInline(entry.item.id, blob, true);
            return;
        }
        requestPreview(entry.item.id);
    }
    function renderInlineVideo(frame:HTMLElement){
        const entry=inline.get(frame);
        const toggle=frame.querySelector<HTMLButtonElement>(".video-inline-toggle");
        const error=frame.querySelector<HTMLElement>(".video-inline-error");
        const progress=frame.querySelector<HTMLProgressElement>(".video-inline-progress");
        if(!entry||!toggle||!error||!progress)return;
        const loading=entry.videoState==="loading";
        const failed=entry.videoState==="failed";
        toggle.replaceChildren(svg(loading?"close":"play"));
        toggle.title=toggle.ariaLabel=loading?"Отменить загрузку":failed?"Повторить видео":"Воспроизвести видео";
        toggle.hidden=!!entry.src && !loading;
        error.hidden=!failed;
        progress.hidden=!loading || !transfers.has(entry.item.id);
        frame.classList.toggle("video-loading",loading);
        frame.classList.toggle("video-failed",failed);
        renderVideoDetails(frame,entry.item);
    }
    function renderVideoDetails(frame:HTMLElement,item:Attachment){
        const name=frame.querySelector<HTMLElement>(".video-name");
        const size=frame.querySelector<HTMLElement>(".video-size");
        if(name)name.textContent=item.name;
        if(size){
            const amount=transfers.get(item.id);
            size.textContent=amount===undefined?formatAttachmentSize(item.size):Math.round(amount*100)+"%";
        }
        const progress = frame.querySelector<HTMLProgressElement>(".video-inline-progress");
        const amount = transfers.get(item.id);
        if (progress) {
            progress.hidden = amount === undefined;
            progress.value = amount ?? 0;
        }
        const entry = inline.get(frame);
        frame.classList.toggle("video-playing", !!entry?.src && entry.videoState !== "loading");
    }
    function toggleInlineVideo(frame: HTMLElement) {
        const entry = inline.get(frame);
        if (!entry) return;
        if (entry.videoState === "loading") {
            discardInline(frame);
            showThumbnail(frame, entry.item);
            return;
        }
        void startVideo(frame, true);
    }
    async function startVideo(frame: HTMLElement, manual: boolean) {
        const entry = inline.get(frame);
        if (!entry || entry.src || entry.opening) return;
        if (!chatPlayer.select(frame, manual, () => releaseInline(frame))) return;
        entry.manual = manual;
        entry.videoState = "loading";
        renderInlineVideo(frame);
        const opening = entry.opening = Symbol();
        const url = await streams.open(entry.item);
        if (entry.opening !== opening || !frame.isConnected || !entry.visible ||
            (!manual && mediaMotion.active) ||
            frame.ownerDocument.hidden || entry.channel !== view.selected()) {
            if (url) streams.revoke(url);
            if (entry.opening === opening) discardInline(frame);
            return;
        }
        entry.opening = undefined;
        if (url) {
            showInline(entry.item.id, url, manual);
            return;
        }
        // A browser without a controller can still play a file on request.
        // Never start an unbounded whole-file download for automatic playback.
        const blob = cachedPreview(entry.item.id);
        if (blob) showInline(entry.item.id, blob, manual);
        else if (manual || entry.item.size <= previewCacheEntryLimit) requestPreview(entry.item.id);
        else discardInline(frame);
    }
    function discardInline(frame: HTMLElement) {
        if (chatPlayer.owns(frame)) chatPlayer.close();
        else releaseInline(frame);
    }
    function releaseInline(frame: HTMLElement) {
        const entry = inline.get(frame);
        if (!entry) return;
        const video = entry.item.kind === "video" && !isGif(entry.item);
        clearTimeout(entry.loadTimer);
        const opening = entry.opening;
        entry.opening = undefined;
        if (video && entry.videoState === "loading") {
            const id = entry.item.id;
            const pending = pendingPreviews.get(id);
            if (!opening && !entry.src && pending && !previews.has(id)) {
                window.clearTimeout(pending.timer);
                pendingPreviews.delete(id);
                action("cancelDownload", id);
            }
            entry.videoState = undefined;
            entry.manual = false;
            renderInlineVideo(frame);
        }
        if (!entry.src) return;
        const player = frame.querySelector("video");
        if (player) {
            player.onerror = player.onloadeddata = null;
            player.pause();
            player.removeAttribute("src");
            player.load();
        }
        streams.revoke(entry.src);
        entry.src = undefined;
        entry.manual = false;
        if (video) {
            frame.querySelector(".web-playback")?.remove();
            entry.videoState = undefined;
            renderInlineVideo(frame);
            showThumbnail(frame, entry.item);
            return;
        }
        const toggle = frame.querySelector(".gif-inline-toggle");
        frame.replaceChildren();
        if (toggle) {
            frame.append(toggle);
            renderGifLoadButton(frame);
        }
    }
    function syncInline() {
        for(const [code,cards] of messageInviteCards){
            for(const card of cards) if(!card.isConnected) inView.unobserve(card);
            const active=cards.filter(card=>card.isConnected);
            if(active.length)messageInviteCards.set(code,active);
            else messageInviteCards.delete(code);
        }
        const deferAutomatic = mediaMotion.active;
        for (const [frame, entry] of inline) {
            const {item} = entry;
            if (!frame.isConnected || entry.channel!==view.selected()) {
                discardInline(frame);
                releaseThumbnail(frame);
                inView.unobserve(frame);
                inline.delete(frame);
                continue;
            }
            const gif = isGif(item);
            const moving = item.kind === "video" || gif;
            if (!entry.visible || frame.ownerDocument.hidden) {
                if (chatPlayer.owns(frame)) {
                    if (entry.src) chatPlayer.leaveViewport(frame);
                    else chatPlayer.close();
                } else if (moving || item.kind === "image") discardInline(frame);
                releaseThumbnail(frame);
                continue;
            }
            // Static posters are still needed when autoplay is disabled.
            if (item.kind === "audio") {
                showThumbnail(frame,item);
                requestThumbnail(item.id,frame);
                continue;
            }
            if (item.kind === "video" && !gif) {
                if (!autoplay() && !chatPlayer.isManual(frame)) discardInline(frame);
                if (!entry.src) {
                    showThumbnail(frame, item);
                    requestThumbnail(item.id,frame);
                    if (autoplay() && !deferAutomatic && !chatPlayer.busy && !entry.videoState && !previews.size)
                        void startVideo(frame, false);
                }
                continue;
            }
            if (gif && !entry.manual && (!autoGif(item) || entry.gifState === "failed")) {
                discardInline(frame);
                showThumbnail(frame,item);
                requestThumbnail(item.id,frame);
                renderGifLoadButton(frame);
                continue;
            }
            if (moving && !entry.src && deferAutomatic && !entry.manual && entry.gifState !== "loading") {
                showThumbnail(frame,item);
                requestThumbnail(item.id,frame);
                continue;
            }
            if (moving && !autoplay() && !entry.manual && entry.videoState!=="loading") {
                discardInline(frame);
                showThumbnail(frame,item);
                requestThumbnail(item.id,frame);
            } else if (!entry.src && entry.videoState!=="loading") {
                const blob=cachedPreview(item.id);
                if (blob) showInline(item.id,blob);
                else {
                    showThumbnail(frame,item);
                    if (moving || item.size>128*1024) requestThumbnail(item.id,frame);
                    requestPreview(item.id);
                }
            }
        }
    }
    const inView = new IntersectionObserver(entries => {
        for (const change of entries) {
            const entry = inline.get(change.target as HTMLElement);
            if (entry) entry.visible = change.isIntersecting;
            else if(change.isIntersecting){
                const target=change.target as HTMLElement,code=target.dataset.inviteCode;
                if(code&&target.dataset.inviteRequested!=="true"){
                    target.dataset.inviteRequested="true";action("inviteCard",code);
                }
            }
        }
        syncInline();
    }, {root: get("history")});
    const mediaMotion = mountMediaMotion(get("history"),mobileChat.media,syncInline);
    new MutationObserver(syncInline).observe(get("messages"), {childList:true});
    document.addEventListener("visibilitychange",syncInline);
    window.addEventListener("driscord-autoplay",syncInline);
    function showInline(id:string, blob:Blob | string, manual=false) {
        for (const [frame, entry] of inline) {
            if (entry.item.kind === "audio") continue;
            if (entry.item.id !== id || entry.src) continue;
            if (!entry.visible || !frame.isConnected || frame.ownerDocument.hidden) {
                if (entry.gifState === "loading") {
                    entry.gifState = undefined;
                    renderGifLoadButton(frame);
                }
                if (chatPlayer.owns(frame)) chatPlayer.close();
                continue;
            }
            const gif = isGif(entry.item);
            if (entry.item.kind === "video" && !gif && !chatPlayer.owns(frame)) continue;
            const force = manual || !!entry.manual || entry.gifState === "loading";
            if (!force && mediaMotion.active) {
                if (entry.item.kind === "video" && !gif) discardInline(frame);
                continue;
            }
            if (!force && entry.item.kind === "video" && !autoplay()) continue;
            if (!force && gif && !autoGif(entry.item)) continue;
            const media = document.createElement(entry.item.kind === "video" ? "video" : "img");
            if (media instanceof HTMLVideoElement) {
                entry.manual=force;
                media.muted = !force;
                media.autoplay = !force;
                media.playsInline=true;
                media.loop=!force;
            } else media.alt = entry.item.name;
            const failed = () => {
                if (!frame.contains(media)) return;
                discardInline(frame);
                if(entry.item.kind==="video" && !gif){
                    const key=account?.id+":"+entry.item.id;
                    const cached=previewCache.get(key);
                    if(cached){previewCacheBytes-=cached.size;previewCache.delete(key);}
                    entry.videoState="failed";
                    showThumbnail(frame,entry.item);
                    renderInlineVideo(frame);
                }else if (gif) {
                    entry.gifState="failed";
                    showThumbnail(frame,entry.item);
                    renderGifLoadButton(frame);
                }else frame.replaceChildren(svg("file"));
            };
            media.onerror = failed;
            if (entry.item.kind !== "video" || gif) releaseThumbnail(frame);
            entry.src = media.src = typeof blob === "string" ? blob : URL.createObjectURL(blob);
            if(media instanceof HTMLVideoElement && !gif){
                streams.bind(entry.src, media);
                chatPlayer.bind(frame, media);
                const takeControl = () => chatPlayer.takeControl(frame, media);
                const player = playback(media, entry.item.name, null, undefined, takeControl);
                media.tabIndex = 0;
                media.onclick = event => {
                    event.stopPropagation();
                    media.focus({preventScroll:true});
                    player.querySelector<HTMLButtonElement>(".web-playback-play")!.click();
                };
                media.ondblclick = event => {
                    event.preventDefault();
                    event.stopPropagation();
                    const control = player.querySelector<HTMLButtonElement>(".web-playback-fullscreen:not([hidden])");
                    (control ?? frame.querySelector<HTMLButtonElement>(".video-open-viewer"))?.click();
                };
                frame.append(player);
                // Keep the poster and cancel button until the first frame arrives.
                entry.loadTimer = window.setTimeout(failed, 10000);
                media.onloadeddata = () => {
                    clearTimeout(entry.loadTimer);
                    releaseThumbnail(frame);
                    entry.videoState = undefined;
                    renderInlineVideo(frame);
                };
                if (force) void media.play().catch(()=>{});
            }else {
                if (media instanceof HTMLVideoElement) media.muted = media.autoplay = media.loop = true;
                entry.manual=force;
                entry.gifState=undefined;
                frame.querySelector(":scope > svg")?.remove();
                frame.insertBefore(media, frame.firstChild);
                renderGifLoadButton(frame);
            }
        }
    }
    const previews = new Map<string,{dialog:HTMLDialogElement;item:Attachment}>();
    const viewerSequences=new WeakMap<HTMLDialogElement,{items:Attachment[];index:number;swiped:number;lastPan:number;stepped:boolean}>();
    const viewerResources=new WeakMap<HTMLDialogElement,{media:HTMLImageElement|HTMLVideoElement|HTMLAudioElement;url:string}>();
    const viewerTransforms=new WeakMap<HTMLDialogElement,{zoom:number;panX:number;panY:number; paint:()=>void}>();
    window.addEventListener("driscord-preview",event=>{
        const {id:responseId,blob}=(event as CustomEvent<{id:string;blob:Blob}>).detail;
        if(responseId.startsWith("thumb:")){
            const [id,nonce]=responseId.slice(6).split(":");
            if(!account||!id||!nonce||requestedThumbnails.get(id)!==nonce)return;
            requestedThumbnails.delete(id);
            const targets=[...inline].filter(([frame,entry])=>frame.isConnected&&entry.visible&&entry.channel===view.selected()&&entry.item.id===id&&!entry.src);
            const viewer=previews.get(id);
            if(!targets.length&&!viewer?.dialog.open)return;
            if(blob.size<=1024*1024){thumbnailCache.set(id,blob);thumbnailCacheBytes+=blob.size;}
            while(thumbnailCacheBytes>thumbnailCacheLimit&&thumbnailCache.size){
                const oldest=thumbnailCache.keys().next().value;if(!oldest)break;
                thumbnailCacheBytes-=thumbnailCache.get(oldest)!.size;thumbnailCache.delete(oldest);
            }
            for(const [frame,entry] of targets)showThumbnail(frame,entry.item,blob);
            if(viewer)presentViewerThumbnail(id,blob);
            return;
        }
        const [id, nonce] = responseId.split(":");
        const gifMatch = /^gif-(preview|source)-(.+)$/.exec(id);
        if(gifMatch){
            emojiUi?.activeGifs?.updateGifMedia(gifMatch[2], gifMatch[1] === "preview", blob);
            return;
        }

        const pending = pendingPreviews.get(id);
        if (!account || !pending || String(pending.nonce) !== nonce) return;
        window.clearTimeout(pending.timer);
        pendingPreviews.delete(id);
        rememberPreview(id,blob);
        const copies=pendingCopyMedia.get(id);
        if(copies) {
            pendingCopyMedia.delete(id);
            void imagePng(blob).then(image => {
                for (const copy of copies) copy.resolve(image);
            }, error => {
                for (const copy of copies) copy.reject(error);
            });
        }
        showInline(id,blob);
        if (pendingAudio?.item.id === id) playAudio(pendingAudio, blob);
        presentPreview(id,blob);
    });
    type ViewerItem = Omit<Attachment,"kind"> & {kind:Attachment["kind"]|"avatar";source?:string};
    function viewerDetails(item:ViewerItem){
        return item.width&&item.height?`${item.width} × ${item.height} - ${formatAttachmentSize(item.size)}`:formatAttachmentSize(item.size);
    }
    function releaseViewerResource(dialog:HTMLDialogElement){
        const resource=viewerResources.get(dialog);if(!resource)return;
        if(resource.media instanceof HTMLMediaElement){resource.media.pause();resource.media.removeAttribute("src");resource.media.load();}
        else resource.media.removeAttribute("src");
        streams.revoke(resource.url);viewerResources.delete(dialog);
    }
    function setViewerGeometry(dialog:HTMLDialogElement,item:ViewerItem){
        const width=item.width&&item.height?item.width:640;
        const height=item.width&&item.height?item.height:360;
        dialog.style.setProperty("--natural-width",width+"px");
        dialog.style.setProperty("--natural-height",height+"px");
        dialog.style.setProperty("--ratio",String(width/height));
        dialog.style.setProperty("--inverse",String(height/width));
    }
    function presentViewerThumbnail(id:string,blob:Blob){
        const entry=previews.get(id);if(!entry?.dialog.open||viewerResources.has(entry.dialog))return;
        const {dialog,item}=entry,stage=dialog.querySelector<HTMLElement>(".attachment-viewer-stage");if(!stage)return;
        setViewerGeometry(dialog,item);
        const frame=text("div","");frame.className="attachment-viewer-frame";
        const image=document.createElement("img");image.className="attachment-viewer-media attachment-viewer-thumbnail";
        image.alt=item.name;image.draggable=false;
        const url=URL.createObjectURL(blob);image.src=url;
        stage.replaceChildren(frame);frame.append(image);viewerResources.set(dialog,{media:image,url});
        installViewerGestures(stage,frame,image,dialog,item);
        updateViewerSteps(dialog);
    }
    function viewerStepButton(dialog:HTMLDialogElement,direction:-1|1){
        const step=button(direction<0?"Предыдущее вложение":"Следующее вложение",()=>moveAttachmentViewer(dialog,direction),"chevron-down");
        step.className="attachment-viewer-step attachment-viewer-step-"+(direction<0?"prev":"next");
        return step;
    }
    function updateViewerSteps(dialog:HTMLDialogElement){
        const stage=dialog.querySelector<HTMLElement>(".attachment-viewer-stage");if(!stage)return;
        stage.querySelectorAll(".attachment-viewer-step").forEach(step=>step.remove());
        const sequence=viewerSequences.get(dialog);if(!sequence||sequence.items.length<2)return;
        if(sequence.index>0)stage.append(viewerStepButton(dialog,-1));
        if(sequence.index<sequence.items.length-1)stage.append(viewerStepButton(dialog,1));
    }
    function moveAttachmentViewer(dialog:HTMLDialogElement,direction:-1|1){
        const sequence=viewerSequences.get(dialog);if(!dialog.open||!sequence)return;
        const index=sequence.index+direction;if(index<0||index>=sequence.items.length)return;
        const previous=sequence.items[sequence.index],item=sequence.items[index];
        const old=previews.get(previous.id);if(old?.dialog===dialog)previews.delete(previous.id);
        sequence.index=index;previews.set(item.id,{dialog,item});releaseViewerResource(dialog);viewerTransforms.delete(dialog);
        setViewerGeometry(dialog,item);
        dialog.ariaLabel=item.name;
        fitLightboxName(dialog);
        const detail=dialog.querySelector<HTMLElement>(".attachment-viewer-detail");if(detail)detail.textContent=viewerDetails(item);
        const stage=dialog.querySelector<HTMLElement>(".attachment-viewer-stage");
        if(stage){
            // Replacing a focused step button would leave arrow keys on the page body.
            stage.classList.remove("is-zoomed");
            stage.focus({preventScroll:true});
            stage.replaceChildren(text("p","Загрузка"));
            updateViewerSteps(dialog);
        }
        void loadViewerMedia(item);
    }
    function showAttachmentViewer(item:ViewerItem,source?:string,attachments:Attachment[]=[],host = document){
        const dialog=document.createElement("dialog");
        dialog.className="web-panel attachment-viewer";
        dialog.ariaLabel=item.name;
        const controls=text("div","");controls.className="attachment-viewer-controls";
        if (item.id) controls.append(button("Сохранить как…", () => {
            const sequence = viewerSequences.get(dialog);
            action("download", sequence ? sequence.items[sequence.index].id : item.id);
        },"download"));
        controls.append(button("Закрыть",()=>dialog.close(),"close"));
        const stage=text("div","");stage.className="attachment-viewer-stage";
        setViewerGeometry(dialog,item);
        stage.tabIndex=-1;
        stage.autofocus = true;
        // A swipe may replace the frame before pointerup and the following click.
        // Keep dismissal on the stage for the entire lifetime of the dialog.
        const backdrop = (target: EventTarget | null) => target === stage ||
            (target instanceof HTMLElement && target.classList.contains("attachment-viewer-frame"));
        let tap: PointerEvent | undefined;
        stage.addEventListener("pointerdown", event => {
            tap = event.isPrimary && event.button === 0 && backdrop(event.target) ? event : undefined;
        });
        stage.addEventListener("pointermove", event => {
            if (tap && Math.hypot(event.clientX - tap.clientX, event.clientY - tap.clientY) > 5) tap = undefined;
        });
        stage.addEventListener("pointercancel", () => { tap = undefined; });
        stage.onclick = event => {
            if (tap && backdrop(event.target)) dialog.close();
            tap = undefined;
        };
        if(!source){
            if(item.kind==="audio")stage.append(text("p","Загрузка"));
            else stage.append(Object.assign(text("div",""),{className:"attachment-viewer-frame"}));
        }
        const info=text("div","");info.className="attachment-viewer-info";
        info.append(text("strong",item.name));
        const detail=text("span","");detail.className="attachment-viewer-detail";
        if(item.id)detail.textContent=viewerDetails(item);
        info.append(detail);dialog.append(controls,stage,info);
        const resize = new ResizeObserver(() => {
            fitLightboxName(dialog);
            viewerTransforms.get(dialog)?.paint();
        });
        resize.observe(dialog);
        dialog.onclose=()=>{
            resize.disconnect();
            releaseViewerResource(dialog);
            for(const [id,entry] of previews)if(entry.dialog===dialog)previews.delete(id);
            removeAfterExit(dialog);
        };
        dialog.onkeydown=event=>{
            const sequence=viewerSequences.get(dialog);
            if(event.key==="ArrowLeft"&&sequence&&sequence.index>0){event.preventDefault();moveAttachmentViewer(dialog,-1);}
            else if(event.key==="ArrowRight"){
                if(sequence&&sequence.index<sequence.items.length-1){event.preventDefault();moveAttachmentViewer(dialog,1);}
            }
        };
        host.body.append(dialog);dialog.showModal();
        fitLightboxName(dialog);
        const items=lightboxPictures(attachments);
        const index=items.findIndex(attachment=>attachment.id===item.id);
        if(index>=0&&items.length>1){viewerSequences.set(dialog,{items,index,swiped:0,lastPan:0,stepped:false});updateViewerSteps(dialog);}
        if(source){
            const frame=text("div","");frame.className="attachment-viewer-frame";
            const image = text("span", "");
            image.className = "attachment-viewer-media attachment-viewer-avatar";
            image.ariaLabel = item.name;
            image.role = "img";
            setAvatar(image, source);
            frame.append(image);
            stage.append(frame);
            setAvatarMotion(image, true);
            dialog.addEventListener("close", () => setAvatarMotion(image, false), {once:true});
            if(item.id)detail.textContent=viewerDetails(item);
            installViewerGestures(stage,frame,image,dialog,item);
        }
        return dialog;
    }
    function installViewerGestures(stage:HTMLElement,frame:HTMLElement,media:HTMLElement,dialog:HTMLDialogElement,item:ViewerItem){
        const width = item.width && item.height ? item.width : 640;
        const audio = item.kind==="audio";
        const layoutScale = () => Number(dialog.ownerDocument.documentElement.style.zoom) || 1;
        const saved=viewerTransforms.get(dialog);
        let zoom=saved?.zoom??1,panX=saved?.panX??0,panY=saved?.panY??0,lastPointer:PointerEvent|undefined,pinchDistance=0,pinchZoom=1;
        const pointers=new Map<number,{x:number;y:number}>();
        const distance=()=>{const [a,b]=[...pointers.values()];return a&&b?Math.hypot(a.x-b.x,a.y-b.y):0;};
        // A single touchpad gesture can outlive the displayed attachment.
        const sequence=viewerSequences.get(dialog);
        const resetSwipe=()=>{
            if(sequence){sequence.swiped=0;sequence.stepped=false;}
        };
        const swipe=(dx:number,dy:number)=>{
            if(!sequence||Math.abs(dx)<=Math.abs(dy))return;
            const now=performance.now();
            if(now-sequence.lastPan>=400)resetSwipe();
            sequence.lastPan=now;
            if(sequence.stepped)return;
            sequence.swiped+=dx;
            if(Math.abs(sequence.swiped)<120)return;
            sequence.stepped=true;
            moveAttachmentViewer(dialog,sequence.swiped<0?1:-1);
        };
        // Keep the requested offset when a resize temporarily makes the image
        // fit the viewport. The next gesture starts at the displayed offset.
        let shownX = 0, shownY = 0;
        const paint = () => {
            const maxX = Math.max(0, (media.clientWidth * zoom - stage.clientWidth) / 2);
            const maxY = Math.max(0, (media.clientHeight * zoom - stage.clientHeight) / 2);
            shownX = Math.max(-maxX, Math.min(maxX, panX));
            shownY = Math.max(-maxY, Math.min(maxY, panY));
            media.style.transform = `translate(${shownX}px, ${shownY}px) scale(${zoom})`;
            stage.classList.toggle("is-zoomed", zoom > 1);
            viewerTransforms.set(dialog, {zoom, panX, panY, paint});
        };
        const pan = (dx: number, dy: number) => {
            panX = shownX + dx;
            panY = shownY + dy;
            paint();
        };
        const zoomAt=(x:number,y:number,next:number)=>{
            const fit=frame.clientWidth>0?Math.min(1,frame.clientWidth/width):1;
            const value=Math.max(1,Math.min(Math.max(4,2/fit),next)),bounds=frame.getBoundingClientRect();
            const localX=(x-bounds.left-bounds.width/2)/layoutScale(),localY=(y-bounds.top-bounds.height/2)/layoutScale();
            panX = localX - (localX - shownX) * value / zoom;
            panY = localY - (localY - shownY) * value / zoom;
            zoom = value;
            if(zoom===1)panX=panY=0;paint();
        };
        stage.onwheel=event=>{
            if (audio) return;
            const step=Math.abs(event.deltaY),wheelStep=step%100===0?100:120;
            const touchpad=!event.ctrlKey&&!event.metaKey&&event.deltaMode===0&&(event.deltaX!==0||(step>0&&step%100!==0&&step%120!==0));
            if(touchpad){
                if(zoom>1){event.preventDefault();pan(event.deltaX, event.deltaY);}
                else if(sequence&&Math.abs(event.deltaX)>Math.abs(event.deltaY)){
                    event.preventDefault();
                    swipe(-event.deltaX,-event.deltaY);
                }
                return;
            }
            event.preventDefault();zoomAt(event.clientX,event.clientY,zoom*Math.pow(1.0015,-event.deltaY/wheelStep*120));
        };
        stage.onpointerdown=event=>{
            const target = event.target;
            if (audio || !(target instanceof Element) || (target !== media && target !== frame && target !== stage)) return;
            resetSwipe();
            pointers.set(event.pointerId,{x:event.clientX,y:event.clientY});
            target.setPointerCapture(event.pointerId);
            if(pointers.size===2){pinchDistance=distance();pinchZoom=zoom;lastPointer=undefined;}
            else lastPointer=event;
        };
        stage.onpointermove=event=>{
            if(!pointers.has(event.pointerId))return;
            pointers.set(event.pointerId,{x:event.clientX,y:event.clientY});
            if(pointers.size>1){
                const nextDistance=distance(),points=[...pointers.values()];
                if(pinchDistance>0)zoomAt((points[0].x+points[1].x)/2,(points[0].y+points[1].y)/2,pinchZoom*nextDistance/pinchDistance);
            } else if(lastPointer&&zoom>1){
                pan((event.clientX-lastPointer.clientX)/layoutScale(), (event.clientY-lastPointer.clientY)/layoutScale());
                lastPointer=event;
            } else if(lastPointer){
                swipe((event.clientX-lastPointer.clientX)/layoutScale(),(event.clientY-lastPointer.clientY)/layoutScale());
                lastPointer=event;
            }
        };
        const endPointer=(event:PointerEvent)=>{
            pointers.delete(event.pointerId);pinchDistance=0;lastPointer=undefined;resetSwipe();
        };
        stage.onpointerup=endPointer;stage.onpointercancel=endPointer;
        if (!audio) media.ondblclick=event=>{
            event.preventDefault();
            zoomAt(event.clientX,event.clientY,zoom>1?1:Math.max(2,width/frame.clientWidth));
        };
        paint();
    }
    async function loadViewerMedia(item: Attachment) {
        const viewer = previews.get(item.id);
        if (!viewer) return;
        const cached = cachedPreview(item.id);
        if(!cached&&(item.kind==="image"||item.kind==="video")){
            const thumbnail=thumbnailCache.get(item.id);
            if(thumbnail)presentViewerThumbnail(item.id,thumbnail);
            else requestThumbnail(item.id);
        }
        if ((item.kind === "video" && !isGif(item)) || item.kind === "audio") {
            chatPlayer.close();
            const url = await streams.open(item);
            if (previews.get(item.id) !== viewer || !viewer.dialog.open) {
                if (url) streams.revoke(url);
                return;
            }
            if (url) return presentPreview(item.id, url);
        }
        if (cached) presentPreview(item.id, cached);
        else requestPreview(item.id);
    }
    function presentPreview(id:string,blob:Blob|string){
        const entry=previews.get(id);if(!entry?.dialog.open||entry.item.kind==="file")return;
        const {dialog,item}=entry,stage=dialog.querySelector<HTMLElement>(".attachment-viewer-stage");if(!stage)return;
        const url=typeof blob==="string"?blob:URL.createObjectURL(blob),media=item.kind==="image"?document.createElement("img"):item.kind==="video"?document.createElement("video"):document.createElement("audio");
        media.className="attachment-viewer-media";
        if (media instanceof HTMLVideoElement) {
            media.loop=media.playsInline=media.autoplay=true;
            media.muted=isGif(item);
        }
        media.draggable=false;
        if(media instanceof HTMLImageElement)media.alt=item.name;
        media.onerror=()=>{if(previews.get(id)===entry&&dialog.open)view.error("Не удалось воспроизвести это вложение.");};
        const show=()=>{
            if(previews.get(id)!==entry||!dialog.open){streams.revoke(url);return;}
            releaseViewerResource(dialog);stage.replaceChildren();
            const frame=text("div","");frame.className="attachment-viewer-frame";
            if(media instanceof HTMLMediaElement)streams.bind(url,media);
            frame.append(media instanceof HTMLMediaElement&&!isGif(item)?playback(media,item.name):media);
            stage.append(frame);viewerResources.set(dialog,{media,url});
            const detail=dialog.querySelector<HTMLElement>(".attachment-viewer-detail");
            if(detail)detail.textContent=viewerDetails(item);
            installViewerGestures(stage,frame,media,dialog,item);
            updateViewerSteps(dialog);
        };
        media.src=url;
        if(media instanceof HTMLImageElement)
            void media.decode().then(show,()=>streams.revoke(url));
        else show();
    }
    function preview(item:Attachment,attachments:Attachment[]=[]){
        const existing=previews.get(item.id);if(existing?.dialog.open){existing.dialog.focus();return;}
        const active=[...new Set([...previews.values()].map(entry=>entry.dialog))].find(dialog=>dialog.open);
        if(active){releaseViewerResource(active);active.close();}
        const dialog=showAttachmentViewer(item,undefined,attachments,input.ownerDocument);previews.set(item.id,{dialog,item});
        void loadViewerMedia(item);
    }
    const transfers=new Map<string,number>();
    function updateTransfer(card:HTMLElement,id:string) {
        const progress=card.querySelector("progress")!;
        const amount=transfers.get(id);
        progress.hidden=amount===undefined;
        progress.value=amount??0;
        if (pendingAudio?.card === card) return;
        const actionButton=card.querySelector<HTMLButtonElement>(".file-transfer")!;
        actionButton.title=actionButton.ariaLabel=progress.hidden?"Сохранить как…":"Отменить загрузку";
        actionButton.replaceChildren(svg(progress.hidden?"download":"close"));
    }
    type AudioSelection = {card: HTMLElement; item: Attachment; release?: () => void};
    let pendingAudio: AudioSelection | undefined;
    function setPendingAudio(card:HTMLElement,pending:boolean) {
        const progress=card.querySelector<HTMLProgressElement>("progress");
        const play=card.querySelector<HTMLButtonElement>(".file-play");
        if(!progress||!play)return;
        card.classList.toggle("expanded",pending);
        card.classList.toggle("loading",pending);
        progress.hidden=!pending;
        if(pending)progress.removeAttribute("value");
        else progress.value=0;
        play.replaceChildren(svg(pending?"close":"play"));
        play.title=play.ariaLabel=pending?"Отменить загрузку":"Воспроизвести";
    }
    async function loadAudio(card: HTMLElement, item: Attachment) {
        const selection: AudioSelection = {card, item};
        chatPlayer.select(card, true, () => {
            if (pendingAudio === selection) {
                pendingAudio = undefined;
                const pending = pendingPreviews.get(item.id);
                if (pending && !previews.has(item.id)) {
                    clearTimeout(pending.timer);
                    pendingPreviews.delete(item.id);
                    action("cancelDownload",item.id);
                }
                setPendingAudio(card, false);
            }
            selection.release?.();
        });
        pendingAudio = selection;
        setPendingAudio(card, true);
        const url = await streams.open(item);
        if (pendingAudio !== selection || !card.isConnected) {
            if (url) streams.revoke(url);
            if (pendingAudio === selection) chatPlayer.close();
            return;
        }
        const source = url ?? cachedPreview(item.id);
        if (source) playAudio(selection, source);
        else requestPreview(item.id);
    }
    function playAudio(selection: AudioSelection, blob: Blob | string) {
        const {card, item} = selection;
        if (!card.isConnected) return chatPlayer.close();
        pendingAudio = undefined;
        setPendingAudio(card, false);
        const media = document.createElement("audio");
        const url = typeof blob === "string" ? blob : URL.createObjectURL(blob);
        media.src = url;
        streams.bind(url, media);
        chatPlayer.bind(card, media);
        media.onerror = () => {
            chatPlayer.close();
            view.error("Не удалось воспроизвести это вложение.");
        };
        // Reuse the cover and save button, including any in-flight thumbnail.
        const collapsed = Array.from(card.childNodes);
        const save = card.querySelector<HTMLElement>(".file-transfer")!;
        const progress = card.querySelector<HTMLProgressElement>("progress")!;
        const detail = item.artist ? item.artist + " - " + formatAttachmentSize(item.size) : formatAttachmentSize(item.size);
        const player = playback(media, item.title || item.name, card.querySelector<HTMLElement>(".audio-cover"), detail);
        const heading = player.querySelector<HTMLElement>(".web-playback-heading")!;
        heading.insertBefore(save, heading.querySelector(".web-playback-play"));
        // Keep the output alive if a history window evicts this message. The
        // controls move with their card, the media lasts until the chat closes.
        media.hidden = true;
        chatPane.append(media);
        card.replaceChildren(player,progress);
        card.classList.add("expanded");
        selection.release = () => {
            media.onerror = null;
            media.remove();
            media.pause();
            media.removeAttribute("src");
            media.load();
            streams.revoke(url);
            card.classList.remove("expanded");
            card.replaceChildren(...collapsed);
            card.querySelector("strong")!.after(progress);
            updateTransfer(card, item.id);
        };
        void media.play().catch(()=>{});
    }
    function fileCard(item:Attachment,all:Attachment[]) {
        const card=text("div","");
        card.className="file-card";
        card.dataset.attachment=item.id;
        card.classList.toggle("audio",item.kind==="audio");
        if (item.kind==="audio") {
            const cover=text("span","");
            cover.className="audio-cover";
            cover.append(svg("music"));
            if (item.width && item.height) {
                inline.set(cover,{item,visible:false,channel:view.selected()});
                inView.observe(cover);
            }
            card.append(cover);
        } else card.append(svg("file"));
        const info=text("div","");
        const name=text("strong",item.title || item.name);
        name.title=item.name;
        const size=formatAttachmentSize(item.size);
        info.append(name,document.createElement("progress"),text("small",item.artist ? item.artist+" - "+size : size));
        const save=button("Сохранить как…",()=>{
            if(transfers.has(item.id)){
                if (pendingAudio?.card === card) return action("download", item.id);
                const pending=pendingPreviews.get(item.id);
                if(pending) clearTimeout(pending.timer);
                pendingPreviews.delete(item.id);
                action("cancelDownload",item.id);
            } else action("download",item.id);
        },"download");
        save.className="file-transfer icon";
        card.append(info,save);
        updateTransfer(card,item.id);
        if (item.kind!=="file") {
            const play=button("Воспроизвести",()=>{
                if(item.kind!=="audio")return preview(item,all);
                if (pendingAudio?.card === card) return chatPlayer.close();
                void loadAudio(card,item);
            },"play");
            play.className="file-play";
            card.append(play);
        }
        return card;
    }

    const selected=new Map<string,Message>();
    const selectedTools=text("div","");
    selectedTools.className="selection-bar";
    above.append(selectedTools);
    const canDelete=(m:Message)=> !!chat?.moderate || (m.own && !m.special);
    const canThread=(m:Message)=> !directMode && !thread && !m.special && (!!m.replies || !input.disabled);
    const ordered=()=>[...selected.values()].sort((a,b)=>a.time-b.time || a.id.length-b.id.length || a.id.localeCompare(b.id));
    const clipboardError=()=>view.error("Нет доступа к буферу обмена.");
    let replySelected:HTMLButtonElement | undefined;
    function updateReplyTitle(){
        if (!replySelected) return;
        replySelected.title=replySelected.ariaLabel=messageSelection.fragment()?"Ответить на выделенное":"Ответить";
    }
    function copySelected(){
        const content=messageSelection.fragment() || ordered().map(m=>m.author+": "+(m.source ?? m.text)).join("\n\n");
        void navigator.clipboard.writeText(content).catch(clipboardError);
    }
    function clearSelection(){
        messageSelection.release();
        selected.clear();
        refreshSelected();
    }
    function deleteSelected(){
        const rows=ordered();
        if (!rows.length || !rows.every(canDelete)) return;
        const origin=view.selected();
        confirmSelectionDeletion(input.ownerDocument, rows.length, () => {
            if (origin!==view.selected() || !rows.every(row=>selected.has(row.id) && canDelete(row))) return;
            clearSelection();
            for (const row of rows) action("delete",row.id);
        });
    }
    function refreshSelected(){
        replySelected=undefined;
        selectedTools.replaceChildren();
        get("chat-pane").classList.toggle("selecting",!!selected.size);
        for(const row of input.ownerDocument.querySelectorAll<HTMLElement>("#messages article")){
            row.classList.toggle("picked",selected.has(row.id.slice(4)));
            const replies = row.querySelector<HTMLButtonElement>(".message-footer button");
            if (replies) replies.disabled = !!selected.size;
            for (const card of row.querySelectorAll<HTMLElement>(".message-channel-card,.message-invite-card"))
                card.inert = !!selected.size;
        }
        if(!selected.size)return;
        const mobile=input.ownerDocument.defaultView!.matchMedia(mobileChat.media).matches;
        const count=text("span",mobile?String(selected.size):"Выбрано: %1 / %2".replace("%1",String(selected.size)).replace("%2","50"));
        selectedTools.append(count);
        if(mobile && selected.size===1 && !input.disabled) {
            const id=ordered()[0].id;
            replySelected=button("Ответить",()=>{
                const quote=messageSelection.fragment();
                clearSelection();
                action("reply",id,quote);
            },"reply");
            updateReplyTitle();
            selectedTools.append(replySelected);
        }
        const forward=button("Переслать",()=>forwardMessages(ordered()),"arrow-right");
        const remove=button("Удалить сообщения",deleteSelected,"trash");
        forward.disabled=ordered().some(row=>row.special);
        remove.disabled=!ordered().every(canDelete);
        selectedTools.append(button("Копировать текст",copySelected,"copy"),forward,remove,
            button("Отменить выбор",clearSelection,"close"));
    }
    // Keep the native selection alive until Copy or Reply reads the fragment.
    selectedTools.onmousedown=event=>{if(messageSelection.fragment())event.preventDefault();};
    mobileChat.addEventListener("change",()=>{if(selected.size)refreshSelected();});
    function pick(message:Message){
        if (message.id==="0") return;
        messageSelection.release();
        if(selected.has(message.id))selected.delete(message.id);
        else if(selected.size<50)selected.set(message.id,message);
        refreshSelected();
    }
    function flash(id:string){
        const row=get("msg-"+id);
        if (!row) return;
        row.scrollIntoView({block:"center"});
        // MessageRow.qml restarts the flash on every jump, including consecutive jumps to the same row.
        for (const animation of row.getAnimations()) if (animation.id==="message-flash") animation.cancel();
        const style=getComputedStyle(row);
        const enter=parseFloat(style.getPropertyValue("--anim-normal"));
        const hold=parseFloat(style.getPropertyValue("--attention-hold"));
        const fade=parseFloat(style.getPropertyValue("--attention-fade"));
        const {duration,visibleAt,fadeAt}=flashTiming(enter,hold,fade);
        const fill="var(--brand-soft, color-mix(in srgb,var(--brand) 25.1%,transparent))";
        row.animate([
            {backgroundColor:"transparent",offset:0,easing:style.getPropertyValue("--ease-standard")},
            {backgroundColor:fill,offset:visibleAt},
            {backgroundColor:fill,offset:fadeAt,easing:style.getPropertyValue("--ease-exit")},
            {backgroundColor:"transparent",offset:1}
        ],{id:"message-flash",duration});
    }
    async function imagePng(blob:Blob):Promise<Blob>{
        const image=await createImageBitmap(blob);
        try {
            const canvas=document.createElement("canvas");
            canvas.width=image.width;
            canvas.height=image.height;
            canvas.getContext("2d")!.drawImage(image,0,0);
            return await new Promise<Blob>((resolve,reject)=>canvas.toBlob(b=>b?resolve(b):reject()));
        } finally {
            image.close();
        }
    }
    function copyMedia(id:string,blob?:Blob):Promise<void>{
        if(!navigator.clipboard?.write||typeof ClipboardItem==="undefined")return Promise.reject(new Error());
        const supports=(ClipboardItem as unknown as {supports?:(type:string)=>boolean}).supports;
        if(supports&&!supports("image/png"))return Promise.reject(new Error());
        const image=blob?imagePng(blob):new Promise<Blob>((resolve,reject)=>{
            const copies = pendingCopyMedia.get(id) ?? [];
            copies.push({resolve,reject});
            pendingCopyMedia.set(id,copies);
            requestPreview(id);
        });
        return navigator.clipboard.write([new ClipboardItem({"image/png":image})]);
    }
    const messageSelection=mountMessageGestures(get("history"),mobileChat.media,selected,pick,updateReplyTitle,(message,paragraph,e,word)=>{
        const range=paragraph.ownerDocument.getSelection();
        const excerpt=range && paragraph.contains(range.anchorNode) && paragraph.contains(range.focusNode)?range.toString():"";
        const frame=(e.target as Element).closest<HTMLElement>(".attachment-frame");
        const part=frame && inline.get(frame)?.item;
        const mediaParts=message.files.filter(item=>item.kind!=="file");
        const copyable=part?.kind==="image"?part:mediaParts.length===1&&mediaParts[0].kind==="image"?mediaParts[0]:undefined;
        const media=copyable?{id:copyable.id,blob:cachedPreview(copyable.id)}:undefined;
        menu(message,paragraph,e.clientX,e.clientY,excerpt,media,"",word);
    });
    let refreshReactions: (()=>void) | undefined;
    function menu(message:Message, paragraph:HTMLElement, x:number, y:number, selection="",media?:{id:string;blob?:Blob}, filter="",word?:MessageWord) {
        // Messages.cpp uses zero for a local message awaiting its server ID.
        if (message.id==="0") return;
        const doc=paragraph.ownerDocument;
        const batch=selected.size>0;
        const mobile=doc.defaultView!.matchMedia(mobileChat.media).matches;
        const generation=chatGeneration;
        const currentText=()=>generation===chatGeneration
            ? doc.getElementById("msg-"+message.id)?.querySelector("p") ?? null : null;
        if (mobile) messageSelection.release();
        const {dialog, option, closeThen, reactions, open}=messageMenu(doc,currentText,x,y,batch,mobile);
        const id=message.id;
        function addReactions() {
            if (message.system === "call" || (batch && !filter)) return false;
            const update = reactions(filter,load=>client.reactionPeople(id,filter,load),face,paintEmoji,person=>{
                const anchor = doc.getElementById("msg-"+id);
                if (anchor) memberMenu(chatMember(person.id) ?? {
                    ...person,name:person.name || "Неизвестный пользователь",online:false,status:"unknown",
                },anchor);
            });
            const hasPeople = update();
            if (filter && !hasPeople) return false;
            const refresh = () => {
                if (dialog.open && generation===chatGeneration) update();
            };
            refreshReactions = refresh;
            dialog.addEventListener("close",()=>{
                if (refreshReactions === refresh) refreshReactions = undefined;
            },{once:true});
            return hasPeople;
        }
        if (filter) {
            if (addReactions()) open();
            return;
        }
        // Only a click on the chip toggles a reaction. The picker and quick menu always add it.
        const react=(emoji:string)=>action("react",id,emoji);
        if (message.system !== "call") {
            const picker=()=>void openEmojiPicker({x,y,host:chatPane},react);
            const quick=text("div","");quick.className="quick-reactions";
            for(const emoji of ["❤️","👍","😂","🔥"]) {
                const item=button(emoji,()=>{dialog.close();react(emoji);});
                item.ariaLabel="Добавить реакцию"+" "+emoji;
                quick.append(item);
                paintEmoji(item,emoji);
            }
            quick.append(button("Добавить реакцию",()=>closeThen(picker),"emoji"));
            dialog.append(quick);
            const reply=(quote="")=>{
                if(selected.size)clearSelection();
                action("reply",id,quote);
            };
            if(!input.disabled)option("Ответить","reply",()=>reply());
            if(!input.disabled&&!message.special&&selection.trim())
                option("Ответить на выделенное","reply",()=>reply(selection));
            if(!batch && message.own && !message.special && !message.forward)
                option("Изменить сообщение","pencil",()=>action("beginEdit",id));
            if(!batch && (directMode ? !input.disabled : chat?.moderate)) {
                const pinned=message.pinned;
                option(pinned?"Открепить сообщение":"Закрепить сообщение","pin",()=>action("pin",id,pinned?"0":"1"),true);
            }
        }
        if (batch) {
            option("Копировать выбранное","copy",copySelected,true);
            option("Переслать выбранное","arrow-right",()=>forwardMessages(ordered())).disabled=ordered().some(m=>m.special);
        } else {
            if(!mobile || message.text.trim() || message.special)
                option("Скопировать текст","copy",()=>void navigator.clipboard.writeText(selection||message.source||(message.system ? summary(message) : message.text)).catch(clipboardError),true);
            if(media)option("Копировать медиа","copy",()=>void copyMedia(media.id,media.blob).catch(clipboardError),true);
            if(!message.special) option("Переслать","arrow-right",()=>forwardMessages([message]));
            if(canThread(message)) option(message.replies ? threadLabel(message.replies,doc.documentElement.lang,true) : "Обсудить","chat",()=>action("thread",id));
        }
        if(batch?ordered().every(canDelete):canDelete(message))dialog.append(document.createElement("hr"));
        if(!batch && canDelete(message))option("Удалить сообщение","trash", () => {
            const color = directMode ? undefined : view.member?.(message.authorId)?.roleColor;
            confirmMessageDeletion(doc, message, color, () => action("delete",id));
        }).className="delete-message";
        if(batch){
            const remove=option("Удалить выбранное","trash",deleteSelected);
            remove.disabled=!ordered().every(canDelete);
            remove.className="delete-message";
            option("Снять выделение","circle-check",clearSelection);
        } else {
            if(mobile && word) option("Выделить текст","text-cursor",()=>messageSelection.select(currentText(),word));
            option("Выбрать сообщения","circle-check",()=>pick(message));
        }
        addReactions();
        if(message.time) dialog.append(text("time",messageTime(message.time)));
        open();
    }
    function chatMember(id:string):Member | undefined {
        const member = view.member?.(id);
        if (member) return member;
        if (account && id === account.id) {
            return {...account, name:account.displayName || account.name, username:account.name,
                avatar:account.avatarUrl, banner:account.profileBannerUrl, about:account.bio,
                accent:account.profileAccent, online:account.visibility!=="invisible",
                status:account.visibility==="invisible" ? "invisible" : account.visibility==="do_not_disturb" ? "dnd" : "online"};
        }
        const person = conversations.find(peer=>peer.id===view.selected())?.members?.find(peer=>peer.id===id) ??
            conversations.find(peer=>peer.id==="dm:"+id);
        if (person) return {...person,id,online:person.status==="online" || person.status==="dnd"};
    }
    function linkedGifCard(linked:LinkedMedia){
        const card=text("div","");card.className="message-linked-gif";
        const frame=button("Воспроизвести GIF",()=>{});frame.className="message-linked-gif-frame";
        const width=linked.width>0?linked.width:320,height=linked.height>0?linked.height:180;
        const fit=Math.min(1,400/width,300/height);
        frame.style.width=Math.max(1,Math.round(width*fit))+"px";frame.style.aspectRatio=`${width}/${height}`;
        if(linked.still){const still=document.createElement("img");still.alt="";still.src=linked.still;frame.append(still);}
        const play=svg("play");frame.append(play);
        frame.onclick=()=>{
            if(linked.kind==="movie"){
                const video=document.createElement("video");video.playsInline=true;video.src=linked.url;
                const container=playback(video,"GIF");
                container.style.width=frame.style.width;
                container.style.aspectRatio=frame.style.aspectRatio;
                frame.replaceWith(container);
                void video.play().catch(()=>{});
            }else{
                const image=document.createElement("img");image.alt="GIF";image.src=linked.url;frame.replaceChildren(image);
            }
        };
        card.append(frame);return card;
    }
    const drawnInvites = new WeakMap<HTMLElement, string>();
    function inviteMessageCard(code:string) {
        const card = text("section", "");
        card.dataset.inviteCode = code;
        card.inert = !!selected.size;
        renderInviteMessage(card, {code, state:"loading"}, () => joinServer(code));
        card.onpointerenter = event => {
            if (event.pointerType !== "touch") action("inviteCard", code);
        };
        const entries = (messageInviteCards.get(code) ?? []).filter(entry => entry.isConnected);
        entries.push(card);
        messageInviteCards.set(code, entries);
        inView.observe(card);
        return card;
    }
    function applyInviteCards(cards:InviteCardUpdate[]) {
        for (const data of cards) {
            const targets = messageInviteCards.get(data.code);
            if (!targets) continue;
            const key = JSON.stringify(data);
            for (const card of targets) {
                if (!card.isConnected || drawnInvites.get(card) === key) continue;
                drawnInvites.set(card, key);
                renderInviteMessage(card, data, () => joinServer(data.code));
            }
        }
    }
    function decorate(row:HTMLElement,body:HTMLElement,message:Message){
        row.classList.toggle("picked",selected.has(message.id));
        row.onclick=e=>{if((selected.size||e.ctrlKey||e.metaKey)&&!(e.target as Element).closest("a,button,input,video,audio"))pick(message);};
        const profileLink=(anchor:HTMLElement,id:string)=>{
            anchor.classList.add("chat-profile-link");
            anchor.tabIndex=0;
            anchor.setAttribute("role","button");
            anchor.setAttribute("aria-label",anchor.textContent || message.author);
            anchor.onclick=event=>{
                if (selected.size || event.ctrlKey || event.metaKey) return;
                const person = chatMember(id);
                if (person) memberMenu(person,anchor);
                else if (id===message.authorId) memberMenu({...message,id,name:message.author,online:false,status:"unknown"},anchor);
            };
            anchor.onkeydown=event=>{
                if (event.key==="Enter" || event.key===" ") {event.preventDefault();anchor.click();}
            };
        };
        if (!message.system && message.authorId && message.authorId!=="0" && !row.classList.contains("grouped")) {
            const avatar = row.querySelector<HTMLElement>(".avatar")!;
            profileLink(avatar,message.authorId);
            avatar.ariaLabel=message.author;
            profileLink(body.querySelector("b")!,message.authorId);
        }
        const paragraph=body.querySelector("p")!;
        if(message.linked)body.append(linkedGifCard(message.linked));
        if(message.channelLink)body.append(channelCards.create(message.channelLink));
        if(message.inviteCode)body.append(inviteMessageCard(message.inviteCode));
        const parts=message.text.split(/(<@&?\d+>|@[\p{L}\d_.-]+|https?:\/\/[^\s<>"]+)/gu);
        if (message.system) {
            paragraph.replaceChildren();
            for (const part of systemParts(message)) {
                if (!part.id) paragraph.append(part.label);
                else {
                    const name = text("strong",part.label);
                    profileLink(name,part.id);
                    paragraph.append(name);
                }
            }
        } else if(parts.length>1 || containsEmoji.test(message.text)){
            paragraph.replaceChildren();
            parts.forEach((part,i)=>{
                if(i%2===0)appendMessageText(paragraph,part);
                else if(part.startsWith("<@&")){
                    const role=mentionRoles.find(r=>r.id===part.slice(3,-1));
                    const mark=text("mark","@"+(role?.username||part.slice(3,-1)));
                    if(role?.color) mark.style.color=role.color;
                    paragraph.append(mark);
                }
                else if(part.startsWith("<@")){
                    const id=part.slice(2,-1);
                    const person=chatMember(id);
                    const mark=text("mark","@"+(person?.name||id));
                    if (person) profileLink(mark,id);
                    paragraph.append(mark);
                }
                else if(part.startsWith("@"))paragraph.append(text("mark",part));
                else {
                    const link=document.createElement("a");link.href=part;link.target="_blank";
                    link.rel="noopener noreferrer";link.textContent=part;paragraph.append(link);
                    const open = (event:MouseEvent) => {
                        if (event.button===2) return;
                        event.preventDefault();
                        action("link","",part);
                    };
                    link.onclick = link.onauxclick = open;
                }
            });
        }
        row.tabIndex=0;
        row.classList.toggle("targeted",composition.targeted()===message.id);
        messageSelection.register(row,message);
        const reply=message.reply;
        if (reply) row.prepend(replyLine(reply,()=>action("jump",reply.id)));
        if(message.forward) body.prepend(text("small","Переслано от %1".replace("%1",()=>message.forward!)));
        if(message.edited) paragraph.append(text("small"," (изменено)"));
        const footer=text("div","");
        footer.className="message-footer";
        if(message.replies && canThread(message)){
            const open=button(threadLabel(message.replies,document.documentElement.lang,false),()=>action("thread",message.id),"reply");
            open.disabled = !!selected.size;
            open.append(String(message.replies));
            open.classList.toggle("unread",!!message.threadUnread);
            footer.append(open);
        }
        const time=body.querySelector("time")!;
        time.title=messageTime(message.time);
        footer.append(time);
        if(message.own&&!message.special)footer.append(svg(message.read?"check-check":"check"));
        row.classList.toggle("compact-footer", !message.files.length&&!message.linked&&!message.channelLink&&!message.inviteCode);
        for(const item of message.files){
            const active = chatPlayer.row;
            if (active?.dataset.attachment === item.id && active.dataset.message === message.id) {
                body.append(active.closest(".attachment-box") ?? active);
                continue;
            }
            const gif = isGif(item);
            const previewable = item.kind === "video" || (item.kind === "image" && item.size <= previewCacheEntryLimit);
            if (previewable || gif) {
                const box = mediaAttachment(item, message.files);
                box.querySelector<HTMLElement>(".attachment-frame")!.dataset.message = message.id;
                body.append(box);
                continue;
            }
            const card = fileCard(item,message.files);
            card.dataset.message = message.id;
            body.append(card);
        }
        if (message.reactions.length) {
            const reactions = text("div", "");
            reactions.className = "reactions";
            reactionMenu(reactions,(emoji,x,y)=>menu(message,paragraph,x,y,"",undefined,emoji));
            for (const { emoji, count, mine } of message.reactions) {
                const control = button(emoji + ", " + count, () => action(mine ? "unreact" : "react", message.id, emoji));
                control.className = "reaction";
                control.dataset.emoji = emoji;
                control.setAttribute("aria-pressed", String(mine));
                const graphic=text("span",emoji);
                control.replaceChildren(graphic,String(count));
                paintEmoji(graphic,emoji);
                reactions.append(control);
            }
            body.append(reactions);
        }
        body.append(footer);
    }

    async function acceptCall(call:PrivateCall, fromBanner = false) {
        if (accepting || call.pending) return;
        accepting = true;
        renderIncomingCalls();
        try {
            await view.call(call.name, () => action("accept", call.id), () =>
                availableCalls.some(item => item.id === call.id && !item.pending &&
                    (!fromBanner || (item.incoming && Date.parse(item.expires) > Date.now()))));
        } finally {
            accepting = false;
            renderIncomingCalls();
        }
    }

    function callList(calls:PrivateCall[]) {
        availableCalls = calls.map(call=>({...call,name:call.name || "Личный звонок"}));
        renderIncomingCalls();
    }

    function incomingCard(id: string) {
        const card = text("div", "");
        const phone = text("span", "");
        phone.append(svg("phone"));
        const title = text("div", "");
        const name = text("strong", "");
        title.append(text("small", "Входящий звонок"), name);
        const accept = button("Принять", () => {
            const call = availableCalls.find(item => item.id === id);
            if (call) void acceptCall(call, true);
        });
        const decline = button("Отклонить", () => {
            incomingRinging("", true);
            action("decline", id);
        });
        card.append(phone, title, accept, decline);
        return {card, name, accept, decline};
    }

    function renderIncomingCalls() {
        clearTimeout(timer);
        const now = Date.now();
        const pending = availableCalls.filter(call=>call.incoming && Date.parse(call.expires)>now);
        const calls = account && account.visibility !== "do_not_disturb" ? pending : [];
        incomingRinging(accepting ? "" : calls.find(call=>!call.pending)?.id ?? "", pending.length > 0);
        // Keep the focused button and any in-flight pointer press across call updates.
        const activeIds = new Set(calls.map(call => call.id));
        for (const [id, row] of incomingCards) {
            if (activeIds.has(id)) continue;
            row.card.remove();
            incomingCards.delete(id);
        }
        calls.forEach((call, index) => {
            let row = incomingCards.get(call.id);
            if (!row) {
                row = incomingCard(call.id);
                incomingCards.set(call.id, row);
                alertUser("Входящий звонок", call.name);
            }
            if (row.name.textContent !== call.name) row.name.textContent = call.name;
            row.accept.disabled = row.decline.disabled = accepting || call.pending;
            const current = incoming.children.item(index);
            if (current !== row.card) incoming.insertBefore(row.card, current);
        });
        if (pending.length) {
            const remaining = Math.min(...pending.map(call=>Date.parse(call.expires))) - now;
            timer = window.setTimeout(renderIncomingCalls,Math.min(remaining, 0x7fffffff));
        }
    }

    const toasts = text("div","");
    toasts.id = "message-notifications";
    toasts.setAttribute("aria-live","polite");
    get("app").append(toasts);
    function positionToasts() {
        toasts.dataset.corner = preferences.getItem("driscord-notification-corner") || "bottom-right";
        if (preferences.getItem("driscord-notification-mode")==="none")
            for (const toast of toasts.querySelectorAll(":scope > :not(.poke)")) toast.remove();
    }
    positionToasts();
    window.addEventListener("driscord-message-settings",positionToasts);
    window.addEventListener("storage", event => {
        if (event.key === "driscord-notify") {
            notify = event.newValue === "true";
            reflectAlerts();
        }
        if (event.key === "driscord-notification-corner" || event.key === "driscord-notification-mode") positionToasts();
    });
    const claimNotification = messageNotificationsForTabs();
    const chatFocused = () => input.ownerDocument.hasFocus() && !input.ownerDocument.hidden;
    async function incomingMessage(data:IncomingMessage) {
        const muted = () => account?.visibility === "do_not_disturb";
        if (!account || data.own || muted()) return;
        const user = account.id;
        const focusedAtArrival = chatFocused();
        const reading = () => chatFocused() && view.selected() === data.target && !!get("history").offsetWidth;
        const alreadyRead = reading();
        if (!await claimNotification(user, data.id, focusedAtArrival || document.hasFocus())) return;
        if (account?.id !== user || muted() || alreadyRead || reading()) return;
        const override = data.target ? preferences.getItem(notificationKey(data.target)) : null;
        const inherited = data.server ? preferences.getItem(notificationKey("server:"+data.server)) : null;
        const mode = override || inherited || preferences.getItem("driscord-notification-mode");
        if(mode==="none")return;
        if(mode==="mentions" && !data.mentioned)return;
        const focused = chatFocused() || document.hasFocus();
        const {title,body,photo} = notificationCopy(data);
        const open = () => {
            if(account?.id!==user || !data.target)return;
            if(data.server)view.openChannel(data.server,data.target);
            else {home();view.open(data.target,conversations.find(c=>c.id===data.target)?.name || title);}
        };
        void playAlert("message");
        if(!focused) { alertUser(title,body,open); return; }
        if(!data.target)return;
        showToast(title,body,open,photo);
    }
    // MessageNotifications.qml animates the surviving rows to their new positions.
    function moveToasts(update:()=>void) {
        const style=getComputedStyle(toasts);
        const duration=parseFloat(style.getPropertyValue("--anim-slow"));
        if (!duration || document.body.classList.contains("reduced-motion")) return update();
        const previous=Array.from(toasts.children,node=>({node,top:node.getBoundingClientRect().top}));
        for (const {node} of previous) node.getAnimations().forEach(animation=>animation.cancel());
        update();
        const zoom=Number(document.documentElement.style.zoom)||1;
        for (const {node,top} of previous) {
            if (!node.isConnected) continue;
            const dy=(top-node.getBoundingClientRect().top)/zoom;
            if (dy) node.animate([{transform:"translateY("+dy+"px)"},{transform:"translateY(0)"}],
                {duration,easing:style.getPropertyValue("--ease-standard").trim()});
        }
    }
    function showToast(title:string,body:string,open:()=>void,photo?:string,poke=false) {
        const toast=text("div","");
        toast.classList.toggle("poke",poke);
        const dismiss=()=>{
            window.clearTimeout(expire);
            if (toast.isConnected) moveToasts(()=>toast.remove());
        };
        const content=button("",()=>{dismiss();open();});
        const avatar = face(title,photo);
        const copy=text("span","");
        copy.append(text("strong",title),text("span",body));
        content.append(avatar,copy);
        toast.append(content,button("Скрыть",dismiss,"close"));
        toast.onclick = event => { if (event.target === toast) content.click(); };
        moveToasts(()=>{
            toasts.prepend(toast);
            if(toasts.childElementCount>4)toasts.lastElementChild!.remove();
        });
        let expire=window.setTimeout(dismiss,6000);
        toast.onpointerenter=()=>window.clearTimeout(expire);
        toast.onpointerleave=()=>{expire=window.setTimeout(dismiss,6000);};
    }
    function alertUser(title:string,body:string,open?:()=>void) {
        if (account?.visibility==="do_not_disturb" || !notify || document.hasFocus() ||
            !("Notification" in window) || Notification.permission!=="granted") return;
        try {
            const notification=new Notification(title,{body,icon:"driscord.svg"});
            notification.onclick=()=>{window.focus(); notification.close();open?.();};
        } catch { /* Some mobile browsers require a service worker. */ }
    }
    type SoundState = Extract<ExtraUpdate,["sounds",unknown]>[1];
    let soundPopup: {dialog: HTMLDialogElement; receive(state:SoundState):void; error:HTMLElement} | undefined;
    let soundGain: GainNode | undefined;
    let volume = Math.max(0, Math.min(1, Number(preferences.getItem("driscord-soundboard-volume") ?? 1)));
    let soundPermissions = {manage:false, speak:false};
    let soundContext:AudioContext|undefined;
    let playing:AudioBufferSourceNode|undefined;
    function soundBoard(host = document) {
        soundPopup?.dialog.close();
        const dialog = panel("Саундпад", true, host);
        dialog.classList.add("soundboard-popup");
        dialog.setAttribute("closedby", "any");
        const owner = host.defaultView!;
        function childDialog(child: HTMLDialogElement) {
            const dismiss = () => child.close();
            dialog.addEventListener("close", dismiss, {once:true});
            child.addEventListener("close", () => dialog.removeEventListener("close", dismiss), {once:true});
        }
        get("soundboard").ariaPressed = "true";
        const release = () => {
            owner.removeEventListener("pagehide", release);
            if (soundPopup?.dialog !== dialog) return;
            soundPopup = undefined;
            get("soundboard").ariaPressed = "false";
        };
        owner.addEventListener("pagehide", release);
        dialog.addEventListener("close", release, {once:true});
        const search=field("Поиск звуков");
        const list=text("div","Загрузка звуков…");list.className="soundboard-grid";
        const refresh=button("Обновить",()=>request("sounds"));
        refresh.title = refresh.ariaLabel = "Обновить звуки";
        dialog.querySelector("header button")!.before(refresh);
        const row=text("label","");row.className="soundboard-volume";
        const slider=document.createElement("input");
        slider.type="range";slider.min="0";slider.max="100";slider.step="1";
        slider.ariaLabel = "Громкость саундпада";
        slider.value=String(Math.round(volume*100));
        styleSlider(slider);
        const percentage=text("span",slider.value+"%");
        slider.oninput=()=>{
            volume=Number(slider.value)/100;
            preferences.setItem("driscord-soundboard-volume",String(volume));
            percentage.textContent=slider.value+"%";
            if(soundGain)soundGain.gain.value=volume;
        };
        row.append(text("span","Громкость"),slider,percentage);
        const actions=text("div","");actions.className="soundboard-actions";
        const error = text("p", "");
        error.className = "soundboard-error";
        error.setAttribute("role", "alert");
        dialog.append(search, list, error, row, actions);
        let all:Server[] = [];
        let busy = false;
        let decoding = false;
        function request(command:string, id = "", value = "") {
            error.textContent = "";
            action(command, id, value);
        }
        const render=()=>{
            const matches=all.filter(sound=>sound.name.toLocaleLowerCase().includes(search.value.trim().toLocaleLowerCase()));
            list.replaceChildren();
            refresh.disabled = busy || decoding;
            add.disabled = refresh.disabled || all.length >= 32;
            add.textContent = add.ariaLabel = refresh.disabled ? "Обработка…" : "Добавить звук";
            if (!matches.length) list.append(text("p",refresh.disabled ? "Загрузка звуков…" : all.length ? "Подходящих звуков нет." : "Звуков пока нет. Добавьте короткую аудиозапись."));
            for (const sound of matches) {
                const tile=text("div","");tile.className="soundboard-tile";
                const play=button(sound.name,()=>request("soundPlay",sound.id),"voice");
                play.ariaLabel = "Воспроизвести %1 для канала".replace("%1", () => sound.name);
                play.append(text("span",sound.name));
                play.disabled=!soundPermissions.speak;
                const preview=button("Прослушать только у себя",()=>request("soundPreview",sound.id),"headphones");
                preview.ariaLabel = "Прослушать %1 только у себя".replace("%1", () => sound.name);
                tile.append(play,preview);
                if (soundPermissions.manage) {
                    const remove = button("Удалить звук",()=>{
                        const confirm = creation("Удалить звук?", "Удалить", 360, host);
                        childDialog(confirm.dialog);
                        confirm.dialog.classList.add("directory-dialog", "soundboard-delete");
                        confirm.dialog.querySelector("footer")!.prepend(confirm.save);
                        confirm.body.append(text("p", "Этот звук будет удалён из саундпада сервера."));
                        confirm.save.className = "danger";
                        confirm.body.onsubmit = event => {
                            event.preventDefault();
                            confirm.dialog.close();
                            if (dialog.open && !busy && !decoding && soundPermissions.manage) request("soundRemove", sound.id);
                        };
                        confirm.dialog.focus();
                    },"x");
                    remove.disabled = busy || decoding;
                    remove.ariaLabel = "Удалить %1".replace("%1", () => sound.name);
                    tile.append(remove);
                }
                list.append(tile);
            }
        };
        search.oninput=render;
        soundPopup = {dialog, error, receive(state) {
            all = state.sounds;
            busy = state.busy;
            render();
        }};
        const add = button("Добавить звук", () => {
            const prompt = creation("Добавить звук", "Загрузить", 400, host);
            childDialog(prompt.dialog);
            prompt.dialog.classList.add("directory-dialog", "soundboard-add");
            prompt.dialog.querySelector("footer")!.prepend(prompt.save);
            const name = field("Название звука");
            name.maxLength = 32;
            const upload = host.createElement("input");
            upload.type = "file";
            upload.accept = "audio/*";
            upload.hidden = true;
            const choose = button("Выбрать аудиофайл", () => upload.click());
            const filename = text("span", "");
            filename.className = "soundboard-filename";
            function updateUpload() {
                const file = upload.files?.[0];
                filename.textContent = filename.title = file?.name ?? "";
                prompt.save.disabled = !file || !name.value.trim();
            }
            name.oninput = upload.onchange = updateUpload;
            updateUpload();
            prompt.body.append(text("p", "Аудио до 20 секунд и 10 МиБ. Будет доступно участникам сервера."),
                name, choose, upload, filename);
            prompt.body.onsubmit = event => {
                event.preventDefault();
                const file = upload.files?.[0];
                const title = name.value.trim();
                if (!file || !title || busy || decoding || !dialog.open || !soundPermissions.manage) return;
                prompt.dialog.close();
                void uploadSound(file, title);
            };
            prompt.dialog.focus();
        });
        async function uploadSound(file: File, title: string) {
            if (file.size > 10485760) {
                error.textContent = "Размер файла не должен превышать 10 МБ.";
                return;
            }
            error.textContent = "";
            decoding = true;
            render();
            try {
                const audio = new OfflineAudioContext(1, 1, 48000);
                const decoded = await audio.decodeAudioData(await file.arrayBuffer());
                if (decoded.duration > 20) throw Error();
                const frames = new OfflineAudioContext(1, decoded.length, 48000);
                const source = frames.createBufferSource();
                source.buffer = decoded;
                source.connect(frames.destination);
                source.start();
                const samples = (await frames.startRendering()).getChannelData(0);
                const pcm = new Uint8Array(Int16Array.from(samples, v => Math.round(Math.max(-1, Math.min(1, v)) * 32767)).buffer);
                let binary = "";
                for (let i = 0; i < pcm.length; i += 16000) binary += String.fromCharCode(...pcm.subarray(i, i + 16000));
                if (dialog.open && soundPopup?.dialog === dialog && soundPermissions.manage)
                    request("soundUpload", title, btoa(binary));
            } catch {
                error.textContent = "Выберите аудиофайл длительностью не более 20 секунд.";
            } finally {
                decoding = false;
                if (dialog.open) render();
            }
        }
        add.classList.add("soundboard-add-action");
        add.hidden = !soundPermissions.manage;
        actions.append(add, button("Остановить", () => action("soundStop")));
        dialog.focus();
        action("sounds");
    }
    get("soundboard").onclick = () => soundBoard();
    function update(...[type,data]:ExtraUpdate) {
        switch(type){
            case "downloadProgress":
                if (data.progress<0)transfers.delete(data.id);else transfers.set(data.id,data.progress);
                for (const [frame,entry] of inline)
                    if (entry.item.id === data.id) {
                        if(isGif(entry.item))renderGifLoadButton(frame);
                        else if(entry.item.kind==="video")renderVideoDetails(frame,entry.item);
                    }
                for(const card of input.ownerDocument.querySelectorAll<HTMLElement>(".file-card[data-attachment]"))
                    if(card.dataset.attachment===data.id)updateTransfer(card,data.id);
                break;
            case "forwardResult":finishForward?.(data);break;
            case "pokeResult": {
                const target = pendingPoke;
                pendingPoke = undefined;
                if (target) pokeResult?.(target, data);
                break;
            }
            case "poked": {
                if (!account || account.visibility==="do_not_disturb") break;
                const recipient=account.id;
                const title=data.name+" подтолкнул вас";
                const body=data.message || "Толчок!";
                const open=()=>{if (account?.id===recipient && account.state==="ready") openPeer(data);};
                void playAlert("message");
                if (document.hasFocus()) showToast(title,body,open,data.avatar,true);
                else alertUser(title,body,open);
                break;
            }
            case "link":confirmLink(input.ownerDocument,data.host,data.url);break;
            case "memberRoles":
                if (data.server === currentServer && activeProfile?.id === data.user) activeProfile.roles?.render(data);
                break;
            case "rolesChanged":
                if (activeProfile?.roles && activeProfile.dialog.open) action("memberRoles",activeProfile.id,currentServer);
                admin?.adminEvent(type,data);
                break;
            case "regions":case "channelDeletion":case "channelDeleted":case "overwrites":case "admin":admin?.adminEvent(type,data);break;
            case "gifs":
                refreshGifStars(data);
                emojiUi?.activeGifs?.updateGifs(data);
                break;
            case "gifFile":
                emojiUi?.activeGifs?.updateGifFile(data);
                break;
            case "gifUpload":
                gifUpload = data;
                if (data.state !== "uploading") releaseGifFile();
                emojiUi?.activeGifs?.updateUpload();
                break;
            case "soundClip":{
                playing?.stop();playing=undefined;
                if(!data||get("deafen")?.ariaPressed==="true")break;
                const bytes=Uint8Array.from(atob(data.pcm),c=>c.charCodeAt(0));
                if(!bytes.length||bytes.length%2)break;
                soundContext??=new AudioContext();
                const samples=new Int16Array(bytes.buffer);
                const buffer=soundContext.createBuffer(1,samples.length,48000);
                buffer.copyToChannel(Float32Array.from(samples,v=>v/32768),0);
                playing=soundContext.createBufferSource();playing.buffer=buffer;
                if (!soundGain) {
                    soundGain=soundContext.createGain();
                    soundGain.connect(soundContext.destination);
                }
                soundGain.gain.value=volume;
                playing.connect(soundGain);
                playing.start();
                if (volume > 0 && data.sender && data.durationMs) view.soundPlayed(data.sender, data.durationMs);
                break;
            }
            case "sounds": soundPopup?.receive(data); break;
            case "soundError":
                if (soundPopup?.dialog.open) soundPopup.error.textContent = data;
                else view.error(data);
                break;
            case "incomingCalls":callList(data);break;
            case "incoming":void incomingMessage(data);break;
            case "directs":
                conversations=[...data].sort((a,b) => Number(!!b.savedMessages)-Number(!!a.savedMessages) ||
                    Number(BigInt(b.lastMessageId || "0") - BigInt(a.lastMessageId || "0")));
                forwardDialog?.refresh();
                refreshMemberProfile();
                if (groupHistoryDialog && !listedGroup(groupHistoryDialog.id)) groupHistoryDialog.dialog.close();
                if (groupHistoryMenu && !listedGroup(groupHistoryMenu.id)) groupHistoryMenu.dialog.close();
                renderUnreadDirects();
                if (activeGroup) {
                    const live = data.find(item => item.id === activeGroup?.id);
                    if (live && live.id === view.selected()) {
                        activeGroup.update(live);
                        get("channel-name").textContent = live.name;
                    } else activeGroup.close();
                }
                updateActions();
                renderDirects();
                break;
            case "groupHistory":
                groupHistoryClearing = data.clearing;
                groupHistoryMenu?.update();
                groupHistoryDialog?.update(data.clearing,data.failed,data.message);
                break;
            case "typists":typists.textContent=data.length?data.join(", ")+(data.length===1?" печатает…":" печатают…"):"";break;
            case "unread":unread=new Set(data);updateActions();break;
            case "openGroup":view.open(data,conversations.find(c=>c.id===data)?.name??"Группа");break;
            case "closeGroup":
                if (activeGroup?.id === data) activeGroup.close();
                if (view.selected() === data) home();
                break;
            case "jumped":requestAnimationFrame(()=>flash(data));break;
            case "composer":
                if(data.channel!==view.selected()) break;
                attached=data.uploads;
                if(attached.every(item=>item.ready||item.failed)) clearAttachments();
                composition.update(data);
                view.changed();
                break;
            case "foundUsers":
                if(!found?.isConnected) break;
                found.dispatchEvent(new CustomEvent("user-list",{detail:data}));
                break;
            case "inviteUsers":
                if (data.server!==currentServer) break;
                inviteUsersSession?.receiveUsers(data);
                break;
            case "publicServers":showPublic?.(data);break;
            case "invitePreview":showInvite?.(data);break;
            case "channelCards":channelCards.replace(data);break;
            case "inviteCards":applyInviteCards(data);break;
            case "invites":
                if (data.server!==currentServer) break;
                latestInviteData=data;
                admin?.adminEvent("invites",data);
                inviteUsersSession?.receiveInvites(data);
                break;
            case "discovery":
                if (data.channel===view.selected()) browse.update(data);
                break;
        }
    }
    function updateTyping(preedit = "") {
        if (input.ownerDocument.activeElement === input) action("typing",input.value || preedit ? "1" : "0");
    }
    input.addEventListener("input",()=>updateTyping());
    input.addEventListener("compositionupdate",event=>updateTyping(event.data));
    input.addEventListener("compositionend",()=>updateTyping());
    input.addEventListener("blur",()=>action("typing","0"));
    function chatKey(event:KeyboardEvent) {
        if(event.currentTarget!==chatPane.ownerDocument && event.currentTarget!==chatPane) return;
        if(!account || chatPane.ownerDocument.querySelector("dialog[open]")) return;
        if (event.defaultPrevented || event.isComposing || !get("chat-pane").offsetWidth) return;
        if ((event.ctrlKey||event.metaKey) && !event.altKey && !event.shiftKey && event.code==="KeyF" && view.selected()) {
            event.preventDefault();browse.open(false);
        }
        if(selected.size && (event.ctrlKey||event.metaKey) && event.code==="KeyC"){
            event.preventDefault();
            copySelected();
        }
        if(event.key==="Escape" && !event.defaultPrevented) {
            if (chatPane.ownerDocument.querySelector(":popover-open, [role=menu]:not([popover],[hidden])")) return;
            if (messageSelection.release()) event.preventDefault();
            else if (selected.size) { event.preventDefault(); clearSelection(); }
            else if (browse.escape()) event.preventDefault();
            else if (!browse.opened() && view.selected()) {
                if (composition.targeted()) { event.preventDefault(); action("compose"); }
                else if (thread) { event.preventDefault(); action("closeThread"); }
            }
        }
    }
    function handleChatBack():boolean {
        const doc=chatPane.ownerDocument;
        if (!mobileChat.matches || !account || !chatPane.offsetWidth ||
            doc.querySelector("dialog[open], :popover-open, [role=menu]:not([popover],[hidden])")) return false;
        if (messageSelection.release()) return true;
        if (selected.size) {
            clearSelection();
            return true;
        }
        if (browse.escape()) return true;
        if (thread) {
            action("closeThread");
            return true;
        }
        return false;
    }
    document.addEventListener("keydown",chatKey);
    function closeChatDialogs(doc: Document) {
        for (const dialog of doc.querySelectorAll<HTMLDialogElement>("dialog[open]:is(.attachment-viewer,.message-context,.forward-dialog,.message-confirm)"))
            dialog.close();
    }
    let chatHost:Window=window;
    chatPane.addEventListener("driscord-chat-host",()=>{
        messageSelection.release();
        if (selected.size) refreshSelected();
        closeChatDialogs(chatHost.document);
        resetPress();
        layoutActions();
        if (seenFrame) chatHost.cancelAnimationFrame(seenFrame);
        seenFrame=0;
        if (chatHost!==window) {
            chatHost.removeEventListener("focus",updateLatest);
            chatHost.removeEventListener("pointerdown",dismissProfile,true);
            chatHost.removeEventListener("click",resetPress);
            chatHost.removeEventListener("keydown",resetPress,true);
            chatHost.document.removeEventListener("visibilitychange",syncInline);
            chatPane.removeEventListener("keydown",chatKey);
        }
        chatHost=chatPane.ownerDocument.defaultView ?? window;
        if (chatHost!==window) {
            chatHost.addEventListener("focus",updateLatest);
            chatHost.addEventListener("pointerdown",dismissProfile,true);
            chatHost.addEventListener("click",resetPress);
            chatHost.addEventListener("keydown",resetPress,true);
            chatHost.document.addEventListener("visibilitychange",syncInline);
            chatPane.addEventListener("keydown",chatKey);
        }
        updateLatest();
        syncInline();
    });
    let invitation = new URL(location.href).searchParams.get("invite");
    function reset(){
        inviteUsersSession?.dialog.close();
        latestInviteData=undefined;
        savedGifsData=undefined;savedGifIds.clear();savedGifsLoaded=false;savedGifsRequested=false;
        for(const star of input.ownerDocument.querySelectorAll<HTMLButtonElement>(".gif-star-button"))paintGifStar(star);
        chat = openedPeer = undefined;
        thread = unreadThreads = emptyThread = false;
        resetScope();
        updateActions();
    }
    function resetScope() {
        messageSelection.release();
        mediaMotion.reset();
        ++chatGeneration;
        clearFileDrag();
        if (actionPopup.matches(":popover-open")) actionPopup.hidePopover();
        emojiUi?.closePicker();
        chatPlayer.close();
        closeChatDialogs(chatPane.ownerDocument);
        clearAttachments();
        selected.clear();refreshSelected();
        browse.reset();composition.reset(chat);mentions.reset();
        seen=undefined;
        attached=[];contextual=false;latest=true;newest=undefined;jumpLatest.hidden=true;typists.textContent="";
        requestAnimationFrame(()=>{
            if (!mobileChat.matches && input.offsetWidth && !input.disabled && !selected.size && !browse.opened() &&
                !input.ownerDocument.querySelector("dialog[open], :popover-open") && input.ownerDocument.activeElement===input.ownerDocument.body)
                input.focus({preventScroll:true});
        });
    }
    return {
        update,decorate,memberMenu,refreshMemberProfile,reset,resetScope,manage,createChannel,inviteUsers,poke,kick,composition,mentions,handleChatBack,
        soundBoard,messageSelection,
        privateCall(state:PrivateCallState) {
            privateCall = state;
            updateCallButton();
        },
        privateHome() {
            if (!directMode) home(true);
        },
        showCallChat() {
            const id = callChats()[0];
            if (!id) return;
            if (!directMode) home(true);
            const title = conversations.find(item=>item.id===id)?.name || get("call-title").textContent;
            view.open(id,title || "Личный звонок");
        },
        voice(id:string) {
            voiceId = id;
            channelCards.voice(id);
            updateCallButton();
            refreshMemberProfile();
            if (!id) {
                soundPopup?.dialog.close();
                soundPermissions={manage:false,speak:false};
                return;
            }
            const channel = currentChannels.find(item=>item.id===id);
            if (channel) soundPermissions={manage:canManage,speak:channel.speak!==false};
        },
        hasUploads:()=>attached.length>0,
        hasFiles:()=>attached.some(f=>f.ready),
        waiting:()=>attached.some(f=>!f.ready&&!f.failed),
        isHome:()=>directMode,
        conversations:()=>conversations,
        privateCalls:()=>availableCalls.map(call=>({id:call.id,name:call.name,accept:()=>void acceptCall(call)})),
        account(user:Account){
            if(user.id!==account?.id){
                inviteUsersSession?.dialog.close();
                latestInviteData=undefined;
            }
            if(user.id!==account?.id || user.state!=="ready"){
                emojiUi?.closePicker();
                releaseGifFile();
                gifUpload=undefined;
                savedGifsData=undefined;savedGifIds.clear();savedGifsLoaded=false;savedGifsRequested=false;
                for(const star of input.ownerDocument.querySelectorAll<HTMLButtonElement>(".gif-star-button"))paintGifStar(star);
            }
            if(user.id!==account?.id || user.state!=="ready" || user.visibility==="do_not_disturb")toasts.replaceChildren();
            if(user.id!==account?.id || user.state!=="ready"){
                activeProfile?.dialog.close();
                transfers.clear();chatPlayer.close();
                streams.clear();
                previewCache.clear();
                previewCacheBytes=0;
                for (const {timer} of pendingPreviews.values()) window.clearTimeout(timer);
                pendingPreviews.clear();
                for (const copies of pendingCopyMedia.values())
                    for (const copy of copies) copy.reject(new Error());
                pendingCopyMedia.clear();
                for (const {dialog} of previews.values()) dialog.close();
                previews.clear();
                for (const frame of inline.keys()) {
                    discardInline(frame);
                    releaseThumbnail(frame);
                }
                thumbnailCache.clear();thumbnailCacheBytes=0;requestedThumbnails.clear();messageInviteCards.clear();
                mediaMotion.reset();
                inView.disconnect();
                inline.clear();
            }
            const previousVisibility = account?.visibility;
            account=user.state==="ready"?user:undefined;
            if (account && previousVisibility !== account.visibility) renderIncomingCalls();
            if(!account){
                void soundContext?.close();soundContext=undefined;soundGain=undefined;playing=undefined;
                finishForward=undefined;
                pendingPoke=undefined;pokeResult=undefined;
                privateCall=undefined;voiceId="";
                channelCards.replace([]);
                channelCards.voice("");
                callList([]);conversations=[];renderUnreadDirects();directMode=false;currentServer="";reset();
                for(const el of document.querySelectorAll<HTMLDialogElement>(".web-panel[open]")) el.close();
                return;
            }
            notify=preferences.getItem("driscord-notify")==="true";
            reflectAlerts();
            if(invitation) {
                const code=invitation;
                invitation=null;
                joinServer(code);
                history.replaceState(null,"",location.pathname);
            }
        },
        server(id:string){
            if (currentServer !== id) {
                admin?.closeSettings();
                activeProfile?.dialog.close();
                inviteUsersSession?.dialog.close();
                latestInviteData=undefined;
            }
            currentServer=id;
            mentionRoles=[];
            directMode=false;
            canManage=canCreate=canRoles=canInvite=false;isOwner=false;
            canViewInvites=canManageInvites=false;
            updateActions();
        },
        channels(data:{manage:boolean;owner:boolean;channels:Channel[];create:boolean;roles:boolean;invite:boolean;viewInvites:boolean;manageInvites:boolean;mentionRoles?:typeof mentionRoles}){
            mentionRoles=data.mentionRoles??[];
            mentions.refresh();
            canViewInvites=data.viewInvites;canManageInvites=data.manageInvites;
            canCreate=data.create||data.manage;canInvite=data.invite;canRoles=data.roles;
            currentChannels=data.channels;canManage=data.manage;isOwner=data.owner;updateActions();
            forwardDialog?.refresh();
            admin?.adminEvent("invitePermissions",{
                server:currentServer,canInvite,canViewInvites,canManageInvites,
            });
            if (!canInvite && inviteUsersSession?.server===currentServer)
                inviteUsersSession.dialog.close();
            else inviteUsersSession?.refreshInviteData();
        },
        chat(channel:Channel) {
            chat = channel;
            composition.channel(channel);
            updateActions();
        },
        scroll(following:boolean){
            latest=following;
            updateLatest();
        },
        messages(inThread:boolean,inContext:boolean,last:string|undefined,hasUnread:boolean,peer?:Conversation,root?:Message){
            refreshReactions?.();
            browse.thread(root, root && view.member?.(root.authorId)?.roleColor);
            const empty = inThread && (!last || last === root?.id);
            const changed = thread !== inThread || emptyThread !== empty ||
                unreadThreads !== hasUnread || (peer && !conversations.some(c=>c.id === peer.id));
            thread = inThread;
            emptyThread = empty;
            openedPeer = peer;
            unreadThreads = hasUnread;
            if (changed) updateActions();
            contextual=inContext;
            newest=last;
        },
    };
}
