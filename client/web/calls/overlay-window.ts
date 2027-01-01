import type {OverlaySize} from "./overlay-geometry.js";

type PipApi = {window:Window|null; requestWindow(size:OverlaySize):Promise<Window>};

// Only the browser can grant automatic entry on a tab switch. Never replace
// an existing call, stream or media player window to display the HUD.
export function overlayWindow(refresh:()=>void) {
    const api = (window as Window & {documentPictureInPicture?:PipApi}).documentPictureInPicture;
    const action = "enterpictureinpicture" as MediaSessionAction;
    let child:Window|null = null;
    let size:OverlaySize|null = null;
    let pending = false;
    let generation = 0;
    let listening = false;
    function syncTheme() {
        if (!child) return;
        const root = child.document.documentElement;
        root.lang = document.documentElement.lang;
        root.dataset.theme = document.documentElement.dataset.theme ?? "";
        root.dataset.themeId = document.documentElement.dataset.themeId ?? "";
        root.style.cssText = document.documentElement.style.cssText;
        child.document.body.className = document.body.className;
    }
    function close() {
        generation++;
        const old = child;
        child = null;
        old?.close();
    }
    async function enter() {
        if (!size || !api || pending || child || api.window || document.pictureInPictureElement) return;
        const request = ++generation;
        pending = true;
        try {
            const popup = await api.requestWindow(size);
            if (request !== generation || popup.closed) return popup.close();
            child = popup;
            popup.addEventListener("pagehide", () => {
                if (child !== popup) return;
                child = null;
                refresh();
            }, {once:true});
            const doc = popup.document;
            doc.title = "Driscord";
            for (const link of document.querySelectorAll<HTMLLinkElement>('link[rel="stylesheet"]')) {
                if (new URL(link.href).pathname.endsWith("/mobile.css")) continue;
                const copy = doc.createElement("link");
                copy.rel = "stylesheet";
                copy.href = link.href;
                copy.media = link.media;
                doc.head.append(copy);
            }
            const icons = document.querySelector("svg.icons");
            if (icons) doc.body.append(icons.cloneNode(true));
            syncTheme();
            popup.addEventListener("resize", refresh);
            refresh();
        } catch {
            // Permission denied, or another window was opened in the meantime.
            if (request === generation) close();
        } finally {
            pending = false;
        }
    }
    function update(enabled:boolean, requested:OverlaySize|null) {
        size = enabled ? requested : null;
        if (!size && (child || pending)) close();
        if (api && navigator.mediaSession && enabled !== listening) {
            try {
                navigator.mediaSession.setActionHandler(action, enabled ? enter : null);
                listening = enabled;
            } catch { /* Automatic PiP is optional even with Document PiP. */ }
        }
        return child;
    }
    return {update, close, syncTheme};
}
