import type { MemberRoles } from "../driscord_web.js";
import { button, field, text } from "./controls.js";
import { visibleRoleCount } from "./member-role-layout.js";

// ServerMemberDialog.qml uses a two-row flow and a picker inside the profile.
export function mountMemberRoles(
    dialog: HTMLDialogElement,
    assign: (role: string, value: boolean) => void,
    host?: {body: HTMLElement; onToggle: (expanded: boolean) => void},
) {
    const section = text("section", "");
    section.className = "member-roles";
    section.hidden = true;
    const chips = text("div", "");
    chips.className = "member-role-chips";
    const empty = text("small", "Нет пользовательских ролей");
    const more = button("Показать все роли", toggle);
    more.className = "member-roles-more";
    const less = button("Свернуть список ролей", toggle, "chevron-down");
    less.className = "member-roles-less";
    const add = button("Добавить роль", () => {
        search.value = "";
        filter();
        picker.showPopover();
        positionPicker();
        search.focus({preventScroll:true});
    }, "plus");
    const picker = text("div", "");
    picker.className = "member-role-picker";
    picker.popover = "auto";
    const search = field("Найти роль");
    const results = text("div", "");
    search.oninput = filter;
    picker.append(search, results);
    section.append(text("b", "Роли"), chips, empty, picker);
    (host?.body ?? dialog).append(section);

    type Role = MemberRoles["roles"][number];
    type Badge = { chip: HTMLElement; label: HTMLElement; role: Role; remove: HTMLButtonElement };
    let expanded = false;
    let choices: Role[] = [];
    let badges: Badge[] = [];
    let lastRoles: Role[] = [];
    let hasRendered = false;
    const badgesById = new Map<string, Badge>();
    let measuredWidth = 0;
    function filter() {
        const query = search.value.toLocaleLowerCase().trim();
        const previousScroll = results.scrollTop;
        const active = dialog.ownerDocument.activeElement;
        const focusedId = results.contains(active) ? (active as HTMLElement).dataset.roleId : undefined;
        results.replaceChildren();
        requestAnimationFrame(() => {
            results.scrollTop = previousScroll;
            if (focusedId) results.querySelector<HTMLElement>('[data-role-id="' + CSS.escape(focusedId) + '"]')
                ?.focus({preventScroll:true});
        });
        for (const role of choices) {
            if (!role.name.toLocaleLowerCase().includes(query)) continue;
            const item = button(role.name, () => { picker.hidePopover(); assign(role.id, true); });
            item.dataset.roleId = role.id;
            item.style.setProperty("--role", role.color || "var(--normal)");
            results.append(item);
        }
        if (!results.childElementCount) results.append(text("small", "Роли не найдены"));
    }
    function positionPicker() {
        if (!picker.matches(":popover-open")) return;
        picker.style.width = dialog.offsetWidth - 32 + "px";
        picker.style.maxHeight = Math.min(280, dialog.offsetHeight - 32) + "px";
        picker.style.left = dialog.offsetLeft + 16 + "px";
        picker.style.top = dialog.offsetTop + dialog.offsetHeight - picker.offsetHeight - 16 + "px";
    }
    function layout() {
        measuredWidth = chips.clientWidth;
        if (!measuredWidth) return;
        // Read layout widths before the animated scale, rounding up like QML.
        for (const badge of badges) badge.chip.hidden = false;
        const widths = badges.map(badge => Math.ceil(parseFloat(getComputedStyle(badge.chip).width)));
        const shown = visibleRoleCount(measuredWidth, widths, hidden => {
            more.textContent = "+" + hidden;
            more.hidden = false;
            return Math.ceil(parseFloat(getComputedStyle(more).width));
        }, !add.hidden);
        for (const [index, badge] of badges.entries()) badge.chip.hidden = !expanded && index >= shown;
        const overflow = shown < badges.length;
        more.hidden = expanded || !overflow;
        less.hidden = !expanded || !overflow;
    }
    function toggle() {
        expanded = !expanded;
        if (!host) dialog.style.height = "";
        layout();
        if (host) host.onToggle(expanded);
        else if (!expanded) dialog.scrollTop = 0;
        (expanded ? less : more).focus({preventScroll:true});
    }

    function render({roles}: MemberRoles) {
        if (!dialog.open) return;
        const sortedRoles = [...roles].sort((a,b) => b.position - a.position);
        if (hasRendered && sortedRoles.length === lastRoles.length && sortedRoles.every((role, index) => {
            const previous = lastRoles[index];
            return role.id === previous.id && role.name === previous.name && role.position === previous.position &&
                role.color === previous.color && role.assigned === previous.assigned && role.editable === previous.editable;
        })) return;
        const previousChoices = choices;
        choices = sortedRoles.filter(role => !role.assigned && role.editable);
        const choicesChanged = choices.length !== previousChoices.length || choices.some((role, index) => {
            const previous = previousChoices[index];
            return !previous || role.id !== previous.id || role.name !== previous.name || role.color !== previous.color;
        });
        badges = sortedRoles.filter(role => role.assigned).map(role => {
            let existing = badgesById.get(role.id);
            if (existing) {
                if (existing.role.name !== role.name) {
                    existing.label.textContent = role.name;
                    existing.chip.title = role.name;
                }
                if (existing.role.color !== role.color)
                    existing.chip.style.setProperty("--role", role.color || "var(--muted)");
                existing.remove.hidden = !role.editable;
                existing.role = role;
                return existing;
            }
            const chip = text("span", "");
            chip.className = "member-role";
            chip.title = role.name;
            chip.style.setProperty("--role", role.color || "var(--muted)");
            const label = text("span", role.name);
            const remove = button("Удалить роль", () => assign(role.id, false), "close");
            remove.hidden = !role.editable;
            chip.append(label, remove);
            const badge: Badge = {chip, label, role, remove};
            badgesById.set(role.id, badge);
            return badge;
        });
        const activeIds = new Set(badges.map(badge => badge.role.id));
        for (const [id, badge] of badgesById) {
            if (activeIds.has(id)) continue;
            badge.chip.remove();
            badgesById.delete(id);
        }
        const orderedNodes = [...badges.map(badge => badge.chip), more, less, add];
        const active = dialog.ownerDocument.activeElement;
        const focused = chips.contains(active) ? active as HTMLElement : null;
        for (const [index, node] of orderedNodes.entries()) {
            if (chips.children[index] !== node) chips.insertBefore(node, chips.children[index] ?? null);
        }
        while (chips.children.length > orderedNodes.length) chips.lastElementChild?.remove();
        if (focused?.isConnected && !focused.hidden && dialog.ownerDocument.activeElement !== focused)
            focused.focus({preventScroll:true});
        empty.hidden = !!badges.length;
        add.hidden = !choices.length;
        section.hidden = false;
        if (picker.matches(":popover-open")) {
            if (add.hidden) picker.hidePopover();
            else if (choicesChanged) filter();
        }
        layout();
        lastRoles = sortedRoles.map(role => ({...role}));
        hasRendered = true;
    }
    const observer = new ResizeObserver(() => {
        if (!dialog.open) return;
        if (chips.clientWidth !== measuredWidth) layout();
        positionPicker();
    });
    observer.observe(chips);
    observer.observe(picker);
    dialog.addEventListener("close", () => {
        observer.disconnect();
        if (picker.matches(":popover-open")) picker.hidePopover();
    }, {once:true});
    return {render, positionPicker};
}
