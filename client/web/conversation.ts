import type { Channel, Discovery, ExtraUpdate, Message, Reply, Upload, Writing } from "./driscord_web.js";
import { paintRoleColor, svg } from "./settings.js";
import { replyExcerpt, summary } from "./chat/excerpt.js";
import { button, face, field, text } from "./chat/controls.js";
import { fitAttachmentName, formatAttachmentSize } from "./chat/lightbox.js";

export { projectVoiceRooms, updateJoinedRoom, type JoinedRoom, type RoomSnapshot } from "./calls/voice-roster.js";
export { clearServerPreference, clearTextChannelPreference, readNavigationPreference,
    readTextChannelPreference, saveHomePreference, saveServerPreference,
    saveTextChannelPreference, type NavigationPreference } from "./chat/navigation-preferences.js";
export { openForwardDialog } from "./chat/forward-dialog.js";
export { button, face, field, text, summary, svg, formatAttachmentSize };
export { fitLightboxName, lightboxPictures } from "./chat/lightbox.js";
export { clipboardAttachment } from "./chat/clipboard.js";
export { mountChannelCards } from "./chat/channel-card.js";
export { messageMenu } from "./chat/message-menu.js";
export { holdMenu, reactionMenu } from "./chat/hold-menu.js";
export { mountMessageGestures, type MessageWord } from "./chat/message-gestures.js";
export { mountMediaMotion } from "./chat/media-motion.js";
export { confirmLink, confirmMessageDeletion, confirmSelectionDeletion } from "./chat/confirm-dialog.js";
export { openDirectPicker, openGroupSettings } from "./chat/direct-dialogs.js";
export { mountDirectList } from "./chat/direct-list.js";
export { privateCallChats, voiceBanner } from "./chat/private-call.js";
export { flashTiming, notificationCopy, systemParts, threadLabel } from "./chat/excerpt.js";
export { messageNotificationsForTabs } from "./chat/notification-tabs.js";
export { available, memberSections, memberState, memberStatus } from "./chat/member-sections.js";
export { renderGroupMembers } from "./chat/group-members.js";
export { mountMemberRoles } from "./chat/member-roles.js";
export { openMemberProfile, type ProfileActivity, type ProfileInvite } from "./chat/member-profile.js";

import { appElement as get } from "./chat/pane.js";
export { appElement, voiceChatResize } from "./chat/pane.js";

const clock = () => document.documentElement.lang === "en" ? "en" : "ru";
export function messageTime(ms:number) {
    if (!ms) return "";
    const date = new Date(ms), now = new Date();
    const hhmm = date.toLocaleTimeString(clock(), {hour:"2-digit", minute:"2-digit"});
    if (date.toDateString() === now.toDateString()) return "Сегодня в %1".replace("%1", hhmm);
    now.setDate(now.getDate()-1);
    if (date.toDateString() === now.toDateString()) return "Вчера в %1".replace("%1", hhmm);
    return date.toLocaleString(clock(), {dateStyle:"short", timeStyle:"short"});
}

export function replyLine(reply:Reply, jump:()=>void) {
    const label=replyExcerpt(reply);
    const node=button(label,jump);
    node.className="reply-line";
    if (!reply.authorId) {
        node.disabled=true;
        node.replaceChildren(svg("reply"),text("em",label));
        return node;
    }
    node.replaceChildren(face(reply.author,reply.avatar));
    if (!reply.system) {
        const author=text("strong",reply.author);
        author.dataset.roleAuthor=reply.authorId;
        node.append(author);
    }
    if (reply.still) {
        const img=document.createElement("img");
        img.src=reply.still;img.alt="";img.loading="lazy";
        node.append(img);
    }
    node.append(text(reply.attachment && !reply.system ? "em" : "span",label));
    return node;
}

type Action = (name:string, key?:string, value?:string) => void;

export const mobileChat = matchMedia("(max-width: 820px)");

