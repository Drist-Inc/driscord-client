import type {SpaceMap, SpaceMotion, SpaceOccupant} from "../space.js";

export type AvatarMotion = {movement: SpaceMotion; from: number; to: number; start: number};

type Position = {x: number; y: number; floor: number; elevation: number};

// Separate stacking context above all floors. Equal depths use the same
// numeric user ID and kind ordering as SpaceView, independent of arrival.
export function avatarPopups(layer: HTMLElement) {
    const active = new Map<string, Map<string, {node: HTMLElement; timer: number}>>();

    function remove(id: string) {
        const entries = active.get(id);
        if (!entries) return;
        for (const {node, timer} of entries.values()) {
            window.clearTimeout(timer);
            node.remove();
        }
        active.delete(id);
    }

    function show(id: string, kind: string, node: HTMLElement, durationMs: number) {
        let entries = active.get(id);
        if (!entries) active.set(id, entries = new Map());
        const old = entries.get(kind);
        if (old) {
            window.clearTimeout(old.timer);
            old.node.remove();
        }
        const actor = BigInt(id);
        const next = Array.from(layer.children).find(child => {
            const data = (child as HTMLElement).dataset;
            const other = BigInt(data.userId!);
            return other > actor || (other === actor && data.kind! > kind);
        });
        node.dataset.userId = id;
        node.dataset.kind = kind;
        node.style.opacity = "0";
        node.classList.add("space-avatar-popup");
        layer.insertBefore(node, next ?? null);
        const timer = window.setTimeout(() => {
            node.remove();
            entries.delete(kind);
            if (!entries.size) active.delete(id);
        }, durationMs);
        entries.set(kind, {node, timer});
    }

    function position(id: string, x: number, y: number, depth: number, opacity: number) {
        const entries = active.get(id);
        if (!entries) return;
        for (const {node} of entries.values()) {
            node.style.left = x + "px";
            node.style.top = y + "px";
            node.style.zIndex = String(depth);
            node.style.opacity = String(opacity);
        }
    }

    function streaming(id: string, value: boolean) {
        const entries = active.get(id);
        if (entries) for (const {node} of entries.values()) node.style.marginTop = value ? "-27px" : "";
    }

    return {show, position, streaming,
        retain(cells: AvatarPositions["cells"]) {
            for (const id of active.keys()) if (!cells.has(id)) remove(id);
        },
        clear() { for (const id of active.keys()) remove(id); }};
}

// Keep occupancy independent of visible floor layers. A jump can start or
// finish two floors away, beyond the range of the adjacent floor previews.
export class AvatarPositions {
    readonly cells = new Map<string, Position>();
    readonly motions = new Map<string, AvatarMotion>();

    clear() {
        this.cells.clear();
        this.motions.clear();
    }

    update(people: SpaceOccupant[], maps: SpaceMap[], movement: SpaceMotion | null | undefined, now: number) {
        const present = new Set<string>();
        for (const {id, x, y, floor} of people) {
            const map = maps.find(entry => entry.floor === floor);
            if (!map || x < map.originX || y < map.originY ||
                x >= map.originX + map.width || y >= map.originY + map.height) continue;
            present.add(id);
            const elevation = map.tiles[(y - map.originY) * map.width + x - map.originX]?.elevation ?? 0;
            const previous = this.cells.get(id);
            const active = this.motions.get(id)?.movement;
            const matches = movement?.id === id && movement.toX === x && movement.toY === y && movement.toFloor === floor;
            if (matches && movement.kind !== "teleport" && movement.duration > 0 &&
                    previous?.floor === movement.fromFloor && previous.x === movement.fromX && previous.y === movement.fromY &&
                    maps.some(entry => entry.floor === movement.fromFloor)) {
                this.motions.set(id, {movement, from: previous.elevation, to: elevation, start: now});
            } else if (active && (active.toX !== x || active.toY !== y || active.toFloor !== floor ||
                    !maps.some(entry => entry.floor === active.fromFloor) || (matches && movement.kind === "teleport"))) {
                this.motions.delete(id);
            }
            this.cells.set(id, {x, y, floor, elevation});
        }
        for (const id of this.cells.keys()) {
            if (present.has(id)) continue;
            this.cells.delete(id);
            this.motions.delete(id);
        }
    }
}

// The browser owns the frame clock. The shared motion model samples the route.
export function avatarFrame(track: AvatarMotion, now: number, startZ: number, targetZ: number) {
    const {movement, from, to, start} = track;
    return movement.sample(movement, from, to, movement.duration > 0 ? (now-start)/movement.duration : 1, startZ, targetZ);
}

// SpaceView has two independent NumberAnimations. Re-rendering a snapshot
// must not restart either one. A new target starts at the last displayed value.
export class FloorPosition {
    value = 0;
    target = 0;
    private from = 0;
    private start = 0;
    private duration = 0;

    get running() { return this.duration > 0; }
    get blocksInput() { return Math.abs(this.value - this.target) >= .001; }

    move(target: number, now: number, duration: number) {
        if (duration > 0 && this.target === target) return;
        this.target = target;
        this.from = this.value;
        this.start = now;
        this.duration = duration > 0 && this.from !== target ? duration : 0;
        if (!this.running) this.value = target;
    }

    advance(now: number) {
        if (!this.running) return;
        const t = Math.max(0, (now - this.start) / this.duration);
        if (t >= 1) {
            this.duration = 0;
            this.value = this.target;
            return;
        }
        const eased = t < .5 ? 4 * t ** 3 : 1 - (-2 * t + 2) ** 3 / 2;
        this.value = this.from + (this.target - this.from) * eased;
    }
}
