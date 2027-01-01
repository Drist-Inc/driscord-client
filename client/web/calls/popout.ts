// ContentPanel.qml moves its existing CallStage into the floating window. Keep
// the same media elements and subscriptions when browsers can do this too.
type DocumentPiP = { requestWindow(options: {width: number; height: number}): Promise<Window> };

export function iconButton(icon: string, label: string, action: () => void) {
    const button = document.createElement("button");
    button.type = "button";
    button.title = button.ariaLabel = label;
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("aria-hidden", "true");
    const use = document.createElementNS(svg.namespaceURI!, "use");
    use.setAttribute("href", "#i-" + icon);
    svg.append(use);
    button.append(svg);
    button.onclick = action;
    return button;
}

export function closeViewers(stage: HTMLElement, target?: Node) {
    let closed = false;
    for (const popup of stage.querySelectorAll<HTMLElement>(".media-stream-viewers-popup:not([hidden])")) {
        const button = popup.closest("figure")?.querySelector(".media-stream-viewers-button");
        if (target && (popup.contains(target) || button?.contains(target))) continue;
        popup.hidden = true;
        button?.setAttribute("aria-expanded", "false");
        closed = true;
    }
    return closed;
}

export function callPopOut(stage: HTMLElement, onChange: (detached: boolean) => void,
                           onError: (message: string) => void, onReturn: () => void, clearFocus: () => void) {
    const backdrop = stage.parentElement!;
    const app = document.getElementById("app");
    const chatPane = document.getElementById("chat-pane");
    const chatHome = chatPane?.parentNode ?? null;
    const chatHomeNext = chatPane?.nextSibling ?? null;
    const api = (window as Window & {documentPictureInPicture?: DocumentPiP}).documentPictureInPicture;
    const note = document.createElement("p");
    note.className = "call-detached-note";
    note.textContent = "Звонок открыт в отдельном окне";
    note.hidden = true;
    const open = iconButton("picture-in-picture", "Открыть в отдельном окне", () => void toggle());
    open.id = "call-popout";
    open.hidden = !api;
    backdrop.append(note, open);
    const ambient = () => backdrop.classList.toggle("ambient-paused", !document.hasFocus() || document.hidden);
    window.addEventListener("focus", ambient);
    window.addEventListener("blur", ambient);
    document.addEventListener("visibilitychange", ambient);
    ambient();

    let popup: Window | null = null;
    let popupHost: HTMLElement | null = null;
    let chatToggle: HTMLButtonElement | null = null;
    let chatFocusBeforeMove: HTMLElement | null = null;
    let generation = 0;
    function placeButton(tile?: HTMLElement) {
        const row = !popup && !open.hidden ? tile?.querySelector(".media-stream-controls") : null;
        const host = row ?? backdrop;
        if (open.parentElement !== host) host.append(open);
    }
    const observer = new MutationObserver(() => {
        syncTheme();
        syncChat();
    });
    function syncTheme() {
        if (!popup) return;
        const root = popup.document.documentElement;
        root.lang = document.documentElement.lang;
        root.dataset.theme = document.documentElement.dataset.theme ?? "";
        root.dataset.themeId = document.documentElement.dataset.themeId ?? "";
        root.style.cssText = document.documentElement.style.cssText;
        popup.document.body.className = document.body.className;
    }
    function updateControl() {
        note.hidden = !popup;
        open.title = open.ariaLabel = popup ? "Вернуться к звонку" : "Открыть в отдельном окне";
        open.querySelector("use")!.setAttribute("href", popup ? "#i-arrow-left" : "#i-picture-in-picture");
        onChange(!!popup);
    }
    function moveChatPane(parent: Node, before: Node | null, resizeWindow: boolean) {
        if (!chatPane || (chatPane.parentNode === parent && chatPane.nextSibling === before)) return;
        const returning = parent === chatHome;
        if (!returning && chatHome?.contains(chatPane)) {
            const active = document.activeElement;
            chatFocusBeforeMove = active instanceof HTMLElement && chatPane.contains(active) ? active : null;
        }
        const history = chatPane.querySelector<HTMLElement>("#history");
        const scrollTop = history?.scrollTop;
        const atEnd = history && history.scrollHeight - history.clientHeight - history.scrollTop < 2;
        parent.insertBefore(chatPane, before && before.parentNode === parent ? before : null);
        chatPane.dispatchEvent(new CustomEvent("driscord-chat-host", {detail: {resizeWindow}}));
        const view = chatPane.ownerDocument.defaultView!;
        if (history && scrollTop !== undefined) view.requestAnimationFrame(() => {
            if (chatPane.parentNode === parent) history.scrollTop = atEnd ? history.scrollHeight : scrollTop;
        });
        if (returning) {
            const focus = chatFocusBeforeMove;
            chatFocusBeforeMove = null;
            if (focus?.isConnected) view.requestAnimationFrame(() => {
                if (focus.ownerDocument === document && document.activeElement === document.body)
                    focus.focus({preventScroll: true});
            });
        }
    }
    function restoreChatPane(resizeWindow = false) {
        if (!chatPane || !chatHome || chatPane.parentNode === chatHome) return;
        moveChatPane(chatHome, chatHomeNext, resizeWindow);
    }
    function syncChat(startsOpen = false) {
        if (!popup || !popupHost || !chatToggle) return;
        const available = app?.dataset.voiceChatAvailable === "true";
        const visible = available && app?.dataset.voiceChatOpen === "true";
        chatToggle.hidden = !available;
        chatToggle.setAttribute("aria-expanded", String(visible));
        chatToggle.setAttribute("aria-pressed", String(visible));
        chatToggle.title = chatToggle.ariaLabel = visible ? "Скрыть чат" : "Показать чат";
        if (visible) moveChatPane(popupHost, popupHost.querySelector(".call-action-bar"), !startsOpen);
        else restoreChatPane(true);
    }
    function togglePopupChat() {
        if (app?.dataset.voiceChatAvailable === "true") document.getElementById("expand")?.click();
    }
    function restore() {
        ++generation;
        open.disabled = false;
        if (!popup) return;
        const old = popup;
        popup = null;
        popupHost = null;
        chatToggle = null;
        restoreChatPane();
        observer.disconnect();
        const menu = old.document.querySelector<HTMLElement>(".media-context-menu");
        if (menu) {
            menu.hidden = true;
            document.body.append(menu);
        }
        const actions = old.document.querySelector(".call-action-bar");
        if (actions) document.getElementById("call")!.append(actions);
        backdrop.prepend(stage);
        updateControl();
        if (!old.closed) old.close();
    }

    // Only user dismissal returns to the original channel. Disconnect, teardown
    // and failed opens must never navigate back into a call.
    function returnToCall() {
        if (!popup) return;
        restore();
        onReturn();
        window.focus();
    }

    async function toggle() {
        if (!api || open.disabled) return;
        if (popup) return returnToCall();
        open.disabled = true;
        const request = ++generation;
        try {
            const chatStartsOpen = app?.dataset.voiceChatAvailable === "true" && app.dataset.voiceChatOpen === "true";
            const requested = 480 + (Number(chatPane?.dataset.detachedWidth) || 360);
            const targetWidth = chatStartsOpen
                ? Math.max(480, Math.min(window.screen.availWidth || requested, requested)) : 480;
            const child = await api.requestWindow({width: targetWidth, height: 340});
            if (request !== generation || child.closed) return child.close();
            popup = child;
            child.addEventListener("pagehide", () => { if (popup === child) returnToCall(); }, {once: true});
            const doc = child.document;
            doc.title = document.getElementById("call-title")!.textContent || "Driscord";
            for (const link of document.querySelectorAll<HTMLLinkElement>('link[rel="stylesheet"]')) {
                if (new URL(link.href).pathname.endsWith("/mobile.css")) continue;
                const copy = doc.createElement("link");
                copy.rel = "stylesheet";
                copy.href = link.href;
                copy.media = link.media;
                doc.head.append(copy);
            }
            doc.body.append(document.querySelector("svg.icons")!.cloneNode(true));
            const host = doc.createElement("section");
            host.id = "call";
            host.className = "call-detached";
            doc.body.append(host);
            // Keep the return button in the main window when the stage moves.
            placeButton();
            host.append(stage);
            const actions = document.querySelector(".call-action-bar");
            if (actions) host.append(actions);
            popupHost = host;
            chatToggle = iconButton("chat", "Показать чат", togglePopupChat);
            chatToggle.id = "call-popout-chat-toggle";
            chatToggle.className = "call-popout-chat-toggle";
            chatToggle.hidden = true;
            host.append(chatToggle);
            syncTheme();
            observer.observe(document.documentElement, {attributes: true, attributeFilter: ["style", "data-theme", "data-theme-id", "lang"]});
            observer.observe(document.body, {attributes: true, attributeFilter: ["class"]});
            if (app) observer.observe(app, {attributes: true, attributeFilter: ["data-voice-chat-available", "data-voice-chat-open"]});
            doc.addEventListener("pointerdown", event => {
                closeViewers(stage, event.target as Node);
                const menu = doc.querySelector<HTMLElement>(".media-context-menu");
                if (menu && !menu.contains(event.target as Node)) menu.hidden = true;
            });
            doc.addEventListener("keydown", event => {
                if (event.key !== "Escape" || event.defaultPrevented) return;
                const menu = doc.querySelector<HTMLElement>(".media-context-menu:not([hidden])");
                if (menu) menu.hidden = true;
                else if (doc.querySelector("dialog[open], :popover-open, [role=menu]:not([popover],[hidden])")) return;
                else if (!closeViewers(stage)) clearFocus();
            });
            syncChat(chatStartsOpen);
            updateControl();
        } catch {
            if (request !== generation) return;
            restore();
            onError("Не удалось открыть звонок в отдельном окне.");
        } finally {
            if (request === generation) open.disabled = false;
        }
    }
    window.addEventListener("pagehide", restore);
    return {restore, returnToCall, placeButton, get detached() { return !!popup; }};
}
