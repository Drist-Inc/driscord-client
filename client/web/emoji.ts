import {mountGifs, type GifActions} from "./chat/gif-panel.js";
import { popupInsets } from "./chat/popup-insets.js";
import {cell, mobileCell, pickerGeometry, visibleCells} from "./chat/emoji-grid.js";

declare const emojiChoices: [string, string, string, number][];
declare const emojiAliases: [string, number][];
declare const emojiSheetSize: number;

type Choice = { emoji: string; name: string; group: string; id: number };

const recentKey = "driscord-emoji-recent";
const recentLimit = 24;
const choices: Choice[] = emojiChoices.map(([emoji, name, group, id]) => ({ emoji, name, group, id }));
const choiceByEmoji = new Map(choices.map(choice => [choice.emoji, choice]));
const idByEmoji = new Map(emojiAliases);
for (const choice of choices) idByEmoji.set(choice.emoji, choice.id);
const pendingEmojiArt = new Set<HTMLElement>();
let emojiArtObserver: IntersectionObserver | undefined;
let emojiArtCleanup: MutationObserver | undefined;

function node<K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, doc: Document = document): HTMLElementTagNameMap[K] {
    const result = doc.createElement(tag);
    if (cls) result.className = cls;
    return result;
}

function emojiSheetHref(id: number): string {
    return `/emoji-${Math.floor(id / emojiSheetSize)}.svg#e${id}`;
}

function svgEmoji(id: number, loaded: () => void, doc: Document = document): SVGSVGElement {
    const image = doc.createElementNS("http://www.w3.org/2000/svg", "svg");
    image.classList.add("emoji-art-svg");
    image.setAttribute("aria-hidden", "true");
    image.setAttribute("focusable", "false");
    const use = doc.createElementNS(image.namespaceURI, "use");
    use.setAttribute("href", emojiSheetHref(id));
    use.addEventListener("load", loaded, { once: true });
    image.append(use);
    return image;
}

function loadEmojiArt(target: HTMLElement) {
    const id = Number(target.dataset.emojiId);
    if (!Number.isInteger(id) || id < 0 || !target.isConnected || target.dataset.emojiRequested === "true") return;
    target.dataset.emojiRequested = "true";
    target.append(svgEmoji(id, () => target.classList.add("emoji-art-loaded"), target.ownerDocument));
}

function observeEmojiArt(target: HTMLElement) {
    if (!("IntersectionObserver" in window)) return;
    if (!emojiArtObserver) {
        emojiArtObserver = new IntersectionObserver(entries => {
            for (const entry of entries) {
                const target = entry.target as HTMLElement;
                if (!target.isConnected) {
                    emojiArtObserver?.unobserve(target);
                    pendingEmojiArt.delete(target);
                } else if (entry.isIntersecting) {
                    emojiArtObserver?.unobserve(target);
                    pendingEmojiArt.delete(target);
                    loadEmojiArt(target);
                }
            }
            if (pendingEmojiArt.size === 0) {
                emojiArtCleanup?.disconnect();
                emojiArtCleanup = undefined;
            }
        });
    }
    if (!emojiArtCleanup) {
        emojiArtCleanup = new MutationObserver(records => {
            for (const record of records)
                for (const removed of record.removedNodes)
                    if (!removed.isConnected) cleanupRemovedEmojiArt(removed);
            if (pendingEmojiArt.size === 0) {
                emojiArtCleanup?.disconnect();
                emojiArtCleanup = undefined;
            }
        });
        emojiArtCleanup.observe(document.documentElement, { childList: true, subtree: true });
    }
    pendingEmojiArt.add(target);
    emojiArtObserver.observe(target);
}

function cleanupRemovedEmojiArt(removed: Node) {
    const cleanup = (target: HTMLElement) => {
        if (!pendingEmojiArt.delete(target)) return;
        emojiArtObserver?.unobserve(target);
    };
    if (removed instanceof HTMLElement && removed.classList.contains("emoji-art")) cleanup(removed);
    if (removed instanceof Element)
        removed.querySelectorAll<HTMLElement>(".emoji-art").forEach(cleanup);
}

function emojiArt(value: string, id: number, observe = true, doc: Document = document): HTMLElement {
    const art = node("span", "emoji-art", doc);
    art.dataset.emojiId = String(id);
    const fallback = node("span", "emoji-art-fallback", doc);
    fallback.textContent = value;
    art.append(fallback);
    if (observe) observeEmojiArt(art);
    return art;
}

