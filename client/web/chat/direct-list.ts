import type { Conversation } from "../driscord_web.js";
import { avatarTint, setAvatar, svg } from "../settings.js";
import { button, text } from "./controls.js";

type DirectActions = {
    search(): void;
    open(id:string, name:string): void;
    selected(): string;
    groupMenu(row:HTMLButtonElement, id:string, x:number, y:number): void;
};

export function mountDirectList(list: HTMLElement, actions: DirectActions) {
    const search = button("Поиск в переписке", actions.search, "search");
    search.className = "direct-search";
    search.append(text("span","Поиск в переписке"));
    const header = document.createElement("div");
    header.className = "direct-search-header";
    header.append(search);
    const heading = text("div", "ПЕРЕПИСКИ");
    heading.className = "direct-heading";
    heading.append(button("Новая переписка", actions.search, "plus"));
    list.before(header,heading);
    const emptyDirects = text("p", "Переписок пока нет.");
    emptyDirects.className = "direct-empty";
    const directRowAvatarUrls = new WeakMap<HTMLButtonElement,string>();
    function createDirectRow(item: Conversation) {
        const row = document.createElement("button");
        row.type = "button";
        row.classList.add("direct-conversation");
        row.dataset.id = item.id;
        row.dataset.kind = item.savedMessages ? "saved" : item.id.startsWith("group:") ? "group" : "dm";
        if (row.dataset.kind === "saved") {
            const saved = svg("star");
            saved.classList.add("direct-saved-icon");
            row.append(saved);
        } else {
            const avatar = text("span","");
            avatar.className = "direct-avatar";
            if (row.dataset.kind === "dm") {
                const status = text("span","");
                status.className = "direct-status";
                avatar.append(status);
            }
            row.append(avatar);
        }
        const label = text("span","");
        label.className = "direct-name";
        row.append(label);
        let pressedPointer: {id:number;x:number;y:number} | undefined;
        let dragged = false;
        row.onpointerdown = event => {
            if (event.button !== 0) return;
            pressedPointer = {id:event.pointerId,x:event.clientX,y:event.clientY};
            dragged = false;
        };
        row.onpointermove = event => {
            if (pressedPointer?.id === event.pointerId
                && Math.max(Math.abs(event.clientX - pressedPointer.x),Math.abs(event.clientY - pressedPointer.y)) >= 4)
                dragged = true;
        };
        row.onpointerup = event => {
            if (pressedPointer?.id !== event.pointerId) return;
            pressedPointer = undefined;
            window.setTimeout(() => { dragged = false; },0);
        };
        row.onpointercancel = () => { pressedPointer = undefined; dragged = false; };
        row.onclick = event => {
            if (dragged) {
                event.preventDefault();
                return;
            }
            const selection = window.getSelection();
            if (event.detail > 0 && event.target instanceof Node && label.contains(event.target)
                && selection && !selection.isCollapsed && selection.anchorNode && label.contains(selection.anchorNode))
                return;
            if (row.isConnected) actions.open(item.id,row.title);
        };
        if (row.dataset.kind === "group") {
            row.oncontextmenu = event => {
                event.preventDefault();
                actions.groupMenu(row,item.id,event.clientX,event.clientY);
            };
            row.onkeydown = event => {
                if (event.key !== "ContextMenu" && !(event.key === "F10" && event.shiftKey)) return;
                event.preventDefault();
                const bounds = row.getBoundingClientRect();
                actions.groupMenu(row,item.id,bounds.left+bounds.width/2,bounds.top+bounds.height/2);
            };
        }
        return row;
    }
    function updateDirectRow(row: HTMLButtonElement, item: Conversation) {
        row.title = item.name;
        const state = item.savedMessages ? "" : row.dataset.kind === "group" ? "Группа" :
            item.status === "online" ? "В сети" : item.status === "dnd" ? "Не беспокоить" :
            !item.status || item.status === "unknown" ? "" : "Не в сети";
        row.ariaLabel = [item.name, state, item.unread ? "непрочитано" : ""].filter(Boolean).join(", ");
        row.setAttribute("aria-current",String(item.id === actions.selected()));
        row.classList.toggle("unread",!!item.unread);
        row.classList.toggle("direct-present",item.status === "online" || item.status === "dnd" || item.status === "unknown");
        const label = row.querySelector<HTMLElement>(".direct-name")!;
        if (label.textContent !== item.name) label.textContent = item.name;
        const avatar = row.querySelector<HTMLElement>(".direct-avatar");
        if (avatar) {
            const status = avatar.querySelector<HTMLElement>(".direct-status");
            const avatarChanged = directRowAvatarUrls.get(row) !== (item.avatar || "");
            const nameChanged = row.dataset.displayName !== item.name;
            if (avatarChanged || (nameChanged && !item.avatar)) {
                const initials = [...item.name][0]?.toUpperCase() || "?";
                avatar.textContent = initials;
                avatar.style.backgroundColor = avatarTint(item.name);
                if (avatarChanged) setAvatar(avatar,item.avatar);
                if (status) avatar.append(status);
                directRowAvatarUrls.set(row,item.avatar || "");
            }
            if (nameChanged) row.dataset.displayName = item.name;
            if (status) status.dataset.status = item.status || "unknown";
        }
        const tagKey = JSON.stringify([item.tag,item.tagIcon,item.tagColor]);
        if (row.dataset.tagKey !== tagKey) {
            let tag = row.querySelector<HTMLElement>(".tag");
            if (item.tag) {
                tag ??= text("span","");
                tag.className = "tag";
                tag.replaceChildren();
                if (item.tagIcon) tag.append(svg("server-tag-" + item.tagIcon));
                tag.append(item.tag);
                tag.style.color = item.tagColor || "";
                row.append(tag);
            } else tag?.remove();
            row.dataset.tagKey = tagKey;
        }
    }
    return (conversations: readonly Conversation[]) => {
        const old = new Map(Array.from(list.querySelectorAll<HTMLButtonElement>(".direct-conversation"), row => [row.dataset.id!,row]));
        for (let index = 0; index < conversations.length; ++index) {
            const item = conversations[index];
            const kind = item.savedMessages ? "saved" : item.id.startsWith("group:") ? "group" : "dm";
            let row = old.get(item.id);
            if (row && row.dataset.kind !== kind) {
                row.remove();
                row = undefined;
            }
            if (!row) row = createDirectRow(item);
            updateDirectRow(row,item);
            const next = list.children[index] ?? null;
            if (next !== row) {
                const movable = list as HTMLElement & {moveBefore?:(node:Node,before:Node|null)=>void};
                if (row.parentElement === list && movable.moveBefore) movable.moveBefore(row,next);
                else list.insertBefore(row,next);
            }
            old.delete(item.id);
        }
        for (const row of old.values()) row.remove();
        if (!conversations.length) list.append(emptyDirects);
        else emptyDirects.remove();
    };
}