export function mountBrowse(action:Action) {
    const pane = get("chat-pane");
    const pinBar = text("div","");
    pinBar.className = "pinned-bar";
    const panel = text("section","");
    panel.className = "message-browse";
    const rootCard = text("div","");
    rootCard.className = "thread-root";
    pinBar.hidden = panel.hidden = rootCard.hidden = true;
    get("history").before(pinBar, panel, rootCard);
    const search = field("Поиск в переписке");
    search.maxLength = 256;
    const head = text("div","");
    const hits = text("div","");
    const status = text("span","");
    head.className = "browse-head";
    hits.className = "browse-hits";
    status.className = "browse-status";
    status.role = "status";
    const more = button("Загрузить ещё", () => pins ? action("pins","more") : action("moreResults"));
    panel.append(head,hits,status,more);

    let data:Discovery|undefined;
    let index = 0;
    let pins = false;
    let delay:number|undefined;
    const jump = button("",()=>{
        const current = currentPin();
        if (current) action("jump",current.id);
    });
    const next = button("Следующее закреплённое сообщение",()=>{
        if (!data?.pins.length) return;
        index = (index+1) % data.pins.length;
        paintPin();
    });
    pinBar.append(jump,next);
    function currentPin() {
        const rows = data?.pins ?? [];
        return rows[Math.min(index,rows.length-1)];
    }
    function paintPin() {
        const current = currentPin();
        pinBar.hidden = !current;
        if (!current) return;
        const count = data?.pins.length ?? 0;
        const label = "Закреплено - %1: %2".replace("%1",()=>current.author).replace("%2",()=>summary(current));
        jump.title = jump.ariaLabel = jump.textContent = label;
        next.hidden = count < 2;
        next.textContent = Math.min(index+1,count)+"/"+count;
    }
    function render() {
        if (panel.hidden) return;
        const rows = (pins ? data?.pins : data?.results) ?? [];
        const busy = pins ? data?.loadingPins : data?.searching;
        const error = pins ? data?.pinsFailed : data?.searchFailed;
        const offset = hits.scrollTop;
        const focused = hits.querySelector<HTMLButtonElement>("button:focus")?.dataset.message;
        hits.replaceChildren();
        for (const msg of rows) {
            const excerpt = summary(msg);
            const item = button(msg.author+": "+excerpt,()=>{
                action("jump",msg.id);
                if (mobileChat.matches) close();
            });
            item.dataset.message = msg.id;
            item.replaceChildren();
            if (msg.linked?.still) {
                const gif = document.createElement("img");
                gif.src=msg.linked.still; gif.alt=""; gif.loading="lazy";
                item.append(gif);
            }
            const copy = text("span","");
            copy.append(text("small", msg.author+" - "+messageTime(msg.time)),text("span",excerpt));
            item.append(copy);
            hits.append(item);
            if (focused === msg.id) item.focus({preventScroll:true});
        }
        hits.hidden = !rows.length && (pins || !busy);
        hits.scrollTop = offset;
        status.hidden = !busy && !error && (rows.length>0 || (!pins && !search.value));
        status.textContent = busy ? "Загрузка…" : error ? "Не удалось загрузить сообщения. Попробуйте ещё раз."
            : pins ? "Нет закреплённых сообщений" : "Сообщения не найдены";
        more.hidden = !(pins ? data?.morePins : data?.moreResults);
        more.disabled = !!busy;
    }
    function runSearch() {
        clearTimeout(delay);
        hits.scrollTop = 0;
        action("search","",search.value);
    }
    search.oninput=()=>{
        clearTimeout(delay);
        delay = window.setTimeout(runSearch,300);
    };
    search.onkeydown=event=>{
        if(event.key==="Enter" && !event.isComposing) {
            event.preventDefault();
            runSearch();
        }
    };
    function close(reset = false) {
        if (panel.hidden) return false;
        clearTimeout(delay);
        panel.hidden = true;
        pane.classList.remove("browsing");
        hits.replaceChildren();
        if (!pins && search.value && !reset) action("search","","");
        search.value = "";
        return true;
    }
    function open(pinned:boolean) {
        if (!panel.hidden && pins===pinned) {
            if (pins) close(); else search.focus();
            return;
        }
        close();
        pins = pinned;
        panel.hidden = false;
        pane.classList.add("browsing");
        panel.classList.toggle("pins",pins);
        head.replaceChildren();
        if (pins) head.append(svg("star"),text("strong","Закреплённые сообщения"));
        else head.append(search);
        const cancel = button(pins ? "Закрыть закреплённые" : "Закрыть поиск",()=>close(),"close");
        cancel.className = "icon";
        head.append(cancel);
        hits.scrollTop = 0;
        render();
        if (pins) action("pins");
        else search.focus();
    }
    get("search").onclick = ()=>open(false);
    get("pins").onclick = ()=>open(true);
    function reset(){
        close(true);
        index = 0;
        data = undefined;
        paintPin();
        rootCard.hidden = true;
        rootCard.replaceChildren();
    }
    return {
        reset,open,rootCard,
        opened:()=>!panel.hidden,
        escape:()=> (mobileChat.matches || !pins) && close(),
        update(value:Discovery){
            data=value;
            paintPin();
            render();
        },
        thread(message?:Message, roleColor?:string) {
            rootCard.hidden = !message;
            if (!message) return;
            const body = text("div","");
            const author = text("strong",message.author);
            author.dataset.roleAuthor = message.authorId;
            paintRoleColor(author,roleColor);
            body.append(author, text("span",summary(message)));
            rootCard.replaceChildren(face(message.author,message.avatar),body);
        }
    };
}

