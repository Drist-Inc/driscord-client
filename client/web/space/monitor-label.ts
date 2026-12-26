export type MonitorLabelInfo = {
    monitorId: number;
    name: string;
    room: string;
    assignment: string;
    opacity: number;
    selected: boolean;
};

export function monitorName(id: number, desktop = false) {
    return (desktop ? "Настольный монитор №%1" : "Монитор №%1").replace("%1", String(id));
}

// Keep the label in the monitor's own depth and opacity group. Bounds are
// viewport pixels, the positioned child inherits both map and client zoom.
export function monitorLabel(mark: HTMLElement, bounds: DOMRect, viewport: DOMRect,
                             scale: number, info: MonitorLabelInfo) {
    const label = document.createElement("span");
    label.className = "space-monitor-label";
    label.dataset.monitorId = String(info.monitorId);
    label.style.opacity = String(info.opacity);
    label.style.borderColor = info.selected ? "var(--brand)" : "var(--line)";
    label.style.maxWidth = `${Math.max(1, Math.min(240, viewport.width / scale - 8))}px`;

    const name = document.createElement("span");
    name.className = "space-monitor-label-name";
    name.textContent = info.name;
    const room = document.createElement("span");
    room.className = "space-monitor-label-room";
    room.textContent = info.room ? "Комната: %1".replace("%1", () => info.room) : "Не назначено";
    label.append(name, room);
    if (info.assignment) {
        const assignment = document.createElement("span");
        assignment.className = "space-monitor-label-assignment";
        assignment.textContent = info.assignment;
        label.append(assignment);
    }

    mark.append(label);
    const labelBounds = label.getBoundingClientRect();
    const centered = bounds.left + (bounds.width - labelBounds.width) / 2;
    const left = Math.max(viewport.left + 4 * scale,
        Math.min(centered, viewport.right - labelBounds.width - 4 * scale));
    const top = Math.max(viewport.top + 4 * scale, bounds.top - labelBounds.height - 8 * scale);
    label.style.left = (left - bounds.left) / scale + "px";
    label.style.top = (top - bounds.top) / scale + "px";
}
