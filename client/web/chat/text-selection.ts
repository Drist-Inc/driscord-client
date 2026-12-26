// ChatView.qml keeps a range independent of the row while a flick is in progress.
// DOM offsets in rich text are relative to each link, mention or emoji node.
type Fragment = { id:string; text:string; start:number; end:number };

const words = typeof Intl.Segmenter === "function" ? new Intl.Segmenter(undefined,{granularity:"word"}) : null;

export function wordSpan(text:string, offset:number) {
    if (offset < 0 || !text.length) return;
    const index = Math.min(offset,text.length-1);
    const word = words?.segment(text).containing(index);
    if (word) return {start:word.index,end:word.index+word.segment.length};
    for (const match of text.matchAll(/[\p{L}\p{M}\p{N}_]+|\s+|./gu)) {
        const end = match.index! + match[0].length;
        if (index < end) return {start:match.index!,end};
    }
}

// SelectableText.wordPositionAt uses the character under the finger, not the
// nearest caret. The latter can point past the last letter into punctuation.
export function wordAt(body:HTMLElement,x:number,y:number) {
    const doc = body.ownerDocument;
    const text = body.textContent ?? "";
    if (!text || !Array.from(body.getClientRects()).some(r=>x>=r.left && x<r.right && y>=r.top && y<r.bottom)) return;
    body.setAttribute("data-hit-test","");
    try {
        const point = doc.caretPositionFromPoint?.(x,y);
        const fallback = !point ? doc.caretRangeFromPoint?.(x,y) : null;
        const node = point?.offsetNode ?? fallback?.startContainer;
        const offset = point?.offset ?? fallback?.startOffset;
        if (!node || !body.contains(node) || offset === undefined) return;
        const prefix = doc.createRange();
        prefix.selectNodeContents(body);
        prefix.setEnd(node,offset);
        let index = prefix.toString().length;
        if (index) {
            const previous = rangeFor(body,{start:index-1,end:index})?.getBoundingClientRect();
            if (previous && x>=previous.left && x<previous.right && y>=previous.top && y<previous.bottom) --index;
        }
        const span = wordSpan(text,index);
        if (span) return {...span,text};
    } finally {
        body.removeAttribute("data-hit-test");
    }
}

function selectedRange(body:HTMLElement) {
    const selection = body.ownerDocument.getSelection();
    if (!selection || selection.isCollapsed || !selection.rangeCount ||
        !body.contains(selection.anchorNode) || !body.contains(selection.focusNode)) return;
    return selection.getRangeAt(0);
}

function snapshot(body:HTMLElement, id:string):Fragment | undefined {
    const range = selectedRange(body);
    if (!range) return;
    const prefix = body.ownerDocument.createRange();
    prefix.selectNodeContents(body);
    prefix.setEnd(range.startContainer,range.startOffset);
    const start = prefix.toString().length;
    return {id, text:body.textContent ?? "", start, end:start + range.toString().length};
}

function rangeFor(body:HTMLElement, fragment:Pick<Fragment,"start"|"end">) {
    const doc = body.ownerDocument;
    const walker = doc.createTreeWalker(body,NodeFilter.SHOW_TEXT);
    const range = doc.createRange();
    let offset = 0;
    for (let node = walker.nextNode(); node; node = walker.nextNode()) {
        const next = offset + (node.nodeValue?.length ?? 0);
        if (offset <= fragment.start && fragment.start < next)
            range.setStart(node,fragment.start - offset);
        if (fragment.end <= next) {
            range.setEnd(node,fragment.end - offset);
            return range;
        }
        offset = next;
    }
}

export function selectionVisible(range:DOMRect, viewport:DOMRect) {
    if (!range.height || !viewport.height) return false;
    return range.height > viewport.height
        ? range.bottom > viewport.top && range.top < viewport.bottom
        : range.top >= viewport.top && range.bottom <= viewport.bottom;
}

export function mountMessageSelection(view:HTMLElement, mobileQuery:string, changed=()=>{}) {
    let owner:HTMLElement | undefined;
    let paused:Fragment | undefined;
    let timer:number | undefined;
    let listeners:AbortController | undefined;

    function detach() {
        if (!owner) return;
        const doc = owner.ownerDocument;
        if (selectedRange(owner)) doc.getSelection()?.removeAllRanges();
        if (doc.activeElement === owner) owner.blur();
        owner.removeAttribute("tabindex");
        owner = undefined;
    }

    function release() {
        if (!owner && !paused) return false;
        globalThis.clearTimeout(timer);
        listeners?.abort();
        paused = undefined;
        detach();
        changed();
        return true;
    }

    function activate(body:HTMLElement, range:Range) {
        owner = body;
        body.tabIndex = -1;
        body.focus({preventScroll:true});
        const selection = body.ownerDocument.getSelection();
        selection?.removeAllRanges();
        selection?.addRange(range);
    }

    function select(body:HTMLElement | null, word?:Omit<Fragment,"id">) {
        release();
        if (!body?.textContent || !body.getClientRects().length) return;
        const doc = body.ownerDocument;
        const mobile = doc.defaultView!.matchMedia(mobileQuery);
        if (!mobile.matches || (word && body.textContent !== word.text)) return;
        const range = word ? rangeFor(body,word) : doc.createRange();
        if (!range) return;
        if (!word) range.selectNodeContents(body);
        listeners = new AbortController();
        const {signal} = listeners;
        mobile.addEventListener("change",release,{signal});
        doc.defaultView!.addEventListener("focus",resume,{signal});
        doc.addEventListener("focusin",event=>{
            const target = event.target as HTMLElement;
            if (target.matches("textarea,input,[contenteditable=true]") || !view.closest("#chat-pane")?.contains(target)) release();
        },{signal});
        view.addEventListener("scroll",pause,{passive:true,signal});
        activate(body,range);
        changed();
    }

    function resume() {
        if (paused && timer === undefined) timer = globalThis.setTimeout(restore,120);
    }

    function restore() {
        timer = undefined;
        if (!paused) return;
        const doc = view.ownerDocument;
        if (!doc.hasFocus() || doc.querySelector("dialog[open]") ||
            (doc.activeElement !== doc.body && doc.activeElement !== owner)) return;
        // Never fetch history or scroll to the old selection.
        const body = doc.getElementById(paused.id)?.querySelector("p");
        if (!body || !view.contains(body)) return;
        if (body.textContent !== paused.text) return void release();
        const range = rangeFor(body,paused);
        if (!range || !selectionVisible(range.getBoundingClientRect(),view.getBoundingClientRect())) return;
        paused = undefined;
        activate(body,range);
    }

    function pause() {
        if (!paused && owner) {
            paused = snapshot(owner,owner.closest("article")!.id);
            if (!paused) return void release();
            if (owner.ownerDocument.activeElement === owner) owner.blur();
        }
        globalThis.clearTimeout(timer);
        timer = undefined;
        resume();
    }

    // A read receipt or reaction can rebuild the row without changing its text.
    function beforeRemove(row:Element) {
        if (!owner || !row.contains(owner)) return;
        pause();
        detach();
    }

    function fragment() {
        if (paused) return paused.text.slice(paused.start,paused.end);
        return owner ? selectedRange(owner)?.toString() ?? "" : "";
    }

    return {select,release,beforeRemove,resume,fragment};
}
