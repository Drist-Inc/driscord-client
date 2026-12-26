import type { Client } from "./driscord_web.js";
import { appearanceCatalog, comboBox, colorControl, displayNameFonts, loadCatalog, paintOrnament, removeAfterExit, revealSetting, setServerIcon, settingsSearch, rankSettings,
    regionLabel, ChannelDraft, mediaPayload, voiceRegionReason, type ChannelMedia, type VoiceRegions,
    ChannelPermissions, targetKey, type OverwriteTarget, type OverrideMode } from "./settings.js";
import { face, svg } from "./conversation.js";
import { avatarControl } from "./account.js";
import { inviteURL, renderInviteMessage } from "./invite.js";

type Channel = {id:string; name:string; manage:boolean; connect?:boolean; voice:boolean; text:boolean; media?:ChannelMedia; region:string; accent?:string};
type Role = {id:string; name:string; color:string|null; edit:boolean; permissions:string[]; hoist:boolean; is_everyone:boolean;
    position:number; canDelete:boolean; canMoveUp:boolean; canMoveDown:boolean};
type Permission = {id:string; label:string; description:string; grantable:boolean; channel:boolean};
type Person = {id:string; name:string; username:string; avatar:string; roleColor?:string; owner:boolean; assigned:string[]; editable:string[]};
type InviteRecord = {code:string;creatorName:string;creatorUsername:string;createdAt:string;expiresAt:string;maxUses:string;usesCount:string;targetChannelId:string;status:string;usageCountSince:string;greeting:string;appearanceAccent:string;appearanceEffect:string;appearanceFrame:string;appearanceFont:string;coverUrl:string;canRevoke:boolean};
type InviteData = {allRecords:InviteRecord[];ownRecords:InviteRecord[];created:string;memberCount:number;ownServerTime:string;allServerTime:string;template:{greeting:string;appearanceAccent:string;appearanceEffect:string;appearanceFrame:string;appearanceFont:string;coverBytes?:Uint8Array<ArrayBuffer>;coverUrl?:string;hasCover:boolean};templateLoading:boolean;templateError:string;inviteError:string;busy:boolean};
type State = VoiceRegions & {server:string; edit:boolean; manageRoles:boolean; canEdit:boolean; canApply:boolean; template?:ChannelMedia;
    channelDeleting:boolean; channelDeleteError:string;
    version:string; rolesEnabled:boolean; rolePending:boolean; roleReordering:boolean; roleError:string; nameMaxLength:number; tagLimit:number;
    description:string; avatar:string; username:string; accent:string; system:string; afkTimeoutMinutes:number;
    tag?:{text:string; icon:string; color:string}; roles:Role[]; permissionOptions:Permission[]; people:Person[]; channels:Channel[]; memberCount?:number; canViewInvites?:boolean; canManageInvites?:boolean};
