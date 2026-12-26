import type { Message } from "../driscord_web.js";
import { holdMenu } from "./hold-menu.js";
import { mountMessageSelection, wordAt } from "./text-selection.js";

export type MessageWord = ReturnType<typeof wordAt>;

// MessageRow.qml routes short taps, long presses and secondary clicks separately.
// Delegate to the history pane so replacing a row never leaves a live gesture on it.
export function mountMessageGestures(view:HTMLElement, mobileQuery:string, selected:Map<string,Message>,
    pick:(message:Message)=>void, changed:()=>void,
    open:(message:Message, body:HTMLElement, event:MouseEvent, word:MessageWord)=>void) {
    const rows = new WeakMap<Element, Message>();
    const selection = mountMessageSelection(view,mobileQuery,changed);
    const mobile = ()=>view.ownerDocument.defaultView!.matchMedia(mobileQuery).matches;
    const rowAt = (target:Element)=>target.closest("#messages article");

    function dispatch(event:MouseEvent, hold:boolean) {
        const row = rowAt(event.target as Element);
        const message = row && rows.get(row);
        const body = row?.querySelector("p");
        if (!message || !body) return;
        const word = mobile() ? wordAt(body,event.clientX,event.clientY) : undefined;
        if (hold && mobile()) {
            if (selected.has(message.id) && word) selection.select(body,word);
            else pick(message);
        } else open(message,body,event,word);
    }

    holdMenu(view,target=>!!rowAt(target) && !target.closest(".reaction"),dispatch);
    view.addEventListener("click",event=>{
        if (!mobile() || event.defaultPrevented || event.button!==0) return;
        const target = event.target as Element;
        const row = rowAt(target);
        // A press on another row may still become a swipe. Clear only on tap.
        if (selection.release()) {
            event.preventDefault();
            event.stopPropagation();
            return;
        }
        if (!row || event.ctrlKey || event.metaKey || event.shiftKey) return;
        const message = rows.get(row);
        if (!message) return;
        if (selected.size) {
            event.preventDefault();
            event.stopPropagation();
            pick(message);
            return;
        }
        if (target.closest("a,button,input,video,audio,.chat-profile-link,.attachment-frame,.web-playback")) return;
        if (target===row || target.parentElement===row || target.closest("p,.message-footer"))
            dispatch(event,false);
    },true);

    return {...selection,register:(row:HTMLElement,message:Message)=>rows.set(row,message)};
}
