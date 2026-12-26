import type {SpaceMap} from "../space.js";

const svgNS = "http://www.w3.org/2000/svg";

export function previewBrush(
    canvas: HTMLElement,
    map: SpaceMap,
    cells: number[],
    project: (map: SpaceMap, x: number, y: number) => {x: number; y: number},
    extension = false,
): void {
    const layer = extension ? "space-extension" : "space-brush-preview";
    canvas.querySelector("." + layer)?.remove();
    const overlay = document.createElementNS(svgNS, "svg");
    overlay.classList.add("space-outline", layer);
    overlay.setAttribute("aria-hidden", "true");
    overlay.style.pointerEvents = "none";

    for (let i=0; i<cells.length; i+=3) {
        const cellX = cells[i], cellY = cells[i+1], elevation = cells[i+2];
        const points = [
            project(map, cellX, cellY),
            project(map, cellX + 1, cellY),
            project(map, cellX + 1, cellY + 1),
            project(map, cellX, cellY + 1),
        ].map(point => `${point.x},${point.y - elevation * 8}`).join(" ");
        const polygon = document.createElementNS(svgNS, "polygon");
        polygon.setAttribute("points", points);
        polygon.setAttribute("fill", extension ? "none" : "var(--brand)");
        polygon.setAttribute("fill-opacity", "0.25");
        polygon.setAttribute("stroke", extension ? "var(--muted)" : "var(--brand)");
        polygon.setAttribute("stroke-width", extension ? "1" : "2");
        overlay.append(polygon);
    }
    canvas.append(overlay);
}
