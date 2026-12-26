import { comboBox } from "../settings.js";
import type { VoiceMediaLimits } from "../voice.js";
import { defaultShareQuality, shareFrameRates, shareQualities, shareRate } from "./share-options.js";

type ShareDraft = { width: number; height: number; fps: number; audio: boolean };

// ShareDialog.qml uses the browser's own target picker, with a compact footer
// for quality, frame rate and source audio. Editing keeps the captured source.
export function mountShareControls(body: HTMLElement, footer: HTMLElement, edit: boolean,
                                   draft: ShareDraft, limits: () => VoiceMediaLimits, save: () => void) {
    function hint(style: string, value: string) {
        const node = document.createElement("p");
        node.className = style;
        node.textContent = value;
        body.append(node);
        return node;
    }
    if (!edit) hint("media-dialog-hint", "Браузер предложит выбрать вкладку, окно или весь экран.");
    const channelHint = hint("media-dialog-channel-limit", "");
    hint("media-dialog-limit", "В браузере частота трансляции ограничена до 60 кадров/с.");

    function field(title: string, combo: ReturnType<typeof comboBox>) {
        const column = document.createElement("div");
        column.className = "media-dialog-field";
        const label = document.createElement("span");
        label.textContent = title;
        combo.element.classList.add("compact");
        column.append(label, combo.element);
        footer.append(column);
    }

    let requestedFps = draft.fps;
    const quality = comboBox("Качество", "", [], value => {
        [draft.width, draft.height] = value.split("x").map(Number);
        refresh();
        if (!edit) save();
    });
    const fps = comboBox("Кадры/с", "", [], value => {
        requestedFps = draft.fps = Number(value);
        if (!edit) save();
    });
    const audio = comboBox("Аудио", "source", [
        { id:"source", name:"Окно или экран для трансляции" },
        { id:"off", name:"Без звука" },
    ], value => { draft.audio = value === "source"; });
    field("Качество", quality);
    field("Кадры/с", fps);
    if (!edit) {
        draft.audio = true;
        field("Аудио", audio);
    }

    const actions = document.createElement("div");
    actions.className = "media-share-actions";
    const cancel = document.createElement("button");
    cancel.type = "button";
    cancel.className = "media-action-button media-dialog-button";
    cancel.textContent = "Отмена";
    const start = document.createElement("button");
    start.type = "button";
    start.className = "media-action-button media-dialog-button primary";
    start.textContent = edit ? "Применить" : "Выбрать источник";
    actions.append(cancel, start);
    footer.append(actions);

    function refresh() {
        const { maxHeight, maxFps, canStream } = limits();
        const choices = shareQualities(window.screen, window.devicePixelRatio, maxHeight);
        const selected = defaultShareQuality(choices, `${draft.width}x${draft.height}`);
        quality.setOptions(choices, selected);
        [draft.width, draft.height] = selected.split("x").map(Number);
        const rates = shareFrameRates(selected, maxFps);
        const rate = shareRate(rates, requestedFps);
        fps.setOptions(rates, rate);
        draft.fps = Number(rate);
        const parts = [];
        if (maxHeight > 0) parts.push(maxHeight + "p");
        if (maxFps > 0) parts.push("%1 кадр/с".replace("%1", String(maxFps)));
        channelHint.hidden = parts.length === 0;
        channelHint.textContent = "Канал ограничивает трансляцию: %1.".replace("%1", parts.join(", "));
        quality.trigger.disabled = fps.trigger.disabled = audio.trigger.disabled = cancel.disabled;
        start.disabled = cancel.disabled || !canStream || (!edit && !navigator.mediaDevices?.getDisplayMedia) ||
            !choices.some(option => !option.disabled) || !rates.some(option => !option.disabled);
    }
    refresh();
    return {start, cancel, refresh};
}
