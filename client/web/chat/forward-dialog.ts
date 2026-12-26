import type { Channel, Conversation, UserSummary } from "../driscord_web.js";
import { button, face, field, text } from "./controls.js";

type Actions = {
    create(title:string, accept:string, width:number): {dialog:HTMLDialogElement; body:HTMLFormElement; save:HTMLButtonElement};
    conversations(): Conversation[];
    channels(): Channel[];
    members(): Set<string>;
    search(query:string): void;
    submit(destination:string): void;
};

// ForwardMessageDialog.qml uses a local list until a non-empty search adds people.
export function openForwardDialog(count:number, ui:Actions) {
    const {dialog,body,save} = ui.create("Переслать сообщения", "Переслать", 420);
    dialog.classList.add("chat-dialog", "forward-dialog");
    const cancel = dialog.querySelector<HTMLButtonElement>("footer button")!;
    const query = field("Поиск переписок, каналов и людей");
    const surface = text("div", "");
    surface.className = "forward-surface";
    const list = text("div", "");
    list.className = "forward-targets";
    surface.append(list);
    const limit = 50; // handlers::limits::kMessageForwardMessageIds
    const tooMany = count > limit;
    const error = text("small", tooMany ? "Можно переслать не более %1 сообщений.".replace("%1",String(limit)) : "");
    error.setAttribute("role","alert");
    const plural = new Intl.PluralRules(document.documentElement.lang || "ru").select(count);
    const prompt = plural === "one" ? "Выберите, куда переслать %1 сообщение." :
        plural === "few" ? "Выберите, куда переслать %1 сообщения." : "Выберите, куда переслать %1 сообщений.";
    body.append(text("p",prompt.replace("%1",String(count))),query,surface,error);
    save.disabled = true;
    let destination = "";
    let people:UserSummary[] = [];
    let timer = 0;
    function render() {
        if (!dialog.open) return;
        const prefix = query.value.trim().toLocaleLowerCase();
        const targets = new Set<string>();
        const rows = document.createDocumentFragment();
        function row(id:string, label:string, kind:string, avatar?:string, username?:string) {
            if (targets.has(id) || (!label.toLocaleLowerCase().includes(prefix) &&
                !username?.toLocaleLowerCase().includes(prefix))) return;
            targets.add(id);
            const item = button(label, () => {
                if (query.disabled) return;
                destination = id;
                save.disabled = tooMany;
                for (const other of list.querySelectorAll("button")) other.ariaPressed = String(other === item);
            });
            const name = text("span","");
            name.append(text("b",/^\d+$/.test(id) ? "# "+label : label),text("small",kind));
            item.ariaPressed = String(destination===id);
            item.replaceChildren(face(label,avatar),name,text("small","Выбрано"));
            rows.append(item);
        }
        for (const conversation of ui.conversations()) {
            if (conversation.savedMessages) row(conversation.id,"Сохранённые сообщения","Избранное");
            else row(conversation.id,conversation.name,conversation.id.startsWith("group:") ?
                "Групповая переписка" : "Личное сообщение",conversation.avatar);
        }
        for (const channel of ui.channels())
            if (channel.kind==="text" && channel.write!==false) row(channel.id,channel.name,"Текстовый канал");
        if (prefix && people.length) {
            const members = ui.members();
            for (const person of people)
                if (!members.has(person.id)) row("dm:"+person.id,person.name,"Личное сообщение",person.avatar,person.username);
        }
        if (!targets.size) rows.append(text("p","Ничего не найдено"));
        list.replaceChildren(rows);
    }
    // findUser increments the native request serial. Before it runs, ignore
    // replies from the previous query, including a previously closed dialog.
    list.addEventListener("user-list", event => {
        if (!dialog.open || timer || !query.value.trim()) return;
        people = (event as CustomEvent<UserSummary[]>).detail;
        render();
    });
    query.oninput = () => {
        clearTimeout(timer);
        people = [];
        list.scrollTop = 0;
        render();
        const prefix = query.value.trim();
        if (prefix) timer = window.setTimeout(() => {
            timer = 0;
            if (dialog.open) ui.search(prefix);
        },250);
    };
    dialog.oncancel = event => { if (query.disabled) event.preventDefault(); };
    dialog.addEventListener("close", () => clearTimeout(timer), {once:true});
    function sending(value:boolean) {
        // A browser close request can dispatch a non-cancelable cancel event.
        dialog.setAttribute("closedby",value ? "none" : "closerequest");
        cancel.disabled = save.disabled = query.disabled = list.inert = value;
        save.title = save.ariaLabel = save.textContent = value ? "Пересылка…" : "Переслать";
        error.textContent = value ? "" : "Не удалось переслать сообщения. Проверьте доступ к сообщениям и получателю и повторите попытку.";
    }
    body.onsubmit = event => {
        event.preventDefault();
        if (save.disabled || !destination) return;
        sending(true);
        ui.submit(destination);
    };
    render();
    query.focus();
    return {dialog, list, refresh:render, failed:() => sending(false)};
}
