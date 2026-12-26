// ChatView is the same DOM subtree in the call and its Document Picture-in-Picture window.
let chatDocument: Document | undefined;

export function appElement<T extends HTMLElement = HTMLElement>(id: string): T {
    return (document.getElementById(id) ?? chatDocument?.getElementById(id)) as T;
}

export function voiceChatWidths(available: number, appWidth?: number) {
    if (appWidth === undefined) {
        // Document PiP can be narrower than the native window minimum. Keep both panes usable.
        const maximum = Math.max(available - 340, Math.min(280, Math.floor(available / 2)));
        return { minimum: Math.min(280, maximum), maximum, defaultWidth: 360 };
    }
    return {
        minimum: Math.min(280, Math.floor(available * 0.4)),
        maximum: available - Math.min(340, Math.floor(available / 2)),
        defaultWidth: Math.min(360, appWidth * 0.4),
    };
}

// ContentPanel.popOutChat.trackLeftEdge. A left-edge drag changes the
// width to restore on close. A right-edge drag only changes the chat.
export function resizeDetachedChat(closedWidth: number, chatWidth: number, delta: number, left: number) {
    if (Math.abs(left) > Math.abs(left + delta))
        return {closedWidth: Math.max(340, closedWidth + delta), chatWidth};
    return {closedWidth, chatWidth: chatWidth + delta};
}

export function voiceChatResize(app: HTMLElement, narrow: MediaQueryList) {
    const pane = document.getElementById("chat-pane")!;
    const main = pane.closest("main")!;
    const handle = document.createElement("div");
    handle.className = "voice-chat-resize-handle";
    handle.tabIndex = 0;
    handle.setAttribute("role", "separator");
    handle.setAttribute("aria-label", "Изменить ширину чата звонка");
    handle.setAttribute("aria-controls", "chat-pane");
    handle.setAttribute("aria-orientation", "vertical");
    pane.prepend(handle);

    let customWidth: number | undefined;
    let detachedWidth = 360;
    let owner = window;
    let closedWidth = 0, previousWidth = 0, previousX = 0;
    let openingWidth: number | undefined;
    let drag: { pointer: number; x: number; width: number; scale: number } | undefined;
    function limits() {
        return owner === window ? voiceChatWidths(main.clientWidth, app.clientWidth)
            : voiceChatWidths(pane.parentElement!.clientWidth);
    }
    function refresh() {
        const { minimum, maximum, defaultWidth } = limits();
        const requested = owner === window ? customWidth ?? defaultWidth : detachedWidth;
        const width = Math.min(maximum, Math.max(minimum, requested));
        pane.style.setProperty("--voice-chat-width", width + "px");
        handle.setAttribute("aria-valuemin", String(minimum));
        handle.setAttribute("aria-valuemax", String(maximum));
        handle.setAttribute("aria-valuenow", String(width));
    }
    function resize(value: number) {
        const { minimum, maximum } = limits();
        const width = Math.min(maximum, Math.max(minimum, Math.round(value)));
        if (owner === window) customWidth = width;
        else {
            detachedWidth = width;
            pane.dataset.detachedWidth = String(width);
        }
        refresh();
    }
    function reset() {
        if (owner === window) customWidth = undefined;
        else {
            detachedWidth = 360;
            delete pane.dataset.detachedWidth;
        }
        refresh();
    }
    function fitWindow(width: number) {
        // resizeTo works on the outer frame. Keep the current height even
        // when the user has resized the window with the chat open.
        try {
            const frame = owner.outerWidth - owner.innerWidth;
            const target = Math.min(owner.screen.availWidth || Infinity, width + frame);
            owner.resizeTo(target, owner.outerHeight);
        } catch { /* A browser may restrict PiP resizing. The pane still fits the available width. */ }
    }
    function windowResized() {
        const width = owner.innerWidth;
        const delta = width - previousWidth;
        const left = owner.screenX - previousX;
        previousWidth = width;
        previousX = owner.screenX;
        // The asynchronous resize caused by opening chat is not a divider drag.
        const opening = openingWidth !== undefined && Math.abs(width - openingWidth) <= 1;
        if (delta) openingWidth = undefined;
        if (!delta || opening) return refresh();
        const next = resizeDetachedChat(closedWidth, detachedWidth, delta, left);
        closedWidth = next.closedWidth;
        resize(next.chatWidth);
    }
    pane.addEventListener("driscord-chat-host", event => {
        const fit = (event as CustomEvent).detail?.resizeWindow;
        if (owner !== window) {
            owner.removeEventListener("resize", windowResized);
            if (fit) fitWindow(closedWidth);
        }
        observer.disconnect();
        owner = pane.ownerDocument.defaultView ?? window;
        chatDocument = owner === window ? undefined : pane.ownerDocument;
        drag = undefined;
        handle.classList.remove("dragging");
        if (owner !== window) {
            observer.observe(pane.parentElement!);
            previousWidth = owner.innerWidth;
            previousX = owner.screenX;
            closedWidth = fit ? previousWidth : Math.max(340, previousWidth - detachedWidth);
            openingWidth = undefined;
            owner.addEventListener("resize", windowResized);
            if (fit) {
                const frame = owner.outerWidth - owner.innerWidth;
                openingWidth = Math.min((owner.screen.availWidth || Infinity) - frame, closedWidth + detachedWidth);
                fitWindow(openingWidth);
            }
        } else {
            observer.observe(main);
            observer.observe(app);
        }
        refresh();
    });
    handle.onpointerdown = event => {
        if (event.button !== 0 || !event.isPrimary || drag || (owner === window && narrow.matches)) return;
        event.preventDefault();
        handle.setPointerCapture(event.pointerId);
        const scale = pane.getBoundingClientRect().width / pane.offsetWidth || 1;
        drag = { pointer: event.pointerId, x: event.clientX, width: pane.offsetWidth, scale };
        handle.classList.add("dragging");
    };
    handle.onpointermove = event => {
        if (drag?.pointer !== event.pointerId) return;
        resize(drag.width + (drag.x - event.clientX) / drag.scale);
    };
    handle.onlostpointercapture = event => {
        if (drag?.pointer !== event.pointerId) return;
        drag = undefined;
        handle.classList.remove("dragging");
    };
    handle.ondblclick = reset;
    handle.onkeydown = event => {
        const { minimum, maximum } = limits();
        const current = pane.offsetWidth;
        if (event.key === "Home") resize(minimum);
        else if (event.key === "End") resize(maximum);
        else if (event.key === "Enter") reset();
        else if (event.key === "ArrowLeft" || event.key === "ArrowRight")
            resize(current + (event.key === "ArrowLeft" ? 1 : -1) * (event.shiftKey ? 10 : 1));
        else return;
        event.preventDefault();
    };
    const observer = new ResizeObserver(refresh);
    observer.observe(main);
    observer.observe(app);
    window.addEventListener("resize", refresh);
    refresh();
}