export function drawEmoji(host: HTMLElement, value: string, observe = true, doc: Document = host.ownerDocument) {
    const id = idByEmoji.get(value);
    host.replaceChildren(id === undefined ? doc.createTextNode(value) : emojiArt(value, id, observe, doc));
}


const graphemes = typeof Intl.Segmenter === "function" ? new Intl.Segmenter(undefined, { granularity:"grapheme" }) : null;

export function drawMessageEmoji(host: HTMLElement) {
    if ([...host.childNodes].some(child => child.nodeType !== Node.TEXT_NODE)) return;
    if (!graphemes) return;
    const value = host.textContent ?? "";
    const fragment = document.createDocumentFragment();
    let start = 0;
    for (const {segment, index} of graphemes.segment(value)) {
        const id = idByEmoji.get(segment);
        if (id === undefined) continue;
        if (index > start) fragment.append(value.slice(start, index));
        fragment.append(emojiArt(segment, id));
        start = index + segment.length;
    }
    if (!start) return;
    if (start < value.length) fragment.append(value.slice(start));
    host.replaceChildren(fragment);
}

function readRecent(): string[] {
    try {
        const saved: unknown = JSON.parse(localStorage.getItem(recentKey) ?? "[]");
        if (!Array.isArray(saved)) return [];
        return saved.filter((value): value is string => typeof value === "string" && choiceByEmoji.has(value)).slice(0, recentLimit);
    } catch { return []; }
}

function remember(emoji: string) {
    const recent = readRecent().filter(item => item !== emoji);
    recent.unshift(emoji);
    try { localStorage.setItem(recentKey, JSON.stringify(recent.slice(0, recentLimit))); } catch { /* Storage may be disabled. */ }
}

function recentChoices(): Choice[] {
    return readRecent().flatMap(emoji => {
        const choice = choiceByEmoji.get(emoji);
        return choice ? [{ ...choice, group: "Недавние" }] : [];
    });
}

export type PickerAnchor = HTMLElement | {x:number; y:number; host?: HTMLElement};

let current: HTMLDialogElement | undefined;
let selectedTab = 0;
export let activeGifs: ReturnType<typeof mountGifs> | undefined;

export function closePicker() {
    current?.close();
}

