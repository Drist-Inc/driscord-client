import { loadVoice } from "./settings.js";
import type { SpaceAction as RoomAction } from "./space.js";
import type { SpacePeople, SpacePresence } from "./space/voice-rooms.js";
import type { ActivityApp, ActivityLaunch, ActivitySession, ActivityState } from "./driscord_web.js";
type ActivityHost = {
    open(handle: string, url: string, title: string, timeout: number, failed: () => void,
         fullscreen: (active: boolean) => void, audioMuted?: boolean, expectedOrigin?: string, background?: boolean): boolean;
    setBackground(handle: string, background: boolean): void;
    close(handle: string): void;
    resize(handle: string, x: number, y: number, width: number, height: number,
           clipX: number, clipY: number, clipWidth: number, clipHeight: number): void;
    focus(handle: string): void;
    setAudioMuted(handle: string, muted: boolean): void;
};

const host = () => (window as Window & { driscordActivityHost?: ActivityHost }).driscordActivityHost;
const node = <K extends keyof HTMLElementTagNameMap>(tag: K, className = "") => {
    const element = document.createElement(tag);
    element.className = className;
    return element;
};
const svgIcon = (name: string) => {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", `#i-${name}`);
    svg.append(use);
    return svg;
};

type SpaceModule = typeof import("./space.js");
type SpaceView = ReturnType<SpaceModule["mountSpace"]>;
type SpaceState = Parameters<SpaceView["update"]>[0];