type AdminCombo = HTMLDivElement & {value:string;selectedIndex:number;setOptions:(options:string[][],value?:string)=>void};
export type SettingsContext = {
    notificationCard?:()=>HTMLElement;
    profile?:(person:Person,anchor:HTMLElement,parent:HTMLDialogElement)=>void;
    serverName?:string; channelName?:string; owner?:boolean; rolesEnabled?:boolean;
    canInvite?:boolean; canViewInvites?:boolean; canManageInvites?:boolean; canDeleteChannel?:boolean;
    action?:(name:string,id?:string,value?:string)=>void; channels?:Channel[];
};
export type InviteCreateChannel = {id:string;name:string};
export type InviteCreateDraft = {target:string;lifetime:string;limit:string};
export type InviteCreateCommand = {lifetime:string;max_uses:string|null;channel:string};
export type InviteCreateSnapshot = {channels:readonly InviteCreateChannel[];busy:boolean;error:string};
export type InviteCreateEditor = {update:(snapshot:InviteCreateSnapshot)=>void;dispose:()=>void};
export function mountInviteCreateEditor(
    host:HTMLElement,
    draft:InviteCreateDraft,
    snapshot:InviteCreateSnapshot,
    submit:(command:InviteCreateCommand)=>void
):InviteCreateEditor {
    host.classList.add("server-invite-form");
    host.replaceChildren();
    const lifetimeOptions:string[][] = [
        ["30m","30 минут"],["1h","1 час"],["6h","6 часов"],["12h","12 часов"],["1d","1 день"],
        ["7d","7 дней"],["14d","14 дней"],["30d","30 дней"],["never","Бессрочно"],
    ];
    const lifetime=choose(lifetimeOptions,draft.lifetime);
    const destinations = () => [["","На сервер"],...snapshot.channels.map(channel=>[channel.id,channel.name])];
    const target=choose(destinations(),draft.target,"Голосовой канал недоступен - выберите назначение");
    const uses=input("text",draft.limit);
    uses.inputMode="numeric";
    uses.placeholder="Без ограничений";
    const limitError=node("small","Введите целое число больше нуля");
    limitError.className="server-invite-error";
    const serviceError=node("p");
    serviceError.className="server-invite-error";
    const create=button("Создать приглашение",()=>{
        updateDraft();
        if (!validLimit(draft.limit)) { uses.focus(); return; }
        if (!create.disabled) submit({lifetime:draft.lifetime,max_uses:draft.limit.replace(/^0+/,"")||null,channel:draft.target});
    });
    create.className="primary";
    function validLimit(value:string) {
        return value==="" || /^[0-9]+$/.test(value) && /[1-9]/.test(value);
    }
    function updateDraft() {
        draft.lifetime=lifetime.value;
        draft.limit=uses.value;
        limitError.hidden=validLimit(draft.limit);
        create.disabled=snapshot.busy||!limitError.hidden||target.value!==draft.target;
    }
    target.addEventListener("change",()=>{draft.target=target.value;updateDraft();});
    lifetime.addEventListener("change",updateDraft);
    uses.addEventListener("input",updateDraft);
    line(host,"Назначение",target);
    line(host,"Срок действия",lifetime);
    line(host,"Лимит использований",uses);
    host.append(node("small","Оставьте поле пустым - число использований не ограничено"),limitError,serviceError,create);
    updateDraft();
    function update(next:InviteCreateSnapshot) {
        snapshot=next;
        target.setOptions(destinations(),draft.target);
        serviceError.textContent=tr(snapshot.error);
        serviceError.hidden=!snapshot.error;
        updateDraft();
    }
    update(snapshot);
    return {update,dispose:()=>host.replaceChildren()};
}
const permissionAliases:Record<string,string> = {
    view_channel:"Видеть канал",connect:"Подключаться",speak:"Говорить",video:"Включать камеру",stream:"Показывать экран",
    send_messages:"Писать сообщения",attach_files:"Прикреплять файлы",manage_messages:"Управлять сообщениями",
    edit_spaces:"Изменять пространство",manage_space_rooms:"Управлять комнатами",create_invite:"Создавать приглашения",
    manage_invites:"Управлять приглашениями",manage_channels:"Управлять каналами",manage_server:"Управлять сервером",
    manage_roles:"Управлять ролями",add_members:"Добавлять участников",kick_members:"Исключать участников",administrator:"Администратор"
};
const node=<K extends keyof HTMLElementTagNameMap>(tag:K,text="")=>{
    const item=document.createElement(tag);item.textContent=text;return item;
};
const tr=(value:string)=> (window as Window & {driscordText?:(value:string)=>string}).driscordText?.(value) ?? value;
function button(label:string,run:()=>void) {
    const b=node("button",label);b.type="button";b.onclick=run;return b;
}
function input(type="text",value=""){
    const e=node("input");e.type=type;e.value=value;return e;
}
function choose(options:string[][],initial?:string,placeholder?:string){
    let items=options.map(([id,name])=>({id,name}));
    let select!:AdminCombo;
    const picker=comboBox("",initial??items[0]?.id??"",items,()=>{
        select.dispatchEvent(new Event("change",{bubbles:true}));
    },placeholder);
    select=picker.element as AdminCombo;
    Object.defineProperties(select,{
        value:{get:()=>picker.value(),set:(value:string)=>picker.setOptions(items,value)},
        selectedIndex:{get:()=>items.findIndex(option=>option.id===picker.value())},
        setOptions:{value:(next:string[][],value=picker.value())=>{
            items=next.map(([id,name])=>({id,name}));
            picker.setOptions(items,value);
        }},
    });
    return select;
}
function line(parent:HTMLElement,label:string,control:HTMLElement){
    const row=node("label");row.className="preference-row";row.append(node("span",label),control);
    if(control.classList.contains("server-tag-entry-control"))row.classList.add("server-tag-entry");
    if(control.classList.contains("server-tag-color-control"))row.classList.add("server-tag-color-entry");
    control.querySelector<HTMLButtonElement>(".media-select-trigger")?.setAttribute("aria-label",label);
    control.querySelector<HTMLInputElement>(".server-color-input")?.setAttribute("aria-label",label);
    parent.append(row);
}
function discordSwitch(label:string, checked:boolean, changed:(value:boolean)=>void) {
    const control=node("button");
    control.type="button";
    control.className="discord-switch";
    control.setAttribute("role","switch");
    control.setAttribute("aria-label",label);
    control.setAttribute("aria-checked",String(checked));
    const thumb=node("span");
    thumb.className="discord-switch-thumb";
    control.append(thumb);
    control.onclick=()=>{
        checked=!checked;
        control.setAttribute("aria-checked",String(checked));
        changed(checked);
    };
    return control;
}
function switchRow(label:string, control:HTMLButtonElement, description="") {
    const row=node("div");
    row.className="role-switch-row";
    const text=node("div");
    text.className="role-switch-copy";
    text.append(node("span",label));
    if(description)text.append(node("small",description));
    row.append(text,control);
    return row;
}
let current:ReturnType<typeof openAdmin>|undefined;
let closeCurrent:(()=>void)|undefined;
let currentToken:object|undefined;
export function adminEvent(type:string,value:unknown){current?.receive(type,value);}
export function closeSettings(){closeCurrent?.();}
export function settings(client:Client,server:string,page="overview",code="",context:SettingsContext={}){
    closeCurrent?.();
    const token={};currentToken=token;
    current=openAdmin(client,server,page,code,context,token);
}
function openAdmin(client:Client,server:string,initial:string,code:string,context:SettingsContext,token:object) {
    const dialog=node("dialog");dialog.className="web-panel server-dialog";
    const header=node("header"),title=node("h2"),body=node("div"),tabs=node("nav");
    title.textContent=context.channelName?"Настройки канала":"Настройки сервера";
    header.append(title);
    const {panel:search,field:filter,back:searchBack}=settingsSearch();
    tabs.className="server-settings-tabs";tabs.setAttribute("role","tablist");
    const results=node("div");results.className="settings-results server-settings-results";results.hidden=true;
    searchBack.onclick=()=>{
        pendingRoleSearch=undefined;
        const cancelledPicker=!!pendingPermission;
        pendingPermission="";
        searchMode="results";
        updateSearchView();
        if (cancelledPicker && page==="channelPermissions") showAccess();
        filter.focus();
    };
    const footer=node("footer"),leading=node("div");
    const close=button("Закрыть",()=>dialog.close());
    footer.append(leading,close);
    const channelError=node("div");channelError.className="channel-error";channelError.setAttribute("role","alert");channelError.hidden=true;
    body.className="server-options";dialog.append(header,search,results,tabs,body,channelError,footer);document.body.append(dialog);
    dialog.classList.toggle("channel-dialog",!!context.channelName);
    dialog.onclose=()=>{
        if (currentToken===token) {
            current=undefined;
            closeCurrent=undefined;
            currentToken=undefined;
        }
        removeAfterExit(dialog);
    };
    closeCurrent=()=>{if(dialog.open)dialog.close();};
    dialog.showModal();
    // Keep focus on the dialog until the user enters search or selects a control.
    dialog.focus();
    let state:State,channelId=code,page=initial==="invite"?"invites":initial;
    const permissions=new ChannelPermissions();
    let accessRequested=false,accessLoading=false,accessPending=false,accessError="",pendingPermission="";
    let deletionRequested=false;
    let channelSettingsDraft:ChannelDraft|undefined;
    function draftForChannel(channel:Channel) {
        if (channelSettingsDraft?.id!==channel.id) channelSettingsDraft=new ChannelDraft(channel);
        return channelSettingsDraft;
    }
    function channelProblem() {
        const error=(deletionRequested && state.channelDeleteError) || state.roleError;
        channelError.hidden=!error;
        channelError.textContent=error ? tr(error) : "";
    }
    let activationVersion:string|undefined;
    const activationHint="Активация применит права @everyone, назначенных ролей и переопределения каналов. Владелец сохранит полный контроль. Проверьте изменения перед активацией.";
    let inviteData:InviteData|undefined,inviteView=initial==="invite"?(code?"details":"create"):"list",selectedInvite=initial==="invite"?code:"",showAllInvites=true,appearanceTab="basics";
    const inviteClocks = {own:{snapshot:"",offset:NaN}, all:{snapshot:"",offset:NaN}};
    let inviteStatusTimer: number | undefined;
    let appearanceDraftKey="",appearanceDraft:{greeting:string;accent:string;effect:string;frame:string;font:string}|undefined,awaitingInviteCreated=false,previousCreatedCode="",inviteCatalogRequested=false;
    let templateCover = "";
    dialog.addEventListener("close",()=>{ stopInviteStatusTimer(); if (templateCover) URL.revokeObjectURL(templateCover); },{once:true});
    let focusChannelName = initial==="channelGeneral";
    // ChannelSettingsDialog accepts one draft across General and Media.
    function channelChanges() {
        const channel=state.channels.find(c=>c.id===channelId);
        if (!channel?.manage || page==="channelPermissions" || state.channelDeleting) return;
        const draft=draftForChannel(channel);
        return draft.changes(channel,state,client.validName(draft.name));
    }
    function updateChannelSave() {
        if (channelSaveButton) channelSaveButton.disabled=!channelChanges();
    }
    function acceptChannel() {
        const changes=channelChanges();
        if (!changes || !dialog.open) return;
        const {rename,media,region}=changes;
        dialog.close();
        if (rename) action("renameChannel",channelId,rename);
        if (media || region!==undefined) send("media",media,{channel:channelId,region,apply:false});
    }
    let channelSaveButton: HTMLButtonElement|undefined;
    let regionRefresh: (()=>void)|undefined;
    let avatarCrop: ReturnType<typeof avatarControl> | undefined;
    dialog.addEventListener("close",()=>avatarCrop?.destroy(),{once:true});
    let createDraft={target:"",lifetime:"30d",limit:""};
    const send=(name:string,value:unknown=null,extra:Record<string,unknown>={})=>client.action("admin",name,JSON.stringify({server,role:"",user:"",channel:"",value,...extra}));
    const action=(name:string,id="",value="")=>context.action?context.action(name,id,value):client.action(name,id,value);
    const save=(label:string,run:()=>void)=>{
        const apply=button(label,run);apply.className="primary";body.append(apply);
    };
    function section(name:string){
        body.replaceChildren();body.scrollTop=0;
        if (!name) return;
        const heading=node("h3",name);heading.className="server-section-title";body.append(heading);
    }
    type SearchEntry={key:string;title:string;hint:string;path:string;aliases:readonly string[];page:string;targetRole?:boolean};
    let searchMode:"page"|"results"|"choosing"|"revealing"="page";
    let pendingRoleSearch:SearchEntry|undefined;
    let explicitRoleId:string|undefined;
    let selectedSearchKey="";
    const afkTimeoutTitle = "Таймаут АФК (минуты)";
    const afkTimeoutHint = "Отключать участников после 1–4320 минут молчания. Время с выключенным микрофоном тоже учитывается.";
    const usernameHint="С именем пользователя любой сможет найти этот сервер и присоединиться к нему. Удалите имя, чтобы сделать сервер закрытым. Существующие участники останутся. Используйте от 3 до 32 латинских букв, цифр или подчёркиваний.";
    function searchEntries():SearchEntry[]{
        const words={overview:"Обзор",
            server:"Сервер",
            avatar:"Аватар",
            name:"Название",
            system:"Системный канал",
            tag:"Тег",
            iconPack:"Пакет значков",
            icon:"Значок",
            colour:"Цвет",
            roles:"Роли",
            members:"Участники",
            invites:"Приглашения",
            notifications:"Уведомления",
            media:"Медиа",
            activation:"Активация"};
        const entries:SearchEntry[]=[];
        const add=(key:string,title:string,hint:string,path:string,page:string,aliases:readonly string[]=[],targetRole=false)=>entries.push({key,title:tr(title),hint:tr(hint),path:tr(path),page,aliases,targetRole});
        if(context.channelName){
            const channel=state.channels.find(c=>c.id===channelId);
            add("channel.general.name","Название канала","","Общие","channelGeneral",["канал", "переименовать", "channel name rename"]);
            if(channel?.voice&&channel.manage)add("channel.accent","Акцент оформления",words.colour,channel.name,"channelGeneral");
            if(state.manageRoles && channel?.manage && permissions.targets.length) {
                for (const option of state.permissionOptions.filter(item=>item.channel)) {
                    const aliases=[option.id,option.id.replaceAll("_"," "),permissionAliases[option.id]??"","права канала","permissions"];
                    if (option.id==="send_messages") aliases.push("отправлять сообщения");
                    add("channel.permissions/"+option.id,option.label,option.description,"Права","channelPermissions",aliases);
                }
            }
            if(channel?.voice&&channel.manage) {
                addMedia("channelMedia",words.media);
                add("channel.media.voice-region","Предпочтительный регион комнаты","",words.media,"channelMedia",["region","регион"]);
            }
            return entries;
        }
        const serverPath="Настройки сервера";
        if(state.edit){
            add("server.overview.accent","Акцент оформления","",words.overview,"overview");
            add("server.overview.avatar", "Изменить аватар", "JPEG, PNG, WebP или GIF", words.overview,"overview",[words.avatar,"изображение"]);
        }
        add("server.overview.name","Название сервера",serverPath,words.overview,"overview",[words.server,"server name"]);
        add("server.overview.username","Имя пользователя сервера",usernameHint,words.overview,"overview",["username","Имя сервера","приватный","публичный"]);
        add("server.overview.description","Описание сервера","",words.overview,"overview",["about"]);
        if(state.edit)add("server.overview.system-channel",words.system,"Канал для сообщений о вступлении, выходе или исключении участников.",words.overview,"overview",["приветствие","вступление","выход"]);
        add("server.overview.afk-timeout",afkTimeoutTitle,afkTimeoutHint,words.overview,"overview");
        if(state.edit){
            add("server.tag.text",words.tag,"Изменение текста тега сбросит выбор участников.",words.tag,"serverTag",["текст"]);
            add("server.tag.pack",words.iconPack,"",words.tag,"serverTag",["icons"]);
            add("server.tag.icon",words.icon,"",words.tag,"serverTag",["emoji"]);
            add("server.tag.colour",words.colour,"",words.tag,"serverTag",["color","hex"]);
        }
        if(state.manageRoles)add("server.members",words.members,"",words.members,"members",["участник","пользователи"]);
        if(state.roles.length){
            add("server.roles.name",words.name,"",words.roles,"roles",["role name"],true);
            add("server.roles.colour","Цвет имени: #RRGGBB или пустое поле","",words.roles,"roles",["name colour","name color","цвет имени"],true);
            add("server.roles.hoist","Показывать участников в сети отдельной группой","",words.roles,"roles",["hoist","отдельная группа"],true);
            for(const permission of state.permissionOptions)
                add("server.roles.permission/"+permission.id,tr(permission.label),tr(permission.description),words.roles,"roles",[permission.id],true);
        }
        if(context.notificationCard)add("server.notifications.mode","Уведомления о сообщениях","Выберите, для каких сообщений получать уведомления.",words.notifications,"notifications",["уведомления","сообщения"]);
        if(context.canViewInvites)add("server.invites",words.invites,"",words.invites,"invites",["invite","link"]);
        if(!state.rolesEnabled&&context.owner){
            if (activationVersion && activationVersion === state.version)
                for(const permission of state.permissionOptions)
                    add("server.activation.permissions/"+permission.id,tr(permission.label),tr(permission.description),words.activation,"activation",[permission.id]);
            add("server.activation.preview","Проверить права",activationHint,words.activation,"activation",["права","предпросмотр"]);
        }
        if(state.canEdit) addMedia("mediaTemplate",words.media);
        function addMedia(page:string,path:string) {
            const keyPrefix=page==="channelMedia"?"channel.media.":"server.media-template.";
            for(const [key,title,aliases] of [
                ["voice-bitrate","Битрейт голоса",["voice","audio","голос"]],
                ["stream-audio-bitrate","Битрейт звука трансляции экрана",["screen share","audio","звук"]],
                ["stream-max-bitrate","Максимальный битрейт трансляции",["stream","video","видео"]],
                ["stream-max-height","Максимальное разрешение трансляции",["resolution","height","разрешение"]],
                ["stream-max-fps","Максимальная частота кадров трансляции",["fps","frame rate","частота кадров"]],
            ] as const)add(keyPrefix+key,title,"",path,page,aliases);
        }
        return entries;
    }
    function renderSearchResults() {
        const query=filter.value.trim().toLocaleLowerCase();
        results.replaceChildren();
        results.scrollTop=0;
        if (!query || !state) return;
        const role=state.roles.find(role=>role.id===explicitRoleId);
        const matches=rankSettings(searchEntries(),query);
        if (!matches.some(entry=>entry.key===selectedSearchKey)) selectedSearchKey=matches[0]?.key??"";
        results.append(node("strong","Результатов: %1".replace("%1",String(matches.length))));
        if (!matches.length) results.append(node("p","Настройки не найдены. Попробуйте другое название или описание."));
        for (const entry of matches) {
            const item=button(entry.title,()=>{
                selectedSearchKey=entry.key;
                if (entry.targetRole && !role) {
                    pendingRoleSearch=entry;
                    searchMode="choosing";
                    showPage("roles");
                    body.querySelector<HTMLButtonElement>(".server-role")?.focus({preventScroll:true});
                } else openSearchEntry(entry,entry.targetRole?role?.id:undefined);
            });
            item.dataset.searchKey=entry.key;
            item.className="server-search-result";
            item.setAttribute("aria-selected",String(entry.key===selectedSearchKey));
            item.append(node("span",entry.path));
            if (entry.hint) item.append(node("small",entry.hint));
            if (context.channelName && entry.page!=="channelPermissions") {
                const channel=state.channels.find(c=>c.id===channelId);
                const reason=state.channelDeleting ? "Дождитесь завершения удаления канала." :
                    entry.key==="channel.media.voice-region" && channel ? voiceRegionReason(state,channel.region) : "";
                if (reason) item.append(node("small","Недоступно: %1".replace("%1",reason)));
            }
            if (entry.targetRole) {
                if (!role) item.append(node("small","Выберите роль"));
                else {
                    item.append(node("small",role.name));
                    const reason=roleReason(entry.key,role);
                    if (reason) item.append(node("small","Недоступно: %1".replace("%1",reason)));
                }
            }
            if (entry.page==="channelPermissions") {
                if (permissions.explicit && permissions.active) {
                    item.append(node("small",targetLabel(permissions.active)));
                    const option=state.permissionOptions.find(option=>entry.key==="channel.permissions/"+option.id);
                    const reason=option && accessReason(option);
                    if (reason) item.append(node("small","Недоступно: %1".replace("%1",reason)));
                } else item.append(node("small","Выберите роль или участника"));
            }
            item.onfocus=()=>{
                selectedSearchKey=entry.key;
                for (const row of results.querySelectorAll<HTMLButtonElement>("[data-search-key]"))
                    row.setAttribute("aria-selected",String(row===item));
            };
            results.append(item);
        }
    }
    function roleReason(key:string,role:Role) {
        if (role.is_everyone && (key==="server.roles.name" || key==="server.roles.hoist"))
            return "Имя роли @everyone и отдельную группу участников для неё нельзя изменить.";
        if (!state.manageRoles || !role.edit) return "Эта роль доступна только для просмотра из-за вашего положения в иерархии ролей.";
        if (state.rolePending && !state.roleReordering) return "Дождитесь завершения текущей операции с ролями.";
        const option=state.permissionOptions.find(option=>key==="server.roles.permission/"+option.id);
        return option && !option.grantable ? "Вы можете выдавать только те права, которые есть у вас." : "";
    }
    function openSearchEntry(entry:SearchEntry,roleId?:string) {
        pendingRoleSearch=undefined;
        searchMode="revealing";
        pendingPermission=entry.page==="channelPermissions"?entry.key:"";
        if (page===entry.page && roleId && refreshRoles) {
            updateSearchView();
            refreshRoles();
        } else showPage(entry.page);
        if (entry.page==="channelPermissions") return;
        requestAnimationFrame(()=>{
            if (!dialog.open || page!==entry.page || searchMode!=="revealing" || selectedSearchKey!==entry.key) return;
            if (roleId && (explicitRoleId!==roleId || !state.roles.some(r=>r.id===roleId))) return;
            const selectors:Record<string,string>={
                "channel.general.name":"[data-setting=\"channel.general.name\"]",
                "server.overview.avatar":".admin-avatar-row",
                "server.members":".admin-members",
                "server.invites":".server-invite-actions",
                "server.tag.text":".server-tag-entry",
                "server.tag.pack":".server-tag-packs",
                "server.tag.icon":".server-tag-icons",
                "server.tag.colour":".server-tag-colors",
                "server.notifications.mode":".notification-card",
                "server.activation.preview":".role-activation-preview-button",
            };
            const selector=selectors[entry.key] || `[data-setting="${CSS.escape(entry.key)}"]`;
            const target=body.querySelector<HTMLElement>(selector) ??
                [...body.querySelectorAll<HTMLElement>(".admin-field,.preference-row")].find(row=>
                    row.firstElementChild?.textContent?.trim()===entry.title);
            if (target) revealSetting(target);
        });
    }
    function updateSearchView() {
        const showing=searchMode==="results";
        body.querySelector(".role-layout")?.classList.toggle("choosing-role",searchMode==="choosing");
        results.hidden=!showing;
        tabs.hidden=body.hidden=showing;
        searchBack.hidden=searchMode==="page"||searchMode==="results";
        dialog.classList.toggle("searching",showing);
        if (showing) renderSearchResults();
        else results.replaceChildren();
    }
    function editSearch() {
        pendingRoleSearch=undefined;
        if (!filter.value.trim()) selectedSearchKey="";
        pendingPermission="";
        searchMode=filter.value.trim()?"results":"page";
        updateSearchView();
    }
    filter.oninput=editSearch;
    filter.onkeydown=e=>{
        if (e.key==="Enter" || e.key==="ArrowDown" || e.key==="ArrowUp") {
            e.preventDefault();
            const first=results.querySelector<HTMLButtonElement>("[aria-selected=true]") ??
                results.querySelector<HTMLButtonElement>(e.key==="ArrowUp"?"button:last-child":"button");
            if (e.key==="Enter") first?.click();
            else first?.focus();
        }
    };
    results.onkeydown=e=>{
        if (!(e.target instanceof HTMLButtonElement)) return;
        if (e.key==="ArrowDown" || e.key==="ArrowUp") {
            e.preventDefault();
            const sibling=e.key==="ArrowDown"?e.target.nextElementSibling:e.target.previousElementSibling;
            if (sibling instanceof HTMLButtonElement) sibling.focus();
            else if (e.key==="ArrowUp") filter.focus();
        }
    };
    dialog.addEventListener("keydown",event=>{
        if (!dialog.open || event.defaultPrevented || event.isComposing || event.repeat || event.altKey
            || !(event.ctrlKey || event.metaKey) || event.code!=="KeyF"
            || !(event.target instanceof Element) || event.target.closest("dialog")!==dialog)
            return;
        event.preventDefault();
        filter.focus();
    });
    if (!context.channelName) {
        dialog.addEventListener("click",event=>{
            if (!dialog.open || event.target!==dialog || event.detail===0 || filter.value.trim()) return;
            const bounds=dialog.getBoundingClientRect();
            if (event.clientX>=bounds.left && event.clientX<=bounds.right
                && event.clientY>=bounds.top && event.clientY<=bounds.bottom)
                return;
            dialog.close();
        });
    }
    dialog.addEventListener("cancel",event=>{
        if (!filter.value) return;
        event.preventDefault();
        if (searchMode==="results") { filter.value=""; editSearch(); filter.focus(); }
        else searchBack.click();
    });
    const channelScroll=new Map<string,number>();
    function showPage(next:string,id=channelId,extra:Partial<SettingsContext>={}){
        const previous=body.dataset.page;
        if (previous && !body.hidden) channelScroll.set(previous,body.scrollTop);
        const focused=previous===next && body.contains(document.activeElement) ? document.activeElement : null;
        const field=focused?.closest<HTMLElement>("[data-setting]");
        const controls="input,button,textarea";
        const index=field && focused ? Array.from(field.querySelectorAll(controls)).indexOf(focused) : -1;
        if(next!=="invites")stopInviteStatusTimer();
        if (pendingRoleSearch && next!=="roles") {
            pendingRoleSearch=undefined;
            searchMode="results";
        }
        page=next;channelId=id;Object.assign(context,extra);
        if (channelSettingsDraft && channelSettingsDraft.id!==channelId)
            channelSettingsDraft=undefined;
        refreshRoles = undefined;
        regionRefresh=undefined;
        if (context.channelName) {
            channelProblem();
            body.dataset.page=page;
        }
        title.textContent=context.channelName?"Настройки канала":"Настройки сервера";
        leading.replaceChildren();
        footer.replaceChildren(leading);
        close.textContent=context.channelName&&page!=="channelPermissions"?"Отмена":"Закрыть";
        channelSaveButton=undefined;
        if(context.channelName&&page!=="channelPermissions"){
            channelSaveButton=button("Сохранить",acceptChannel);
            channelSaveButton.className="primary";
            channelSaveButton.disabled=true;
            footer.append(close,channelSaveButton);
        }else footer.append(close);
        renderTabs();
        if(next==="overview"||next==="channelGeneral")overview();
        else if(next==="serverTag")appearance();
        else if(next==="roles")roles();
        else if(next==="members")assign();
        else if(next==="invites") {
            invitation();
            if (!inviteData) send("loadInvites");
        }
        else if(next==="notifications" && context.notificationCard) body.replaceChildren(context.notificationCard());
        else if(next==="mediaTemplate")media();
        else if(next==="channelMedia")media(state.channels.find(c=>c.id===channelId));
        else if(next==="channelPermissions"){
            showAccess();
        }else if(next==="activation")activation();
        if (context.channelName) {
            body.scrollTop=channelScroll.get(page) ?? 0;
            if (index>=0 && field?.dataset.setting) {
                const row=body.querySelector(`[data-setting="${CSS.escape(field.dataset.setting)}"]`);
                const control=row?.querySelectorAll<HTMLElement>(controls)[index];
                control?.focus({preventScroll:true});
                if (control instanceof HTMLInputElement && focused instanceof HTMLInputElement &&
                    focused.selectionStart!==null && control.value===focused.value)
                    control.setSelectionRange(focused.selectionStart,focused.selectionEnd);
            }
        }
    }
    function renderTabs(){
        const restoreFocus=tabs.contains(document.activeElement);
        tabs.replaceChildren();
        function tab(key:string,label:string,terms=""){
            const item=button(label,()=>showPage(key));
            item.className="server-settings-tab"+(page===key?" active":"");
            item.dataset.terms=terms;
            item.setAttribute("role","tab");item.setAttribute("aria-selected",String(page===key));tabs.append(item);
        }
        if(context.channelName){
            const channel=state.channels.find(c=>c.id===channelId);
            dialog.classList.toggle("has-overwrites",!!(state.manageRoles && channel?.manage));
            dialog.classList.toggle("has-voice",!!channel?.voice);
            tab("channelGeneral","Общие","название цвет удаление");
            if(state.manageRoles && channel?.manage)tab("channelPermissions","Права","доступ участники");
            if(channel?.voice && channel.manage)tab("channelMedia","Медиа","качество голос регион трансляции");
        }else{
            tab("overview","Обзор","аватар описание название имя акцент системный канал");
            if(state.edit)tab("serverTag","Тег сервера","значок цвет");
            if(state.manageRoles || state.roles.length)tab("roles","Роли","права");
            if(state.manageRoles)tab("members","Участники","роль");
            if(context.notificationCard)tab("notifications","Уведомления","сообщения звук упоминания");
            if(context.canViewInvites)tab("invites","Приглашения","ссылка код срок");
            if(!state.rolesEnabled&&context.owner)tab("activation","Активация");
            if(state.canEdit)tab("mediaTemplate","Медиа","качество голос шаблон трансляции");
        }
        updateSearchView();
        if (!tabs.hidden) {
            const active=tabs.querySelector<HTMLButtonElement>(".active");
            if (restoreFocus) active?.focus({preventScroll:true});
            if (context.channelName && active && tabs.scrollWidth>tabs.clientWidth)
                active.scrollIntoView({block:"nearest",inline:"nearest"});
        }
    }
    function fieldGroup(label:string,control:HTMLElement,apply?:()=>void,hint="",setting?:string){
        const group=node("div"),row=node("div");
        group.className="admin-field";row.className="admin-field-input";
        if(setting)group.dataset.setting=setting;
        group.append(node("strong",label));
        control.setAttribute("aria-label",label);
        control.querySelector<HTMLButtonElement>(".media-select-trigger")?.setAttribute("aria-label",label);
        control.querySelector<HTMLInputElement>(".server-color-input")?.setAttribute("aria-label",label);
        row.append(control);
        if(apply){
            const save=button("Сохранить",apply);
            row.append(save);
            const color=control.querySelector<HTMLInputElement>(".server-color-input");
            save.className="primary";
            const field = color ?? control;
            if (field instanceof HTMLInputElement || field instanceof HTMLTextAreaElement) {
                const initial=field.value.trim();
                const update=()=>{
                    const value=field.value.trim();
                    if (color) save.disabled=color.disabled || !color.validity.valid || value.toLowerCase()===initial.toLowerCase();
                    else if (field instanceof HTMLInputElement && field.pattern) {
                        const username=value.replace(/^@/,"").toLowerCase();
                        save.disabled=username===initial || !field.validity.valid;
                    } else save.disabled=value===initial || (field.required && !value);
                };
                field.addEventListener("input", update);
                if (field instanceof HTMLInputElement) field.addEventListener("keydown",event=>{
                    if(event.key==="Enter"&&!event.isComposing){event.preventDefault();save.click();}
                });
                update();
            }
        }
        group.append(row);if(hint)group.append(node("small",hint));body.append(group);
    }
    function removeServer(){
        const confirmBox=node("dialog");confirmBox.className="web-panel";
        const typed=input();
        const remove=button("Удалить сервер",()=>{
            if(typed.value!==context.serverName)return;
            send("deleteServer",typed.value);
            confirmBox.close();dialog.close();
        });
        remove.className="danger";remove.disabled=true;
        typed.oninput=()=>{remove.disabled=typed.value!==context.serverName;};
        const actions=node("footer");actions.append(button("Отмена",()=>confirmBox.close()),remove);
        confirmBox.append(node("h2","Удалить сервер"),node("p","Будут удалены все каналы, сообщения и участники. Это действие нельзя отменить."),
            node("p","Введите название сервера для подтверждения."),typed,actions);
        confirmBox.onclose=()=>removeAfterExit(confirmBox);dialog.append(confirmBox);confirmBox.showModal();
    }
    function confirmAction(title:string,message:string,acceptLabel:string,run:()=>void,kind?:"leave"|"channel"){
        const box=node("dialog");box.className="web-panel server-confirmation";
        const actions=node("footer");
        const cancel=button("Отмена",()=>box.close());
        const accept=button(acceptLabel,()=>{run();box.close();});accept.className="danger";
        const heading=node("h2",title);
        if (kind) {
            box.classList.add("directory-dialog",kind==="leave"?"leave-server-confirmation":"delete-channel-confirmation");
            const header=node("header");
            header.append(heading);
            box.append(header);
            actions.append(accept,cancel);
            cancel.autofocus=true;
        } else {
            box.append(heading);
            actions.append(cancel,accept);
        }
        box.append(node("p",message),actions);
        box.onclose=()=>removeAfterExit(box);dialog.append(box);box.showModal();
    }
    function overview(){
        section("");
        if(context.channelName){
            const channel=state.channels.find(c=>c.id===channelId);
            if (!channel) return;
            const draft=draftForChannel(channel);
            const name=input("text",draft.name);name.maxLength=state.nameMaxLength;
            name.disabled=!channel.manage || state.channelDeleting;
            const wait=state.channelDeleting ? "Дождитесь завершения удаления канала." : "";
            fieldGroup("Название канала",name,undefined,wait,"channel.general.name");
            name.oninput=()=>{draft.name=name.value;updateChannelSave();};
            name.onkeydown=event=>{
                if (event.key==="Enter" && !event.isComposing) {
                    event.preventDefault();
                    channelSaveButton?.click();
                }
            };
            updateChannelSave();
            if (focusChannelName) {
                focusChannelName=false;
                if (searchMode==="page" && !name.disabled && (document.activeElement===dialog || document.activeElement===filter)) {
                    name.focus({preventScroll:true});
                    name.select();
                }
            }
            if(channel.voice && channel.manage){
                const accent=colorControl(channel.accent || "","Акцент оформления");
                accent.input.placeholder="Как у сервера";
                accent.disabled=state.channelDeleting;
                fieldGroup("Акцент оформления",accent,()=>send("channelAccent",accent.value.trim().toUpperCase(),{channel:channelId}),"","channel.accent");
                accent.input.addEventListener("input",()=>{draft.accent=accent.value;});
                if (draft.accent!==accent.value) {
                    accent.value=draft.accent;
                    accent.input.dispatchEvent(new Event("input"));
                }
            }
            if(channel.manage){
                const warning=node("div");
                warning.className="channel-delete";
                const remove=button(state.channelDeleting?"Удаление…":"Удалить канал",()=>confirmAction(
                    "Удалить канал","Удалить «%1»? Это действие нельзя отменить.".replace("%1",()=>channel.name),
                    "Удалить",()=>{
                        if (state.channelDeleting || !state.channels.find(c=>c.id===channelId)?.manage) return;
                        deletionRequested=true;
                        action("deleteChannel",channelId);
                    },"channel"));
                remove.disabled=!context.canDeleteChannel || state.channelDeleting;
                remove.className="danger";
                warning.append(node("p","Удаление канала нельзя отменить. Его переопределения прав тоже будут удалены."),remove);
                body.append(warning);
            }
            return;
        }
        const leave=context.owner?button("Удалить сервер",removeServer):button("Покинуть сервер",()=>{
            const message=state.username!==""
                ? "Покинуть сервер «%1»? Пока он общедоступен, вы сможете снова найти его по имени пользователя."
                : "Покинуть сервер «%1»? Вернуться можно будет только по новому приглашению.";
            confirmAction("Покинуть сервер",message.replace("%1",()=>context.serverName||server),"Покинуть сервер",()=>{
                action("leaveServer");dialog.close();
            },"leave");
        });
        leave.className="danger";leading.append(leave);
        const icon=node("div");
        icon.className="admin-server-icon";
        setServerIcon(icon,context.serverName??"",state.avatar,80);
        const avatarRow=node("div");avatarRow.className="admin-avatar-row";avatarRow.append(icon);body.append(avatarRow);
        if(state.edit){
            const controls=node("div");
            controls.append(button("Изменить аватар",()=>{
                const crop=avatarCrop??=avatarControl(dialog,true);
                crop.upload.onclick=async()=>{
                    try {
                        crop.upload.disabled=true;
                        const bytes=atob(await crop.pngBase64());
                        if(!dialog.open)return;
                        send("avatar", Array.from(bytes,character=>character.charCodeAt(0)));
                        crop.saved();
                    } catch {
                        crop.actionStatus.textContent="Не удалось подготовить изображение.";
                        crop.actionStatus.hidden=false;
                        crop.upload.disabled=false;
                    }
                };
                crop.open(state.avatar);
            }),node("small","JPEG, PNG или WebP. Изображение будет обрезано до квадрата."));
            avatarRow.append(controls);
            const accent=colorControl(state.accent || "","Акцент оформления сервера");
            accent.input.placeholder="Акцент клиента";
            fieldGroup("Акцент оформления",accent,()=>send("accent",accent.value));
        }
        const name=input("text",context.serverName||server);name.maxLength=state.nameMaxLength;name.required=true;
        const address=input("text",state.username);address.placeholder="Закрытый - только по приглашению";
        address.maxLength=33;address.pattern="@?[a-zA-Z0-9_]{3,32}";
        const description=node("textarea");description.value=state.description;description.rows=3;
        for(const control of [name,address,description])control.disabled=!state.edit;
        fieldGroup("Название сервера",name,state.edit?()=>action("renameServer","",name.value.trim()):undefined);
        fieldGroup("Имя пользователя сервера",address,state.edit?()=>send("username",address.value.trim()):undefined,usernameHint);
        fieldGroup("Описание сервера",description,state.edit?()=>action("describeServer","",description.value.trim()):undefined);
        if(state.edit){
            const system=choose([["","Нет системных сообщений"],...state.channels.filter(c=>c.text).map(c=>[c.id,c.name])],state.system);
            fieldGroup("Системный канал",system);system.onchange=()=>send("system",null,{channel:system.value});
        }
        const timeout=input("text",String(state.afkTimeoutMinutes));
        timeout.inputMode="numeric";timeout.maxLength=2;timeout.pattern="[1-9]|[1-5][0-9]|60";timeout.required=true;timeout.disabled=!state.edit;
        fieldGroup(tr(afkTimeoutTitle),timeout,state.edit?()=>send("afkTimeoutMinutes",Number(timeout.value)):undefined,tr(afkTimeoutHint),"server.overview.afk-timeout");
    }
    function appearance(){
        section("");
        const packs=[
            {id:"basic",icons:["star","heart","bolt","shield","crown","gem"]},
            {id:"judaica",icons:["star-six","menorah","scroll","shofar","pomegranate","olive-branch"]},
            {id:"fantasy",icons:["sword","dragon","potion","staff","castle","rune"]},
            {id:"nature",icons:["leaf","tree","mountain","wave","snowflake","flame"]},
            {id:"space",icons:["planet","comet","rocket","satellite","moon","constellation"]},
            {id:"tech",icons:["chip","terminal","gear","robot","circuit","antenna"]},
            {id:"food",icons:["pizza","burger","sushi","donut","ice-cream","coffee"]},
        ];
        const labels:Record<string,string> = { basic:"Базовый",judaica:"Иудаика",fantasy:"Фэнтези",nature:"Природа",
            space:"Пространство",tech:"Технологии",food:"Еда" };
        const colors=["#5865f2","#3ba55c","#faa61a","#ed4245","#eb459e","#00a8fc","#9b59b6","#f0b232"];
        let currentIcon=state.tag?.icon??"shield",currentPack=packs.find(p=>p.icons.includes(currentIcon))?.id??"basic";
        const tag=input("text",state.tag?.text),color=colorControl(state.tag?.color||"#5865f2","Цвет тега","#5865f2");
        tag.disabled=!state.edit;
        color.disabled=!state.edit;
        color.classList.toggle("disabled",!state.edit);
        tag.maxLength=state.tagLimit;
        tag.placeholder="До %1 латинских букв или цифр".replace("%1",String(state.tagLimit));
        tag.pattern="[A-Za-z0-9]{1,"+state.tagLimit+"}";
        tag.classList.add("server-tag-entry-control");
        line(body,"Тег",tag);
        const packLabel=node("span",currentPack);
        line(body,"Набор значков",packLabel);
        packLabel.closest("label")?.classList.add("server-tag-current-pack");
        const packHeading=node("strong","\u041F\u0430\u043A\u0435\u0442 \u0437\u043D\u0430\u0447\u043A\u043E\u0432");packHeading.className="server-tag-heading";
        const packRow=node("div");packRow.className="server-tag-packs";
        packRow.setAttribute("role","group");packRow.setAttribute("aria-label",packHeading.textContent||"");
        const iconRow=node("div");iconRow.className="server-tag-icons";
        const iconHeading=node("strong","\u0417\u043D\u0430\u0447\u043E\u043A");iconHeading.className="server-tag-heading";
        iconRow.setAttribute("role","group");iconRow.setAttribute("aria-label",iconHeading.textContent||"");
        const preview=node("div");preview.className="server-tag-preview";
        const previewLabel=node("strong","\u041F\u0440\u0435\u0434\u043F\u0440\u043E\u0441\u043C\u043E\u0442\u0440");previewLabel.className="server-tag-preview-label";
        const previewFrame=node("div");previewFrame.className="server-tag-preview-frame";
        const tagHint=node("small","Изменение текста тега сбросит его выбор у участников. Они смогут выбрать его снова в настройках аккаунта. Изменение значка или цвета сохранит выбор.");tagHint.className="server-tag-hint";
        const previewIcon=node("span"),previewText=node("strong");
        preview.setAttribute("role","img");
        preview.setAttribute("aria-label",context.serverName||server);
        preview.title=context.serverName||server;
        preview.append(previewIcon,previewText);previewFrame.append(preview);body.append(previewLabel,previewFrame,tagHint);
        const update=()=>{
            previewIcon.replaceChildren(svg("server-tag-"+currentIcon));
            previewText.textContent=tag.value.trim();
            preview.hidden=tag.value.trim()==="";
            preview.setAttribute("aria-label",tag.value.trim()+", "+(context.serverName||server));
            preview.style.setProperty("--tag-color",color.value||"#5865f2");
            const dirty=tag.value!==baseline.text||currentIcon!==baseline.icon||color.value.toUpperCase()!==baseline.color.toUpperCase();
            saveTag.disabled=!state.edit||!dirty||!tag.value.trim()||!tag.value.trim().match(new RegExp("^[A-Za-z0-9]{1,"+state.tagLimit+"}$"))||!color.input.checkValidity();
            cancel.hidden=!state.edit||!dirty;
            clear.hidden=!state.edit||!state.tag||!cancel.hidden;
            packLabel.textContent=labels[currentPack];
            for(const choice of packRow.querySelectorAll<HTMLButtonElement>("button")){
                choice.classList.toggle("selected",choice.dataset.pack===currentPack);
                choice.setAttribute("aria-pressed",String(choice.dataset.pack===currentPack));
            }
            for(const swatch of colorRow.querySelectorAll<HTMLButtonElement>("button"))
                swatch.setAttribute("aria-pressed",String(swatch.style.getPropertyValue("--tag-color").toLowerCase()===color.value.toLowerCase()));
        };
        const baseline={text:tag.value,icon:currentIcon,color:color.value};
        for(const pack of packs){
            const choice=button(labels[pack.id],()=>{
                currentPack=pack.id;
                if(!pack.icons.includes(currentIcon))currentIcon=pack.icons[0];
                renderIcons();update();
            });
            choice.disabled=!state.edit;
            choice.dataset.pack=pack.id;packRow.append(choice);
        }
        body.append(packHeading,packRow);
        const renderIcons=()=>{
            iconRow.replaceChildren();
            for(const name of packs.find(p=>p.id===currentPack)!.icons){
                const choice=button(name,()=>{currentIcon=name;renderIcons();update();});
                choice.replaceChildren(svg("server-tag-"+name));
                choice.disabled=!state.edit;
                choice.ariaLabel=choice.title="Значок тега: %1".replace("%1",name);
                choice.classList.toggle("selected",name===currentIcon);
                choice.setAttribute("aria-pressed",String(name===currentIcon));
                iconRow.append(choice);
            }
        };
        renderIcons();body.append(iconHeading,iconRow);
        const colorRow=node("div");colorRow.className="server-tag-colors";
        color.classList.add("server-tag-color-control");
        const colorHeading=node("strong","\u0426\u0432\u0435\u0442");colorHeading.className="server-tag-heading";body.append(colorHeading);
        colorRow.setAttribute("role","group");colorRow.setAttribute("aria-label",colorHeading.textContent||"");
        for(const value of colors){
            const swatch=button("",()=>{color.value=value;update();});
            swatch.disabled=!state.edit;
            swatch.style.setProperty("--tag-color",value);swatch.title=swatch.ariaLabel=value;
            swatch.setAttribute("aria-pressed",String(color.value.toLowerCase()===value.toLowerCase()));
            colorRow.append(swatch);
        }
        line(body,"Цвет",color);body.append(colorRow);
        const saveTag=button("Сохранить тег",()=>send("tag",{text:tag.value.trim(),icon:currentIcon,color:color.value}));
        saveTag.className="primary";
        const cancel=button("Отмена",()=>showPage("serverTag"));cancel.className="neutral";
        const clear=button("Убрать тег",()=>send("clearTag"));clear.className="neutral";
        const actions=node("div");actions.className="admin-actions";actions.append(saveTag,cancel,clear);body.append(actions);
        tag.closest("label")?.append(actions);
        tag.oninput=color.input.oninput=update;update();
    }
    let refreshRoles: (() => void) | undefined;
    function roles() {
        section("");
        const layout = node("div"), column = node("div"), list = node("div"), editor = node("div");
        layout.className = "role-layout";
        layout.classList.toggle("choosing-role",!!pendingRoleSearch);
        column.className = "role-column";
        list.className = "role-list";
        editor.className = "role-editor";
        layout.append(column, editor);
        body.append(layout);
        const title = node("div", tr("Роли: сначала высшие"));
        title.className = "role-heading";
        const help = node("div");
        help.className = "role-help";
        help.popover = "auto";
        help.append(node("p", tr("Цвет имени участника задаёт его высшая роль с цветом. Вы можете управлять ролями ниже вашей высшей роли и назначать их. Владелец сервера может управлять всеми ролями.")),
            node("p", tr("Перетаскивайте маркеры, чтобы поменять порядок. @everyone всегда находится внизу.")));
        const hint = button("", () => {
            if (help.matches(":popover-open")) return help.hidePopover();
            const r = hint.getBoundingClientRect();
            const scale = r.width / hint.offsetWidth;
            help.showPopover();
            const bounds = help.getBoundingClientRect();
            help.style.left = Math.max(8, Math.min(r.left, innerWidth - bounds.width - 8)) / scale + "px";
            help.style.top = Math.max(8, Math.min(r.bottom + 4, innerHeight - bounds.height - 8)) / scale + "px";
        });
        hint.replaceChildren(node("span","?"));
        hint.ariaLabel = tr("Справка по иерархии ролей");
        title.append(hint, help);
        const create = button(tr("Создать роль"), () => {
            if (!state.manageRoles || pendingRoleSearch) return;
            explicitRoleId=undefined;
            select(undefined);
        });
        create.className = "primary";
        column.append(title, list, create);
        const problem = node("p");
        problem.className = "role-problem";
        column.append(problem);

        let selected = explicitRoleId;
        let loaded = "";
        let creating: Set<string> | undefined;
        let controls: () => void = () => {};
        let cancelDrag: (() => void) | undefined;
        const key = (r?: Role) => JSON.stringify([r?.id, r?.name, r?.color, r?.hoist, r?.permissions, r?.edit]);
        const currentRole = () => state.roles.find(r => r.id === selected);

        function choose(role:Role) {
            explicitRoleId=role.id;
            if (selected===role.id) {
                layout.classList.add("editor-open");
                controls();
            }
            else select(role);
            if (pendingRoleSearch) openSearchEntry(pendingRoleSearch,role.id);
        }

        function select(role?: Role, open = true) {
            selected = role?.id;
            loaded = key(role);
            if (open) layout.classList.add("editor-open");
            for (const row of list.querySelectorAll<HTMLButtonElement>(".server-role"))
                row.setAttribute("aria-current", String(row.dataset.role === selected));

            const back = button(tr("Назад к ролям"), () => layout.classList.remove("editor-open"));
            back.className = "role-back";
            editor.replaceChildren(back, node("strong", tr(role ? "Изменить роль" : "Новая роль")));
            editor.scrollTop = 0;
            const name = input("text", role?.name);
            name.maxLength=state.nameMaxLength;
            const color = colorControl(role?.color || "",tr("Цвет роли"),"","var(--normal)");
            const fields = node("div");
            fields.className = "role-color";
            fields.append(color);
            const nameLabel = node("label", tr("Название"));
            nameLabel.append(name);
            const colorLabel = node("label", tr("Цвет имени: #RRGGBB или пустое поле"));
            colorLabel.append(fields);
            editor.append(nameLabel, colorLabel);
            color.input.setAttribute("aria-label",tr("Цвет роли в шестнадцатеричном формате"));
            let hoistValue=!!role?.hoist;
            const hoistLabel=tr("Показывать участников в сети отдельной группой");
            const hoist=discordSwitch(hoistLabel,hoistValue,value=>hoistValue=value);
            const hoistRow=switchRow(hoistLabel,hoist);
            editor.append(hoistRow);
            const reasons=new Map<string,HTMLElement>();
            function explain(row:HTMLElement,key:string) {
                const reason=node("small");
                reason.className="role-search-reason";
                row.dataset.setting=key;
                reasons.set(key,reason);
                row.append(reason);
            }
            explain(nameLabel,"server.roles.name");
            explain(colorLabel,"server.roles.colour");
            explain(hoistRow,"server.roles.hoist");

            const up = button(tr("Переместить выше"), () => {if(!state.rolePending)send("moveRole", 1, {role: selected});});
            const down = button(tr("Переместить ниже"), () => {if(!state.rolePending)send("moveRole", -1, {role: selected});});
            if (role && !role.is_everyone) {
                const moves = node("div");
                moves.className = "role-moves";
                moves.append(up, down);
                editor.append(moves);
            }
            editor.append(node("strong", tr("Права")));
            const permissions = new Set(role?.permissions ?? []);
            const switches: {control:HTMLButtonElement;id:string}[] = [];
            for (const option of state.permissionOptions) {
                const label=tr(option.label),description=tr(option.description);
                const control=discordSwitch(label,permissions.has(option.id),checked=>{
                    if(checked)permissions.add(option.id);else permissions.delete(option.id);
                });
                switches.push({control,id:option.id});
                const row=switchRow(label,control,description);
                row.classList.add("role-permission-row");
                explain(row,"server.roles.permission/"+option.id);
                editor.append(row);
            }
            const remove = button(tr("Удалить роль"), () => {
                const current=currentRole();
                if(state.rolePending||!current?.canDelete)return;
                confirmAction(tr("Удалить роль"),tr("Удалить роль %1? Её назначения и переопределения прав каналов будут удалены.").replace("%1",role?.name ?? ""),tr("Удалить роль"),()=>{
                    const latest=currentRole();
                    if(!state.rolePending&&latest?.canDelete)send("deleteRole", null, {role: selected});
                });
            });
            remove.className = "danger";
            const apply = button(tr(role ? "Сохранить роль" : "Создать"), () => {
                if (!role) creating = new Set(state.roles.map(r => r.id));
                const values = {name: name.value.trim(), color: color.value.toUpperCase() || null, hoist: hoistValue};
                const patch = role?.is_everyone ? {color:values.color} : values;
                send(role ? "editRole" : "createRole", { ...patch, permissions: [...permissions] }, {role: selected ?? ""});
            });
            apply.className = "primary";
            const footer = node("div");
            footer.className = "role-actions";
            if (role && !role.is_everyone) footer.append(remove);
            footer.append(apply);
            editor.append(footer);

            controls = () => {
                const current = currentRole();
                const roleBusy=state.rolePending&&!state.roleReordering;
                const locked = roleBusy || !state.manageRoles || (!!role && !current?.edit);
                name.disabled = hoist.disabled = locked || !!role?.is_everyone;
                color.disabled = locked;
                up.disabled = locked || !current?.canMoveUp;
                down.disabled = locked || !current?.canMoveDown;
                for (const entry of switches)
                    entry.control.disabled = locked || !state.permissionOptions.find(option=>option.id===entry.id)?.grantable;
                for (const [key,label] of reasons) {
                    const reason=current && current.id===explicitRoleId ? roleReason(key,current) : "";
                    if (label.textContent!==reason) label.textContent=reason;
                    label.hidden=!reason;
                }
                remove.disabled = locked || !current?.canDelete;
                apply.disabled = locked || !name.value.trim() || name.value.trim().length > state.nameMaxLength || !color.input.validity.valid;
            };
            name.oninput = controls;
            color.input.oninput = controls;
            controls();
            if (!role) name.focus();
        }

        function dragRole(event: PointerEvent, role: Role, row: HTMLElement, grip: HTMLElement) {
            if (state.rolePending || event.button !== 0 || !event.isPrimary) return;
            const start = event.clientY;
            const rect = row.getBoundingClientRect();
            const scale = rect.height / row.offsetHeight;
            const ghost = node("div", role.name);
            ghost.className = "role-drag-preview";
            ghost.style.color = role.color || "";
            let timer: number | undefined, target: string | undefined, before = false;
            let x = event.clientX, y = event.clientY;
            grip.setPointerCapture(event.pointerId);
            function update() {
                const bounds = list.getBoundingClientRect();
                const offset = Math.max(0, Math.min(bounds.height - rect.height, y - bounds.top - (start - rect.top)));
                ghost.style.top = list.scrollTop + offset / scale + "px";
                target = undefined;
                if (x < bounds.left || x > bounds.right || y < bounds.top || y > bounds.bottom) return;
                const to = document.elementFromPoint(x, y)?.closest<HTMLElement>(".server-role");
                if (!to || !list.contains(to)) return;
                const r = to.getBoundingClientRect();
                before = y < r.top + r.height / 2;
                target = to.dataset.role;
            }
            grip.onpointermove = move => {
                if (move.pointerId !== event.pointerId) return;
                x = move.clientX;
                y = move.clientY;
                if (timer === undefined) {
                    if (Math.abs(y - start) < 5 * scale) return;
                    list.append(ghost);
                    row.classList.add("dragging");
                    timer = window.setInterval(() => {
                        const r = list.getBoundingClientRect();
                        const direction = y < r.top + 24 * scale ? -1 : y > r.bottom - 24 * scale ? 1 : 0;
                        if (!direction) return;
                        list.scrollTop += direction * 12;
                        update();
                    }, 60);
                }
                update();
            };
            cancelDrag = () => {
                clearInterval(timer);
                row.classList.remove("dragging");
                ghost.remove();
                grip.onpointerup = grip.onpointermove = grip.onlostpointercapture = null;
                if (grip.hasPointerCapture(event.pointerId)) grip.releasePointerCapture(event.pointerId);
                if (cancelDrag) dialog.removeEventListener("close", cancelDrag);
                cancelDrag = undefined;
            };
            grip.onlostpointercapture = cancelDrag;
            dialog.addEventListener("close", cancelDrag, { once: true });
            grip.onpointerup = end => {
                if (end.pointerId !== event.pointerId) return;
                if (timer !== undefined) { x = end.clientX; y = end.clientY; update(); }
                cancelDrag?.();
                if (timer === undefined) choose(role);
                else if (target && target !== role.id) send("moveRoleTo", {target, before}, {role:role.id});
            };
        }

        function refresh() {
            cancelDrag?.();
            const scroll = list.scrollTop;
            const ordered = [...state.roles].sort((a,b) => b.position - a.position);
            list.replaceChildren();
            problem.textContent=tr(state.roleError);
            problem.hidden=!state.roleError;
            create.hidden = !state.manageRoles;
            create.disabled = !state.manageRoles || (state.rolePending && !state.roleReordering) || ordered.length >= 65;
            for (const role of ordered) {
                const row = button("", () => choose(role));
                row.className = "server-role";
                row.dataset.role = role.id;
                row.setAttribute("aria-current", String(role.id === selected));
                const grip = node("span");
                grip.className = "role-grip";
                if (role.edit && !role.is_everyone && (role.canMoveUp || role.canMoveDown)) {
                    grip.textContent = "⋮⋮";
                    grip.onpointerdown = event => dragRole(event, role, row, grip);
                    grip.onclick = event => event.stopPropagation();
                } else {
                    grip.classList.add("locked");
                    grip.title = tr("Порядок ролей заблокирован");
                    grip.setAttribute("aria-label",grip.title);
                }
                const label = node("span", role.name);
                label.style.color = role.color || "";
                row.append(grip, label);
                list.append(row);
            }
            list.scrollTop = scroll;
            if (creating && !state.rolePending) {
                const added = ordered.find(r => !creating!.has(r.id));
                creating = undefined;
                if (added && !state.roleError) select(added);
            }
            const role = currentRole();
            if (!loaded || (selected && !role)) select(role ?? ordered[0], !!role && searchMode==="revealing");
            else if (role && key(role) !== loaded) select(role, false);
            else controls();
        }
        refreshRoles = refresh;
        refresh();
    }
    function activation(){
        section("");
        if (!context.owner || state.rolesEnabled) return;
        const pane=node("div");
        pane.className="role-activation";
        body.append(pane);
        pane.append(node("p","На этом сервере действуют устаревшие разрешения. Все участники сейчас могут управлять сервером."),node("p",activationHint));
        const preview=button("Проверить права",()=>{activationVersion=state.version;activation();});
        preview.className="role-activation-preview-button";
        preview.dataset.setting="server.activation.preview";
        preview.disabled=state.rolePending;
        pane.append(preview);
        if (state.roleError) pane.append(node("p",tr(state.roleError)));
        if (!activationVersion || activationVersion!==state.version) return;

        const everyone=state.roles.find(role=>role.is_everyone);
        const selected=new Set(everyone?.permissions??[]);
        const affected=Math.max(0,(state.memberCount??state.people.length)-1);
        pane.append(node("p","Права роли и переопределения канала будут применены к участникам: %1. Владелец сохранит полный контроль.".replace("%1",String(affected))));
        const list=node("div");
        list.className="role-activation-permissions role-editor";
        for(const option of state.permissionOptions){
            const label=tr(option.label);
            const control=discordSwitch(label,selected.has(option.id),()=>{});
            control.disabled=true;
            const row=switchRow(label,control,tr(option.description));
            row.classList.add("role-permission-row");
            row.dataset.setting="server.activation.permissions/"+option.id;
            list.append(row);
        }
        const activate=button("Активировать разрешения ролей",()=>{
            const version=activationVersion;
            if (!version || version!==state.version || state.rolePending) return;
            const confirmation=node("dialog");
            confirmation.className="web-panel server-confirmation role-activation-confirmation";
            const actions=node("footer");
            const cancel=button("Отмена",()=>confirmation.close());
            const accept=button("Активировать",()=>{
                if (version===state.version && !state.rolePending && !state.rolesEnabled) send("activateRoles",version);
                confirmation.close();
            });
            accept.className="primary";
            actions.append(cancel,accept);
            confirmation.append(node("h2","Активировать разрешения ролей"),node("p","Участники потеряют прежний доступ к управлению сервером. Подготовленные роли и переопределения каналов вступят в силу. Активировать роли для этого сервера?"),actions);
            confirmation.onclose=()=>removeAfterExit(confirmation);
            dialog.append(confirmation);
            confirmation.showModal();
        });
        activate.className="primary role-activation-confirm";
        activate.disabled=state.rolePending;
        pane.append(list,activate);
    }
    function assign(){
        section("");
        const list=node("div");list.className="admin-members";
        const people=[...state.people].sort((a,b)=>a.name.localeCompare(b.name,undefined,{sensitivity:"base"})||
            (BigInt(a.id)<BigInt(b.id)?-1:BigInt(a.id)>BigInt(b.id)?1:0));
        for(const person of people){
            const row=button(person.name,()=>context.profile?.(person,name,dialog));
            row.className="admin-member-row";
            const avatar=face(person.name,person.avatar);
            avatar.classList.add("admin-member-avatar");
            const name=node("span",person.name);name.className="admin-member-name";name.style.color=person.roleColor||"";
            row.replaceChildren(avatar,name);
            if(person.owner)row.append(node("small",tr("Владелец сервера")));
            list.append(row);
        }
        if(!state.people.length)list.append(node("p",tr("Участников нет.")));
        body.append(list);
    }
    function accessReason(option:Permission) {
        if (!permissions.active?.canEdit) return "Ваша позиция в иерархии ролей позволяет только просматривать эту цель.";
        if (accessPending || accessLoading) return "Дождитесь завершения текущего действия с ролями.";
        return option.grantable ? "" : "Можно выдавать только те права, которые есть у вас.";
    }
    // ChannelPermissionEditor.qml only reveals a searched permission after an explicit target choice.
    function showAccess() {
        const panel=node("div");
        panel.className="channel-permissions";
        const heading=node("strong","Права канала");
        panel.inert=state.channelDeleting;
        const hint=node("small","Переопределения применяются к роли или участнику. «По умолчанию» сохраняет права сервера.");
        panel.append(heading,hint);
        body.replaceChildren(panel);
        if (accessError) panel.append(node("small",accessError));
        const active=permissions.active;
        if(!active) {
            if (!accessLoading && !accessError) panel.append(node("small","Нет доступных переопределений прав."));
            return;
        }

        const choosing=!!pendingPermission && !permissions.explicit;
        const picker=comboBox("Настроить доступ",targetKey(active),permissions.targets.map(target=>({
            id:targetKey(target),name:targetLabel(target),
        })),id=>{
            if (!permissions.choose(id)) return;
            showAccess();
            if (!choosing) body.querySelector<HTMLButtonElement>("[data-target-picker] .media-select-trigger")?.focus({preventScroll:true});
        });
        picker.element.dataset.targetPicker="";
        panel.append(picker.element);
        if (choosing) {
            const trigger=picker.element.querySelector<HTMLButtonElement>(".media-select-trigger")!;
            const menu=picker.element.querySelector<HTMLElement>(".media-select-menu")!;
            menu.addEventListener("toggle",()=>{
                if (menu.hidden && panel.isConnected && pendingPermission && searchMode==="revealing") searchBack.click();
            });
            requestAnimationFrame(()=>{
                if(!panel.isConnected || body.hidden || !pendingPermission) return;
                trigger.focus();
                trigger.click();
            });
            return;
        }
        const editable=active.canEdit && !state.channelDeleting && !accessPending && !accessLoading;
        for (const option of state.permissionOptions.filter(item=>item.channel)) {
            const key="channel.permissions/"+option.id;
            const label=tr(option.label);
            const row=node("div");
            row.className="channel-permission";
            row.dataset.setting=key;
            const field=comboBox(label,permissions.value(option.id),[
                {id:"",name:document.documentElement.lang==="en"?"Inherit":"По умолчанию"},
                {id:"allow",name:"Разрешить"}, {id:"deny",name:"Запретить"},
            ],value=>permissions.set(option.id,value as OverrideMode));
            const input=field.element.querySelector<HTMLButtonElement>(".media-select-trigger")!;
            const reason=accessReason(option);
            input.disabled=!!reason;
            row.append(node("span",label),field.element);
            if (reason && permissions.explicit) row.append(node("small",reason));
            panel.append(row);
            if (pendingPermission===key && !accessLoading) {
                pendingPermission="";
                requestAnimationFrame(()=>{
                    if (row.isConnected && !body.hidden && searchMode==="revealing" && selectedSearchKey===key)
                        revealSetting(row);
                });
            }
        }
        function write(reset:boolean) {
            if (!editable || permissions.active!==active || !active || accessPending || accessLoading) return;
            const value=permissions.submit(reset);
            if (value) send("overwrite",value,{channel:channelId,[active.kind]:active.id});
        }
        const actions=node("div");
        actions.className="admin-actions";
        const reset=button("Сбросить до значения по умолчанию",()=>write(true));
        reset.className="neutral";
        const apply=button("Сохранить права",()=>write(false));
        apply.className="primary";
        reset.disabled=apply.disabled=!editable;
        actions.append(reset,apply);
        panel.append(actions);
    }
    function targetLabel(target:OverwriteTarget) {
        return (target.kind==="role"?"Роль: %1":"Участник: %1").replace("%1",()=>target.name);
    }
    function receiveAccess(data:{channel:string;targets?:OverwriteTarget[];pending:boolean;failed:boolean}) {
        if (!accessRequested || data.channel!==channelId) return;
        accessPending=data.pending;
        accessLoading=!data.targets && !data.failed;
        accessError=data.failed ? (data.targets ? "Не удалось изменить роли сервера." : "Не удалось загрузить права канала.") : "";
        if (data.targets || data.failed) {
            const positions=new Map(state.roles.map(role=>[role.id,role.position]));
            const position=(item:OverwriteTarget)=>item.kind==="role" ? positions.get(item.id) ?? 0 : -1;
            const wasExplicit=permissions.explicit;
            permissions.update((data.targets??[]).sort((a,b)=>position(b)-position(a)),data.pending,data.failed);
            if (wasExplicit && !permissions.explicit && searchMode==="revealing" && page==="channelPermissions")
                searchBack.click();
        }
        if (page==="channelPermissions") showAccess();
        if (searchMode==="results") renderSearchResults();
    }
    function media(channel?:Channel){
        section(channel?"":"Шаблон качества");
        const draft=channel ? draftForChannel(channel) : undefined;
        const value=channel?.media??state.template??{voice_bitrate:64,stream_audio_bitrate:128};
        const bitrateOptions=[32,64,96,128,160,192,224,256,288,320,352,384];
        const fields=[
            ["voice_bitrate","Битрейт голоса",bitrateOptions,(n:number)=>"%1 кбит/с".replace("%1",String(n)),64],
            ["stream_audio_bitrate","Битрейт звука трансляции экрана",bitrateOptions,(n:number)=>"%1 кбит/с".replace("%1",String(n)),128],
            ["stream_max_bitrate","Максимальный битрейт трансляции",[0,2000,4000,6000,8000,12000,16000,24000,30000],(n:number)=>n===0?"Авто":"%1 Мбит/с".replace("%1",String(n/1000)),0],
            ["stream_max_height","Максимальное разрешение трансляции",[0,2160,1440,1080,720,480,360],(n:number)=>n===0?"Любое":`${n}p`,0],
            ["stream_max_fps","Максимальная частота кадров трансляции",[0,240,160,144,120,60,30,15],(n:number)=>n===0?"Любое":"%1 кадр/с".replace("%1",String(n)),0],
        ] as const;
        const values=fields.map(([id,label,allowed,labelOf,fallback])=>{
            const current=Number(draft?.media[id]??value[id]??fallback);
            const options=[...allowed];
            const saved=Number(value[id]??fallback);
            if(!options.includes(saved))options.push(saved);
            if(!options.includes(current))options.push(current);
            options.sort((a,b)=>a===0?-1:b===0?1:id==="stream_max_height"||id==="stream_max_fps"?b-a:a-b);
            const picker=choose(options.map(n=>[String(n),labelOf(n)]),String(current));
            const key=(channel?"channel.media.":"server.media-template.")+id.replaceAll("_","-");
            const waiting=!!channel && state.channelDeleting;
            fieldGroup(label,picker,undefined,waiting?"Дождитесь завершения удаления канала.":"",key);
            picker.querySelector<HTMLButtonElement>(".media-select-trigger")!.disabled=waiting;
            if (draft) picker.addEventListener("change",()=>{
                draft.media[id]=picker.value;
                updateChannelSave();
            });
            return [id,picker] as const;
        });
        if(channel && draft){
            const region=choose([],draft.region);
            fieldGroup("Предпочтительный регион комнаты",region,undefined,"","channel.media.voice-region");
            const status=node("small");
            region.closest(".admin-field")!.append(status);
            const trigger=region.querySelector<HTMLButtonElement>(".media-select-trigger")!;
            regionRefresh=()=>{
                const options=[["","Авто"],...state.regions.map(r=>[r,regionLabel(r)])];
                if (channel.region && !state.regions.includes(channel.region)) {
                    const label=regionLabel(channel.region);
                    options.push([channel.region,state.regionsAvailable?"%1 (недоступен)".replace("%1",()=>label):label]);
                }
                if (!options.some(([code])=>code===draft.region)) draft.region=channel.region || "";
                region.setOptions(options,draft.region);
                const reason=state.channelDeleting ? "Дождитесь завершения удаления канала." : voiceRegionReason(state,channel.region);
                trigger.disabled=!!reason;
                status.textContent=reason || "При смене региона все участники комнаты переподключатся.";
                updateChannelSave();
            };
            region.addEventListener("change",()=>{
                draft.region=region.value;
                updateChannelSave();
            });
            regionRefresh();
        }else{
            body.append(node("p","Эти значения будут использоваться для новых голосовых каналов."));
            if(state.canApply)body.append(node("p","Применение заменит настройки медиа на существующих голосовых каналах."));
            const template=()=>mediaPayload(Object.fromEntries(values.map(([id,picker])=>[id,picker.value])));
            const dirty=()=>values.some(([id,picker])=>Number(picker.value)!==Number(value[id]??0));
            const saveTemplate=button("Сохранить для новых каналов",()=>send("media",template(),{channel:"",region:"",apply:false}));
            saveTemplate.className="secondary";saveTemplate.disabled=!state.canEdit||!dirty();
            for(const [,picker] of values)picker.addEventListener("change",()=>{saveTemplate.disabled=!state.canEdit||!dirty();});
            body.append(saveTemplate);
            if(state.canApply)body.append(button("Сохранить и применить",()=>confirmAction(
                "Применить настройки медиа",
                "Заменить настройки медиа на существующих голосовых каналах?",
                "Применить",
                ()=>send("media",template(),{channel:"",region:"",apply:true})
            )));
        }
    }
    function invitationRecords() {
        return showAllInvites && context.canManageInvites ? inviteData?.allRecords : inviteData?.ownRecords;
    }

    // Directory::showInvites anchors each snapshot once. Re-emitting it during a
    // template edit must not reset its age or use the device's wall clock.
    function updateInviteClock(scope:"own"|"all", snapshot:string) {
        const clock = inviteClocks[scope];
        if (snapshot === clock.snapshot) return;
        clock.snapshot = snapshot;
        clock.offset = Date.parse(snapshot) - performance.now();
    }
    function stopInviteStatusTimer() {
        window.clearInterval(inviteStatusTimer);
        inviteStatusTimer = undefined;
    }

    // ServerInvitesPanel.qml keeps history, creation, details and appearance mutually exclusive.
    function invitation() {
        stopInviteStatusTimer();
        const records = invitationRecords();
        const selected = records?.find(item => item.code === selectedInvite);
        const busy = !inviteData || inviteData.busy;
        const container = node("div");
        container.className = "server-invites";
        body.replaceChildren(container);
        body.scrollTop = 0;
        const row = (className = "server-invite-actions") => {
            const item = node("div");
            item.className = className;
            container.append(item);
            return item;
        };
        function heading(text:string) {
            const title = node("h3", text);
            title.className = "server-section-title";
            return title;
        }
        function control(label:string, run:()=>void, style="neutral") {
            const item = button(label,run);
            item.className = style;
            item.disabled = busy;
            return item;
        }
        function target(item:InviteRecord) {
            if (!item.targetChannelId) return "На сервере";
            return state.channels.find(channel=>channel.id===item.targetChannelId)?.name || "Недоступный голосовой канал";
        }
        const dateFormat = new Intl.DateTimeFormat(document.documentElement.lang || undefined,
            { dateStyle:"medium", timeStyle:"short" });
        function date(value:string) {
            const time = Date.parse(value);
            return Number.isNaN(time) ? value : dateFormat.format(time);
        }
        function back() {
            if (inviteView==="appearance") inviteView="details";
            else {
                inviteView="list";
                selectedInvite="";
            }
            awaitingInviteCreated=false;
            invitation();
        }
        function editAppearance(template:boolean) {
            inviteView=template ? "template" : "appearance";
            appearanceDraftKey="";
            appearanceTab="basics";
            send("loadInviteTemplate");
            invitation();
        }
        if (inviteView==="list") {
            const actions = row();
            if (context.canInvite) actions.append(control("Создать приглашение",()=>{
                inviteView="create";
                createDraft={target:"",lifetime:"30d",limit:""};
                invitation();
            },"primary"));
            if (context.canManageInvites) actions.append(control("Шаблон приглашений",()=>editAppearance(true)));
            actions.append(control("Обновить",()=>send("loadInvites")));
            const history = row();
            history.append(heading("История приглашений"));
            if (context.canManageInvites) {
                const scope = choose([["all","Все приглашения"],["mine","Мои приглашения"]],showAllInvites?"all":"mine");
                scope.classList.add("server-invite-scope");
                scope.setAttribute("aria-label","Область истории приглашений");
                scope.addEventListener("change",()=>{showAllInvites=scope.value==="all";invitation();});
                history.append(scope);
            }
        } else {
            const title = inviteView==="create" ? "Создать приглашение" : inviteView==="template" ? "Шаблон приглашений"
                : inviteView==="appearance" ? "Изменить оформление приглашения" : "Детали приглашения";
            row().append(button("Назад",back),heading(title));
        }
        const problem = inviteView==="template" ? inviteData?.templateError : inviteData?.inviteError;
        if (problem && inviteView!=="create") {
            const error=node("p",tr(problem));
            error.className="server-invite-error";
            container.append(error);
        }
        if (inviteView==="list") {
            if (!records?.length && !problem) {
                const empty = row("server-invite-empty");
                empty.textContent = busy ? "Загрузка приглашений…" : "Приглашений пока нет";
                return;
            }
            const list = row("server-invite-history");
            const clock = showAllInvites && context.canManageInvites ? inviteClocks.all : inviteClocks.own;
            const expiring = new Map<HTMLElement, number>();
            const now = performance.now() + clock.offset;
            for (const item of records ?? []) {
                const card = node("div");
                card.className="server-invite-row";
                const info = node("div");
                info.className="server-invite-summary";
                const title = node("div");
                const expiry = Date.parse(item.expiresAt);
                const expired = item.status==="expired" || expiry <= now;
                const status = node("small", expired ? "Срок истёк" : item.status==="exhausted" ? "Лимит исчерпан" : "Действует");
                if (expired || item.status==="exhausted") status.className="server-invite-error";
                if (!expired && expiry > now) expiring.set(status, expiry);
                title.append(node("strong",item.code),status);
                const creator = node("small","Автор: %1".replace("%1",item.creatorName) +
                    (item.creatorUsername ? " (@"+item.creatorUsername+")" : ""));
                const place = node("small",target(item));
                creator.title=creator.textContent!;
                place.title=place.textContent!;
                info.append(title,creator,place);
                card.onclick=()=>{selectedInvite=item.code;inviteView="details";invitation();};
                const open = node("button","Детали");
                open.type="button";
                card.append(info,open);
                list.append(card);
            }
            // Update labels in place so the list keeps its scroll position and keyboard focus.
            if (expiring.size) inviteStatusTimer = window.setInterval(() => {
                const time = performance.now() + clock.offset;
                for (const [status, expiry] of expiring) {
                    if (time < expiry) continue;
                    status.textContent = tr("Срок истёк");
                    status.className = "server-invite-error";
                    expiring.delete(status);
                }
                if (!expiring.size) stopInviteStatusTimer();
            }, 1000);
            return;
        }
        if (inviteView==="create") {
            if (!context.canInvite) return;
            const form=row("server-invite-form");
            mountInviteCreateEditor(form,createDraft,{
                channels:state.channels.filter(channel=>channel.voice&&channel.connect),
                busy,
                error:inviteData?.inviteError??"",
            },command=>{
                previousCreatedCode=inviteData?.created||"";
                awaitingInviteCreated=true;
                send("invite",{lifetime:command.lifetime,max_uses:command.max_uses},{channel:command.channel});
            });
            return;
        }
        if (inviteView==="details") {
            if (!selected) return;
            function copyField(label:string, value:string, copy:string, style:string) {
                const field=input("text",value);
                field.readOnly=true;
                field.ariaLabel=label;
                const copyButton=button(copy,()=>{
                    void navigator.clipboard.writeText(value).catch(()=>{field.focus();field.select();});
                });
                copyButton.className=style;
                row("server-invite-copy").append(field,copyButton);
            }
            copyField("Ссылка-приглашение",inviteURL(selected.code).href,"Скопировать ссылку","primary");
            copyField("Код приглашения",selected.code,"Скопировать код","neutral");
            const actions=row();
            if (context.canManageInvites) actions.append(control("Изменить оформление приглашения",()=>editAppearance(false)));
            if (selected.canRevoke) actions.append(control("Отозвать",()=>action("revokeInvite",selected.code),"danger"));
            const details=row("server-invite-info");
            const uses=selected.maxUses ? "Использований: %1 / %2".replace("%2",selected.maxUses) : "Использований: %1 - Без ограничений";
            details.append(node("p",target(selected)),node("small",uses.replace("%1",selected.usesCount || "0")),
                node("small",selected.expiresAt ? "Истекает %1".replace("%1",date(selected.expiresAt)) : "Бессрочно"));
            if (selected.createdAt) details.append(node("small","Создано %1".replace("%1",date(selected.createdAt))));
            if (selected.usageCountSince) details.append(node("small","Использования считаются с %1, более ранние подключения не учитываются."
                .replace("%1",date(selected.usageCountSince))));
            return;
        }
        const editingTemplate=inviteView==="template";
        const record=editingTemplate ? inviteData?.template : selected;
        if (!context.canManageInvites || !record) return;
        if (editingTemplate && inviteData?.templateLoading) {
            container.append(node("small","Загрузка шаблона приглашения…"));
            return;
        }
        if (editingTemplate && problem) {
            row().append(button("Повторить",()=>send("loadInviteTemplate")));
            return;
        }
        renderInviteAppearance(container,record,editingTemplate);
    }
    function renderInviteAppearance(container:HTMLElement, record:InviteRecord|InviteData["template"], editingTemplate:boolean) {
        const catalog=appearanceCatalog();
        if (!catalog && !inviteCatalogRequested) {
            inviteCatalogRequested=true;
            void loadCatalog().then(()=>{
                if (dialog.open && page==="invites" && (inviteView==="template" || inviteView==="appearance")) invitation();
            });
        }
        const key=editingTemplate?"template":selectedInvite;
        if (!appearanceDraft || appearanceDraftKey!==key) {
            appearanceDraftKey=key;
            appearanceDraft={greeting:record.greeting,accent:record.appearanceAccent,effect:record.appearanceEffect,
                frame:record.appearanceFrame,font:record.appearanceFont};
        }
        const draft=appearanceDraft;
        const busy=!!inviteData?.busy;
        const template=editingTemplate?undefined:inviteData?.template;
        const layout=node("div"), editor=node("div"), preview=node("div"), tabs=node("div");
        layout.className="server-invite-appearance";
        editor.className="server-invite-editor";
        preview.className="server-invite-preview";
        tabs.className="server-invite-appearance-tabs";
        container.append(node("small",editingTemplate?"Приглашения наследуют из шаблона все поля, оставленные пустыми.":
            "Пустые поля берутся из шаблона сервера."),layout);
        layout.append(editor,preview);
        editor.append(tabs);
        const accent=colorControl(draft.accent,"Цвет оформления");
        const save=button("Сохранить оформление",()=>{
            const value={greeting:draft.greeting.trim(),appearance_accent:draft.accent.toUpperCase(),
                decorations:{appearance_effect:draft.effect||null,appearance_frame:draft.frame||null,appearance_font:draft.font||null}};
            send(editingTemplate?"inviteTemplate":"inviteEdit",value,{code:selectedInvite});
        });
        save.className="primary";
        function updatePreview() {
            const changed=draft.greeting!==record.greeting || draft.accent!==record.appearanceAccent ||
                draft.effect!==record.appearanceEffect || draft.frame!==record.appearanceFrame || draft.font!==record.appearanceFont;
            save.disabled=busy || !changed || !accent.input.validity.valid;
            const card = node("section");
            renderInviteMessage(card, {
                state:"ready",code:"",name:context.serverName||state.username,description:state.description,avatar:state.avatar,
                members:inviteData?.memberCount||state.memberCount,greeting:draft.greeting.trim()||template?.greeting,
                accent:(accent.input.validity.valid && draft.accent.trim())||template?.appearanceAccent||state.accent,
                profileEffect:draft.effect||template?.appearanceEffect,profileFrame:draft.frame||template?.appearanceFrame,
                displayNameFont:draft.font||template?.appearanceFont,cover:record.coverUrl||template?.coverUrl
            });
            preview.replaceChildren(node("span","Предпросмотр приглашения"),card);
        }
        for (const [section,label] of [["basics","Основное"],["effect","Эффект"],["frame","Рамка"]]) {
            const tab=button(label,()=>{appearanceTab=section;invitation();});
            tab.ariaPressed=String(appearanceTab===section);
            tabs.append(tab);
        }
        if (appearanceTab==="basics") {
            const greeting=input("text",draft.greeting);
            greeting.maxLength=280;
            greeting.ariaLabel="Приветствие";
            greeting.placeholder="Необязательное приветствие для гостей";
            greeting.oninput=()=>{draft.greeting=greeting.value;updatePreview();};
            const fonts=displayNameFonts(editingTemplate?"Шрифт по умолчанию":"Шрифт из шаблона");
            const font=comboBox("Шрифт",draft.font,fonts,value=>{draft.font=value;updatePreview();});
            font.trigger.disabled=busy||fonts.length<2;
            accent.input.placeholder=editingTemplate?"Использовать цвет сервера":"Акцент из шаблона";
            accent.input.addEventListener("input",()=>{draft.accent=accent.value;updatePreview();});
            editor.append(node("span","Приветствие"),greeting,node("span","Шрифт"),font.element,accent,node("span","Обложка приглашения"));
            const hasCover="hasCover" in record?record.hasCover:!!record.coverUrl;
            const cover=node("div"), file=input("file");
            cover.className="server-invite-cover-actions";
            file.accept="image/png,image/jpeg,image/gif,image/webp";
            file.hidden=true;
            const chooseImage=button(hasCover?"Изменить обложку":"Выбрать обложку",()=>file.click());
            const remove=button("Убрать обложку",()=>send("removeInviteCover",null,{code:selectedInvite,template:editingTemplate}));
            chooseImage.disabled=busy;
            remove.disabled=busy||!hasCover;
            cover.append(file,chooseImage,remove);
            const error=node("small");
            error.className="server-invite-error";
            error.hidden=true;
            editor.append(cover,error);
            file.onchange=async()=>{
                const image=file.files?.[0];
                if (!image) return;
                file.value="";
                if (image.size>5*1024*1024) {
                    error.textContent="Файл обложки превышает 5 МБ.";
                    error.hidden=false;
                    return;
                }
                try {
                    const bytes=new Uint8Array(await image.arrayBuffer());
                    if (editor.isConnected && dialog.open) send(editingTemplate?"uploadInviteTemplateCover":"uploadInviteCover",
                        {bytes:Array.from(bytes),contentType:image.type},{code:selectedInvite});
                } catch {
                    error.textContent="Не удалось загрузить обложку.";
                    error.hidden=false;
                }
            };
        } else {
            const field=appearanceTab==="effect"?"effect":"frame";
            const options=(field==="effect"?catalog?.profileEffects:catalog?.profileFrames)??[];
            const grid=node("div");
            grid.className="server-invite-decoration-grid";
            editor.append(grid);
            const none=editingTemplate?"Нет":"Из шаблона";
            for (const option of [{id:"",name:none,nameRu:none},...options]) {
                const label=document.documentElement.lang==="en"?option.name:option.nameRu||option.name;
                const tile=button("",()=>{
                    draft[field]=option.id;
                    for (const item of grid.children) item.ariaPressed=String(item===tile);
                    updatePreview();
                });
                tile.title=label;
                tile.ariaPressed=String(option.id===draft[field]);
                tile.disabled=busy;
                const box=node("span"), cover=node("span");
                box.className="server-invite-thumbnail";
                box.append(cover);
                tile.append(box,node("span",label));
                grid.append(tile);
                paintOrnament(box,cover,field==="effect"?{profileEffect:option.id}:{profileFrame:option.id},"still");
            }
        }
        editor.append(save);
        updatePreview();
    }
    send("describe");
    return {receive(type:string,value:unknown){
        if(!dialog.open)return;
        if (type === "rolesChanged") {
            if ((context.channelName || page==="roles" || page==="activation") && state) send("refreshRoles");
        } else if(type==="invitePermissions"){
            const next=value as {server:string;canInvite:boolean;canViewInvites:boolean;canManageInvites:boolean};
            if(next.server!==server)return;
            const changed=context.canInvite!==next.canInvite || context.canViewInvites!==next.canViewInvites ||
                context.canManageInvites!==next.canManageInvites;
            if(!changed)return;
            context.canInvite=next.canInvite;
            context.canViewInvites=next.canViewInvites;
            context.canManageInvites=next.canManageInvites;
            // The permissions event can arrive before the first admin snapshot or on another tab.
            if(!context.canViewInvites){
                inviteView="list";
                selectedInvite="";
                awaitingInviteCreated=false;
                inviteData=undefined;
                if(templateCover) URL.revokeObjectURL(templateCover);
                templateCover="";
                if(page==="invites"){
                    if(!state){stopInviteStatusTimer();page="roles";}
                    else showPage(state.manageRoles || state.roles.length ? "roles" : "overview");
                    return;
                }
            }else{
                if(inviteView==="create"&&!context.canInvite){
                    inviteView="list";
                    awaitingInviteCreated=false;
                }
                if(!context.canManageInvites){
                    if(inviteView==="template")inviteView="list";
                    if(inviteView==="appearance")inviteView="details";
                    if(inviteView==="details"&&!invitationRecords()?.some(item=>item.code===selectedInvite)){
                        selectedInvite="";
                        inviteView="list";
                    }
                }
            }
            if(!state)return;
            if(page==="invites")invitation();
            renderTabs();
        } else if(type==="admin"){
            const nextState=value as State;
            if(nextState.server!==server){dialog.close();return;}
            if (context.channelName && state && channelSettingsDraft?.id===channelId) {
                const previousChannel=state.channels.find(item=>item.id===channelId);
                const nextChannel=nextState.channels.find(item=>item.id===channelId);
                if (previousChannel && !nextChannel) {dialog.close();return;}
                if (previousChannel && nextChannel) channelSettingsDraft.refresh(previousChannel,nextChannel);
            }
            state=nextState;
            if (activationVersion!==state.version || state.rolesEnabled) {
                activationVersion=undefined;
                dialog.querySelector<HTMLDialogElement>(".role-activation-confirmation[open]")?.close();
            }
            if (context.channelName) {
                const channel=state.channels.find(c=>c.id===channelId);
                if (!channel) {dialog.close();return;}
                context.channelName=channel.name;
                if (!channel.manage || state.channelDeleting)
                    dialog.querySelector<HTMLDialogElement>(".delete-channel-confirmation[open]")?.close();
                if (page==="channelMedia" && !(channel.manage && channel.voice)) page="channelGeneral";
                if (state.manageRoles && channel?.manage && !accessRequested) {
                    accessRequested=accessLoading=true;
                    send("access",null,{channel:channelId});
                } else if (!state.manageRoles || !channel?.manage) {
                    accessRequested=false;
                    permissions.update([],false,false);
                    pendingPermission="";
                    if (page==="channelPermissions") page="channelGeneral";
                }
            }
            if (explicitRoleId && !state.roles.some(role=>role.id===explicitRoleId)) {
                explicitRoleId=undefined;
                if (page==="roles" && searchMode==="revealing") searchBack.click();
            }
            if (pendingRoleSearch && !state.roles.length) searchBack.click();
            if (page === "roles" && !state.manageRoles && !state.roles.length) showPage("overview");
            else if (page === "roles" && refreshRoles) {
                refreshRoles();
                renderTabs();
            }
            else if (page === "activation" && state.rolesEnabled) showPage("roles");
            else showPage(page);
        }else if(type==="overwrites"){
            receiveAccess(value as Parameters<typeof receiveAccess>[0]);
        }else if(type==="invites"){
            if(!context.canViewInvites)return;
            const previous = inviteData;
            inviteData=value as InviteData;
            updateInviteClock("own",inviteData.ownServerTime);
            updateInviteClock("all",inviteData.allServerTime);
            if (templateCover) URL.revokeObjectURL(templateCover);
            const bytes = inviteData.template?.coverBytes;
            templateCover = bytes?.length ? URL.createObjectURL(new Blob([bytes], {type:"image/png"})) : "";
            if (inviteData.template) inviteData.template.coverUrl = templateCover;
            if (inviteView==="create" && awaitingInviteCreated && !inviteData.busy) {
                awaitingInviteCreated=false;
                if (inviteData.created && inviteData.created!==previousCreatedCode) {
                    selectedInvite=inviteData.created;
                    inviteView="details";
                }
            }
            if (inviteView==="template" && previous?.templateLoading && !inviteData.templateLoading) appearanceDraftKey="";
            if ((inviteView==="details" || inviteView==="appearance") && selectedInvite && !inviteData.busy &&
                !invitationRecords()?.some(item=>item.code===selectedInvite)) {
                selectedInvite="";
                inviteView="list";
            }
            if (page==="invites" && state) invitation();
        }else if(type==="regions" && state && context.channelName){
            const {regions,regionsLoading,regionsAvailable}=value as VoiceRegions;
            Object.assign(state,{regions,regionsLoading,regionsAvailable});
            regionRefresh?.();
            if (searchMode==="results") renderSearchResults();
        }else if(type==="channelDeletion" && state && context.channelName){
            const {channelDeleting,channelDeleteError}=value as Pick<State,"channelDeleting"|"channelDeleteError">;
            Object.assign(state,{channelDeleting,channelDeleteError});
            showPage(page);
        }else if(type==="channelDeleted" && context.channelName && value===channelId){
            dialog.close();
        }
    }};
}
