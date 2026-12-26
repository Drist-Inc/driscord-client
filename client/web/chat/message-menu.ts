import type { ReactionPerson } from "../driscord_web.js";
import { removeAfterExit, svg } from "../settings.js";
import { button, text } from "./controls.js";
import { reactionUpdates, sameParticipant } from "./reaction-people.js";
import { popupInsets } from "./popup-insets.js";

// MessageMenu.qml opens over the same window as the message, including a detached call.
export function messageMenu(doc:Document, currentText:()=>HTMLElement|null, x:number, y:number, batch:boolean, mobile:boolean) {
    const host = doc.defaultView!;
    const dialog = doc.createElement("dialog");
    dialog.className = "web-panel message-context chat-actions";
    dialog.ariaLabel = "Действия с сообщением";
    dialog.classList.toggle("batch", batch);
    dialog.classList.toggle("touch", mobile);
    let next: (()=>void) | undefined;
    function closeThen(run:()=>void) {
        next = run;
        dialog.close();
    }
    dialog.onclose = async () => {
        await removeAfterExit(dialog);
        // A read receipt may replace the original row while the menu fades out.
        if (next && currentText()) next();
    };
    dialog.onkeydown = event => {
        if (event.key === "Escape" && dialog.oncancel) {
            // Mobile Back leaves the nested list. Escape closes the popup.
            event.preventDefault();
            dialog.close();
            return;
        }
        if (event.key !== "ArrowDown" && event.key !== "ArrowUp") return;
        const people = dialog.querySelectorAll<HTMLButtonElement>(".reaction-people button");
        if (people.length) {
            event.preventDefault();
            const current = [...people].indexOf(doc.activeElement as HTMLButtonElement);
            const next = current + (event.key === "ArrowDown" ? 1 : -1);
            const item = people[Math.max(0,Math.min(next,people.length-1))];
            item.focus({preventScroll:true});
            item.scrollIntoView({block:"nearest"});
            return;
        }
        const rows = [...dialog.querySelectorAll<HTMLButtonElement>(":scope > button:enabled")];
        if (!rows.length) return;
        event.preventDefault();
        const current = rows.indexOf(doc.activeElement as HTMLButtonElement);
        const delta = event.key === "ArrowDown" ? 1 : -1;
        const start = current < 0 && delta < 0 ? 0 : current;
        rows[(start + delta + rows.length) % rows.length].focus();
    };
    // Touch browsers can defer :active until release on scrollable popups.
    // Implicit pointer capture sends pointercancel when the finger starts a scroll.
    if (mobile) {
        const clear = () => dialog.querySelector(".pressed")?.classList.remove("pressed");
        dialog.onpointercancel = dialog.onpointerup = clear;
        dialog.onlostpointercapture = clear;
    }
    dialog.onpointerdown = event => {
        if (mobile && event.pointerType==="touch" && event.isPrimary)
            (event.target as Element).closest("button:enabled")?.classList.add("pressed");
        if (event.target !== dialog) return;
        const r = dialog.getBoundingClientRect();
        if (event.clientX < r.left || event.clientY < r.top || event.clientX >= r.right || event.clientY >= r.bottom)
            dialog.close();
    };
    function option(title:string, icon:string, run:()=>void, immediate=false) {
        // Clipboard actions need the original user gesture. Editors and modals wait for the exit.
        const item = button(title, () => {
            if (immediate) {
                run();
                dialog.close();
            } else closeThen(run);
        }, icon);
        item.removeAttribute("title");
        item.append(text("span",title));
        dialog.append(item);
        return item;
    }
    function reactions(filter:string, read:(loadMissing:boolean)=>ReactionPerson[],
                       face:(name:string,src?:string)=>HTMLElement, paintEmoji:(node:HTMLElement,emoji:string)=>void,
                       profile:(person:ReactionPerson)=>void) {
        const title = "Реакции";
        const name = (person:ReactionPerson) => person.name || "Неизвестный пользователь";
        const actionsTitle = dialog.ariaLabel;
        const summary = button(title,show,"emoji");
        summary.className = "reaction-summary";
        summary.removeAttribute("title");
        const label = text("span","");
        const preview = text("span","");
        preview.className = "reaction-preview";
        summary.append(label,preview);

        const head = text("div","");
        head.className = "reaction-heading";
        const back = button("Назад",leave,"arrow-left");
        const total = text("span","");
        head.append(back,text("strong",title),total);
        const list = text("ul","");
        list.className = "reaction-people";
        list.ariaLabel = filter || title;
        let actions:Element[] = [];
        let people:ReactionPerson[] = [];
        let rows = new Map<string,{person:ReactionPerson; row:HTMLElement}>();

        function personRow(person:ReactionPerson) {
            const row = text("li","");
            const item = button(name(person),()=>closeThen(()=>profile(person)));
            item.removeAttribute("title");
            const symbols = text("span","");
            symbols.className = "reaction-symbols";
            item.replaceChildren(face(name(person),person.avatar),text("span",name(person)),symbols);
            for (const emoji of person.emojis) {
                const node = text("span",emoji);
                node.ariaLabel = emoji;
                symbols.append(node);
                paintEmoji(node,emoji);
            }
            row.append(item);
            return {person,row};
        }
        function renderList() {
            const focused = doc.activeElement;
            const index = [...list.children].findIndex(row=>row.contains(focused));
            const scroll = list.scrollTop;
            const next:typeof rows = new Map();
            for (const person of people) {
                const prior = rows.get(person.id);
                next.set(person.id,prior && sameParticipant(prior.person,person) ? prior : personRow(person));
            }
            rows = next;
            list.replaceChildren(...Array.from(rows.values(),entry=>entry.row));
            if (index >= 0) {
                const item = focused?.isConnected ? focused : list.children[Math.min(index,people.length-1)].firstElementChild;
                (item as HTMLElement).focus({preventScroll:true});
            }
            list.scrollTop = scroll;
        }
        function show() {
            actions = [...dialog.children];
            dialog.classList.add("show-reactions");
            dialog.ariaLabel = list.ariaLabel;
            dialog.replaceChildren(list);
            dialog.scrollTop = 0;
            renderList();
            list.scrollTop = 0;
            if (!filter) {
                dialog.prepend(head);
                back.focus({preventScroll:true});
                if (mobile) dialog.oncancel = event => { event.preventDefault(); leave(); };
            }
        }
        function leave() {
            if (filter) return dialog.close();
            dialog.oncancel = null;
            dialog.ariaLabel = actionsTitle;
            dialog.classList.remove("show-reactions");
            dialog.replaceChildren(...actions);
            rows.clear();
            list.replaceChildren();
            if (people.length) summary.focus({preventScroll:true});
            else {
                summary.remove();
                dialog.focus();
            }
            dialog.scrollTop = dialog.scrollHeight;
        }
        return reactionUpdates(read,(updated,count)=>{
            people = updated;
            if (!count) {
                if (list.parentElement) leave();
                else summary.remove();
                return;
            }
            if (!filter) {
                total.textContent = String(count);
                label.textContent = summary.ariaLabel = title + "  " + count;
                preview.replaceChildren(...people.slice(0,3).map(p=>face(name(p),p.avatar)),svg("chevron-down"));
            }
            if (list.parentElement) renderList();
            else if (filter) show();
            else if (!summary.parentElement) dialog.insertBefore(summary,dialog.querySelector("time"));
        });
    }
    function open() {
        doc.body.append(dialog);
        dialog.showModal();
        const viewport = host.visualViewport;
        function place() {
            const zoom = Number(doc.documentElement.style.zoom) || 1;
            const safe = popupInsets(dialog,zoom);
            const width = (viewport?.width ?? host.innerWidth) / zoom - safe.left - safe.right;
            const height = (viewport?.height ?? host.innerHeight) / zoom - safe.top - safe.bottom;
            const left = (viewport?.offsetLeft ?? 0) / zoom + safe.left;
            const top = (viewport?.offsetTop ?? 0) / zoom + safe.top;
            const boundsHeight = Math.max(1, height - 16);
            dialog.style.maxHeight = Math.max(1, mobile && !dialog.classList.contains("show-reactions")
                ? boundsHeight * .55 : boundsHeight) + "px";
            dialog.style.maxWidth = Math.max(1, width - 16) + "px";
            const dx = mobile ? Math.round((width - dialog.offsetWidth) / 2)
                : Math.max(8, Math.min(x/zoom - left, width - dialog.offsetWidth - 8));
            const dy = Math.max(8, Math.min(y/zoom - top, height - dialog.offsetHeight - 8));
            dialog.style.left = left + dx + "px";
            dialog.style.top = top + dy + "px";
        }
        place();
        const size = new ResizeObserver(place);
        size.observe(dialog);
        viewport?.addEventListener("resize", place);
        viewport?.addEventListener("scroll", place);
        dialog.addEventListener("close", () => {
            size.disconnect();
            viewport?.removeEventListener("resize", place);
            viewport?.removeEventListener("scroll", place);
        }, {once:true});
        dialog.focus();
    }
    return {dialog, option, closeThen, reactions, open};
}