export function mountRooms(container: HTMLElement, action: RoomAction, error: (message: string) => void,
                           connect: (channel: string) => void, selfId:()=>string, people: SpacePeople) {
    const chatPane = document.getElementById("chat-pane")!;
    const picker = document.getElementById("activity-picker") as HTMLButtonElement;
    const dialog = node("dialog", "activity-picker");
    dialog.id = "activity-dialog";
    dialog.setAttribute("aria-labelledby", "activity-title");
    const title = node("h2");
    title.id = "activity-title";
    title.textContent = "Активности";
    const content = node("div", "activity-content");
    const categories = node("div", "activity-categories");
    const status = node("div", "activity-status");
    status.setAttribute("role", "status");
    const empty = node("div", "activity-empty");
    empty.textContent = "Нет доступных активностей.";
    const list = node("div", "activity-list");
    const footer = node("footer");
    const close = node("button");
    close.textContent = "Закрыть";
    close.onclick = closePicker;
    footer.append(close);
    content.append(status, categories, list);
    dialog.append(title, content, footer);
    document.body.append(dialog);

    const stage = node("section", "activity-panel");
    const tools = node("div", "activity-tools");
    const name = node("strong");
    const count = node("span");
    const activityError = node("div", "activity-error");
    activityError.setAttribute("role", "alert");
    const audio = node("button", "icon");
    audio.hidden = true;
    const add = node("button", "icon");
    add.title = "Добавить активность";
    add.ariaLabel = add.title;
    add.append(svgIcon("plus"));
    const minimize = node("button");
    minimize.textContent = "Вернуться к звонку";
    const leave = node("button", "danger");
    leave.textContent = "Покинуть активность";
    leave.onclick = () => action("activity.leave");
    const dock = node("button", "icon");
    const closeDock = node("button", "icon");
    closeDock.append(svgIcon("x"));
    closeDock.onclick = () => minimize.click();
    let expanded = false;
    dock.onclick = () => { expanded = !expanded; visibility(); };
    tools.append(name, count, audio, add, dock, closeDock, minimize, leave);
    const screen = node("div");
    screen.id = "activity-screen";
    stage.append(tools, activityError, screen);

    const space = node("section", "rooms-space");
    container.replaceChildren(stage, space);
    let spaceView: SpaceView | undefined;
    let monitors:import("./space.js").MonitorSource[]=[];
    let spaceState: SpaceState | undefined;
    let spacePresence: SpacePresence | undefined;
    let spaceVoice = "";
    let viewingBroadcast = false;
    let mapSelected = false;
    let current: ActivityState | undefined;
    let callVisible = false;
    let chatOpen = false;
    let selected = "";
    let mounted = "";
    let minimized = false;
    let muted = false;
    let suppressed = false;
    let fullscreen = false;
    let audioMuteKey = "";
    let selectedCategory = "all";
    let favoriteOwner = "";
    let favoriteApps = new Set<string>();
    let handle = "";
    const players = new Map<string, { identity: string; background: boolean }>();
    const playerKey = (launch: ActivityLaunch) => "web-activity:" + launch.appId;
    const playerIdentity = (launch: ActivityLaunch) => launch.id + ":" + launch.generation;
    const autoListenPreference = "driscord-activity-auto-listen";
    let accountReady = false;
    const dispatchAutoListen = (enabled: boolean) => action("activity.autoListen", "", String(enabled));
    const savedAutoListen = () => {
        try { return localStorage.getItem(autoListenPreference) === "true"; }
        catch { return false; }
    };
    window.addEventListener("driscord-account", event => {
        const ready = (event as CustomEvent<{ state?: string }>).detail?.state === "ready";
        // Session publishes the account before creating the chat and room services.
        if (ready && !accountReady) queueMicrotask(() => {
            if (accountReady) dispatchAutoListen(savedAutoListen());
        });
        accountReady = ready;
    });
    window.addEventListener("driscord-auto-listen", event => {
        if (accountReady) dispatchAutoListen((event as CustomEvent<boolean>).detail === true);
    });

    function loadFavoriteApps() {
        const account = selfId();
        const owner = account ? `driscord-activity-favorites:${location.origin}:${account}` : "";
        if (owner === favoriteOwner) return;
        favoriteOwner = owner;
        favoriteApps = new Set();
        if (!owner) return;
        try {
            const stored: unknown = JSON.parse(localStorage.getItem(owner) ?? "[]");
            if (Array.isArray(stored))
                favoriteApps = new Set(stored.filter((id): id is string => typeof id === "string" && id.length > 0));
        } catch { /* Favorites are optional when browser storage is unavailable. */ }
    }

    function saveFavoriteApps() {
        loadFavoriteApps();
        if (!favoriteOwner) return;
        try { localStorage.setItem(favoriteOwner, JSON.stringify([...favoriteApps])); }
        catch { /* The picker remains usable when browser storage is unavailable. */ }
    }

    const pickerText = (russian: string, english: string) =>
        document.documentElement.lang === "en" ? english : russian;
    const favoriteTabText = () => pickerText(["Избран", "ное"].join(""), "Favorites");
    const categoryOf = (app: ActivityApp) => app.category === "games" || app.category === "media"
        ? app.category : "other";

    function activeSpaceActivity() {
        return !!spaceState && mapSelected && !viewingBroadcast && !!spaceVoice
            && !!current && current.server === spaceState.server && current.channel === spaceVoice;
    }
    function activityIsPresented() {
        return !!mounted && !minimized && !viewingBroadcast
            && (callVisible || activeSpaceActivity());
    }

    function visibility() {
        stage.hidden = !activityIsPresented();
        const inSpace = !stage.hidden && activeSpaceActivity();
        if (!inSpace) expanded = false;
        const canDock = inSpace && !fullscreen
            && !!current?.sessions.some(s => s.id === current?.launch?.id && s.compact);
        const docked = canDock && !expanded;
        dock.hidden = !canDock;
        dock.ariaLabel = dock.title = docked ? "Развернуть активность" : "Показать рядом с картой";
        dock.replaceChildren(svgIcon(docked ? "maximize" : "minimize"));
        closeDock.hidden = !docked;
        closeDock.ariaLabel = closeDock.title = "Вернуться в Пространство";
        count.hidden = add.hidden = minimize.hidden = leave.hidden = docked;
        stage.classList.toggle("docked", docked);
        const wasHidden = space.hidden;
        space.hidden = !spaceState || !mapSelected || (!stage.hidden && !docked) || viewingBroadcast;
        if (wasHidden !== space.hidden) {
            if (space.hidden) people.dismissPreview();
            spaceView?.refreshMonitors();
        }
        container.hidden = stage.hidden && space.hidden;
        // A voice chat beside the activity is still interactive.
        chatPane.inert = !container.hidden && !chatOpen;
        container.classList.toggle("activity-fullscreen", fullscreen && !stage.hidden);
        picker.hidden = !host() || (!current?.voiceReady && !mounted);
        picker.ariaPressed = String(!!mounted);
        picker.title = mounted ? "Вернуться к активности" : "Активности";
        picker.ariaLabel = picker.title;
        minimize.textContent = activeSpaceActivity() ? "Вернуться в Пространство" : "Вернуться к звонку";
        if (mounted) {
            if (fullscreen && !stage.hidden) {
                host()?.resize(handle, 0, 0, 1, 1, 0, 0, 0, 0);
            } else {
                const size = stage.hidden ? 0 : 1;
                host()?.resize(handle, 0, 0, size, size, 0, 0, 0, 0);
            }
        }
    }

    function closeActivity() {
        expanded = false;
        handle = "";
        mounted = "";
        fullscreen = false;
        muted = minimized = false;
        audioMuteKey = "";
        audio.hidden = true;
        stage.classList.remove("fullscreen");
        container.classList.remove("activity-fullscreen");
    }

    function reflectAudio() {
        audio.replaceChildren(svgIcon(muted || suppressed ? "volume-x" : "voice"));
        audio.title = suppressed ? "Звук активности отключён в настройках звука." :
            muted ? "Включить звук активности для себя" : "Выключить звук активности для себя";
        audio.ariaLabel = audio.title;
        audio.ariaPressed = String(muted || suppressed);
        audio.ariaDisabled = String(suppressed);
        host()?.setAudioMuted(handle, muted || suppressed || !current?.voiceReady);
    }
    const muteKey = (state: ActivityState, app: ActivityLaunch) =>
        "driscord-activity-muted:" + state.server + ":" + state.channel + ":" + app.appId;
    const sessionMutes = new Map<string, boolean>();
    function readMuted(key: string) {
        if (key === audioMuteKey && key) return muted;
        if (sessionMutes.has(key)) return sessionMutes.get(key)!;
        try { return !!key && localStorage.getItem(key) === "true"; }
        catch { return false; }
    }
    function writeMuted(key: string, silent: boolean) {
        if (!key) return;
        try { localStorage.setItem(key, String(silent)); }
        catch { sessionMutes.set(key, silent); }
    }
    function syncPlayers(state: ActivityState) {
        const desired = new Map((state.background ?? []).map(app => [playerKey(app), app]));
        if (state.launch) desired.set(playerKey(state.launch), state.launch);
        for (const [key, player] of players) {
            const app = desired.get(key);
            if (app && playerIdentity(app) === player.identity) continue;
            host()?.close(key);
            players.delete(key);
        }
        for (const [key, app] of desired) {
            const background = app !== state.launch;
            const player = players.get(key);
            const audioMuted = suppressed || !state.voiceReady || (app.audioAvailable && readMuted(muteKey(state, app)));
            if (player) {
                if (player.background !== background) host()?.setBackground(key, background);
                player.background = background;
                host()?.setAudioMuted(key, audioMuted);
                continue;
            }
            const identity = playerIdentity(app);
            const failed = () => {
                if (players.get(key)?.identity !== identity) return;
                players.delete(key);
                if (current?.launch?.id === app.id) error("Не удалось открыть активность");
                action("activity.hostFailed", app.appId, app.id);
            };
            players.set(key, { identity, background });
            if (!host()?.open(key, app.url, app.title, 15000, failed, active => {
                if (handle !== key || mounted !== identity) return;
                fullscreen = active;
                stage.classList.toggle("fullscreen", active);
                visibility();
            }, audioMuted, app.origin, background))
                queueMicrotask(failed);
        }
    }
    function syncActivityAudio(state: ActivityState, launch: ActivityLaunch) {
        const joined = state.sessions.find(item => item.id === launch.id);
        const here = joined && joined.server === state.server && joined.channel === state.channel;
        const key = launch.audioAvailable && here ? muteKey(state, launch) : "";
        audio.hidden = !key;
        if (key === audioMuteKey) {
            host()?.setAudioMuted(handle, muted || suppressed || !state.voiceReady);
            return;
        }
        muted = readMuted(key);
        audioMuteKey = key;
        reflectAudio();
    }
    audio.onclick = () => {
        if (suppressed) return;
        muted = !muted;
        writeMuted(audioMuteKey, muted);
        reflectAudio();
        for (const button of space.querySelectorAll<HTMLButtonElement>(".activity-audio"))
            button.dispatchEvent(new Event("refresh"));
    };
    minimize.onclick = () => {
        minimized = true;
        visibility();
    };

    function showPicker() {
        selected = "";
        if (mounted) {
            minimized = true;
            visibility();
        }
        if (!dialog.open) dialog.showModal();
        action("activity.list");
    }
    function closePicker() {
        dialog.close();
        if (mounted) {
            minimized = true;
            visibility();
        }
    }
    add.onclick = showPicker;
    picker.onclick = () => {
        if (!mounted) return showPicker();
        action("activity.present");
        minimized = false;
        visibility();
        host()?.focus(handle);
    };
    dialog.onclose = () => {
        selected = "";
        selectedCategory = "all";
    };
    dialog.addEventListener("cancel", event => {
        event.preventDefault();
        closePicker();
    });
    dialog.onclick = event => {
        if (event.target !== dialog) return;
        const rect = dialog.getBoundingClientRect();
        if (event.clientX < rect.left || event.clientX > rect.right ||
            event.clientY < rect.top || event.clientY > rect.bottom) closePicker();
    };

    // ActivityChip.qml and ActivityPreviewContent.qml use the next publisher
    // after five seconds without a frame. Only one tooltip is active at a time.
    const tip = node("aside","activity-tooltip");
    tip.role = "tooltip";
    let anchor:HTMLButtonElement | undefined;
    let pendingTip=0, watchdog=0, sequence=0;
    let releasePreview:(()=>void) | undefined;
    let grant: {key:string; receive:(token:string)=>void} | undefined;
    let frameUrl="";
    function stopPreview() {
        clearTimeout(watchdog);
        grant=undefined;
        releasePreview?.();
        releasePreview=undefined;
    }
    function hideTip() {
        clearTimeout(pendingTip);
        stopPreview();
        anchor=undefined;
        tip.remove();
        if (frameUrl) URL.revokeObjectURL(frameUrl);
        frameUrl="";
    }
    function showTip(chip:HTMLButtonElement,session:ActivitySession,immediate:boolean) {
        hideTip();
        anchor=chip;
        pendingTip=window.setTimeout(()=>{
            if(!chip.isConnected || document.hidden) return hideTip();
            const title=node("strong"), summary=node("strong"), subtitle=node("small");
            const participants=node("small");
            title.textContent=session.name;
            summary.textContent=session.previewTitle || "Присоединиться к активности в этом канале";
            subtitle.textContent=session.previewSubtitle || "";
            participants.textContent=document.documentElement.lang === "en"
                ? `${session.participants} joined` : `Участников: ${session.participants}`;
            tip.replaceChildren(title);
            if (summary.textContent.trim()!==title.textContent.trim()) tip.append(summary);
            if (subtitle.textContent) tip.append(subtitle);
            tip.append(participants);
            const video=session.previewVideo && chip.closest<HTMLElement>(".voice-details")?.dataset.connect!=="false";
            const surface=node("div");
            if (video) {
                surface.textContent="Загрузка…";
                tip.prepend(surface);
            }
            document.body.append(tip);
            const rect=chip.getBoundingClientRect();
            // Qt Basic centers the implicit content width on the chip, even with a fixed popup width.
            const contentWidth=Math.max(title.offsetWidth,summary.offsetWidth,subtitle.offsetWidth,participants.offsetWidth);
            const left=rect.left+(rect.width-contentWidth)/2-12;
            const above=rect.top-tip.offsetHeight-3;
            tip.style.left=Math.max(8,Math.min(innerWidth-tip.offsetWidth-8,left))+"px";
            tip.style.top=Math.max(8,Math.min(innerHeight-tip.offsetHeight-8,above>=8?above:rect.bottom+3))+"px";
            if (!video) return;
            const publishers=(session.publishers || []).filter(id=>id!==selfId());
            const next=()=>{
                stopPreview();
                if (anchor!==chip || !chip.isConnected) return hideTip();
                const identity=publishers.shift();
                if (!identity) { surface.textContent="Превью недоступно";return; }
                const key=identity+":activity:"+(++sequence);
                const receive=async (token?:string)=>{
                    if(token==="") return next();
                    try {
                        const ui=await loadVoice();
                        await ui.prepareVoice();
                        if(grant?.key!==key) return;
                        type PreviewMedia={
                            startActivityPreview(key:string,source:{identity:string;activity:string;token?:string},frame:(jpeg:Blob)=>void):Promise<void>;
                            stopActivityPreview(key:string):void;
                        };
                        const media=(window as Window & {driscordMedia?:PreviewMedia}).driscordMedia!;
                        releasePreview=()=>media.stopActivityPreview(key);
                        await media.startActivityPreview(key,{identity,activity:session.id,token},jpeg=>{
                            if(grant?.key!==key) return;
                            if(frameUrl) URL.revokeObjectURL(frameUrl);
                            const frame=new Image();
                            frame.alt="";
                            frame.src=frameUrl=URL.createObjectURL(jpeg);
                            surface.replaceChildren(frame);
                            clearTimeout(watchdog);
                            if (ui.singleFramePreview()) stopPreview();
                            else watchdog=window.setTimeout(next,5000);
                        });
                    } catch { if(grant?.key===key) next(); }
                };
                grant={key,receive};
                watchdog=window.setTimeout(next,5000);
                if (current?.voiceReady && current.server===session.server && current.channel===session.channel)
                    void receive();
                else action("activity.preview",session.channel,session.id+":"+key);
            };
            next();
        },immediate?0:300);
    }
    document.addEventListener("visibilitychange",()=>{ if (document.hidden) hideTip(); });
    window.addEventListener("blur",hideTip);
    document.getElementById("channels")?.addEventListener("scroll",hideTip);
    let pendingChannel: ActivitySession | undefined;
    function activityChip(session: ActivitySession) {
        const chip = node("button");
        chip.classList.add("activity-chip");
        chip.ariaLabel = "Открыть %1".replace("%1",()=>session.name);
        chip.onpointerenter = event => {
            if (event.pointerType === "touch" || chip.disabled) return;
            people.dismissPreview();
            showTip(chip, session, false);
        };
        chip.onfocus = ()=>{ if(chip.matches(":focus-visible")) showTip(chip,session,true); };
        chip.onblur = chip.onpointerleave = ()=>{ if(anchor===chip) hideTip(); };
        chip.ariaPressed = String(session.mine);
        chip.classList.toggle("activity-current", !!session.current);
        chip.classList.toggle("activity-joined", session.mine);
        const fallback = svgIcon("server-tag-rocket");
        chip.append(fallback, String(session.participants));
        if (session.icon) {
            const image = new Image(14, 14);
            image.alt = "";
            image.onload = () => fallback.replaceWith(image);
            image.src = session.icon;
        }
        chip.onclick = () => {
            hideTip();
            if (session.current) return picker.click();
            if (current?.voiceReady && current.server === session.server && current.channel === session.channel) {
                action("activity.present");
                minimized = false;
                visibility();
                action("activity.join", session.appId);
            }
            else {
                pendingChannel = session;
                connect(session.channel);
            }
        };
        return chip;
    }

    function activities(server: string, channel: string) {
        return current?.sessions.filter(entry => entry.server === server && entry.channel === channel) ?? [];
    }

    function spaceAudio(app: ActivityLaunch) {
        const toggle = node("button", "activity-audio");
        const key = muteKey(current!, app);
        const update = () => {
            const silent = readMuted(key);
            toggle.ariaLabel = silent ? "Включить звук активности для себя" : "Выключить звук активности для себя";
            toggle.title = suppressed ? "Звук активности отключён в настройках звука." : toggle.ariaLabel;
            toggle.ariaPressed = String(silent || suppressed);
            toggle.ariaDisabled = String(suppressed);
            toggle.replaceChildren(svgIcon(silent || suppressed ? "volume-x" : "voice"));
        };
        toggle.addEventListener("refresh", update);
        toggle.onclick = () => {
            if (suppressed || !current) return;
            if (audioMuteKey === key) audio.click();
            else {
                const silent = !readMuted(key);
                writeMuted(key, silent);
                host()?.setAudioMuted(playerKey(app), silent || !current.voiceReady);
            }
            update();
        };
        update();
        return toggle;
    }

    function fillChips(strip: HTMLElement, channel: string, sessions: ActivitySession[], inSpace: boolean) {
        const server = sessions[0]?.server ?? current?.server;
        const ready = !!current?.voiceReady && current.server === server && current.channel === channel;
        // The activity host ships with the lazy voice bundle. A chip can initiate the first join.
        const supported = !!host() || (!current?.voiceReady && "sandbox" in HTMLIFrameElement.prototype);
        const pending = current?.phase === "listing" || current?.phase === "joining";
        const canConnect = inSpace || strip.closest<HTMLElement>(".voice-details")?.dataset.connect !== "false";
        const launches = inSpace && current
            ? [current.launch, ...(current.background ?? [])].filter((app): app is ActivityLaunch => !!app?.audioAvailable)
            : [];
        const signature = JSON.stringify([sessions, ready, supported, canConnect, pending, launches.map(app => app.id), suppressed]);
        if (strip.dataset.state === signature) return;
        strip.dataset.state = signature;
        if (anchor && strip.contains(anchor)) hideTip();
        strip.replaceChildren();
        if (!sessions.length) return;
        for (const session of sessions) {
            const chip = activityChip(session);
            if (!inSpace) {
                chip.disabled = !supported || !canConnect;
                strip.append(chip);
                continue;
            }
            const row = node("div", "space-activity-row");
            chip.disabled = !ready || !supported;
            row.append(chip);
            const launch = launches.find(app => app.id === session.id);
            if (launch) row.append(spaceAudio(launch));
            strip.append(row);
        }
        if (ready && supported && canConnect && !inSpace) {
            const more = node("button", "icon");
            more.title = "Добавить активность";
            more.ariaLabel = more.title;
            more.append(svgIcon("plus"));
            more.disabled = pending;
            more.onclick = showPicker;
            strip.append(more);
        }
    }

    function renderChips(server: string) {
        if (anchor && !anchor.isConnected) hideTip();
        for (const parent of document.querySelectorAll<HTMLElement>("#channels .voice-details")) {
            const channel = parent.dataset.channel!;
            fillChips(parent.querySelector(".activity-chips")!, channel, activities(server, channel), false);
        }
        spaceView?.refreshPeople();
    }

    function renderActivityRows(state: ActivityState, pending: boolean) {
        loadFavoriteApps();
        list.replaceChildren();
        const apps = selectedCategory === "favorites"
            ? state.apps.filter(app => favoriteApps.has(app.id))
            : selectedCategory === "all"
                ? state.apps.filter(app => favoriteApps.has(app.id)).concat(
                    state.apps.filter(app => !favoriteApps.has(app.id)))
                : state.apps.filter(app => categoryOf(app) === selectedCategory);

        if (selectedCategory === "favorites" && apps.length === 0) {
            const note = node("div", "activity-favorites-empty");
            note.textContent = pickerText(
                "Нажмите звезду рядом с активностью на вкладке «Все», чтобы добавить её в избранное.",
                "Select a star in All to add an activity here.");
            list.append(note);
        }

        for (const app of apps) {
            const row = node("div", "activity-entry");
            const favorite = favoriteApps.has(app.id);
            const star = node("button", "activity-star icon");
            star.type = "button";
            star.title = pickerText(
                favorite ? "Убрать из избранного" : "Добавить в избранное",
                favorite ? "Remove from favorites" : "Add to favorites");
            star.setAttribute("aria-label", `${star.title} ${app.name}`);
            star.setAttribute("aria-pressed", String(favorite));
            star.append(svgIcon(favorite ? "star-filled" : "star"));
            star.onclick = () => {
                loadFavoriteApps();
                if (favoriteApps.has(app.id)) favoriteApps.delete(app.id);
                else favoriteApps.add(app.id);
                saveFavoriteApps();
                renderActivityRows(state, pending);
            };

            const label = node("div", "activity-entry-label");
            const appName = node("div", "activity-entry-name");
            appName.textContent = app.name;
            label.append(appName);
            if (app.running) {
                const running = node("small");
                running.textContent = pickerText("В активности уже %1", "Running - %1 joined")
                    .replace("%1", String(app.participants));
                label.append(running);
            }

            const join = node("button", "primary");
            join.textContent = pickerText(app.running ? "Открыть" : "Начать", app.running ? "Open" : "Start");
            join.disabled = !state.voiceReady || pending;
            join.onclick = () => {
                if (state.launch?.appId === app.id) {
                    dialog.close();
                    picker.click();
                    return;
                }
                selected = app.name;
                action("activity.present");
                minimized = false;
                visibility();
                action("activity.join", app.id);
            };
            row.append(star, label, join);
            list.append(row);
        }
    }

    function renderActivityPicker(state: ActivityState, pending: boolean) {
        loadFavoriteApps();
        categories.replaceChildren();
        categories.setAttribute("role", "tablist");
        const hasGames = state.apps.some(app => app.category === "games");
        const hasMedia = state.apps.some(app => app.category === "media");
        const hasOther = state.apps.some(app => categoryOf(app) === "other");
        const tabs: [string, string][] = [
            ["favorites", favoriteTabText()],
            ["all", pickerText("Все", "All")],
        ];
        if (hasGames) tabs.push(["games", pickerText("Игры", "Games")]);
        if (hasMedia) tabs.push(["media", pickerText("Медиа", "Media")]);
        if (hasOther && (hasGames || hasMedia)) tabs.push(["other", pickerText("Другое", "Other")]);
        categories.hidden = state.apps.length === 0;
        for (const [category, label] of tabs) {
            const tab = node("button", "activity-category");
            tab.type = "button";
            tab.textContent = label;
            tab.setAttribute("role", "tab");
            const active = selectedCategory === category;
            tab.setAttribute("aria-selected", String(active));
            tab.classList.toggle("selected", active);
            tab.onclick = () => {
                selectedCategory = category;
                renderActivityPicker(state, pending);
            };
            categories.append(tab);
        }
        renderActivityRows(state, pending);
    }

    function updateActivity(state: ActivityState) {
        current = state;
        spaceView?.activityVoice(state.voiceReady ? state.channel : "");
        syncPlayers(state);
        if (state.voiceReady && pendingChannel?.server === state.server && pendingChannel.channel === state.channel) {
            const session = pendingChannel;
            pendingChannel = undefined;
            minimized = false;
            visibility();
            action("activity.join", session.appId);
        }
        const pending = state.phase === "listing" || state.phase === "joining";
        if (!state.voiceReady) dialog.close();
        status.hidden = !pending && !state.error;
        status.classList.toggle("pending", pending);
        status.classList.toggle("error", !!state.error);
        status.textContent = state.error || (pending
            ? selected
                ? pickerText("Открытие «%1»…", "Opening %1…").replace("%1", selected)
                : pickerText("Загрузка активностей…", "Loading activities…")
            : "");
        empty.textContent = pickerText("Нет доступных активностей.", "No activities are available.");
        empty.hidden = pending || state.apps.length > 0 || !!state.error;
        renderActivityPicker(state, pending);
        const launch = state.launch;
        if (!launch) {
            closeActivity();
            visibility();
            return;
        }
        name.textContent = launch.title;
        activityError.textContent = state.error || "";
        activityError.hidden = !state.error;
        const joined = state.sessions.find(item => item.id === launch.id);
        count.textContent = joined ? "Присоединились: " + joined.participants : "Подключение…";
        add.disabled = !state.voiceReady || pending;
        const identity = playerIdentity(launch);
        if (mounted !== identity) {
            closeActivity();
            dialog.close();
            mounted = identity;
            handle = playerKey(launch);
            minimized = false;
            syncActivityAudio(state, launch);
            reflectAudio();
        }
        syncActivityAudio(state, launch);
        visibility();
    }

    function resetSpace() {
        spaceState = spacePresence = undefined;
        spaceVoice = "";
        viewingBroadcast = mapSelected = false;
        monitors=[];
        spaceView?.reset();
        visibility();
    }

    async function updateSpace(state: SpaceState) {
        if (state.phase === "closed" || state.phase === "ended") return resetSpace();
        spaceState = state;
        try {
            if (!spaceView) {
                const { mountSpace } = await import("./space.js");
                if (spaceState !== state) return;
                spaceView = mountSpace(space, action, {
                    ...people, selfId, presence: () => spacePresence, activities,
                    canStartActivity: channel => !!host() && !!current?.voiceReady && current.channel === channel,
                    startActivity: showPicker,
                    chips: (strip, channel, sessions) => fillChips(strip, channel, sessions, true),
                });
                spaceView.voice(spaceVoice);
                spaceView.activityVoice(current?.voiceReady ? current.channel : "");
            }
            visibility();
            spaceView.update(state);
            spaceView.monitors(monitors);
        } catch {
            resetSpace();
            error("Не удалось открыть пространство");
        }
    }

    visibility();
    return {
        updateActivity, updateSpace, resetSpace, renderChips,
        activityPopup(event: import("./driscord_web.js").ActivityPopup) { spaceView?.activityPopup(event); },
        joinedSpace() {
            return spaceState?.phase === "ready" || spaceState?.phase === "saving" ? spaceState.channel : undefined;
        },
        activityParticipants(server: string) {
            const members = new Map<string, Set<string>>();
            for (const session of current?.sessions ?? []) {
                if (session.server !== server) continue;
                const ids = members.get(session.channel) ?? new Set<string>();
                for (const id of session.participantIds) ids.add(id);
                members.set(session.channel, ids);
            }
            return members;
        },
        activityAccess(access:{request:string;token:string}) {
            if (grant?.key===access.request) grant.receive(access.token);
        },
        suppressActivityAudio(blocked:boolean) {
            if (suppressed === blocked) return;
            suppressed = blocked;
            if (mounted) reflectAudio();
            if (current) syncPlayers(current);
            spaceView?.refreshPeople();
        },
        roomGrid(grid:import("./space.js").RoomGrid) { spaceView?.roomGrid(grid); },
        soundPlayed(user: string, durationMs: number) { spaceView?.soundPlayed(user, durationMs); },
        mapSelected: () => mapSelected,
        viewMap(visible: boolean) {
            if (mapSelected === visible) return;
            mapSelected = visible;
            visibility();
        },
        viewBroadcast(visible: boolean) {
            if (viewingBroadcast === visible) return;
            viewingBroadcast = visible;
            visibility();
        },
        spaceVoice(id: string) { spaceVoice = id; spaceView?.voice(id); visibility(); },
        spacePresence(value: SpacePresence) { spacePresence = value; spaceView?.refreshPeople(); },
        spaceParticipants() { return spacePresence?.members ?? []; },
        refreshSpacePeople() { spaceView?.refreshPeople(); },
        refreshMonitors() { spaceView?.refreshMonitors(); },
        monitors(rows:import("./space.js").MonitorSource[]){
            monitors=rows;
            spaceView?.monitors(rows);
        },
        monitorAccess(access:{request:string;peer:string;token:string}) {void spaceView?.monitorAccess(access);},
        viewCall(visible: boolean, chat: boolean) {
            if (callVisible === visible && chatOpen === chat) return;
            callVisible = visible;
            chatOpen = chat;
            visibility();
        },
        activityPresented: activityIsPresented,
        minimizeActivity() {
            if (mounted && !minimized) minimize.click();
        },
        close() {
            hideTip();
            current = pendingChannel = undefined;
            sessionMutes.clear();
            dialog.close();
            closeActivity();
            for (const key of players.keys()) host()?.close(key);
            players.clear();
            resetSpace();
        },
    };
}
