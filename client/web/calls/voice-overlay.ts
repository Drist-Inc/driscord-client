import type {Voice} from "../driscord_web.js";
import {overlaySettings, setOverlaySettings} from "../settings.js";
import {cornerPosition, measureOverlayHud, restoreOverlayGeometry} from "./overlay-geometry.js";
import {overlayDrag} from "./overlay-drag.js";
import {overlayView, type OverlayPerson} from "./overlay-view.js";
import {overlayWindow} from "./overlay-window.js";

type Profile = {name:string; avatar?:string};
type State = Voice["state"];

function connectionLabel(state:State) {
    const en = document.documentElement.lang === "en";
    if (state === "joining") return en ? "Connecting" : "Подключение";
    if (state === "reconnecting") return en ? "Reconnecting" : "Повторное подключение";
    return "";
}

export function createVoiceOverlay(participants:()=>OverlayPerson[]) {
    const view = overlayView();
    const drag = overlayDrag(view.frame, refresh);
    const pip = overlayWindow(refresh);
    const touchOnly = matchMedia("(pointer: coarse) and (hover: none)");
    let state:State = "off";
    let profile:Profile|undefined;
    let handleAbove:boolean|undefined;

    function attach(popup:Window|null) {
        const {frame} = view;
        if (popup) {
            if (frame.parentNode !== popup.document.body) {
                frame.removeAttribute("popover");
                popup.document.body.append(frame);
            }
            return;
        }
        // Keep the editor interactive above a modal settings page. A sibling
        // of a modal dialog would be inert even in the browser's top layer.
        const modal = document.activeElement?.closest("dialog[open]") ??
            [...document.querySelectorAll("dialog[open]")].at(-1);
        const host = modal ?? document.fullscreenElement ?? document.body;
        if (frame.parentNode !== host) host.append(frame);
        if (typeof frame.showPopover === "function" && !frame.matches(":popover-open")) {
            frame.popover = "manual";
            frame.showPopover();
        }
    }

    function refresh() {
        const settings = overlaySettings();
        const {corner, position, editing, onlySpeaking} = settings;
        const active = !touchOnly.matches && state !== "off" && settings.enabled;
        if (!editing) {
            handleAbove = undefined;
            drag.finish();
        }
        if (!editing && !active) {
            pip.update(false, null);
            view.clear();
            return;
        }
        const connection = connectionLabel(state);
        const people = state === "off" ? [] : participants().filter(p => editing || !onlySpeaking || p.speaking);
        const preview = editing && !people.length;
        const visible = people.length > 0 || (!onlySpeaking && !!connection);
        const zoom = Number(document.documentElement.style.zoom) || 1;
        const area = {x:0, y:0, width:Math.floor(innerWidth / zoom), height:Math.floor(innerHeight / zoom)};
        handleAbove ??= (position ?? cornerPosition(corner)).y >= .5;
        const opts = {participantCount:people.length, disconnected:!!connection, handleAbove};
        const geometry = restoreOverlayGeometry({...settings, ...opts, area});
        const popup = pip.update(active && !editing, visible ? {
            width:Math.round(geometry.width * zoom), height:Math.round(geometry.height * zoom),
        } : null);
        if (!editing && (!visible || (!popup && (document.hasFocus() || document.hidden)))) {
            view.clear();
            return;
        }
        if (preview) people.push({
            identity:"", name:profile?.name || (document.documentElement.lang === "en" ? "Voice overlay" : "Оверлей голоса"),
            avatar:profile?.avatar, speaking:true, screenSharing:false,
        });
        attach(popup);
        const right = corner.endsWith("Right");
        if (popup) {
            const width = Math.floor(popup.innerWidth / zoom), height = Math.floor(popup.innerHeight / zoom);
            const metrics = measureOverlayHud({...opts, editing:false, viewportWidth:width, viewportHeight:height,
                areaHeight:height, boundsHeight:height});
            view.draw({x:0,y:0,width,height}, metrics, false, right, people, false, connection);
        } else {
            const {rect, metrics} = drag.layout(area, geometry, zoom, opts);
            view.draw(rect, metrics, handleAbove, right, people, preview, connection);
        }
    }
    function update(next:State, self?:Profile) {
        const ended = state !== "off" && next === "off";
        state = next;
        profile = self;
        if (ended && overlaySettings().editing) setOverlaySettings({editing:false});
        else refresh();
    }
    window.addEventListener("keydown", event => {
        if (event.key !== "Escape" || !overlaySettings().editing) return;
        event.preventDefault();
        event.stopImmediatePropagation();
        setOverlaySettings({editing:false});
    }, true);
    window.addEventListener("blur", refresh);
    window.addEventListener("focus", () => { pip.close(); refresh(); });
    window.addEventListener("resize", refresh);
    window.addEventListener("pagehide", pip.close);
    document.addEventListener("fullscreenchange", refresh);
    document.addEventListener("visibilitychange", refresh);
    touchOnly.addEventListener("change", () => {
        if (touchOnly.matches && overlaySettings().editing) setOverlaySettings({editing:false});
        else refresh();
    });
    const theme = new MutationObserver(() => { pip.syncTheme(); refresh(); });
    theme.observe(document.documentElement, {attributeFilter:["style","data-theme","data-theme-id","lang"]});
    theme.observe(document.body, {attributeFilter:["class"]});
    new MutationObserver(refresh).observe(document.body, {subtree:true, attributeFilter:["open"]});
    return {update, refresh};
}
