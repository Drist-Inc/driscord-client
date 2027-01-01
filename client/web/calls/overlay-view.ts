import {avatarTint, setAvatar, setAvatarMotion, setOverlaySettings, svg} from "../settings.js";
import {iconButton} from "./popout.js";
import type {OverlayHudMetrics, OverlayRect} from "./overlay-geometry.js";

export type OverlayPerson = {
    identity:string; name:string; avatar?:string; speaking:boolean; voice?:string; screenSharing:boolean;
};

function item(className:string) {
    const node = document.createElement("div");
    node.className = className;
    return node;
}

function participantRow() {
    const row = item("overlay-person");
    const face = item("overlay-face");
    const plate = item("overlay-plate");
    const label = document.createElement("span");
    const streaming = svg("screen");
    streaming.classList.add("overlay-streaming");
    streaming.setAttribute("role", "img");
    streaming.setAttribute("aria-label", "Ведёт трансляцию");
    const muted = svg("mic-off");
    const deafened = svg("headphones-off");
    plate.append(label, streaming, muted, deafened);
    row.append(face, plate);
    let name:string | undefined;
    let url:string | undefined;
    return {
        row,
        update(person:OverlayPerson, preview:boolean) {
            if (name !== person.name || url !== person.avatar) {
                name = label.textContent = person.name;
                url = person.avatar;
                face.style.backgroundColor = avatarTint(name);
                face.textContent = [...name][0]?.toUpperCase() ?? "";
                setAvatar(face, url);
            }
            streaming.style.display = person.screenSharing ? "" : "none";
            muted.style.display = person.voice === "muted" || person.voice === "deafened" ? "" : "none";
            deafened.style.display = person.voice === "deafened" ? "" : "none";
            row.classList.toggle("speaking", person.speaking);
            setAvatarMotion(face, !preview && person.speaking);
        },
        remove() {
            setAvatar(face);
            row.remove();
        },
    };
}

// VoiceOverlay.qml uses one stable delegate per visible participant. Replacing
// every avatar on an audio-level change would reset its reel and speaking ring.
export function overlayView() {
    const english = document.documentElement.lang === "en";
    const frame = item("voice-overlay");
    const hud = item("overlay-hud");
    const status = item("overlay-plate overlay-status");
    const list = item("overlay-list");
    const more = item("overlay-plate overlay-more");
    hud.append(status, list, more);
    const editor = item("overlay-editor");
    const hint = document.createElement("span");
    hint.textContent = english ? "Drag anywhere to move - Resize edges" :
        "Перетаскивайте, чтобы переместить - меняйте размер за края";
    const done = iconButton("check", english ? "Done editing overlay" : "Завершить редактирование оверлея",
        () => setOverlaySettings({editing:false}));
    done.title = english ? "Done" : "Готово";
    editor.append(hint, done);
    frame.append(hud, editor);
    for (const edge of ["n","s","e","w","ne","nw","se","sw"]) {
        const handle = item("overlay-edge");
        handle.dataset.edge = edge;
        handle.style.cursor = edge + "-resize";
        frame.append(handle);
    }

    const rows = new Map<string,ReturnType<typeof participantRow>>();
    function clear() {
        for (const row of rows.values()) row.remove();
        rows.clear();
        frame.remove();
    }
    function draw(rect:OverlayRect, metrics:OverlayHudMetrics, handleAbove:boolean, right:boolean,
                  people:OverlayPerson[], preview:boolean, connection:string) {
        const {scale, padding, rowHeight, spacing, contentTop, hudHeight} = metrics;
        const {style} = frame;
        style.left = rect.x + "px";
        style.top = rect.y + "px";
        style.width = rect.width + "px";
        style.height = rect.height + "px";
        style.setProperty("--hud-row", rowHeight + "px");
        style.setProperty("--hud-gap", spacing + "px");
        style.setProperty("--hud-face", Math.round(24 * scale) + "px");
        style.setProperty("--hud-padding", Math.round(8 * scale) + "px");
        style.setProperty("--hud-inset", Math.round(2 * scale) + "px");
        style.setProperty("--hud-icon", Math.round(16 * scale) + "px");
        style.setProperty("--hud-font", Math.round(12 * scale) + "px");
        style.setProperty("--hud-scale", String(scale));
        frame.classList.toggle("editing", !!padding);
        frame.classList.toggle("handle-above", handleAbove);
        frame.classList.toggle("at-right", right);
        hud.style.top = contentTop + "px";
        hud.style.left = padding + "px";
        hud.style.width = metrics.width + "px";
        hud.style.height = hudHeight + "px";
        status.hidden = !connection;
        status.textContent = connection;
        more.hidden = !metrics.overflowVisible;
        more.textContent = "+" + metrics.hiddenCount + (english ? " more" : " ещё");
        const visible = people.slice(0, metrics.rows);
        list.hidden = !visible.length;
        for (const [id, row] of rows) {
            if (!visible.some(person => person.identity === id)) {
                row.remove();
                rows.delete(id);
            }
        }
        visible.forEach((person, index) => {
            const row = rows.get(person.identity) ?? participantRow();
            rows.set(person.identity, row);
            if (list.children[index] !== row.row) list.insertBefore(row.row, list.children[index] ?? null);
            row.update(person, preview);
        });
    }
    return {frame, clear, draw};
}