export function openPicker(anchor: PickerAnchor, onPick: (emoji:string)=>void, gifs?: GifActions) {
    if (current?.open) return closePicker();
    const anchorElement = "ownerDocument" in anchor ? anchor : undefined;
    const owner = "ownerDocument" in anchor ? anchor : anchor.host;
    const doc = owner?.ownerDocument ?? document;
    const windowRef = doc.defaultView!;
    const dialog = node("dialog", "emoji-picker", doc);
    current = dialog;
    dialog.ariaLabel = gifs ? "Эмодзи и GIF" : "Эмодзи";
    const tabs = node("div", "emoji-tabs", doc);
    tabs.hidden = !gifs;
    tabs.setAttribute("role", "tablist");
    const emojiView = node("section", "emoji-view", doc);
    const panel = node("section", "emoji-gifs", doc);
    panel.tabIndex = -1;
    const search = node("input", "emoji-search", doc);
    search.type = "search";
    search.placeholder = search.ariaLabel = "Найти эмодзи";
    search.autocomplete = "off";
    const grid = node("div", "emoji-grid", doc);
    grid.tabIndex = 0;
    const cells = node("div", "emoji-cells", doc);
    const empty = node("p", "emoji-empty", doc);
    empty.textContent = "Эмодзи не найдены";
    grid.append(cells, empty);
    const groups = node("div", "emoji-groups", doc);
    emojiView.append(search, grid, groups);
    dialog.append(tabs, emojiView, panel);
    const mobile = windowRef.matchMedia("(pointer: coarse), (max-width:820px)");
    const viewport = windowRef.visualViewport;
    const recent = recentChoices();
    const catalog = [...recent, ...choices];
    let shown = catalog;
    let columns = 9;
    let cellSize = cell;
    let mounted: typeof activeGifs;
    let selected = gifs ? selectedTab : 0;
    const buttons = new Map<number, HTMLButtonElement>();
    function choose(choice: Choice) {
        remember(choice.emoji);
        dialog.close();
        onPick(choice.emoji);
    }

    function position() {
        if (!dialog.open) return;
        if (anchorElement && (!anchorElement.isConnected || anchorElement.ownerDocument !== doc)) {
            dialog.close();
            return;
        }
        const zoom = Number(doc.documentElement.style.zoom) || 1;
        const mobileLayout = mobile.matches;
        const left = viewport?.offsetLeft ?? 0;
        const top = viewport?.offsetTop ?? 0;
        const rect = anchorElement?.getBoundingClientRect();
        const point = rect ? {x:rect.right, y:rect.top - 8 * zoom} : anchor as {x:number; y:number};
        const box = pickerGeometry((viewport?.width ?? windowRef.innerWidth) / zoom, (viewport?.height ?? windowRef.innerHeight) / zoom,
            shown.length, !!gifs, {x:(point.x - left) / zoom, y:(point.y - top) / zoom}, !!rect, mobileLayout,
            popupInsets(dialog,zoom));
        cellSize = mobileLayout ? mobileCell : cell;
        columns = box.columns;
        Object.assign(dialog.style, {width:box.width+"px", height:box.height+"px",
            left:(box.x + left / zoom)+"px", top:(box.y + top / zoom)+"px"});
        cells.style.height = box.rows * cellSize + "px";
        groups.style.width = mobileLayout ? box.columns * cellSize + "px" : "";
        paint();
    }
    function paint() {
        if (!grid.clientHeight || !dialog.open) return;
        const {first, end} = visibleCells(grid.scrollTop, grid.clientHeight, columns, shown.length, cellSize);
        for (const [index, button] of buttons) {
            if (index >= first && index < end) continue;
            if (doc.activeElement === button) grid.focus({preventScroll:true});
            button.remove();
            buttons.delete(index);
        }
        let next: ChildNode | null = null;
        for (let index = end - 1; index >= first; --index) {
            let button = buttons.get(index);
            if (!button) {
                const choice = shown[index];
                button = node("button", "emoji-choice", doc);
                button.type = "button";
                button.dataset.index = String(index);
                button.title = button.ariaLabel = choice.name;
                button.onclick = () => choose(choice);
                drawEmoji(button, choice.emoji, false, doc);
                cells.insertBefore(button, next);
                const art = button.querySelector<HTMLElement>(".emoji-art");
                if (art) loadEmojiArt(art);
                buttons.set(index, button);
            }
            button.style.left = (index % columns) * cellSize + "px";
            button.style.top = Math.floor(index / columns) * cellSize + "px";
            next = button;
        }
    }
    function focusCell(index: number) {
        if (index < 0 || index >= shown.length) return;
        const top = Math.floor(index / columns) * cellSize;
        if (top < grid.scrollTop) grid.scrollTop = top;
        if (top + cellSize > grid.scrollTop + grid.clientHeight) grid.scrollTop = top + cellSize - grid.clientHeight;
        paint();
        buttons.get(index)?.focus({preventScroll:true});
    }
    function filter() {
        const query = search.value.trim().toLocaleLowerCase();
        shown = query ? choices.filter(choice => choice.name.toLocaleLowerCase().includes(query)) : catalog;
        buttons.clear();
        cells.replaceChildren();
        empty.hidden = !!shown.length;
        groups.style.visibility = query ? "hidden" : "visible";
        grid.scrollTop = 0;
        position();
    }
    search.oninput = filter;
    search.onkeydown = event => {
        if (event.isComposing) return;
        if (event.key === "Enter") {
            event.preventDefault();
            if (shown[0]) choose(shown[0]);
        } else if (event.key === "ArrowDown") {
            event.preventDefault();
            focusCell(0);
        }
    };
    grid.onkeydown = event => {
        const index = event.target instanceof windowRef.HTMLButtonElement ? Number(event.target.dataset.index) : -1;
        const delta = event.key === "ArrowUp" ? -columns : event.key === "ArrowDown" ? columns :
            event.key === "ArrowLeft" ? -1 : event.key === "ArrowRight" ? 1 : 0;
        if (!delta) return;
        event.preventDefault();
        if (index < 0) focusCell(Math.floor(grid.scrollTop / cellSize) * columns);
        else if (index + delta < 0 && event.key === "ArrowUp") search.focus();
        else focusCell(index + delta);
    };
    grid.addEventListener("scroll", paint, {passive:true});
    // Only visible cells exist. CSS snap points would stop a long flick or
    // a category jump at the edge of that small window.
    grid.addEventListener("scrollend", () => {
        if (mobile.matches) grid.scrollTop = Math.round(grid.scrollTop / cellSize) * cellSize;
    });
    catalog.forEach((choice, index) => {
        if (choice.group === catalog[index - 1]?.group) return;
        const group = node("button", "emoji-group", doc);
        group.type = "button";
        group.title = group.ariaLabel = choice.group;
        drawEmoji(group, choice.emoji, false, doc);
        const art = group.querySelector<HTMLElement>(".emoji-art");
        if (art) loadEmojiArt(art);
        group.onclick = () => {
            grid.scrollTop = Math.floor(index / columns) * cellSize;
            paint();
        };
        groups.append(group);
    });
    function setTab(index: number) {
        if (index === selected && dialog.dataset.tab) return;
        selected = index;
        if (gifs) selectedTab = index;
        dialog.dataset.tab = index ? "gifs" : "emoji";
        emojiView.hidden = !!index;
        panel.hidden = !index;
        for (const [i, tab] of [...tabs.children].entries()) {
            tab.setAttribute("aria-selected", String(index === i));
            tab.setAttribute("tabindex", index === i ? "0" : "-1");
        }
        if (index && gifs) {
            mounted = activeGifs = mountGifs(panel, dialog, gifs);
            mounted.focusGrid();
            gifs.action("gifs");
        } else {
            unmountGifs();
            paint();
            if (dialog.open) (mobile.matches ? grid : search).focus({preventScroll:true});
        }
    }
    function unmountGifs() {
        if (activeGifs === mounted) activeGifs = undefined;
        mounted?.dispose();
        mounted = undefined;
    }
    if (gifs) {
        for (const [index, label] of ["Эмодзи", "GIF"].entries()) {
            const tab = node("button", "emoji-tab", doc);
            const section = index ? panel : emojiView;
            tab.type = "button";
            tab.textContent = label;
            tab.id = index ? "emoji-tab-gifs" : "emoji-tab-emoji";
            section.id = index ? "emoji-gifs" : "emoji-view";
            tab.setAttribute("role", "tab");
            tab.setAttribute("aria-controls", section.id);
            section.setAttribute("role", "tabpanel");
            section.setAttribute("aria-labelledby", tab.id);
            tab.onclick = () => setTab(index);
            tabs.append(tab);
        }
        tabs.onkeydown = event => {
            if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
            event.preventDefault();
            setTab(1 - selected);
        };
    }
    dialog.onkeydown = event => {
        if (event.key !== "Escape") return;
        event.preventDefault();
        event.stopPropagation();
        dialog.close();
    };
    dialog.onpointerdown = event => {
        if (event.target !== dialog) return;
        const r = dialog.getBoundingClientRect();
        if (event.clientX < r.left || event.clientX > r.right || event.clientY < r.top || event.clientY > r.bottom)
            dialog.close();
    };
    const chatPane = owner?.closest("#chat-pane");
    const closeOnHostChange = () => dialog.close();
    dialog.onclose = () => {
        if (current === dialog) current = undefined;
        if (activeGifs === mounted) activeGifs = undefined;
        viewport?.removeEventListener("resize", position);
        viewport?.removeEventListener("scroll", position);
        windowRef.removeEventListener("resize", position);
        chatPane?.removeEventListener("driscord-chat-host", closeOnHostChange);
        const finish = () => { unmountGifs(); dialog.remove(); };
        const transitions = dialog.getAnimations().filter(a => a.constructor.name === "CSSTransition");
        if (!transitions.length) finish();
        else void Promise.allSettled(transitions.map(a => a.finished)).then(finish);
    };
    viewport?.addEventListener("resize", position);
    viewport?.addEventListener("scroll", position);
    windowRef.addEventListener("resize", position);
    chatPane?.addEventListener("driscord-chat-host", closeOnHostChange);
    (mobile.matches ? grid : search).autofocus = true;
    doc.body.append(dialog);
    dialog.showModal();
    setTab(gifs ? selectedTab : 0);
    filter();
}
