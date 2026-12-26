import type { Conversation, Member, UserSummary } from "../driscord_web.js";
import { avatarTint, confirmDialog } from "../settings.js";
import { button, field, text } from "./controls.js";

type Actions = {
    panel(title:string): HTMLDialogElement;
    summary(person:UserSummary): HTMLElement;
    selected():string;
    action(name:string, id?:string, value?:string): void;
    self:string;
};

const memberLimit = 100;
const memberCount = (n:number) => {
    if (document.documentElement.lang === "en") return n + (n === 1 ? " member" : " members");
    const form = new Intl.PluralRules("ru").select(n);
    return n + (form === "one" ? " участник" : form === "few" ? " участника" : " участников");
};

// NewDirectDialog.qml keeps the selection across searches, but rechecks
// membership and capacity every time the conversation changes.
export function openDirectPicker(ui: Actions & {
    openPeer(person:UserSummary):void;
    results(list:HTMLElement):void;
}, group?:Conversation) {
    const dialog = ui.panel(group ? "Добавить участников в группу" : "Новая переписка");
    dialog.classList.add("direct-dialog");
    const selected = new Map<string, UserSummary>();
    const query = field("Поиск по имени или имени пользователя");
    query.maxLength = 32;
    query.ariaLabel = "Поиск пользователей по имени или имени пользователя";
    const name = field("Название группы (необязательно)");
    name.maxLength = 100;
    const list = text("div", "");
    list.className = "direct-users";
    const toolbar = text("div", "");
    toolbar.className = "direct-selection";
    const count = text("span", "");
    const save = button("Сообщение", () => {
        if (save.disabled || (group && group.id !== ui.selected())) return;
        if (group || selected.size > 1)
            ui.action(group ? "addGroup" : "createGroup", [...selected.keys()].join(","), name.value.trim());
        else ui.openPeer([...selected.values()][0]);
        dialog.close();
    });
    save.className = "primary";
    toolbar.append(count, save);
    const body = text("div", "");
    body.className = "direct-body";
    body.append(query, name, toolbar, list);
    const footer = text("footer", "");
    footer.append(button("Закрыть", () => dialog.close()));
    dialog.append(body, footer);
    let members = new Set<string>();
    const choices = new Map<string, HTMLButtonElement>();
    function refresh() {
        name.hidden = !!group || selected.size < 2;
        toolbar.hidden = !selected.size;
        count.textContent = "Выбрано: %1".replace("%1",String(selected.size));
        const free = memberLimit - members.size;
        save.disabled = !selected.size || !!group?.groupSaving || selected.size > free;
        save.textContent = save.ariaLabel = save.title = group ? "Добавление участников" : selected.size > 1 ? "Создать группу" : "Сообщение";
        for (const [id, control] of choices) {
            const chosen = selected.has(id);
            const present = members.has(id);
            control.textContent = control.ariaLabel = control.title = group && present ? "Участник" : chosen ? "Выбрано" : "Выбрать";
            control.disabled = present || (!chosen && selected.size >= free);
            control.ariaPressed = String(chosen);
        }
    }
    function update(next?:Conversation) {
        group = next;
        members = new Set(group?.members?.map(item => item.id));
        members.add(ui.self);
        for (const id of members) selected.delete(id);
        refresh();
    }
    function fill(people:UserSummary[]) {
        choices.clear();
        list.replaceChildren();
        if (!people.length) list.append(text("p", query.value.trim() ? "Пользователи не найдены" : "Введите имя для поиска"));
        for (const person of people) {
            const row = ui.summary(person);
            const select = button("Выбрать", () => {
                if (selected.has(person.id)) selected.delete(person.id);
                else selected.set(person.id, person);
                refresh();
            });
            select.dataset.user = person.id;
            choices.set(person.id, select);
            row.append(select);
            list.append(row);
        }
        refresh();
    }
    let timer = 0;
    ui.results(list);
    list.addEventListener("user-list", event => {
        if (query.value.trim() && !timer) fill((event as CustomEvent<UserSummary[]>).detail);
    });
    query.oninput = () => {
        clearTimeout(timer);
        timer = window.setTimeout(() => {
            timer = 0;
            const value = query.value.trim();
            fill([]);
            if (value) ui.action("findUser", "", value);
        }, 250);
    };
    dialog.addEventListener("close", () => clearTimeout(timer), {once:true});
    update(group);
    fill([]);
    query.focus();
    return {dialog, update};
}