// Composer.qml keeps the draft intact while an older message is being edited.
export function mountComposition(action:Action, input:HTMLTextAreaElement,
    mentions:ReturnType<typeof import("./mentions.js").mountMentions>, updatePicker:()=>void) {
    const form = get("composer");
    const attach = get("attach") as HTMLButtonElement;
    const send = get("send") as HTMLButtonElement;
    const field = text("div","");
    field.className = "composer-field";
    const line = text("div","");
    line.className = "composer-line";
    const aim = text("div","");
    aim.className = "composer-aim";
    const uploads = text("div","");
    uploads.className = "composer-uploads";
    const counter = text("small","");
    const mobileCounter = text("small","");
    mobileCounter.className = "message-limit mobile-counter";
    const warning = text("small","");
    warning.className = "message-limit";
    warning.role = "status";
    warning.hidden = mobileCounter.hidden = counter.hidden = true;
    line.append(attach,input,counter,get("emoji"));
    const divider = text("div","");
    divider.className = "upload-divider";
    field.append(uploads,get("send-text-only"),divider,aim,line);
    form.prepend(field);
    const slow = text("small","Не так быстро: отправить сообщение снова можно будет через мгновение.");
    slow.className = "message-limit composer-cooling";
    slow.role = "status";
    const bar = text("div","");
    bar.className = "composer-status";
    bar.role = "status";
    bar.hidden = slow.hidden = true;
    form.before(bar);
    form.after(mobileCounter,warning,slow);

    let editing:Message|undefined;
    let targeted:string|undefined;
    let draft = "";
    let channel:Channel|undefined;
    let writing:Writing|undefined;
    let refused = false;
    let allowed = true;
    let maxUploads = 10;
    let files:Upload[] = [];
    const queued:File[] = [];
    const thumbs = new Map<string,string>();
    function clearThumbs() {
        for(const [id,url] of thumbs) if (!files.some(f=>f.id===id)) {
            URL.revokeObjectURL(url);
            thumbs.delete(id);
        }
    }
    function updateCounter() {
        const remaining = 4000-Array.from(mentions.serialize().trim()).length;
        counter.hidden = mobileCounter.hidden = remaining>200;
        counter.textContent = mobileCounter.textContent = String(remaining);
        mobileCounter.classList.toggle("over",remaining<0);
        field.classList.toggle("over",remaining<0);
        warning.hidden = remaining>=0;
        if (!warning.hidden)
            warning.textContent = "Сообщение превышает ограничение в %2 символов на %1 символ.".replace("%1",String(-remaining)).replace("%2","4000");
        send.hidden = !editing && !input.value.trim() && !files.some(f=>f.ready);
        return remaining;
    }
    function paintAccess() {
        const access = channel?.write === false ? "readOnly" : writing?.access ?? "ready";
        const blocked = access === "blocked" && channel?.id.startsWith("dm:") ? channel : undefined;
        const readOnly = access === "readOnly";
        const notice = readOnly ? "У вас нет права отправлять сообщения в этом канале."
            : blocked ? "Вы заблокировали %1. Вы не можете отправлять сообщения друг другу здесь.".replace("%1",()=>blocked.name)
            : refused && access === "ready" ? "Вы не можете написать этому пользователю." : "";
        input.disabled = access !== "ready";
        form.classList.toggle("unwritable",readOnly || !!blocked);
        if (!writing?.cooling || input.disabled) slow.hidden = true;
        bar.hidden = !notice;
        if ((bar.firstChild?.textContent ?? "") !== notice) {
            bar.replaceChildren();
            if (notice) bar.append(text("span",notice));
            if (blocked) bar.append(button("Разблокировать",()=>action("unblock",blocked.id.slice(3))));
        }
        buttons();
    }
    function buttons() {
        attach.hidden = !!editing || !allowed;
        attach.disabled = input.disabled || files.length>=maxUploads;
        attach.title = files.length>=maxUploads ? "В сообщении можно прикрепить не более %1 файлов".replace("%1",String(maxUploads)) : "Прикрепить файлы";
        attach.ariaLabel = "Прикрепить файлы";
        (get("emoji") as HTMLButtonElement).disabled = input.disabled;
        get("emoji").ariaLabel = get("emoji").title = attach.hidden ? "Эмодзи" : "Эмодзи и GIF";
        send.title = send.ariaLabel = editing ? "Сохранить" : "Отправить сообщение";
        send.querySelector("use")!.setAttribute("href", editing ? "#i-check" : "#i-send");
        updatePicker();
    }
    function paintUploads() {
        clearThumbs();
        const chips = new Map([...uploads.children].map(c=>[(c as HTMLElement).dataset.id,c]));
        for(const file of files) {
            let chip = chips.get(file.id);
            if (!chip) {
                chip = text("div","");
                chip.setAttribute("data-id",file.id);
                const thumb = text("div","");
                const source = queued.shift();
                if (source && source.name===file.name && source.type.startsWith("image/")) {
                    const image = document.createElement("img");
                    image.alt = "";
                    image.src = URL.createObjectURL(source);
                    thumbs.set(file.id,image.src);
                    thumb.append(image);
                } else thumb.append(svg("file"));
                thumb.append(text("small",""));
                const caption = text("span",file.name);
                const progress = document.createElement("progress");
                progress.ariaLabel = file.name;
                chip.append(thumb,caption,progress,text("small",""),
                    button("",()=>action("detach",file.id),"close"));
                uploads.append(chip);
                fitAttachmentName(caption,file.name,134); // 150px chip with 8px padding on both sides.
            }
            chips.delete(file.id);
            chip.classList.toggle("failed",file.failed);
            const progress = chip.querySelector("progress")!;
            progress.hidden = file.ready || file.failed;
            progress.value = Math.max(0,Math.min(1,file.progress));
            const percent = chip.querySelector(":scope > div > small")!;
            percent.textContent = progress.hidden ? "" : Math.round(progress.value*100) + "%";
            const detail = chip.querySelector<HTMLElement>(":scope > small")!;
            detail.hidden = !progress.hidden;
            if (progress.hidden) detail.title = detail.textContent = file.failed ? "Не удалось загрузить файл" : formatAttachmentSize(file.size);
            const remove = chip.querySelector("button")!;
            remove.title = remove.ariaLabel = progress.hidden ? "Удалить вложение" : "Отменить загрузку";
        }
        for(const removed of chips.values()) removed.remove();
    }
    function update(data:Extract<ExtraUpdate,["composer",unknown]>[1]) {
        files = data.uploads;
        maxUploads = data.maxUploads;
        paintUploads();
        const target = data.target;
        const next = data.editing ? target : undefined;
        if (next?.id!==editing?.id || targeted!==target?.id) {
            const previous = editing;
            editing=next;
            if (next) {
                if (!previous) draft = mentions.serialize();
                mentions.load(next.source ?? next.text);
            } else if (previous) {
                mentions.load(draft);
                draft = "";
            }
            targeted = target?.id;
            aim.replaceChildren();
            get("messages").querySelector(".targeted")?.classList.remove("targeted");
            if (target) {
                const title = editing ? "Изменить сообщение" : "Ответить пользователю %1".replace("%1",()=>target.author);
                const jump = button(title,()=>action("jump",target.id));
                jump.replaceChildren(text("strong",title),text("span",data.quote || summary(target)));
                const cancel = button(editing ? "Отменить редактирование" : "Отменить ответ",()=>{
                    action("compose");
                    input.focus();
                },"close");
                cancel.className = "icon";
                aim.append(svg(editing?"pencil":"reply"),jump,cancel);
                get("msg-"+target.id)?.classList.add("targeted");
                input.focus();
            }
        } else if (target && aim.childElementCount) {
            aim.querySelector("span")!.textContent = data.quote || summary(target);
        }
        buttons();
    }

    return {
        update, updateCounter,
        channel(value:Channel) {
            channel = value;
            allowed = value.attach !== false;
            paintAccess();
        },
        writing(state:Writing) {
            if (writing?.channel === state.channel && writing.access === state.access &&
                writing.sending === state.sending && writing.cooling === state.cooling) return false;
            writing = state;
            paintAccess();
            return true;
        },
        refused(value:boolean) {
            if (value === refused) return;
            refused = value;
            paintAccess();
        },
        sending:()=>!!writing?.sending,
        cooling:()=>!!writing?.cooling,
        holdDuringCooldown() {
            if (!writing?.cooling) return false;
            slow.hidden = false;
            return true;
        },
        reset(current?:Channel){
            channel=current;writing=undefined;refused=false;
            allowed=current?.attach!==false;
            files=[];queued.length=0;clearThumbs();
            draft="";editing=undefined;targeted=undefined;
            warning.hidden = mobileCounter.hidden = counter.hidden = true;
            field.classList.remove("over");
            aim.replaceChildren();uploads.replaceChildren();paintAccess();
        },
        accept(files:FileList | readonly File[], allowEditing=false){
            if (!allowed || attach.disabled || (editing && !allowEditing)) return [];
            const accepted = Array.from(files).slice(0,Math.max(0,maxUploads-uploads.children.length-queued.length));
            queued.push(...accepted);
            return accepted;
        },
        canAttach:()=>!attach.hidden,
        canDrop:()=>allowed && !attach.disabled,
        editing:()=>editing,
        targeted:()=>targeted,
        save(){
            if(!editing) return false;
            action("edit",editing.id,mentions.serialize());
            return true;
        }
    };
}
