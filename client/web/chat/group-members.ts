import type { Conversation, Member } from "../driscord_web.js";
import { avatarTint, setAvatar } from "../settings.js";

export function renderGroupMembers(
    list:HTMLElement,
    people:NonNullable<Conversation["members"]>,
    self:string,
    profile:(person:Member,anchor:HTMLElement)=>void,
):void {
    const scrollTop = list.scrollTop;
    const active = document.activeElement as HTMLElement | null;
    const focused = active && list.contains(active) ? active : null;
    const rows = new Map<string,HTMLButtonElement>();
    let empty = list.querySelector<HTMLElement>(":scope > .group-members-empty");

    for (const child of Array.from(list.children)) {
        if (child instanceof HTMLButtonElement && child.dataset.groupUser)
            rows.set(child.dataset.groupUser,child);
    }

    const retained = new Set(people.map(person=>person.id));
    for (const [id,row] of rows) {
        if (!retained.has(id)) row.remove();
    }

    for (const [index, person] of people.entries()) {
        let row = rows.get(person.id);
        if (!row) {
            row = document.createElement("button");
            row.type = "button";
            row.className = "group-member-row";
            row.dataset.groupUser = person.id;

            const avatar = document.createElement("span");
            avatar.className = "group-member-avatar";
            const name = document.createElement("span");
            name.className = "group-member-name";
            const you = document.createElement("small");
            you.className = "group-member-you";
            row.append(avatar,name,you);
        }

        const currentRow = row;
        const [avatar,name,you] = Array.from(currentRow.children) as [HTMLElement,HTMLElement,HTMLElement];
        avatar.style.backgroundColor = avatarTint(person.name);
        const avatarKey = `${person.avatar ?? ""}\u0000${person.name}`;
        if (avatar.dataset.avatarKey !== avatarKey) {
            avatar.dataset.avatarKey = avatarKey;
            avatar.textContent = [...person.name][0]?.toUpperCase() ?? "";
            setAvatar(avatar,person.avatar);
        }
        name.textContent = person.name;
        currentRow.classList.toggle("is-self", person.id === self);
        you.textContent = "Вы";
        you.hidden = person.id !== self;
        currentRow.setAttribute("aria-label",person.id === self ? [person.name, "вы"].join(", ") : person.name);
        currentRow.onclick = () => profile({
            ...person,
            online:person.status === "online" || person.status === "dnd",
        },currentRow);
        if (list.children[index] !== currentRow) list.insertBefore(currentRow, list.children[index] ?? null);
    }

    if (people.length === 0) {
        if (!empty) {
            empty = document.createElement("p");
            empty.className = "group-members-empty";
            empty.textContent = "Нет участников для отображения.";
        }
        list.append(empty);
    } else {
        empty?.remove();
    }

    if (focused?.isConnected && document.activeElement !== focused) focused.focus({preventScroll:true});
    list.scrollTop = scrollTop;
}
