import type {SpaceRoom, SpaceState} from "../space.js";

// The web service reports its phase and resource transfers separately.
export function editorControls(state: SpaceState) {
    const editor = state.editor;
    const busy = (state.phase !== "ready" && !editor?.editingDuringSave) || !!editor?.resourcesBusy;
    const enabled = !!editor?.enabled && !busy;
    return {
        busy,
        history: enabled,
        save: enabled && state.phase === "ready" && editor.dirty && (editor.canEdit || editor.canManageRooms),
        section: enabled,
    };
}

export function roomFieldsChanged(room: SpaceRoom | undefined, name: string, voice: boolean, color: number, opacity: number) {
    return !!room && (room.name !== name || (room.voice ?? false) !== voice ||
        (room.color ?? 0x5865f2) !== color || (room.fillOpacity ?? 20) !== opacity);
}

// SpaceEditSession reports edits after a draft has actually changed. Presence
// updates and repeated snapshots must leave the last status alone.
export function roomEditStatus(before: SpaceState, after: SpaceState): string | undefined {
    const prev = before.editor, next = after.editor;
    if (!prev?.enabled || !next?.enabled || before.channel !== after.channel) return "";
    if (!prev.canRedo && next.canRedo) return "Изменение отменено.";
    if (next.pendingRoomDeletions > prev.pendingRoomDeletions)
        return "Комната удалена. Вложенные комнаты остались в окружающей её комнате.";
    if (next.pendingRoomDeletions < prev.pendingRoomDeletions) return "";
    if (after.rooms.length > before.rooms.length) return "Комната создана. Настройте её правила на панели «Комнаты».";
    if (next.connections.length !== prev.connections.length)
        return next.connections.length > prev.connections.length ? "Видеоподключение добавлено." : "Видеоподключение удалено.";
    if (next.connections.some((item, i) => item.monitors.join() !== prev.connections[i].monitors.join()))
        return "Подключение монитора обновлено.";
    const room = after.rooms.find(item => item.id === next.selectedRoom);
    if (room && roomFieldsChanged(before.rooms.find(item => item.id === room.id), room.name,
        room.voice ?? false, room.color ?? 0x5865f2, room.fillOpacity ?? 20))
        return "Правила комнаты обновлены. Голосовой чат доступен только в этой комнате.";
}

// SpaceEditor.ToolSpin and SpaceObjectCard use Qt Quick Controls.Basic SpinBox.
export function toolSpin(label: string, value: number, min: number, max: number, update: (next: number) => void) {
    const control = document.createElement("div");
    control.className = "space-spin";
    const input = document.createElement("input");
    Object.assign(input, {type: "number", min, max, step: 1, value});
    input.ariaLabel = label;
    const step = (direction: number) => {
        const button = document.createElement("button");
        button.type = "button";
        button.ariaLabel = (direction > 0 ? "Увеличить, " : "Уменьшить, ") + label;
        button.textContent = direction > 0 ? "+" : "−";
        button.tabIndex = -1;
        let timer: number | undefined;
        let repeated = false;
        const stop = () => window.clearTimeout(timer);
        const repeat = () => {
            if (!button.isConnected || button.disabled || !button.matches(":active")) return;
            repeated = true;
            commit(value + direction);
            timer = window.setTimeout(repeat, 100);
        };
        button.onpointerdown = event => {
            if (event.button !== 0) return;
            repeated = false;
            commit(input.valueAsNumber);
            input.focus({preventScroll: true});
            button.setPointerCapture(event.pointerId);
            timer = window.setTimeout(repeat, 300);
        };
        button.onmousedown = event => event.preventDefault();
        button.onlostpointercapture = button.onpointercancel = button.onpointerup = stop;
        button.onclick = event => {
            if (!repeated || !event.detail) commit(value + direction);
        };
        return button;
    };
    const down = step(-1);
    const up = step(1);
    function commit(next: number) {
        if (!Number.isInteger(next)) next = value;
        next = Math.min(max, Math.max(min, next));
        input.valueAsNumber = next;
        down.disabled = next === min;
        up.disabled = next === max;
        if (next !== value) update(value = next);
    }
    input.onchange = () => commit(input.valueAsNumber);
    input.onkeydown = event => {
        if (event.key === "Enter") commit(input.valueAsNumber);
        else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
            const base = input.validity.valid && input.value ? input.valueAsNumber : value;
            commit(base + (event.key === "ArrowUp" ? 1 : -1));
        } else return;
        event.preventDefault();
    };
    commit(value);
    control.append(down, input, up);
    return control;
}
