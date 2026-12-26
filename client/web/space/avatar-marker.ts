import {avatarTint, setAvatar} from "../settings.js";
import type {Member} from "../driscord_web.js";
import type {spaceRoster} from "./voice-rooms.js";

type Occupant = ReturnType<typeof spaceRoster>["people"][number];

// SpaceAvatar.qml keeps the picture, ring and badges alive while coordinates change.
export function spaceAvatar(id: string, icon: (name: string) => SVGSVGElement) {
    const element = document.createElement("span");
    element.className = "space-avatar";
    element.dataset.userId = id;
    function layer(name: string) {
        const node = document.createElement("span");
        node.className = "space-avatar-" + name;
        node.setAttribute("aria-hidden", "true");
        element.append(node);
        return node;
    }
    layer("shadow");
    const face = layer("face");
    layer("speaking-ring");
    let badge: HTMLElement | undefined;
    let broadcast: HTMLElement | undefined;
    let picture: string | undefined;
    let label = "";
    let audible = false;

    function speaking(value: boolean) {
        element.classList.toggle("space-avatar-speaking", audible && value);
    }
    function update(person: Occupant, profile: Member | undefined) {
        const name = profile?.name || "Участник";
        if (picture !== profile?.avatar || label !== name) {
            label = name;
            picture = profile?.avatar;
            element.setAttribute("aria-label", name);
            element.style.setProperty("--avatar-background", avatarTint(name));
            face.textContent = [...name][0].toUpperCase();
            setAvatar(face, picture);
        }
        audible = person.audible;
        const deafened = person.voice === "deafened";
        const muted = person.voice === "muted";
        element.classList.toggle("space-avatar-deafened", deafened);
        element.classList.toggle("space-avatar-muted", muted);
        if (deafened || muted) {
            if (!badge) {
                badge = layer("voice-badge");
                badge.append(icon("mic-off"));
            }
            if (deafened && badge.childElementCount === 1) badge.append(icon("headphones-off"));
            if (muted && badge.childElementCount === 2) badge.lastElementChild!.remove();
        } else if (badge) {
            badge.remove();
            badge = undefined;
        }
        element.classList.toggle("space-avatar-streaming", person.screen);
        if (person.screen && !broadcast) {
            broadcast = layer("broadcast");
            broadcast.append(icon("screen"));
        } else if (!person.screen && broadcast) {
            broadcast.remove();
            broadcast = undefined;
        }
    }
    return {element, update, speaking};
}