// GroupConversationDialog.qml distinguishes the saved name from the computed
// title (member names for an unnamed group). A live update must not eat a draft.
export function openGroupSettings(ui: Actions & {
    notifications(id:string):HTMLElement;
    profile(member:Member, row:HTMLElement, parent:HTMLDialogElement):void;
    picker(group:Conversation):ReturnType<typeof openDirectPicker>;
}, group:Conversation) {
    const dialog = ui.panel("Настройки группы");
    dialog.classList.add("group-dialog");
    let picker:ReturnType<typeof openDirectPicker> | undefined;
    let confirmation:HTMLDialogElement | undefined;

    const tabs = text("nav", "");
    const overview = text("section", "");
    const members = text("section", "");
    const notices = text("section", "");
    const pages = [overview, members, notices];
    function select(page:number) {
        pages.forEach((section, i) => {
            section.hidden = i !== page;
            tabs.children[i].setAttribute("aria-current", String(page === i));
        });
        tabs.children[page].scrollIntoView({block:"nearest", inline:"nearest"});
    }
    ["Обзор", "Участники", "Уведомления"].forEach((name, i) => tabs.append(button(name, () => select(i))));
    const summary = text("div", "");
    summary.className = "group-summary";
    const tint = text("span", "");
    const names = text("div", "");
    const heading = text("strong", "");
    const summaryCount = text("small", "");
    names.append(heading, summaryCount);
    summary.append(tint, names);
    const title = field(group.name, group.groupName ?? "");
    title.ariaLabel = "Название группы";
    title.maxLength = 100;
    const edit = text("form","");
    const save = button("Сохранить", () => {});
    save.type = "submit";
    save.className = "primary";
    const current = () => group.id === ui.selected() && !group.groupSaving && dialog.open;
    function canRename() {
        save.disabled = !current() || !title.value.trim() || title.value.trim() === group.groupName;
    }
    title.oninput = canRename;
    edit.onsubmit = event => {
        event.preventDefault();
        if (save.disabled || !current()) return;
        ui.action("renameGroup", "", title.value.trim());
    };
    edit.append(title, save);
    overview.append(summary, text("strong","Название группы"), edit);

    const toolbar = text("div", "");
    toolbar.className = "direct-selection";
    const count = text("span", "");
    const add = button("Добавление участников", () => {
        if (current()) picker = ui.picker(group);
    });
    toolbar.append(count, add);
    const list = text("div","");
    list.className = "direct-users";
    members.append(toolbar, list);
    notices.append(ui.notifications(group.id));
    const leave = button("Покинуть группу", () => {
        if (!current()) return;
        confirmation = confirmDialog("Покинуть группу",
            "Покинуть группу «%1»? Чтобы вернуться, попросите участника добавить вас снова.".replace("%1",group.name),
            "Покинуть группу", () => { if (current()) ui.action("leaveGroup"); });
        confirmation.classList.replace("confirm-dialog", "leave-group");
        const confirm = confirmation.querySelector<HTMLButtonElement>(".danger")!;
        confirm.parentElement!.prepend(confirm);
    });
    leave.className = "danger";
    const footer = text("footer","");
    footer.append(leave, button("Закрыть", () => dialog.close()));
    dialog.append(tabs, ...pages, footer);
    select(0);

    function renderMembers(people:NonNullable<Conversation["members"]>) {
        const scroll = list.scrollTop;
        const focus = (document.activeElement as HTMLElement | null)?.dataset.groupUser;
        list.replaceChildren();
        for (const person of people) {
            const row = ui.summary({id:person.id, name:person.name, avatar:person.avatar});
            if (person.id === ui.self) row.append(text("small", "Вы"));
            row.tabIndex = 0;
            row.dataset.groupUser = person.id;
            row.setAttribute("role", "button");
            row.onclick = () => ui.profile({...person, online:person.status==="online" || person.status==="dnd"}, row, dialog);
            row.onkeydown = event => {
                if (event.key === "Enter" || event.key === " ") {
                    event.preventDefault();
                    if (!event.repeat) row.click();
                }
            };
            list.append(row);
            if (person.id === focus) row.focus({preventScroll:true});
        }
        list.scrollTop = scroll;
    }
    function update(next:Conversation) {
        if (title.value === (group.groupName ?? "") || title.value.trim() === next.groupName)
            title.value = next.groupName ?? "";
        const people = next.members ?? [];
        const changed = !list.childElementCount || people.length !== group.members?.length || people.some((p,i) => {
            const old = group.members?.[i];
            return !old || old.id !== p.id || old.name !== p.name || old.avatar !== p.avatar || old.status !== p.status;
        });
        group = next;
        heading.textContent = title.placeholder = group.name;
        tint.textContent = [...group.name][0]?.toUpperCase() || "?";
        tint.style.backgroundColor = avatarTint(group.name);
        title.disabled = leave.disabled = !!group.groupSaving;
        if (confirmation?.open) confirmation.querySelector<HTMLButtonElement>(".danger")!.disabled = leave.disabled;
        canRename();
        add.disabled = !!group.groupSaving || people.length >= memberLimit;
        count.textContent = summaryCount.textContent = memberCount(people.length);
        if (changed) renderMembers(people);
        if (picker?.dialog.open) picker.update(next);
    }
    function close() {
        picker?.dialog.close();
        confirmation?.close();
        dialog.close();
    }
    dialog.addEventListener("close", () => {
        picker?.dialog.close();
        confirmation?.close();
    }, {once:true});
    update(group);
    return {id:group.id, dialog, update, close};
}
