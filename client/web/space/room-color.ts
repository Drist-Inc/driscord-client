import type {Hsv} from "../ui/color-selection.js";

// SpaceRoomColorPicker.qml mixes three vertices: hue, white and black.
export function roomColorAt(hue: number, x: number, y: number, width: number, height: number): Hsv {
    const clamp = (n: number) => Math.max(0, Math.min(1, n));
    const t = clamp(y / height);
    const huePart = 1 - t;
    const left = width * huePart / 2;
    const whitePart = t * (1 - clamp((x - left) / Math.max(1, width * t)));
    const value = huePart + whitePart;
    return {hue, saturation:value > 0 ? huePart / value : 0, value};
}

export function roomColorMarker({saturation, value}: Hsv) {
    const huePart = saturation * value;
    const whitePart = value * (1 - saturation);
    return {x:1 - whitePart - huePart / 2, y:1 - huePart};
}

export function roomTriangle(onPick: (x: number, y: number, width: number, height: number) => void) {
    const element = document.createElement("div");
    element.className = "space-color-triangle";
    element.tabIndex = 0;
    element.setAttribute("role", "slider");
    element.ariaLabel = "Насыщенность и яркость цвета";
    element.setAttribute("aria-valuemin", "0");
    element.setAttribute("aria-valuemax", "1");
    const canvas = document.createElement("canvas");
    const marker = document.createElement("span");
    marker.className = "space-color-marker";
    element.append(canvas, marker);
    const pick = (event: PointerEvent) => {
        const rect = element.getBoundingClientRect();
        if (rect.width && rect.height) onPick(event.clientX - rect.left, event.clientY - rect.top, rect.width, rect.height);
    };
    element.onpointerdown = event => {
        if (event.button !== 0) return;
        element.setPointerCapture(event.pointerId);
        element.focus({preventScroll:true});
        pick(event);
    };
    element.onpointermove = event => {
        if (element.hasPointerCapture(event.pointerId)) pick(event);
    };

    let hueColor = "";
    let paintedColor = "";
    const paint = () => {
        const ratio = window.devicePixelRatio || 1;
        const width = Math.round(element.clientWidth * ratio);
        const height = Math.round(element.clientHeight * ratio);
        if (!width || !height || !hueColor) return;
        if (canvas.width === width && canvas.height === height && paintedColor === hueColor) return;
        const painter = canvas.getContext("2d");
        if (!painter) return;
        if (canvas.width !== width || canvas.height !== height) {
            canvas.width = width;
            canvas.height = height;
        } else {
            painter.clearRect(0, 0, width, height);
        }
        paintedColor = hueColor;
        const channels = [1, 3, 5].map(i => Number.parseInt(hueColor.slice(i, i + 2), 16));
        // Paint whole device pixels to avoid seams at fractional Windows scaling.
        for (let y = 0; y < height; ++y) {
            const t = y / height;
            const left = width * (1 - t) / 2;
            const gradient = painter.createLinearGradient(left, 0, width - left, 0);
            const rgb = (white: number) => "rgb(" + channels.map(c => Math.round(c * (1 - t) + white)).join(",") + ")";
            gradient.addColorStop(0, rgb(255 * t));
            gradient.addColorStop(1, rgb(0));
            painter.fillStyle = gradient;
            painter.fillRect(left, y, Math.max(1, width * t), 1);
        }
    };
    const observer = new ResizeObserver(paint);
    observer.observe(element);
    return {
        element,
        update(picked: Hsv, color: string, hue: string) {
            const {x, y} = roomColorMarker(picked);
            marker.style.left = x * 100 + "%";
            marker.style.top = y * 100 + "%";
            marker.style.backgroundColor = color;
            element.setAttribute("aria-valuenow", String(picked.value));
            element.setAttribute("aria-valuetext", color);
            if (hueColor !== hue) {
                hueColor = hue;
                paint();
            }
        },
        disconnect: () => observer.disconnect(),
    };
}
