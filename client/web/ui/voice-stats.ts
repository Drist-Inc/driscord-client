import { latencySummary } from "../calls/latency.js";
import { regionFlag, regionLabel } from "./region.js";

type VoiceStats = {
    rttMs?: number;
    avgRttMs?: number;
    lastRttMs?: number;
    rttHistory?: readonly number[];
    remoteVoiceTracks?: number;
    packetsLost?: number;
    connectionRegion?: string;
    connectionRegionName?: string;
    connectionServerIndex?: number;
    connectionServerName?: string;
    voiceServerRegion?: string;
    voiceServerRegionName?: string;
    screenEncoder?: string;
    screenEncoderHardware?: boolean;
};

const labels = {
    avg: "Средняя задержка", last: "Последняя задержка", tracks: "Входящий звук",
    lost: "Потерянные пакеты", connection: "Регион подключения", room: "Регион комнаты", encoder: "Кодировщик трансляции",
};
type RowKey = keyof typeof labels;

function make<K extends keyof HTMLElementTagNameMap>(tag: K, className: string) {
    const node = document.createElement(tag);
    node.className = className;
    return node;
}

// VoiceStatsPopup.qml. Only the signal button and outside presses toggle the
// non-modal popup. Refreshing metrics must not move focus or reopen the card.
export function mountVoiceStats(button: HTMLButtonElement, options: { onOpenChanged(open: boolean): void }) {
    const popup = make("section", "voice-stats-popup");
    popup.setAttribute("role", "dialog");
    popup.setAttribute("aria-label", "Голосовое соединение");
    popup.setAttribute("aria-modal", "false");
    popup.tabIndex = -1;
    popup.id = "voice-stats-popup";
    popup.hidden = true;
    const title = make("strong", "voice-stats-title");
    title.textContent = "Голосовое соединение";

    const chartCard = make("div", "voice-stats-chart-card");
    const chart = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    chart.classList.add("voice-stats-chart");
    chart.setAttribute("viewBox", "0 0 384 56");
    chart.setAttribute("preserveAspectRatio", "none");
    chart.setAttribute("aria-label", "Голосовое соединение");
    const grid = document.createElementNS(chart.namespaceURI, "g");
    grid.classList.add("voice-stats-grid");
    const axis = document.createElementNS(chart.namespaceURI, "g");
    axis.classList.add("voice-stats-axis");
    const polyline = document.createElementNS(chart.namespaceURI, "polyline");
    polyline.setAttribute("fill", "none");
    polyline.setAttribute("stroke", "currentColor");
    polyline.setAttribute("stroke-width", "2");
    polyline.setAttribute("vector-effect", "non-scaling-stroke");
    chart.append(grid, axis, polyline);
    chartCard.append(chart);

    const rows = make("div", "voice-stats-rows");
    const values = new Map<RowKey, HTMLOutputElement>();
    const valueTexts = new Map<RowKey, Text>();
    const flags = new Map<RowKey, HTMLSpanElement>();
    const rowElements = new Map<RowKey, HTMLDivElement>();
    for (const key of Object.keys(labels) as RowKey[]) {
        const row = make("div", "voice-stats-row");
        row.dataset.stat = key;
        const label = make("span", "voice-stats-label");
        label.textContent = labels[key];
        const output = make("output", "voice-stats-value");
        const valueText = document.createTextNode("-");
        const flag = make("span", "voice-stats-flag");
        flag.setAttribute("aria-hidden", "true");
        output.append(valueText, flag);
        row.append(label, output);
        rows.append(row);
        values.set(key, output);
        valueTexts.set(key, valueText);
        flags.set(key, flag);
        rowElements.set(key, row);
    }
    const divider = make("hr", "voice-stats-divider");
    const hint = make("p", "voice-stats-hint");
    hint.textContent = "При задержке выше 250 мс звук может прерываться. Если проблема не исчезнет, отключитесь и попробуйте снова.";
    const secure = make("p", "voice-stats-secure");
    secure.textContent = "Передача между вами и сервером зашифрована (DTLS-SRTP).";
    popup.append(title, chartCard, rows, divider, hint, secure);
    button.closest("#voice-status")!.append(popup);


    const tooltip = button.title;
    button.setAttribute("aria-haspopup", "dialog");
    button.setAttribute("aria-expanded", "false");
    button.setAttribute("aria-controls", popup.id);
    let samples: number[] = [];
    let connected = !button.disabled;
    if (!connected) button.title = "";
    const scaleLabels = [1, 0.5, 0].map(ratio => {
        const y = 56 * (1 - ratio);
        const line = document.createElementNS(chart.namespaceURI, "line");
        line.setAttribute("x1", "0");
        line.setAttribute("x2", "384");
        line.setAttribute("y1", String(y));
        line.setAttribute("y2", String(y));
        grid.append(line);
        const label = document.createElementNS(chart.namespaceURI, "text");
        label.setAttribute("x", "362");
        label.setAttribute("y", String(y + 8));
        axis.append(label);
        return { ratio, label };
    });

    const set = (key: RowKey, value: string) => { valueTexts.get(key)!.textContent = value; };
    const setFlag = (key: RowKey, value: string) => {
        const flag = flags.get(key)!;
        if (flag.dataset.flag === value) return;
        flag.dataset.flag = value;
        flag.replaceChildren();
        const output = values.get(key)!;
        output.classList.remove("has-flag");
        if (!value) return;
        // The desktop Twemoji sprites are loaded on demand, even on Windows without flag glyphs.
        void import("../emoji.js").then(({drawEmoji}) => {
            if (flag.dataset.flag !== value || !flag.isConnected) return;
            drawEmoji(flag, value);
            if (flag.firstElementChild) output.classList.add("has-flag");
            else flag.replaceChildren();
        }).catch(() => { if (flag.dataset.flag === value) delete flag.dataset.flag; });
    };
    const ms = (value: number) => value < 0 ? "-" : "%1 мс".replace("%1", String(value));
    function update(stats: VoiceStats) {
        if (stats.rttHistory) samples = stats.rttHistory.slice(-60);
        else {
            const rtt = stats.rttMs;
            samples.push(rtt !== undefined && Number.isFinite(rtt) && rtt >= 0 ? Math.round(rtt) : -1);
            if (samples.length > 60) samples.shift();
        }
        const { average, last, maximum, points } = latencySummary(samples);
        for (const { ratio, label } of scaleLabels) label.textContent = String(maximum * ratio);
        polyline.setAttribute("points", points);
        set("avg", ms(stats.avgRttMs ?? average));
        set("last", ms(stats.lastRttMs ?? last));
        set("tracks", String(stats.remoteVoiceTracks ?? 0));
        set("lost", String(stats.packetsLost ?? 0));
        values.get("lost")!.classList.toggle("is-warning", (stats.packetsLost ?? 0) > 0);
        set("connection", regionLabel(stats.connectionRegion, stats.connectionRegionName, stats.connectionServerIndex)
            || stats.connectionServerName || "-");
        setFlag("connection", regionFlag(stats.connectionRegion));
        set("room", regionLabel(stats.voiceServerRegion, stats.voiceServerRegionName) || "-");
        setFlag("room", regionFlag(stats.voiceServerRegion));
        const encoder = stats.screenEncoder?.trim();
        rowElements.get("encoder")!.hidden = !encoder;
        if (encoder) set("encoder", (stats.screenEncoderHardware ? "%1 (аппаратно)" : "%1 (программно)").replace("%1", () => encoder));
    }
    function toggle(open: boolean) {
        if (popup.hidden === !open) return;
        popup.hidden = !open;
        popup.inert = !open;
        button.title = open || !connected ? "" : tooltip;
        button.setAttribute("aria-expanded", String(open));
        options.onOpenChanged(open);
        if (open) popup.focus({ preventScroll: true });
    }
    button.onclick = () => toggle(popup.hidden);
    document.addEventListener("keydown", event => {
        if (popup.hidden || event.defaultPrevented || event.key !== "Escape") return;
        event.preventDefault();
        toggle(false);
        button.focus({ preventScroll: true });
    }, true);
    document.addEventListener("pointerdown", event => {
        if (!popup.hidden && !popup.contains(event.target as Node) && !button.contains(event.target as Node)) toggle(false);
    });
    update({ rttHistory: [] });
    return {
        update,
        setConnected(value: boolean) {
            if (connected === value) return;
            connected = value;
            button.disabled = !value;
            button.title = value ? tooltip : "";
            if (!value) {
                toggle(false);
                update({ rttHistory: [] });
            }
        },
    };
}
