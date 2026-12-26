import {comboBox, type SettingsOption} from "../settings.js";
import type {SpaceConnection, SpaceState} from "../space.js";
import {monitorName} from "./monitor-label.js";

type CachedRender = {signature: string; nodes: Node[]};
const renderCache = new WeakMap<HTMLElement, CachedRender>();

const make = <K extends keyof HTMLElementTagNameMap>(tag: K, className = "") => {
    const element = document.createElement(tag);
    element.className = className;
    return element;
};

function connectionName(connection: SpaceConnection, nameOf: (userId: string) => string) {
    if (connection.source === "activity") return "Активность";
    if (connection.source === "user") {
        const name = nameOf(connection.userId) || connection.userId;
        return `Трансляция пользователя ${name}`;
    }
    return "Любое видео";
}

export function renderConnections(
    list: HTMLElement,
    state: SpaceState,
    roomId: number,
    allowed: boolean,
    nameOf: (userId: string) => string,
    iconButton: (icon: string, label: string) => HTMLButtonElement,
    action: (name: string, id?: string, text?: string) => void,
): void {
    const editor = state.editor;
    const connections = editor?.connections.filter(connection => connection.room === roomId) ?? [];
    const signature = JSON.stringify({
        roomId,
        allowed,
        connections: editor?.connections.map(connection => [
            connection.id,
            connection.room,
            connection.source,
            connection.userId,
            connection.source === "user" ? nameOf(connection.userId) : "",
            connection.monitors,
        ]),
        monitors: editor?.monitors,
        monitorDetails: editor?.monitorDetails,
        rooms: state.rooms.map(room => [room.id, room.name]),
    });
    const previous = renderCache.get(list);
    if (previous?.signature === signature && previous.nodes.length === list.childNodes.length &&
        previous.nodes.every((node, index) => list.childNodes[index] === node)) return;

    list.replaceChildren();
    if (!editor) {
        renderCache.set(list, {signature, nodes: []});
        return;
    }

    for (const connection of connections) {
        const row = make("div", "space-connection");
        const heading = make("div", "space-inline");
        const title = make("span");
        title.textContent = `${connectionName(connection, nameOf)} - #${connection.id}`;
        const removeConnection = iconButton("trash", "Удалить подключение");
        removeConnection.disabled = !allowed;
        removeConnection.onclick = () => action("space.edit.connectionRemove", String(connection.id));
        heading.append(title, removeConnection);
        row.append(heading);

        const assigned = editor.monitors.filter(monitor => connection.monitors.includes(monitor));
        if (!assigned.length) {
            const empty = make("div", "space-help");
            empty.textContent = "Нет подключённых мониторов";
            row.append(empty);
        }

        for (const monitor of assigned) {
            const detail = editor.monitorDetails.find(item => item.id === monitor);
            const monitorRow = make("div", "space-inline");
            const label = make("span");
            const name = monitorName(monitor, detail?.desktop);
            label.textContent = `${name} - этаж ${detail?.floor ?? "?"}`;
            const removeMonitor = iconButton("trash", `Удалить ${name} из подключения`);
            removeMonitor.disabled = !allowed;
            removeMonitor.onclick = () => action("space.edit.connectionMonitor", String(connection.id),
                `${roomId},${monitor},0`);
            monitorRow.append(label, removeMonitor);
            row.append(monitorRow);
        }

        const available = editor.monitors.filter(monitor => !connection.monitors.includes(monitor));
        const options: SettingsOption[] = [{
            id: "0",
            name: available.length ? "Добавить монитор…" : editor.monitors.length ? "Все мониторы добавлены" : "Нет доступных мониторов",
        }, ...available.map(monitor => {
            const detail = editor.monitorDetails.find(item => item.id === monitor);
            const assignment = editor.connections.find(other => other.id !== connection.id && other.monitors.includes(monitor));
            const assignedRoom = assignment && state.rooms.find(room => room.id === assignment.room);
            const moveDescription = assignment
                ? ` - ${assignedRoom?.name ?? `#${assignment.room}`}, подключение №${assignment.id}` : "";
            return {
                id: String(monitor),
                name: `${monitorName(monitor, detail?.desktop)} - этаж ${detail?.floor ?? "?"}${moveDescription}`,
                tooltip: assignment ? "Перемещает монитор из текущего подключения" : "Не назначено",
            };
        })];
        let selectedMonitor = 0;
        const addMonitor = make("button", "space-button primary compact");
        addMonitor.type = "button";
        addMonitor.textContent = "Добавить";
        addMonitor.setAttribute("aria-label", "Добавить выбранный монитор в подключение");

        const picker = comboBox("Добавить монитор в подключение", "0", options, value => {
            selectedMonitor = Number(value);
            addMonitor.disabled = !allowed || selectedMonitor <= 0;
        });
        picker.element.classList.add("space-field");
        picker.trigger.disabled = !allowed || available.length === 0;
        addMonitor.disabled = !allowed || selectedMonitor <= 0;
        addMonitor.onclick = () => {
            if (selectedMonitor <= 0) return;
            const monitor = selectedMonitor;
            selectedMonitor = 0;
            picker.setOptions(options, "0");
            addMonitor.disabled = true;
            action("space.edit.connectionMonitor", String(connection.id), `${roomId},${monitor},1`);
        };

        const controls = make("div", "space-inline");
        controls.append(picker.element, addMonitor);
        row.append(controls);

        if (!editor.monitors.length) {
            const help = make("div", "space-help");
            help.textContent = "Сначала разместите работающий монитор.";
            row.append(help);
        }
        list.append(row);
    }
    renderCache.set(list, {signature, nodes: Array.from(list.childNodes)});
}
