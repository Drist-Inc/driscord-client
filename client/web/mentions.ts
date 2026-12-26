import type { UserSummary } from "./driscord_web.js";
import { button, face, text } from "./conversation.js";

type MentionSpan = { start: number; end: number; wire: string; display: string };
type MentionState = { value: string; spans: MentionSpan[] };
type MentionCandidate = UserSummary & { role?: boolean; color?: string };

function mentionStart(value: string): number {
    let start = -1;
    let boundary = true;
    for (let index = 0; index < value.length; ++index) {
        const character = value[index];
        if (character === "@" && boundary) start = index;
        if (character === "\n") start = -1;
        boundary = /\s|[([{]/u.test(character);
    }
    return start;
}

function username(user: MentionCandidate): string {
    const value = user.username || user.name;
    return user.role ? value.replace(/^@/, "") : value;
}

function copySpans(spans: MentionSpan[]): MentionSpan[] {
    return spans.map(span => ({ ...span }));
}

export function mountMentions(input: HTMLTextAreaElement, candidates: () => UserSummary[]) {
    const popup = input.ownerDocument.createElement("div");
    popup.className = "web-mention-popup";
    popup.id = `web-mention-popup-${Math.random().toString(36).slice(2)}`;
    popup.setAttribute("role", "listbox");
    popup.setAttribute("aria-label", "Упоминания");
    popup.popover = "manual";
    input.ownerDocument.body.append(popup);
    input.setAttribute("aria-controls", popup.id);
    input.setAttribute("aria-autocomplete", "list");

    let spans: MentionSpan[] = [];
    let current: MentionCandidate[] = [];
    let index = 0;
    let dismissed = false;
    let composing = false;
    let tracked = input.value;
    let history: MentionState[] = [{ value: tracked, spans: [] }];
    let historyIndex = 0;
    let mobileLayout = input.ownerDocument.defaultView!.matchMedia("(pointer: coarse), (max-width:820px)");
    let boundWindow = input.ownerDocument.defaultView!;

    function syncDocument() {
        const doc = input.ownerDocument;
        if (popup.ownerDocument !== doc) {
            if (popup.matches(":popover-open")) popup.hidePopover();
            doc.body.append(popup);
            mobileLayout = doc.defaultView!.matchMedia("(pointer: coarse), (max-width:820px)");
        }
        const view = doc.defaultView!;
        if (boundWindow !== view) {
            boundWindow.removeEventListener("resize", positionPopup);
            boundWindow.removeEventListener("scroll", positionPopup, true);
            boundWindow = view;
            boundWindow.addEventListener("resize", positionPopup);
            boundWindow.addEventListener("scroll", positionPopup, true);
        }
    }
    input.closest("#chat-pane")?.addEventListener("driscord-chat-host", () => {
        syncDocument();
        render();
    });

    function currentMention(): { start: number; cursor: number; query: string } | undefined {
        if (composing || input.selectionStart !== input.selectionEnd) return;
        const cursor = input.selectionStart;
        if (spans.some(span => cursor > span.start && cursor <= span.end)) return;
        const start = mentionStart(input.value.slice(0, cursor));
        if (start < 0 || Array.from(input.value.slice(start + 1, cursor)).length > 64) return;
        return { start, cursor, query: input.value.slice(start + 1, cursor) };
    }

    // ChatInput.qml anchors mobile choices above the whole row, including replies and uploads.
    const composer = input.closest<HTMLElement>("#composer") ?? input;
    const resize = new ResizeObserver(positionPopup);
    resize.observe(composer);
    resize.observe(input);

    function positionPopup() {
        syncDocument();
        if (!input.isConnected) {
            if (popup.matches(":popover-open")) popup.hidePopover();
            return;
        }
        if (!popup.matches(":popover-open")) return;
        const doc = input.ownerDocument;
        const view = doc.defaultView!;
        const zoom = Number(doc.documentElement.style.zoom)||1;
        const anchor = mobileLayout.matches ? composer : input;
        const rect = anchor.getBoundingClientRect();
        const width = Math.max(0, Math.min(rect.width, mobileLayout.matches ? 440 * zoom : rect.width,
            view.innerWidth - 16));
        const left = Math.max(8, Math.min(rect.left + (rect.width - width) / 2, view.innerWidth - width - 8));
        popup.style.left = `${left/zoom}px`;
        popup.style.width = `${width/zoom}px`;
        // The surface scales on entry. Position it using the final, unscaled height.
        const height = popup.offsetHeight * zoom;
        const gap = 8 * zoom;
        const above = rect.top - height - gap;
        popup.style.top = `${(above >= 8 ? above : Math.min(view.innerHeight - height - 8, rect.bottom + gap))/zoom}px`;
    }

    function remember() {
        const next = history.slice(0, historyIndex + 1);
        const state = { value: input.value, spans: copySpans(spans) };
        if (next.length && next[next.length - 1].value === state.value)
            next[next.length - 1] = state;
        else
            next.push(state);
        history = next.slice(-100);
        historyIndex = history.length - 1;
    }

    function restoreHistory(direction: -1 | 1): boolean {
        for (let cursor = historyIndex + direction; cursor >= 0 && cursor < history.length; cursor += direction) {
            if (history[cursor].value !== input.value) continue;
            historyIndex = cursor;
            spans = copySpans(history[cursor].spans);
            return true;
        }
        return false;
    }

    function trackText(inputType = "") {
        const previous = tracked;
        const value = input.value;
        let start = 0;
        while (start < previous.length && start < value.length && previous[start] === value[start]) ++start;
        let oldEnd = previous.length;
        let newEnd = value.length;
        while (oldEnd > start && newEnd > start && previous[oldEnd - 1] === value[newEnd - 1]) {
            --oldEnd;
            --newEnd;
        }
        const shift = newEnd - oldEnd;
        spans = spans.flatMap(span => {
            if (oldEnd <= span.start)
                return [{ ...span, start: span.start + shift, end: span.end + shift }];
            if (start >= span.end) return [span];
            return [];
        });
        tracked = value;
        if (inputType === "historyUndo") restoreHistory(-1);
        else if (inputType === "historyRedo") restoreHistory(1);
        else remember();
    }

    function render() {
        syncDocument();
        const active = currentMention();
        current = active ? (candidates() as MentionCandidate[]).filter(user => username(user).toLowerCase().startsWith(active.query.toLowerCase())) : [];
        if (!input.isConnected || !active || dismissed || current.length === 0 || input.ownerDocument.activeElement !== input) {
            if (popup.matches(":popover-open")) popup.hidePopover();
            input.removeAttribute("aria-activedescendant");
            input.setAttribute("aria-expanded", "false");
            return;
        }
        index = Math.min(index, current.length - 1);
        if (!popup.matches(":popover-open")) popup.showPopover();
        popup.replaceChildren(...current.map((user, itemIndex) => {
            const label = user.name || username(user);
            const handle = username(user);
            const option = button(`${label}, @${handle}`, () => choose(itemIndex));
            option.className = "web-mention-option";
            option.id = `${popup.id}-option-${itemIndex}`;
            option.setAttribute("role", "option");
            option.setAttribute("aria-selected", String(itemIndex === index));
            option.dataset.role = String(user.role === true);
            const avatar = face(label, user.avatar);
            avatar.classList.add("web-mention-avatar");
            const identity = popup.ownerDocument.createElement("span");
            identity.className = "web-mention-identity";
            identity.append(text("strong", label), text("small", `@${handle}`));
            option.replaceChildren(avatar, identity);
            option.addEventListener("pointerdown", event => event.preventDefault());
            return option;
        }));
        input.setAttribute("aria-expanded", "true");
        input.setAttribute("aria-activedescendant", `${popup.id}-option-${index}`);
        popup.querySelectorAll<HTMLElement>(".web-mention-option")[index]?.scrollIntoView({ block: "nearest" });
        positionPopup();
    }

    function choose(choiceIndex: number) {
        const active = currentMention();
        const choice = current[choiceIndex];
        if (!active || !choice) return;
        const handle = username(choice);
        const display = `@${handle}`;
        const wire = choice.role ? `<@&${choice.id}>` : `<@${choice.id}>`;
        input.setRangeText(`${display} `, active.start, active.cursor, "end");
        trackText();
        spans.push({ start: active.start, end: active.start + display.length, wire, display });
        spans.sort((left, right) => left.start - right.start);
        remember();
        input.dispatchEvent(new input.ownerDocument.defaultView!.Event("input", { bubbles: true }));
        dismissed = true;
        input.focus();
        render();
    }

    function onKeyDown(event: KeyboardEvent) {
        if (event.isComposing || dismissed || current.length === 0) return;
        if (event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
        if (event.key === "ArrowDown" || event.key === "ArrowUp") {
            event.preventDefault();
            event.stopPropagation();
            index = (index + (event.key === "ArrowDown" ? 1 : -1) + current.length) % current.length;
            render();
        } else if (event.key === "Enter" || event.key === "Tab") {
            event.preventDefault();
            event.stopPropagation();
            choose(index);
        } else if (event.key === "Escape") {
            event.preventDefault();
            event.stopPropagation();
            dismissed = true;
            render();
        }
    }

    input.addEventListener("keydown", onKeyDown, true);
    input.addEventListener("input", event => {
        dismissed = false;
        trackText((event as InputEvent).inputType);
        index = 0;
        render();
    }, true);
    input.addEventListener("click", render);
    input.addEventListener("keyup", render);
    input.addEventListener("select", render);
    input.addEventListener("focus", render);
    input.addEventListener("blur", render);
    input.addEventListener("compositionstart", () => { composing = true; render(); });
    input.addEventListener("compositionend", () => { composing = false; render(); });
    boundWindow.addEventListener("resize", positionPopup);
    boundWindow.addEventListener("scroll", positionPopup, true);

    function serialize(): string {
        let result = "";
        let position = 0;
        for (const span of spans) {
            if (span.start < position || input.value.slice(span.start, span.end) !== span.display) continue;
            result += input.value.slice(position, span.start) + span.wire;
            position = span.end;
        }
        return result + input.value.slice(position);
    }

    function reset() {
        spans = [];
        tracked = input.value;
        dismissed = true;
        index = 0;
        history = [{ value: tracked, spans: [] }];
        historyIndex = 0;
        render();
    }

    function load(value: string) {
        const users = candidates() as MentionCandidate[];
        const foundSpans: MentionSpan[] = [];
        const pattern = /<@(&?)(\d+)>/g;
        let visible = "";
        let position = 0;
        for (const match of value.matchAll(pattern)) {
            const wire = match[0];
            const role = match[1] === "&";
            const user = users.find(candidate => candidate.id === match[2] && !!candidate.role === role);
            visible += value.slice(position, match.index);
            if (!user) {
                visible += wire;
            } else {
                const display = `@${username(user)}`;
                const start = visible.length;
                visible += display;
                foundSpans.push({ start, end: visible.length, wire, display });
            }
            position = match.index + wire.length;
        }
        visible += value.slice(position);
        input.value = visible;
        input.setSelectionRange(visible.length, visible.length);
        spans = foundSpans;
        tracked = visible;
        dismissed = false;
        index = 0;
        history = [{ value: visible, spans: copySpans(spans) }];
        historyIndex = 0;
        input.dispatchEvent(new input.ownerDocument.defaultView!.Event("input", { bubbles: true }));
        render();
    }

    render();
    function refresh() {
        if (!dismissed && input.ownerDocument.activeElement === input && currentMention()) render();
    }

    return { serialize, reset, load, refresh };
}
