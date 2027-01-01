import { avatarTint, comboBox, removeAfterExit, setAvatar, setAvatarMotion, styleSlider, type SettingsOption } from "./settings.js";
import { refreshAlerts } from "./sounds.js";
import type { Voice } from "./driscord_web.js";
import { createVoiceOverlay } from "./calls/voice-overlay.js";
import { holdMenu } from "./chat/hold-menu.js";
import { callFocus } from "./calls/focus.js";
import { streamWatches } from "./calls/watching.js";
import { callLayout, columnMotion, detachedWheel } from "./calls/layout.js";
import { streamZoom, tileViewport, type TileSize } from "./calls/stream-zoom.js";
import { stageActions } from "./calls/tile-actions.js";
import { participantMenu } from "./calls/participant-menu.js";
import { mountVoiceStats } from "./ui/voice-stats.js";
import { mountShareControls } from "./calls/share-dialog.js";
import { callPopOut, closeViewers, iconButton } from "./calls/popout.js";
import { fitWatchActions, focusedStream, focusedVideo, orderTiles, setTileTint, sizeTile, syncBackdropVideo, tileLabel } from "./calls/tile.js";
import { audioProcessingPreferences, mediaFields, mediaHints, overlaySettings, type MediaSetting } from "./settings.js";
type Snapshot = {
    connected: boolean;
    connection: string;
    voiceMode?: string;
    microphoneEnabled: boolean;
    inputLevelDbfs?: number;
    inputGateOpen?: boolean | null;
    inputSensitivityDbfs?: number;
    inputSensitivityAutomatic?: boolean;
    sensitivityGateAvailable?: boolean;
    cameraEnabled: boolean;
    screenSharing: boolean;
    sharingMaxFps?: number;
    sharingSurface?: string;
    sharingSource?: string;
    sharingPaused?: boolean;
    audioPlaybackBlocked: boolean;
    tracks: { sid: string; identity: string; source: string }[];
    participants: { identity: string; name: string; local: boolean; speaking: boolean; camera: boolean; screenSharing: boolean; voice?: string; quality?: number; watching?: string; screenPaused?: boolean; cameraPaused?: boolean }[];
};

type AudioSettings = { inputs: { id: string; name: string }[]; outputs: { id: string; name: string }[];
    inputDeviceError: boolean; outputDeviceError: boolean; microphoneTest: string; connected: boolean;
    inputLevelDbfs: number; inputGateOpen: boolean | null; inputSensitivityDbfs: number;
    inputSensitivityAutomatic: boolean; sensitivityGateAvailable: boolean;
    testNoiseSuppressionUnavailable: boolean };
type CameraSettings = { supported: boolean; devices: { id: string; name: string }[]; preview: string;
    error: string; backgroundSupported: boolean; backgroundLoading: boolean; backgroundError: string; backgroundImageName?: string };
export type VoiceMediaLimits = { canStream: boolean; canVideo: boolean; maxHeight: number; maxFps: number };

let activeMediaLimits: VoiceMediaLimits = { canStream: true, canVideo: true, maxHeight: 0, maxFps: 0 };
let refreshMediaLimitViews: (() => void) | null = null;

let canSpeak = true;
export function mediaLimits(limits: VoiceMediaLimits, speak = true): void {
    canSpeak = speak;
    activeMediaLimits = {
        canStream: limits.canStream,
        canVideo: limits.canVideo,
        maxHeight: Math.max(0, limits.maxHeight || 0),
        maxFps: Math.max(0, limits.maxFps || 0),
    };
    refreshMediaLimitViews?.();
}

type BrowserMedia = {
    ready(): Promise<unknown>;
    watchCall(account: string, transfer: () => void): void;
    claimCall(request: { account: string; server: string; channel: string; transfer: boolean }): Promise<boolean>;
    releaseCall(): void;
    snapshot(): Snapshot;
    mount(target: HTMLElement): Snapshot;
    setVoiceMode(mode: "active" | "muted" | "deafened"): Promise<void>;
    setScreenShareEnabled(enabled: boolean, options?: { audio?: boolean; fps?: number; bitrate?: number;
        width?: number; height?: number; update?: boolean; codec?: string }): Promise<Snapshot>;
    screenEncoderOptions(settings: typeof screenOptions): Promise<{
        av1: boolean; h264: boolean; automatic: "av1" | "h264"; acceleration: { av1?: boolean; h264?: boolean };
    }>;
    setCameraEnabled(enabled: boolean): Promise<Snapshot>;
    watch(id: string, enabled: boolean): Promise<void>;
    setPeerSound(id: string, kind: "voice" | "screen", volume: number, muted: boolean): void;
    setCameraDisabled(id: string, disabled: boolean): void;
    setViewport(id: string, source: string, width: number, height: number): void;
    startAudio(): Promise<void>;
    setAudioGains(master: number, input: number): void;
    setAudioProcessing(echo: boolean, gain: boolean): void;
    setNoiseSuppression(mode: string, threshold?: number): Promise<void> | undefined;
    setInputSensitivity(dbfs: number): void;
    setNotificationVolume(volume: number): void;
    observeAudioSettings(observer: ((settings: AudioSettings) => void) | null): void;
    setAudioInputDevice(id: string): void;
    setAudioOutputDevice(id: string): void;
    startMicrophoneTest(delayMs: number, sampleRate: number, meterIntervalMs: number): Promise<void>;
    stopMicrophoneTest(): void;
    observeCameraSettings(observer: ((settings: CameraSettings) => void) | null): void;
    setCameraDevice(id: string): void;
    openCameraPreview(): Promise<void>;
    closeCameraPreview(): void;
    setCameraBackgroundMode(mode: string): void;
    setCameraBackgroundImage(name: string, bytes: ArrayBuffer): Promise<void>;
    setVideoOutput(callback: (key: string, video: HTMLVideoElement | null, local?: boolean, preview?: boolean) => void): void;
    pictureInPictureSupported(): boolean;
    pictureInPictureActive(identity: string): boolean;
    openPictureInPicture(id: string, controls: {
        label: string;
        setSound(volume: number, muted: boolean): void;
        stop(): void;
        returnToCall(): void;
        onError(): void;
    }): boolean;
    screenStreamStats(key: string, identity: string): Promise<{ valid: boolean; outgoing?: boolean; measuredKbps?: number; video?: Record<string, unknown>; audio?: Record<string, unknown> }>;
    voiceConnectionStats(): Promise<{ valid: boolean; rttMs?: number; packetsReceived?: number; packetsLost?: number;
        remoteVoiceTracks?: number; roomRegion?: string; screenEncoder?: string; screenEncoderHardware?: boolean }>;
    setScreenBitrateMode(useStatic: boolean): void;
    setLocalScreenPreviewFps(fps: number): void;
    setScreenPreview(id: string, enabled: boolean): void;
    screenPreviewElement(id: string, handle?: string): HTMLVideoElement | null;
    startDetachedScreenPreview(handle:string, access:{identity:string; peer:string; token:string},
        onImage?: (image: ImageBitmap | null) => void): Promise<void>;
    stopDetachedScreenPreview(handle:string): void;
};

let preparing: Promise<void> | undefined;

export async function prepareVoice(): Promise<void> {
    if (!preparing) {
        preparing = (async () => {
            const browser = window as Window & { driscordMedia?: BrowserMedia };
            if (!browser.driscordMedia) {
                await new Promise<void>((resolve, reject) => {
                    const script = document.createElement("script");
                    script.src = new URL("./livekit-media.js", import.meta.url).href;
                    const fail = () => {
                        clearTimeout(timer);
                        script.onload = script.onerror = null;
                        script.remove();
                        reject(new Error("Unable to load browser voice support."));
                    };
                    const timer = window.setTimeout(fail, 15000);
                    script.onerror = fail;
                    script.onload = () => {
                        clearTimeout(timer);
                        resolve();
                    };
                    document.head.append(script);
                });
            }
            if (!browser.driscordMedia)
                throw new Error("Browser voice support did not initialize.");
            const media = browser.driscordMedia;
            await media.ready();
            // The first voice connection can happen before the user opens settings.
            media.setAudioGains(audioGains.master, audioGains.input);
            media.setAudioProcessing(audioProcessing.echo, audioProcessing.gain);
            media.setAudioInputDevice(selectedDevices.input);
            media.setAudioOutputDevice(selectedDevices.output);
            media.setNotificationVolume(notificationVolume / 100);
            await media.setNoiseSuppression(audioProcessing.noise, audioProcessing.rnnoiseThreshold);
        })().catch(error => {
            preparing = undefined;
            throw error;
        });
    }
    return preparing;
}

export async function claimTabCall(account: string, server: string, channel: string, transfer: boolean,
                                  leave: () => void): Promise<boolean> {
    await prepareVoice();
    const media = (window as Window & { driscordMedia?: BrowserMedia }).driscordMedia!;
    media.watchCall(account, leave);
    return media.claimCall({ account, server, channel, transfer });
}

export function releaseTabCall(): void {
    (window as Window & { driscordMedia?: BrowserMedia }).driscordMedia?.releaseCall();
}

let mounted = false;
export let openParticipantMenu: ((event: MouseEvent, identity: string, anchor?: HTMLElement) => boolean) | undefined;
export let closeParticipantMenu: (() => void) | undefined;
export let watchFromPreview: ((identity: string, fromSpace?: boolean) => void) | undefined;
export let closeSpaceBroadcast: (() => void) | undefined;
export let clearCallFocus: (() => boolean) | undefined;
const previewSettings = readPreference("stream-preview", { fps: 30, singleFrame: false });
export const singleFramePreview = () => previewSettings.singleFrame;

export function renderStreamPreview(id: string, canvas: HTMLCanvasElement, status: HTMLElement,
    detached?: {request:string; peer:string; token:string}) {
    const media = (window as Window & { driscordMedia?: BrowserMedia }).driscordMedia!;
    const context = canvas.getContext("2d")!;
    const deadline = performance.now() + 5000;
    let timer = 0;
    let requested = false;
    function stop() {
        clearTimeout(timer);
        if (requested && detached) media.stopDetachedScreenPreview(detached.request);
        else if (requested) media.setScreenPreview(id, false);
        requested = false;
    }
    function paint(source: CanvasImageSource, width: number, height: number) {
        const ratio = Math.min(canvas.width / width, canvas.height / height);
        const w = width * ratio, h = height * ratio;
        context.clearRect(0, 0, canvas.width, canvas.height);
        context.drawImage(source, (canvas.width - w) / 2, (canvas.height - h) / 2, w, h);
        canvas.hidden = false;
        status.hidden = true;
    }
    function unavailable() {
        context.clearRect(0, 0, canvas.width, canvas.height);
        canvas.hidden = true;
        status.hidden = false;
        status.textContent = "Превью недоступно";
        stop();
    }
    function draw() {
        if (!canvas.isConnected || document.hidden) return stop();
        const video = media.screenPreviewElement(id,detached?.request);
        if (video?.videoWidth && video.videoHeight && video.readyState >= 2) {
            paint(video, video.videoWidth, video.videoHeight);
            if (previewSettings.singleFrame) return stop();
        } else if (performance.now() > deadline) {
            return unavailable();
        } else if (!requested) {
            requested = true;
            if (detached) void media.startDetachedScreenPreview(detached.request, {
                identity:id, peer:detached.peer, token:detached.token,
            }, image => {
                if (!requested || !canvas.isConnected || document.hidden) return;
                if (!image) return unavailable();
                if (!canvas.hidden) return;
                paint(image, image.width, image.height);
                if (previewSettings.singleFrame) stop();
            });
            else media.setScreenPreview(id, true);
        }
        timer = window.setTimeout(draw, 1000 / 15);
    }
    draw();
    return stop;
}

const watching = new Set<string>();
const hiddenCameras = new Set<string>();
function readPreference<T extends object>(key: string, initial: T): T {
    try { return { ...initial, ...JSON.parse(localStorage.getItem(`driscord.${key}`) ?? "{}") as Partial<T> }; }
    catch { return initial; }
}
function savePreference(key: string, value: object) {
    try { localStorage.setItem(`driscord.${key}`, JSON.stringify(value)); }
    catch { /* Browser storage can be disabled or full. */ }
}
const screenOptions = readPreference("screen-settings", { audio: true, fps: 60, bitrate: 5_000_000,
    width: 0, height: 0, staticBitrate: true, codec: "auto" });
const audioGains = readPreference("audio-gains", { master: 1, input: 1 });
export const silentOutput = () => audioGains.master <= 0;
const audioProcessing = audioProcessingPreferences(readPreference("audio-processing", {}));
const selectedDevices = readPreference("media-devices", { input: "default", output: "default", camera: "" });
const cameraPreferences = readPreference("camera-settings", { background: "off" });
let cameraBackgroundMode = cameraPreferences.background;
let notificationVolume = 60;
try {
    const savedNotificationVolume = Number(localStorage.getItem("driscord-notification-volume") ?? 60);
    if (Number.isFinite(savedNotificationVolume)) notificationVolume = Math.max(0, Math.min(100, savedNotificationVolume));
} catch { /* Browser storage can be disabled. */ }

export type MediaSettingsSection = "audio" | "camera" | "share";

const autoListenPreference = "driscord-activity-auto-listen";
const readAutoListen = () => {
    try { return localStorage.getItem(autoListenPreference) === "true"; }
    catch { return false; }
};

function saveAutoListen(enabled: boolean) {
    try { localStorage.setItem(autoListenPreference, String(enabled)); }
    catch { /* Auto-listen remains active for this page when storage is disabled. */ }
    window.dispatchEvent(new CustomEvent("driscord-auto-listen", { detail: enabled }));
}

const driscordText = (value: string) =>
    (window as Window & { driscordText?: (text: string) => string }).driscordText?.(value) ?? value;

function settingsRow(panel: HTMLElement, setting: string | MediaSetting, description = "") {
    const row = document.createElement("div");
    row.className = "media-setting-row";
    if (typeof setting !== "string") row.dataset.setting = setting.key;
    const copy = document.createElement("div");
    copy.className = "media-setting-copy";
    const heading = document.createElement("span");
    heading.className = "media-setting-title";
    heading.textContent = typeof setting === "string" ? setting : setting.title;
    copy.append(heading);
    if (description) {
        const detail = document.createElement("small");
        detail.className = "media-setting-description";
        detail.textContent = description;
        copy.append(detail);
    }
    const control = document.createElement("div");
    control.className = "media-setting-control";
    row.append(copy, control);
    panel.append(row);
    return control;
}

function settingsSelect(panel: HTMLElement, title: string | MediaSetting, description: string, initial: string,
                        options: SettingsOption[], changed: (value: string) => void) {
    const control = settingsRow(panel, title, description);
    const widget = comboBox(typeof title === "string" ? title : title.title, initial, options, changed);
    control.append(widget.element);
    return widget;
}

function settingsSwitch(panel: HTMLElement, title: string | MediaSetting, description: string, checked: boolean,
                        changed: (checked: boolean) => void) {
    const control = settingsRow(panel, title, description);
    const label = document.createElement("label");
    label.className = "media-switch";
    const input = document.createElement("input");
    input.type = "checkbox";
    input.checked = checked;
    input.setAttribute("aria-label", typeof title === "string" ? title : title.title);
    const track = document.createElement("span");
    track.className = "media-switch-track";
    track.setAttribute("aria-hidden", "true");
    input.onchange = () => changed(input.checked);
    label.append(input, track);
    control.append(label);
    return input;
}

function settingsRange(panel: HTMLElement, title: string, description: string, current: number,
                       changed: (value: number) => void) {
    const control = settingsRow(panel, title, description);
    control.classList.add("media-range-control");
    const input = document.createElement("input");
    input.type = "range";
    input.min = "0";
    input.max = "200";
    input.step = "5";
    input.setAttribute("aria-label", title);
    input.value = String(Math.round(current * 100));
    styleSlider(input);
    const value = document.createElement("output");
    value.className = "media-range-value";
    value.textContent = `${input.value}%`;
    input.oninput = () => {
        value.textContent = `${input.value}%`;
        changed(Number(input.value) / 100);
    };
    control.append(input, value);
    return input;
}

function renderCameraBackgroundControls(parent: HTMLElement, media: BrowserMedia,
                                        updated: (settings: CameraSettings) => void = () => {}) {
    const titleText = mediaFields.background.title;
    const heading = document.createElement("h3");
    heading.className = "media-card-heading";
    heading.textContent = titleText;
    const row = document.createElement("div");
    row.className = "media-choice-row media-background-row";
    row.dataset.setting = mediaFields.background.key;
    const mode = comboBox(titleText, cameraBackgroundMode, [
        { id: "off", name: "Выкл." },
        { id: "blur", name: "Размытие" },
        { id: "image", name: "Изображение" },
    ], value => {
        cameraBackgroundMode = value;
        cameraPreferences.background = value;
        savePreference("camera-settings", cameraPreferences);
        media.setCameraBackgroundMode(value);
        if (value === "image" && !knownImageName) imageInput.click();
        imageButton.hidden = value !== "image";
        imageName.hidden = value !== "image" || !knownImageName;
    });
    const imageButton = document.createElement("button");
    imageButton.type = "button";
    imageButton.className = "media-action-button media-image-button";
    imageButton.dataset.setting = mediaFields.backgroundImage.key;
    imageButton.textContent = mediaFields.backgroundImage.title;
    imageButton.setAttribute("aria-label", "Выбрать изображение фона");
    imageButton.hidden = cameraBackgroundMode !== "image";
    const imageInput = document.createElement("input");
    imageInput.type = "file";
    imageInput.accept = ".png,.jpg,.jpeg,.webp,.bmp,image/png,image/jpeg,image/webp,image/bmp";
    imageInput.className = "media-file-input";
    imageInput.tabIndex = -1;
    imageInput.setAttribute("aria-hidden", "true");
    const imageName = document.createElement("small");
    imageName.className = "media-background-image-name";
    imageName.hidden = true;
    const status = document.createElement("p");
    status.className = "media-settings-status";
    let active = true;
    let knownImageName = "";

    imageButton.onclick = () => imageInput.click();
    imageInput.onchange = () => {
        const file = imageInput.files?.[0];
        if (file) {
            knownImageName = file.name;
            imageName.textContent = knownImageName;
            imageName.hidden = cameraBackgroundMode !== "image";
            void file.arrayBuffer().then(bytes => media.setCameraBackgroundImage(file.name, bytes));
        }
        imageInput.value = "";
    };
    row.append(mode.element, imageButton, imageInput);
    parent.append(heading, row, imageName, status);
    const observer = (settings: CameraSettings) => {
        if (!active) return;
        knownImageName = settings.backgroundImageName ?? knownImageName;
        mode.setOptions([
            { id: "off", name: "Выкл." },
            { id: "blur", name: "Размытие", disabled: !settings.backgroundSupported },
            { id: "image", name: "Изображение", disabled: !settings.backgroundSupported },
        ], cameraBackgroundMode);
        imageButton.disabled = !settings.backgroundSupported;
        imageInput.disabled = !settings.backgroundSupported;
        imageButton.hidden = cameraBackgroundMode !== "image";
        imageName.textContent = knownImageName;
        imageName.hidden = cameraBackgroundMode !== "image" || !knownImageName;
        status.textContent = settings.backgroundLoading ? "Загрузка эффекта фона…" :
            settings.backgroundError === "imageRequired" ? "Выберите фоновое изображение." :
                settings.backgroundError ? "Эффекты фона недоступны." : "";
        updated(settings);
    };
    media.observeCameraSettings(observer);
    return () => {
        active = false;
        media.observeCameraSettings(null);
    };
}

function renderCompactMediaSettings(panel: HTMLElement, section: MediaSettingsSection,
                                    media: BrowserMedia, error: (message: string) => void) {
    panel.classList.add("media-settings-panel");
    panel.replaceChildren();
    let active = true;
    let audioObserver: ((settings: AudioSettings) => void) | null = null;
    let cameraBackgroundCleanup: (() => void) | null = null;
    const makeCard = (title?: string) => {
        const card = document.createElement("section");
        card.className = "media-settings-card";
        if (title) {
            const heading = document.createElement("h3");
            heading.className = "media-card-heading";
            heading.textContent = title;
            card.append(heading);
        }
        panel.append(card);
        return card;
    };
    const choiceRow = (parent: HTMLElement, title: string, hint: string) => {
        const row = document.createElement("div");
        row.className = "media-choice-row";
        const copy = document.createElement("div");
        copy.className = "media-setting-copy";
        const label = document.createElement("span");
        label.className = "media-setting-title";
        label.textContent = title;
        const detail = document.createElement("small");
        detail.className = "media-setting-description";
        detail.textContent = hint;
        copy.append(label, detail);
        row.append(copy);
        parent.append(row);
        return row;
    };
    const select = (parent: HTMLElement, title: MediaSetting, value: string, options: SettingsOption[], changed: (value: string) => void) => {
        const widget = settingsSelect(parent, title, "", value, options, changed);
        widget.element.closest(".media-setting-row")?.classList.add("media-audio-device");
        return widget;
    };
    const choiceSelect = (parent: HTMLElement, title: string, hint: string, value: string,
                          options: SettingsOption[], changed: (value: string) => void) => {
        const row = choiceRow(parent, title, hint);
        const widget = comboBox(title, value, options, changed);
        row.append(widget.element);
        return widget;
    };
    const range = (parent: HTMLElement, setting: MediaSetting, current: number, max: number,
                   changed: (value: number) => void, className = "") => {
        const field = document.createElement("div");
        const title = setting.title;
        field.dataset.setting = setting.key;
        field.className = `media-audio-range ${className}`.trim();
        const label = document.createElement("div");
        label.className = "media-audio-range-label";
        const name = document.createElement("span");
        name.textContent = title;
        const value = document.createElement("output");
        value.className = "media-range-value";
        value.textContent = `${Math.round(current * 100)}%`;
        const input = document.createElement("input");
        input.type = "range";
        input.min = "0";
        input.max = String(max);
        input.step = "1";
        input.value = String(Math.round(current * 100));
        input.setAttribute("aria-label", title);
        styleSlider(input);
        input.oninput = () => {
            value.textContent = `${input.value}%`;
            changed(Number(input.value) / 100);
        };
        label.append(name, value);
        field.append(label, input);
        parent.append(field);
        return input;
    };

    if (section === "audio") {
        const card = makeCard();
        const grid = document.createElement("div");
        grid.className = "media-audio-grid";
        card.append(grid);
        const inputSelect = select(grid, mediaFields.input, selectedDevices.input,
            [{ id: "default", name: "По умолчанию" }], id => {
                selectedDevices.input = id; savePreference("media-devices", selectedDevices); media.setAudioInputDevice(id);
            });
        const outputSelect = select(grid, mediaFields.output, selectedDevices.output,
            [{ id: "default", name: "По умолчанию" }], id => {
                selectedDevices.output = id; savePreference("media-devices", selectedDevices); media.setAudioOutputDevice(id);
                refreshAlerts();
            });
        range(grid, mediaFields.inputVolume, audioGains.input, 200, value => {
            audioGains.input = value; savePreference("audio-gains", audioGains); media.setAudioGains(audioGains.master, audioGains.input);
        });
        range(grid, mediaFields.volume, audioGains.master, 200, value => {
            audioGains.master = value; savePreference("audio-gains", audioGains); media.setAudioGains(audioGains.master, audioGains.input);
            window.dispatchEvent(new Event("driscord-output-volume"));
        });
        range(grid, mediaFields.alerts, notificationVolume / 100, 100, value => {
            notificationVolume = Math.round(value * 100);
            try { localStorage.setItem("driscord-notification-volume", String(notificationVolume)); } catch { /* Browser storage can be disabled. */ }
            media.setNotificationVolume(notificationVolume / 100);
            refreshAlerts();
        }, "media-audio-notification");

        const activityAudioCard = makeCard(driscordText("Звук активности"));
        activityAudioCard.classList.add("activity-audio-card");
        settingsSwitch(activityAudioCard,
            mediaFields.activity,
            driscordText(mediaHints.activity),
            readAutoListen(), saveAutoListen);

        const micTest = document.createElement("div");
        micTest.className = "media-mic-test";
        micTest.dataset.setting = mediaFields.test.key;
        const testControls = document.createElement("div");
        testControls.className = "media-mic-test-controls";
        const testButton = document.createElement("button");
        testButton.type = "button";
        testButton.className = "media-action-button";
        testButton.textContent = "Проверка микрофона";
        const meter = document.createElement("div");
        meter.className = "media-mic-meter";
        meter.setAttribute("role", "meter");
        meter.setAttribute("aria-valuemin", "0");
        meter.setAttribute("aria-valuemax", "100");
        const segments: HTMLSpanElement[] = [];
        for (let i = 0; i < 40; i++) {
            const segment = document.createElement("span");
            segment.className = "media-meter-segment";
            meter.append(segment);
            segments.push(segment);
        }
        testControls.append(testButton, meter);
        const description = document.createElement("small");
        description.className = "media-setting-description media-mic-test-hint";
        micTest.append(testControls, description);
        grid.append(micTest);
        testButton.onclick = () => {
            if (testButton.dataset.running === "true") media.stopMicrophoneTest();
            // Match media::kMicrophoneTestDelay in core/media/media_config.hpp.
            else void media.startMicrophoneTest(400, 48000, 100);
        };
        const advanced = document.createElement("details");
        advanced.className = "media-advanced-settings";
        const summary = document.createElement("summary");
        const chevron = document.createElementNS("http://www.w3.org/2000/svg", "svg");
        chevron.setAttribute("aria-hidden", "true");
        const arrow = document.createElementNS(chevron.namespaceURI!, "use");
        arrow.setAttribute("href", "#i-chevron-down");
        chevron.append(arrow);
        summary.append(chevron, "Расширенные настройки голоса");
        advanced.append(summary);
        card.append(advanced);
        const noiseHint = () => audioProcessing.noise === "rnnoise"
            ? mediaHints.rnnoise
            : audioProcessing.noise === "webrtc"
                ? mediaHints.webrtc
                : mediaHints.off;
        const noiseOptions = (unavailable: boolean) => [
            { id: "rnnoise", name: "Нейросетевое (RNNoise)", disabled: unavailable },
            { id: "webrtc", name: "Стандартное" },
            { id: "off", name: "Выкл." },
        ];
        const applyNoise = () => {
            savePreference("audio-processing", audioProcessing);
            void Promise.resolve(media.setNoiseSuppression(audioProcessing.noise, audioProcessing.rnnoiseThreshold))
                .catch(cause => error(cause instanceof Error ? cause.message : "Не удалось включить шумоподавление."));
        };
        const noise = settingsSelect(advanced, mediaFields.noise, noiseHint(), audioProcessing.noise,
            noiseOptions(!document.querySelector('meta[name="driscord-rnnoise"]')), value => {
                audioProcessing.noise = value;
                thresholdField.hidden = value !== "rnnoise";
                const detail = noise.element.closest(".media-setting-row")?.querySelector("small");
                if (detail) detail.textContent = noiseHint();
                applyNoise();
            });
        const threshold = range(advanced, mediaFields.threshold,
            audioProcessing.rnnoiseThreshold / 100, 100, value => {
                audioProcessing.rnnoiseThreshold = Math.round(value * 100);
                applyNoise();
            }, "media-noise-threshold");
        const thresholdField = threshold.parentElement!;
        thresholdField.hidden = audioProcessing.noise !== "rnnoise";
        const thresholdHint = document.createElement("small");
        thresholdHint.className = "media-setting-description";
        thresholdHint.textContent = mediaHints.threshold;
        thresholdField.append(thresholdHint);
        const sensitivityControl = settingsRow(advanced, mediaFields.sensitivity);
        sensitivityControl.classList.add("media-input-sensitivity-control");
        const sensitivityRow = sensitivityControl.closest<HTMLElement>(".media-setting-row");
        const sensitivityHeading = sensitivityRow?.querySelector<HTMLElement>(".media-setting-copy");
        sensitivityHeading?.classList.add("media-input-sensitivity-heading");
        const sensitivityValue = document.createElement("output");
        sensitivityValue.className = "media-range-value";
        const sensitivityTrack = document.createElement("div");
        sensitivityTrack.className = "media-input-sensitivity-track";
        sensitivityTrack.setAttribute("role", "meter");
        sensitivityTrack.setAttribute("aria-valuemin", "-100");
        sensitivityTrack.setAttribute("aria-valuemax", "0");
        sensitivityTrack.setAttribute("aria-label", driscordText("Уровень микрофона"));
        const sensitivityFill = document.createElement("span");
        sensitivityFill.className = "media-input-sensitivity-fill";
        sensitivityTrack.append(sensitivityFill);
        const sensitivityRange = document.createElement("input");
        sensitivityRange.type = "range";
        sensitivityRange.className = "discord-slider media-input-sensitivity-range";
        sensitivityRange.min = "-100";
        sensitivityRange.max = "0";
        sensitivityRange.step = "1";
        sensitivityRange.value = "-50";
        sensitivityRange.setAttribute("aria-label", mediaFields.sensitivity.title);
        styleSlider(sensitivityRange);
        sensitivityRange.oninput = () => media.setInputSensitivity(Number(sensitivityRange.value));
        const sensitivityMeter = document.createElement("div");
        sensitivityMeter.className = "media-input-sensitivity-meter";
        sensitivityMeter.append(sensitivityTrack, sensitivityRange);
        sensitivityHeading?.append(sensitivityValue);
        sensitivityControl.append(sensitivityMeter);
        const sensitivityHint = document.createElement("small");
        sensitivityHint.className = "media-setting-description media-input-sensitivity-hint";
        sensitivityRow?.append(sensitivityHint);
        settingsSwitch(advanced, mediaFields.echo, mediaHints.echo, audioProcessing.echo, value => {
            audioProcessing.echo = value; savePreference("audio-processing", audioProcessing);
            media.setAudioProcessing(audioProcessing.echo, audioProcessing.gain);
        });
        settingsSwitch(advanced, mediaFields.gain, mediaHints.gain, audioProcessing.gain, value => {
            audioProcessing.gain = value; savePreference("audio-processing", audioProcessing);
            media.setAudioProcessing(audioProcessing.echo, audioProcessing.gain);
        });
        let devices: Pick<AudioSettings, "inputs" | "outputs"> | undefined;
        let noiseUnavailable = false;
        audioObserver = settings => {
            if (!active) return;
            // Meter samples must not close an open device menu.
            if (settings.inputs !== devices?.inputs || settings.outputs !== devices?.outputs) {
                devices = settings;
                inputSelect.setOptions([{ id: "default", name: "По умолчанию" }, ...settings.inputs], selectedDevices.input);
                outputSelect.setOptions([{ id: "default", name: "По умолчанию" }, ...settings.outputs], selectedDevices.output);
            }
            testButton.dataset.running = String(settings.microphoneTest === "on" || settings.microphoneTest === "starting");
            testButton.textContent = testButton.dataset.running === "true" ? "Остановить тест" : "Проверка микрофона";
            const failed = settings.microphoneTest === "failed";
            description.classList.toggle("failed", failed);
            description.textContent = failed ? "Не удалось открыть микрофон или динамик"
                : mediaHints.test;
            sensitivityRange.value = String(settings.inputSensitivityDbfs);
            sensitivityRange.disabled = settings.inputSensitivityAutomatic || !settings.sensitivityGateAvailable;
            sensitivityValue.textContent = settings.inputSensitivityAutomatic
                ? driscordText("Автоматически") : driscordText("%1 дБ").replace("%1", String(Math.round(settings.inputSensitivityDbfs)));
            const displayFloor = settings.inputSensitivityAutomatic
                ? -85 : Math.min(-85, settings.inputSensitivityDbfs);
            const displayedLevel = settings.inputLevelDbfs < displayFloor ? -100 : settings.inputLevelDbfs;
            const meterPercent = Math.max(0, Math.min(100, displayedLevel + 100));
            const activeCount = Math.round(meterPercent / 100 * segments.length);
            segments.forEach((segment, index) => segment.classList.toggle("active", index < activeCount));
            meter.classList.toggle("sending", settings.inputGateOpen === true);
            meter.setAttribute("aria-valuenow", String(Math.round(meterPercent)));
            sensitivityFill.style.width = `${meterPercent}%`;
            sensitivityTrack.setAttribute("aria-valuenow", String(Math.round(displayedLevel)));
            sensitivityControl.classList.toggle("sending", settings.inputGateOpen === true);
            sensitivityHint.textContent = !settings.connected && settings.microphoneTest !== "on"
                ? mediaHints.sensitivity
                : settings.inputSensitivityAutomatic
                    ? "При включённом шумоподавлении микрофон автоматически включается, когда вы говорите"
                    : "Звук тише порога не передаётся";
            meter.setAttribute("aria-label", "Уровень микрофона");
            if (settings.inputDeviceError || settings.outputDeviceError) error("Не удалось переключить аудиоустройство.");
            if (settings.testNoiseSuppressionUnavailable !== noiseUnavailable) {
                noiseUnavailable = settings.testNoiseSuppressionUnavailable;
                noise.setOptions(noiseOptions(noiseUnavailable || !document.querySelector('meta[name="driscord-rnnoise"]')));
            }
        };
        media.observeAudioSettings(audioObserver);
    } else if (section === "camera") {
        const card = makeCard();
        cameraBackgroundCleanup = renderCameraBackgroundControls(card, media);
    } else {
        const card = makeCard("Камера и трансляция экрана");
        const bitrateHint = () => screenOptions.staticBitrate
            ? mediaHints.bitrate
            : mediaHints.adaptive;
        const bitrate = settingsSelect(card, mediaFields.bitrate, bitrateHint(), screenOptions.staticBitrate ? "static" : "adaptive", [
            { id: "adaptive", name: "Адаптивный" },
            { id: "static", name: "Фиксированный" },
        ], value => {
            screenOptions.staticBitrate = value === "static";
            savePreference("screen-settings", screenOptions);
            media.setScreenBitrateMode(screenOptions.staticBitrate);
            bitrate.element.closest(".media-setting-row")!.querySelector("small")!.textContent = bitrateHint();
        });
        const control = settingsRow(card, mediaFields.acceleration,
            mediaHints.acceleration);
        const row = control.closest<HTMLElement>(".media-setting-row")!;
        row.classList.add("screen-encoder-row");
        const automatic = { id: "auto", name: "Автоматически" };
        const encoder = comboBox(mediaFields.acceleration.title, "auto", [automatic], value => {
            screenOptions.codec = value;
            savePreference("screen-settings", screenOptions);
        });
        const refresh = document.createElement("button");
        refresh.type = "button";
        refresh.textContent = "Обновить";
        control.append(encoder.element, refresh);
        const refreshEncoders = async () => {
            refresh.disabled = true;
            try {
                const info = await media.screenEncoderOptions(screenOptions);
                if (!active) return;
                const name = (codec: "av1" | "h264") => codec === "av1" ? "AV1" : "H.264";
                const label = (codec: "av1" | "h264") => {
                    if (!info[codec]) return "%1 (недоступно)".replace("%1", name(codec));
                    const hw = info.acceleration[codec];
                    const text = hw === true ? "%1 (аппаратно, GPU)" : hw === false
                        ? "%1 (программно, CPU)" : "%1 (ускорение неизвестно)";
                    return text.replace("%1", name(codec));
                };
                const hw = info.acceleration[info.automatic];
                const current = name(info.automatic) + (hw === true ? ", GPU" : hw === false ? ", CPU" : "");
                const available = [
                    { id: "auto", name: info[info.automatic] ? "Автоматически (%1)".replace("%1", current) : automatic.name },
                    { id: "av1", name: label("av1"), disabled: !info.av1 },
                    { id: "h264", name: label("h264"), disabled: !info.h264 },
                ];
                const selected = available.find(item => item.id === screenOptions.codec && !item.disabled);
                encoder.setOptions(available, selected?.id ?? "auto");
            } finally {
                refresh.disabled = false;
            }
        };
        refresh.onclick = refreshEncoders;
        void refreshEncoders();
        const previews = makeCard("Превью стримов");
        const mode = settingsRow(previews, mediaFields.preview,
            mediaHints.preview);
        const single = document.createElement("input");
        single.type = "checkbox";
        single.className = "preview-single-frame";
        single.ariaLabel = "Выключить динамическое превью при наведении";
        single.checked = previewSettings.singleFrame;
        single.onchange = () => {
            previewSettings.singleFrame = single.checked;
            savePreference("stream-preview", previewSettings);
        };
        mode.append(single);
        const sharing = makeCard("Трансляция экрана");
        const rates = [0, 240, 160, 144, 120, 60, 30, 15];
        settingsSelect(sharing, mediaFields.previewFps,
            mediaHints.previewFps, String(previewSettings.fps),
            rates.map(fps => ({ id: String(fps), name: fps ? "%1 кадр/с".replace("%1", String(fps)) : "Синхронизировать со стримом" })),
            value => {
                previewSettings.fps = Number(value);
                savePreference("stream-preview", previewSettings);
                media.setLocalScreenPreviewFps(previewSettings.fps);
            });
    }

    return () => {
        active = false;
        if (audioObserver) media.observeAudioSettings(null);
        cameraBackgroundCleanup?.();
        panel.replaceChildren();
        panel.classList.remove("media-settings-panel");
    };
}

export function renderMediaSettings(panel: HTMLElement, section: MediaSettingsSection,
                                   error: (message: string) => void = () => {}) {
    const media = (window as Window & { driscordMedia?: BrowserMedia }).driscordMedia!;
    if (!media) throw new Error("Browser voice support is not ready.");
    return renderCompactMediaSettings(panel, section, media, error);
}

let resetStage: (() => void) | undefined;
export let setCallConnected: ((connected: boolean) => void) | undefined;

// Called for a logical call end or logout. An SDK disconnect during a full
// rejoin must keep the participant window and the user's current selection.
export function resetCall() {
    activeParticipants = [];
    resetStage?.();
    watching.clear();
    hiddenCameras.clear();
}

type ProfileLookup = (id: string) => {name: string; avatar?: string} | undefined;
export type VoiceActions = {
    activityChanged?: () => void;
    returnToCall?: () => void;
    profile?: (identity: string, anchor: HTMLElement) => void;
    canPoke?: (identity: string) => boolean;
    poke?: (identity: string) => void;
    canKick?: (identity: string) => boolean;
    kick?: (identity: string) => void;
    soundboard?: (host: Document) => void;
    soundboardMuted?: (identity: string) => boolean;
    muteSoundboard?: (identity: string, muted: boolean) => void;
};
let profileFor: ProfileLookup | undefined;
let voiceActions: VoiceActions = {};
let activeParticipants: Snapshot["participants"] = [];
export let refreshParticipants: (() => void) | undefined;
let overlay:ReturnType<typeof createVoiceOverlay>|undefined;

export function syncVoiceOverlay(state:Voice["state"], self?:ReturnType<ProfileLookup>) {
    if (!overlay && !overlaySettings().editing && !(state !== "off" && overlaySettings().enabled)) return;
    overlay ??= createVoiceOverlay(() => activeParticipants.map(person => ({
        identity:person.identity, name:participantName(person), avatar:profileFor?.(person.identity)?.avatar,
        speaking:person.speaking, voice:person.voice, screenSharing:person.screenSharing,
    })));
    overlay.update(state, self);
}

export function hasParticipant(identity: string): boolean {
    return activeParticipants.some(person => person.identity === identity);
}

function watchedStreams(person?: Snapshot["participants"][number]): string[] {
    if (!person?.watching) return [];
    try {
        const ids: unknown = JSON.parse(person.watching);
        return Array.isArray(ids) ? ids.filter(id => typeof id === "string" && id.length > 0) : [];
    } catch { return []; }
}

export function participantActivity(identity: string) {
    const person = activeParticipants.find(candidate => candidate.identity === identity);
    if (person) return {screen:person.screenSharing, watching:watchedStreams(person).length > 0};
}

function participantName(person: Snapshot["participants"][number]) {
    return profileFor?.(person.identity)?.name.trim() || person.name.trim() || person.identity;
}

function tileAvatar(target: HTMLElement, person: Snapshot["participants"][number]) {
    const url = profileFor?.(person.identity)?.avatar ?? "";
    const name = participantName(person);
    const initial = [...name][0]?.toUpperCase() || "?";
    const tile = target.matches(".media-participant-avatar, .media-tile-initial");
    if (target.dataset.url !== url || target.dataset.name !== name) {
        target.dataset.name = name;
        target.style.backgroundColor = avatarTint(name);
        target.dataset.url = url;
        target.textContent = initial;
        setAvatar(target, url);
        if (tile) setTileTint(target, avatarTint(name));
    }
    if (tile) setAvatarMotion(target, person.speaking);
}

function videoLayout(media: BrowserMedia, error: (message: string) => void,
                     openMenu: (event: MouseEvent, identity: string, kind: "participant" | "stream", anchor: HTMLElement) => void,
                     streams: ReturnType<typeof streamWatches>,
                     openStreamPicture: (identity: string) => void,
                     onStreamFocus: (tile?: HTMLElement) => void) {
    const videos = document.getElementById("videos")!;
    const streamTiles = new Map<string, HTMLElement>();
    const viewports = new WeakMap<HTMLVideoElement, {width: number; height: number}>();

    function renderViewers(card: HTMLElement, state: Snapshot, identity: string) {
        let control = card.querySelector<HTMLButtonElement>(".media-stream-viewers-button");
        let popup = card.querySelector<HTMLElement>(".media-stream-viewers-popup");
        if (!control || !popup) {
            popup = document.createElement("div");
            popup.className = "media-stream-viewers-popup";
            popup.hidden = true;
            popup.setAttribute("role", "dialog");
            popup.setAttribute("aria-label", "Зрители трансляции");
            popup.onclick = event => event.stopPropagation();
            const empty = document.createElement("small");
            empty.textContent = "Пока нет зрителей";
            const list = document.createElement("div");
            list.className = "media-stream-viewers-list";
            popup.append(document.createElement("strong"), empty, list);

            control = iconButton("eye", "", () => {
                popup!.hidden = !popup!.hidden;
                control!.setAttribute("aria-expanded", String(!popup!.hidden));
            });
            control.className = "media-stream-viewers-button";
            control.setAttribute("aria-expanded", "false");
            const count = document.createElement("span");
            count.className = "media-stream-viewers-count";
            control.append(count);
            const row = document.createElement("div");
            row.className = "media-stream-controls";
            row.addEventListener("click", event => event.stopPropagation());
            row.append(control);
            card.append(row, popup);
        }
        const viewers = state.participants.filter(person => watchedStreams(person).includes(identity));
        const count = String(viewers.length);
        const title = "Зрители (%1)".replace("%1", count);
        if (title !== control.title) {
            control.title = control.ariaLabel = title;
            control.querySelector(".media-stream-viewers-count")!.textContent = count;
            popup.querySelector("strong")!.textContent = title;
        }
        popup.querySelector("small")!.hidden = !!viewers.length;
        const list = popup.querySelector<HTMLElement>(".media-stream-viewers-list")!;
        list.hidden = !viewers.length;
        // Preserve the scroll offset and selection across voice activity updates.
        viewers.forEach((viewer, i) => {
            let row = list.children[i];
            if (!row) {
                row = document.createElement("div");
                row.className = "media-stream-viewer";
                const avatar = document.createElement("span");
                avatar.className = "media-stream-viewer-avatar";
                row.append(avatar, document.createElement("span"));
                list.append(row);
            }
            tileAvatar(row.firstElementChild as HTMLElement, viewer);
            const name = participantName(viewer);
            const label = viewer.local ? "%1 (вы)".replace("%1", () => name) : name;
            if (row.lastElementChild!.textContent !== label) row.lastElementChild!.textContent = label;
        });
        while (list.children.length > viewers.length) list.lastElementChild!.remove();
    }

    // ContentPanel.qml enables presentation switching only in the detached call.
    const stage = document.getElementById("call-stage")!;
    const backdrop = document.getElementById("call-backdrop");
    const people = document.getElementById("people")!;
    const tileSizes = new Map<HTMLElement, TileSize>();
    type Presentation = "all" | "speaker" | "video";
    let presentation: Presentation = "all";
    let popOutPresentation: Presentation = "all";
    let speakerIdentity = "";
    let speakerHasSpoken = false;
    let lastState = media.snapshot();
    const selection = callFocus();
    let stripOpen = true;
    const zoomStates = new WeakMap<HTMLElement, ReturnType<typeof streamZoom>>();
    const layoutToolbar = document.createElement("div");
    layoutToolbar.className = "call-layout-toolbar";
    layoutToolbar.setAttribute("role", "group");
    layoutToolbar.setAttribute("aria-label", "Макет звонка");
    const layoutButtons = new Map<Presentation, HTMLButtonElement>();
    const layoutOptions: [Presentation, string, string][] = [
        ["all", "users", "Все участники"],
        ["speaker", "mic", "Только говорящий"],
        ["video", "camera", "Камеры и трансляции"],
    ];
    function choosePresentation(value: Presentation) {
        presentation = value;
        if (value === "speaker") updateSpeaker(lastState);
        for (const [mode, button] of layoutButtons) {
            button.setAttribute("aria-pressed", String(mode === presentation));
            button.title = button.ariaLabel = layoutOptions.find(([item]) => item === mode)![2];
        }
        layoutTiles();
    }
    for (const [mode, iconName, label] of layoutOptions) {
        const control = document.createElement("button");
        control.type = "button";
        control.title = control.ariaLabel = label;
        control.setAttribute("aria-pressed", String(mode === presentation));
        const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
        svg.setAttribute("aria-hidden", "true");
        const use = document.createElementNS(svg.namespaceURI!, "use");
        use.setAttribute("href", "#i-" + iconName);
        svg.append(use);
        control.append(svg);
        control.onclick = () => {
            popOutPresentation = mode;
            choosePresentation(mode);
        };
        layoutButtons.set(mode, control);
        layoutToolbar.append(control);
    }
    const emptyState = document.createElement("div");
    emptyState.className = "call-layout-empty";
    emptyState.setAttribute("role", "status");
    stage.append(layoutToolbar, emptyState);
    const stripToggle = document.createElement("button");
    stripToggle.type = "button";
    stripToggle.className = "call-strip-toggle";
    stripToggle.hidden = true;
    const stripIcon = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    stripIcon.setAttribute("aria-hidden", "true");
    const stripUse = document.createElementNS(stripIcon.namespaceURI!, "use");
    stripUse.setAttribute("href", "#i-chevron-down");
    stripIcon.append(stripUse);
    stripToggle.append(stripIcon);
    stripToggle.onclick = () => { stripOpen = !stripOpen; layoutTiles(); };
    stage.append(stripToggle);
    function updateSpeaker(state: Snapshot) {
        const participants = state.participants;
        const current = participants.find(person => person.identity === speakerIdentity);
        if (current?.speaking) {
            speakerHasSpoken = true;
            return;
        }
        const active = participants.find(person => person.speaking);
        if (active) {
            speakerIdentity = active.identity;
            speakerHasSpoken = true;
        } else if (speakerHasSpoken && current) {
            return;
        } else {
            speakerIdentity = participants.find(person => !person.local)?.identity ?? participants[0]?.identity ?? "";
            speakerHasSpoken = false;
        }
    }
    function presentationIncludes(tile: HTMLElement) {
        const identity = tile.dataset.identity ?? tile.dataset.id ?? "";
        const source = tile.dataset.source ?? "participant";
        if (presentation === "speaker") return identity === speakerIdentity && source !== "screen_share";
        if (presentation === "video") return source === "camera" || source === "screen_share";
        return true;
    }
    function reportStreamViewports(tiles: HTMLElement[], sizes?: ReadonlyMap<HTMLElement, TileSize>) {
        for (const tile of tiles) {
            if (tile.dataset.local === "true") continue;
            const source = tile.dataset.source;
            if (source !== "screen_share" && source !== "camera") continue;
            const video = tile.querySelector("video");
            if (!video) continue;
            const identity = tile.dataset.identity!;
            // A Space monitor can own this screen independently of the call.
            if (source === "screen_share" && !watching.has(identity)) {
                viewports.delete(video);
                continue;
            }
            const visible = presentationIncludes(tile) && !tile.classList.contains("strip-hidden");
            const zoom = zoomStates.get(tile)?.scale ?? 1;
            const {width, height} = tileViewport(tile, visible, zoom, source === "screen_share", sizes?.get(tile));
            const previous = viewports.get(video);
            if (width === previous?.width && height === previous.height) continue;
            viewports.set(video, {width, height});
            media.setViewport(identity, source, width, height);
        }
    }
    const previous = iconButton("chevron-down", "Прокрутить вверх", () => { --columnFirst; layoutTiles(); });
    const next = iconButton("chevron-down", "Прокрутить вниз", () => { ++columnFirst; layoutTiles(); });
    const pager = document.createElement("div");
    pager.className = "call-column-pager";
    pager.append(previous, next);
    stage.append(pager);
    let columnFirst = 0;
    const columnScroll = columnMotion(stage, layoutTiles);
    const wheelStep = detachedWheel();
    // A ResizeObserver from the main document stops following the stage in Document PiP.
    let stageObserver: ResizeObserver;
    function observeStage() {
        stageObserver?.disconnect();
        stageObserver = new stage.ownerDocument.defaultView!.ResizeObserver(layoutTiles);
        stageObserver.observe(stage);
    }
    const controls = stageActions(stage, () => popOut.restore(), layoutTiles, error);
    const touchInput = matchMedia("(pointer: coarse) and (hover: none)");
    touchInput.addEventListener("change", layoutTiles);
    const popOut = callPopOut(stage, detached => {
        observeStage();
        columnFirst = 0;
        layoutToolbar.hidden = !detached;
        choosePresentation(detached ? popOutPresentation : "all");
    }, error, () => voiceActions.returnToCall?.(), () => {
        if (!selection.selected) return;
        selection.clear();
        layoutTiles();
    });
    layoutToolbar.hidden = true;
    clearCallFocus = () => {
        if (popOut.detached || !selection.selected) return false;
        selection.clear();
        layoutTiles();
        return true;
    };

    function leaveStream(identity: string) {
        streamTiles.get(identity)?.classList.remove("loading");
        selection.leaveStream(identity);
        layoutTiles();
    }

    function switchStream(identity: string) {
        selection.switchStream(identity);
        const operation = streams.switchTo(identity);
        layoutTiles();
        return operation;
    }

    function startWatching(identity: string, alongside: boolean) {
        if (watching.has(identity)) return;
        const operation = alongside ? streams.watch(identity, true) : streams.switchTo(identity);
        void operation.catch(cause => {
            error(cause instanceof Error ? cause.message : "Не удалось открыть трансляцию.");
        });
    }

    function toggleFocus(identity: string, stream = false) {
        if (presentation === "speaker") return;
        const person = lastState.participants.find(candidate => candidate.identity === identity);
        if (!person) return;
        selection.toggle(identity, stream, person.local);
        if (stream && selection.selected && !person.local && person.screenSharing) startWatching(identity, false);
        layoutTiles();
    }

    // The mobile side strip scrolls independently. Offset the existing nodes
    // instead of moving playing videos between containers on each rotation.
    let sideOffset = 0, sideMax = 0, sideTouch: number | undefined;
    function scrollSide(distance: number) {
        sideOffset = Math.min(sideMax, Math.max(0, sideOffset + distance));
        layoutTiles();
    }
    stage.addEventListener("wheel", event => {
        const target = event.target as Element;
        if (columnScroll.current && !pager.hidden && target.closest(".call-column-viewport") &&
            !target.closest("button,.media-stream-stats,.media-stream-viewers-popup,.zoomed,[role=menu]")) {
            const step = wheelStep(event, columnScroll.current.horizontal);
            if (step && !(step < 0 ? previous : next).disabled) {
                columnFirst += step;
                layoutTiles();
            }
        } else if (sideMax && target.closest(".side-item")) {
            event.preventDefault();
            scrollSide(event.deltaY);
        }
    }, {passive:false});
    stage.addEventListener("touchstart", event => {
        sideTouch = sideMax && (event.target as Element).closest(".side-item") ? event.touches[0].clientY : undefined;
    }, {passive:true});
    stage.addEventListener("touchmove", event => {
        if (sideTouch === undefined || !sideMax || event.touches.length !== 1) return;
        event.preventDefault();
        scrollSide(sideTouch - event.touches[0].clientY);
        sideTouch = event.touches[0].clientY;
    }, {passive:false});

    function layoutTiles() {
        const full = controls.fullscreen();
        if (!full) selection.leaveFullscreen();
        // Read stage dimensions before DOM mutations to avoid forced synchronous reflow.
        const stageWidth = stage.clientWidth, stageHeight = stage.clientHeight;
        for (const [id, tile] of streamTiles) {
            if (tile.classList.contains("ended") && !selection.matches(id, true)) {
                tile.remove();
                streamTiles.delete(id);
            }
        }
        const allTiles = [...stage.querySelectorAll<HTMLElement>("#videos > figure, #people > .media-participant-tile")];
        orderTiles(allTiles, lastState.participants);
        const tiles = allTiles.filter(presentationIncludes);
        const column = popOut.detached && presentation === "all";
        // Presentation filters do not change the call's selection.
        const focus = presentation === "speaker" ? -1 : tiles.findIndex(tile =>
            selection.matches(tile.dataset.identity!, tile.dataset.source === "screen_share"));
        for (const tile of allTiles) {
            tile.classList.toggle("presentation-hidden", !presentationIncludes(tile));
            const zoom = zoomStates.get(tile);
            if (zoom && tile !== tiles[focus]) zoom.reset();
        }
        const emptyText = !tiles.length ? !lastState.connected ? "Подключение…" :
            presentation === "video" ? "Нет включённых камер и трансляций" : "Нет трансляций" : "";
        if (emptyState.textContent !== emptyText) emptyState.textContent = emptyText;
        emptyState.hidden = !!tiles.length;
        const mobile = !popOut.detached && touchInput.matches;
        const {slots, toggle, first, last, side, column: track} = callLayout(stageWidth, stageHeight,
            tiles.length, focus, popOut.detached || stripOpen, mobile, column ? columnFirst : null, full,
            columnScroll.current);
        controls.sync(tiles[focus], mobile);
        columnFirst = first;
        pager.hidden = !last;
        const horizontal = track?.horizontal ?? false;
        if (pager.classList.contains("horizontal") !== horizontal) {
            pager.classList.toggle("horizontal", horizontal);
            previous.title = previous.ariaLabel = horizontal ? "Прокрутить влево" : "Прокрутить вверх";
            next.title = next.ariaLabel = horizontal ? "Прокрутить вправо" : "Прокрутить вниз";
        }
        previous.disabled = first === 0;
        next.disabled = first === last;
        stage.classList.toggle("column-mode", column);
        columnScroll.position(track);
        stripToggle.hidden = !toggle || popOut.detached || full;
        if (toggle) {
            stripToggle.title = stripToggle.ariaLabel = stripOpen ? "Скрыть участников" : "Показать участников";
            stripToggle.setAttribute("aria-expanded", String(stripOpen));
            Object.assign(stripToggle.style, {left: toggle.x + "px", top: toggle.y + "px",
                width: toggle.size + "px", height: toggle.size + "px", transform: "rotate(" + toggle.rotation + "deg)"});
        }
        const stripHeight = side ? Math.max(...slots.map((slot,i) => i === focus ? 0 : slot.y + slot.height)) : 0;
        sideMax = side ? Math.max(0, stripHeight - side.height) : 0;
        sideOffset = Math.min(sideOffset, sideMax);
        tileSizes.clear();
        tiles.forEach((tile, i) => {
            const slot = slots[i];
            const strip = side && i !== focus ? side : null;
            const y = slot.y - (strip ? sideOffset : 0);
            const hidden = columnScroll.hidden(slot, track) ||
                !!strip && (strip.height <= 0 || y + slot.height <= 0 || y >= strip.height);
            tile.classList.toggle("expanded", i === focus);
            tile.classList.toggle("strip-hidden", hidden);
            tile.classList.toggle("side-item", !!strip);
            Object.assign(tile.style, {
                left: (slot.x + (strip?.x ?? 0)) + "px", top: (y + (strip?.y ?? 0)) + "px",
                width: slot.width + "px", height: slot.height + "px",
                clipPath: strip && y < 0 ? "inset(" + -y + "px 0 0 0)" : "",
            });
            tileSizes.set(tile, {width: slot.width, height: slot.height});
            sizeTile(tile, slot.width, slot.height);
        });
        const tile = tiles[focus];
        const focusSlot = focus >= 0 ? slots[focus] : undefined;
        popOut.placeButton(full ? undefined : tile);
        if (tile) zoomStates.get(tile)?.paint(focusSlot?.width, focusSlot?.height);
        syncBackdropVideo(backdrop, focusedVideo(tile, lastState.tracks), full, popOut.detached);
        onStreamFocus(focusedStream(tile, lastState.tracks) ? tile : undefined);
        reportStreamViewports(allTiles, tileSizes);
    }
    const observer = new MutationObserver(layoutTiles);
    observer.observe(people, {childList:true});
    observer.observe(videos, {childList:true});
    observeStage();
    document.addEventListener("pointerdown", event => closeViewers(stage, event.target as Node));
    document.addEventListener("keydown", event => {
        if (event.key === "Escape" && !event.defaultPrevented && closeViewers(stage)) event.preventDefault();
    });

    function pauseHint(card: HTMLElement, name: string, visible: boolean, text: string) {
        let hint = card.querySelector<HTMLElement>("." + name);
        if (!visible) return hint?.remove();
        if (hint) return;
        hint = document.createElement("div");
        hint.className = name;
        hint.textContent = text;
        card.append(hint);
    }

    function attachTile(card: HTMLElement, identity: string, video?: HTMLVideoElement) {
        const stream = card.dataset.source === "screen_share";
        const local = card.dataset.local === "true";
        holdMenu(card, target => !target.closest("button,.media-stream-stats,.media-stream-viewers-popup"),
            event => openMenu(event, identity, stream ? "stream" : "participant", card), true);
        if (!stream) {
            const glow = document.createElement("span");
            glow.className = "media-speaking-glow";
            card.append(glow);
        }
        controls.bind(card, {
            activate: () => toggleFocus(identity, stream),
            suppressed: () => !!zoomStates.get(card)?.moved,
            settings: stream && local ? () => {
                if (popOut.detached) popOut.restore();
                document.getElementById("stream-settings")!.click();
            } : undefined,
            stop: stream ? () => {
                if (local) document.getElementById("stop-stream")!.click();
                else void streams.watch(identity, false).catch(() => error("Не удалось изменить просмотр трансляции."));
            } : undefined,
            picture: video && stream && !local && media.pictureInPictureSupported()
                ? () => openStreamPicture(identity) : undefined,
        }, video);
    }

    const reset = () => {
        controls.exit();
        selection.clear();
        speakerIdentity = "";
        speakerHasSpoken = false;
        stripOpen = true;
        popOut.restore();
        popOut.placeButton();
        syncBackdropVideo(backdrop, false, false, false);
    };
    const render = (state: Snapshot) => {
        lastState = state;
        if (state.connected) selection.reconcile(state.participants, watching, controls.fullscreen());
        if (presentation === "speaker") updateSpeaker(state);
        const mountedStreams = new Set<string>();
        for (const video of videos.querySelectorAll("video")) {
            const track = state.tracks.find(track => track.sid === video.dataset.trackSid);
            const person = state.participants.find(person => person.identity === track?.identity);
            const card = video.parentElement!;
            if (!person || !track) continue;
            if (!card.dataset.source) {
                card.dataset.source = track.source;
                card.dataset.local = String(person.local);
                attachTile(card, person.identity, video);
            }
            const label = card.querySelector("figcaption")!;
            tileLabel(label, participantName(person), person.local, person.voice, track.source === "screen_share");
            card.classList.add("media-tile", track.source === "camera" ? "media-participant-tile" : "media-stream-tile");
            card.dataset.identity = person.identity;
            card.dataset.source = track.source;
            card.dataset.local = String(person.local);
            if (track.source === "screen_share" && !zoomStates.has(card))
                zoomStates.set(card, streamZoom(card, video, () => reportStreamViewports([card], tileSizes)));
            card.classList.toggle("speaking", track.source === "camera" && person.speaking);
            const screen = track.source === "screen_share";
            if (screen) mountedStreams.add(person.identity);
            const paused = screen ? person.screenPaused : person.cameraPaused;
            const hiddenWindow = screen && person.local && state.sharingPaused;
            pauseHint(card, "media-tile-paused", !!paused,
                "Видео приостановлено: слабое соединение. Пробуем восстановить…");
            pauseHint(card, "media-sharing-paused", !!hiddenWindow, "Окно скрыто - зрители видят последний кадр");
            if(track.source==="screen_share")renderViewers(card, state, person.identity);
            let avatar = card.querySelector<HTMLElement>(".media-tile-avatar");
            if (!avatar) {
                avatar = document.createElement("div");
                avatar.className = "media-tile-avatar";
                const initial = document.createElement("span");
                initial.className = "media-tile-initial";
                avatar.append(initial);
                card.insertBefore(avatar, card.firstChild);
            }
            tileAvatar(avatar.querySelector<HTMLElement>(".media-tile-initial")!, person);
            card.classList.toggle("has-frame", video.videoWidth > 0 && video.videoHeight > 0);
            if (video.dataset.mediaFrameObserver !== "true") {
                video.dataset.mediaFrameObserver = "true";
                const syncFrame = () => card.classList.toggle("has-frame", video.videoWidth > 0 && video.videoHeight > 0);
                video.addEventListener("loadeddata", syncFrame);
                video.addEventListener("resize", syncFrame);
            }
        }
        const activeStreams = new Set<string>();
        for (const person of state.participants) {
            const id = person.identity;
            const ended = !person.screenSharing && selection.matches(id, true);
            if (person.local || (!person.screenSharing && !ended) || mountedStreams.has(id)) continue;
            activeStreams.add(id);
            let tile = streamTiles.get(id);
            if (!tile) {
                tile = document.createElement("figure");
                tile.className = "media-tile media-stream-tile media-stream-placeholder";
                tile.dataset.identity = person.identity;
                tile.dataset.source = "screen_share";
                const avatar = document.createElement("div"); avatar.className = "media-tile-avatar";
                const initial = document.createElement("span"); initial.className = "media-tile-initial";
                const announcement = document.createElement("strong");
                const actions = document.createElement("div");
                const watchNow = document.createElement("button");
                watchNow.textContent = "Смотреть трансляцию";
                watchNow.onclick = event => { event.stopPropagation(); toggleFocus(id, true); };
                const alongside = document.createElement("button");
                alongside.title = alongside.ariaLabel = "Смотреть вместе с другими трансляциями";
                const icon = document.createElementNS("http://www.w3.org/2000/svg", "svg");
                const use = document.createElementNS(icon.namespaceURI!, "use");
                use.setAttribute("href", "#i-eye");
                icon.append(use);
                alongside.append(icon);
                actions.append(watchNow, alongside);
                fitWatchActions(actions, watchNow, alongside);
                avatar.append(initial, announcement, actions);
                tile.append(avatar, document.createElement("figcaption"));
                alongside.onclick = event => { event.stopPropagation(); startWatching(id, true); };
                attachTile(tile, id);
                streamTiles.set(id, tile);
                videos.append(tile);
            }
            const resumed = tile.classList.contains("ended") && !ended;
            tile.classList.toggle("ended", ended);
            if (resumed && selection.matches(id, true)) startWatching(id, true);
            tileAvatar(tile.querySelector<HTMLElement>(".media-tile-initial")!, person);
            tileLabel(tile.querySelector("figcaption")!, participantName(person), false, person.voice, true, ended);
            tile.querySelector("strong")!.textContent = ended ? "Трансляция завершена"
                : "%1 ведёт трансляцию".replace("%1", () => participantName(person));
            tile.classList.toggle("loading", !ended && watching.has(id));
            renderViewers(tile, state, id);
        }
        for (const [identity, tile] of streamTiles) {
            if (!activeStreams.has(identity)) { tile.remove(); streamTiles.delete(identity); }
        }
    };
    function broadcast(id: string) {
        const local = lastState.participants.some(person => person.identity === id && person.local);
        selection.select(id, true, local);
        if (id && !local) startWatching(id, false);
        layoutTiles();
    }
    return Object.assign(render, { attachTile, leaveStream, switchStream, broadcast, reset,
        layout: layoutTiles, restore: popOut.restore, returnToCall: popOut.returnToCall, exitFullscreen: controls.exit });
}

export function mount(error: (message: string) => void, profiles?: ProfileLookup, actions?: VoiceActions) {
    if (profiles) profileFor = profiles;
    if (actions) voiceActions = actions;
    if (mounted) return;
    const media = (window as Window & { driscordMedia?: BrowserMedia }).driscordMedia!;
    const button = (id: string) => document.getElementById(id) as HTMLButtonElement;
    const videos = document.getElementById("videos")!;
    const people = document.getElementById("people")!;
    const streams = streamWatches(watching, media, id => renderVideos.leaveStream(id));
    const {watch: watchScreen} = streams;
    const renderVideos = videoLayout(media, error, openMediaMenu, streams, openStreamPicture, updateStreamFocus);
    media.setScreenBitrateMode(screenOptions.staticBitrate);
    media.setLocalScreenPreviewFps(previewSettings.fps);
    watchFromPreview = renderVideos.broadcast;
    closeSpaceBroadcast = () => {
        renderVideos.exitFullscreen();
        renderVideos.broadcast("");
        for (const id of watching)
            void watchScreen(id, false).catch(() => error("Не удалось изменить просмотр трансляции."));
    };
    const busy = new Set<HTMLButtonElement>();
    const soundSettings = new Map<string, { volume: number; muted: boolean }>();
    let showStreamStats = false;
    let statsTarget: HTMLElement | undefined;
    let statsRequestedAt = 0;
    resetStage = () => {
        menu.close();
        streams.reset();
        restoreWatch = false;
        voiceStats.setConnected(false);
        showStreamStats = false;
        renderVideos.reset();
        updateStreamFocus();
    };
    let updateCallActionBar: ((state: Snapshot) => void) | null = null;
    let restoreWatch = false;
    const modePreference = "driscord-voice-mode";
    let selfVoiceMode: "active" | "muted" | "deafened" = (() => {
        try {
            const value = localStorage.getItem(modePreference);
            if (value === "muted" || value === "deafened" || value === "active") return value;
        } catch { /* Browser storage can be disabled. */ }
        return media.snapshot().voiceMode === "deafened" ? "deafened" : media.snapshot().voiceMode === "muted" ? "muted" : "active";
    })();
    if (media.snapshot().voiceMode !== selfVoiceMode)
        void media.setVoiceMode(selfVoiceMode).catch(cause => error(cause instanceof Error ? cause.message : "Не удалось восстановить режим голоса."));
    let applyingVoiceMode = false;

    const menu = participantMenu();

    let cameraPreviewOutput: ((video: HTMLVideoElement | null) => void) | null = null;
    media.setVideoOutput((key, video) => {
        if (key === "cam:preview") cameraPreviewOutput?.(video);
    });

    function dialogShell(title: string) {
        const dialog = document.createElement("dialog");
        dialog.className = "media-action-dialog";
        const shell = document.createElement("div");
        shell.className = "media-dialog-shell";
        const header = document.createElement("header");
        header.className = "media-dialog-header";
        const heading = document.createElement("h2");
        heading.textContent = title;
        heading.id = "media-dialog-title";
        heading.tabIndex = -1;
        heading.autofocus = true;
        dialog.setAttribute("aria-labelledby", heading.id);
        header.append(heading);
        const body = document.createElement("div");
        body.className = "media-dialog-body";
        const footer = document.createElement("footer");
        footer.className = "media-dialog-footer";
        shell.append(header, body, footer);
        dialog.append(shell);
        document.body.append(dialog);
        return { dialog, heading, body, footer };
    }

    let cameraDialog: HTMLDialogElement | null = null;
    let refreshCameraDialog: (() => void) | null = null;
    function openCameraDialog() {
        if (cameraDialog) return;
        const { dialog, body, footer } = dialogShell("Камера");
        cameraDialog = dialog;
        dialog.classList.add("media-camera-dialog");
        const frame = document.createElement("div");
        frame.className = "media-camera-preview";
        const message = document.createElement("div");
        message.className = "media-camera-preview-message";
        message.textContent = "Запуск камеры…";
        frame.append(message);
        const device = comboBox("Камера", selectedDevices.camera, [], id => {
            selectedDevices.camera = id;
            savePreference("media-devices", selectedDevices);
            media.setCameraDevice(id);
        });
        device.element.hidden = true;
        const background = document.createElement("section");
        background.className = "media-dialog-background";
        const start = document.createElement("button");
        start.type = "button";
        start.className = "media-action-button media-dialog-button primary";
        start.textContent = "Включить";
        start.disabled = true;
        const cancel = document.createElement("button");
        cancel.type = "button";
        cancel.className = "media-action-button media-dialog-button";
        cancel.textContent = "Отмена";
        footer.append(start, cancel);
        body.append(frame, device.element, background);
        let cameraState: CameraSettings | null = null;
        let video: HTMLVideoElement | null = null;
        const update = () => {
            if (!cameraState) return;
            const hasFrame = !!video && video.videoWidth > 0 && video.videoHeight > 0;
            const ready = activeMediaLimits.canVideo && cameraState.supported && cameraState.devices.length > 0 && hasFrame && cameraState.preview === "on" &&
                !cameraState.backgroundLoading && cameraState.backgroundError === "";
            start.disabled = !ready;
            if (cameraState.backgroundLoading) message.textContent = "Загрузка эффекта фона…";
            else if (cameraState.backgroundError === "imageRequired") message.textContent = "Выберите фоновое изображение.";
            else if (cameraState.backgroundError) message.textContent = "Эффекты фона недоступны.";
            else if (cameraState.error === "permission") message.textContent = "Разрешите этому сайту использовать камеру в настройках браузера. Проверьте также системные разрешения.";
            else if (cameraState.error === "none" || (cameraState.preview === "failed" && cameraState.devices.length === 0))
                message.textContent = "Камера не найдена.";
            else if (cameraState.preview === "failed") message.textContent = "Не удалось открыть камеру.";
            else if (!cameraState.supported) message.textContent = "Камера недоступна в этом браузере.";
            else if (!hasFrame) message.textContent = "Запуск камеры…";
            message.hidden = hasFrame;
            device.element.hidden = !cameraState.devices.length;
            device.setOptions(cameraState.devices, selectedDevices.camera);
        };
        refreshCameraDialog = update;
        const setPreview = (next: HTMLVideoElement | null) => {
            if (video === next) return;
            video?.removeEventListener("loadeddata", update);
            video?.removeEventListener("resize", update);
            video?.remove();
            video = next;
            if (video) {
                video.autoplay = true;
                video.muted = true;
                video.playsInline = true;
                video.classList.add("media-camera-preview-video");
                video.addEventListener("loadeddata", update);
                video.addEventListener("resize", update);
                frame.prepend(video);
            }
            update();
        };
        cameraPreviewOutput = setPreview;
        const cleanupBackground = renderCameraBackgroundControls(background, media, settings => {
            cameraState = settings;
            update();
        });
        media.setCameraDevice(selectedDevices.camera);
        void media.openCameraPreview();
        dialog.addEventListener("close", () => {
            cameraPreviewOutput = null;
            refreshCameraDialog = null;
            cleanupBackground();
            setPreview(null);
            media.closeCameraPreview();
            removeAfterExit(dialog);
            cameraDialog = null;
        }, { once: true });
        cancel.onclick = () => dialog.close();
        start.onclick = () => {
            if (start.disabled) return;
            start.disabled = true;
            void perform(button("camera"), () => media.setCameraEnabled(true)).then(() => {
                if (media.snapshot().cameraEnabled) dialog.close();
                else update();
            });
        };
        dialog.addEventListener("click", event => {
            if (event.target === dialog) dialog.close();
        });
        dialog.showModal();
    }

    let shareDialog: HTMLDialogElement | null = null;
    let refreshShareDialog: (() => void) | null = null;
    function openShareDialog(edit = false) {
        if (shareDialog?.open) return;
        const { dialog, body, footer } = dialogShell(edit ? "Настройки трансляции" : "Транслировать экран");
        shareDialog = dialog;
        dialog.classList.add("media-share-dialog");
        dialog.dataset.edit = String(edit);
        const draft = { ...screenOptions };
        const { start, cancel, refresh: refreshShareLimits } = mountShareControls(
            body, footer, edit, draft, () => activeMediaLimits, () => {
                const { width, height, fps } = draft;
                Object.assign(screenOptions, { width, height, fps });
                savePreference("screen-settings", screenOptions);
            });
        refreshShareDialog = refreshShareLimits;
        dialog.addEventListener("close", () => {
            removeAfterExit(dialog);
            if (refreshShareDialog === refreshShareLimits) refreshShareDialog = null;
            shareDialog = null;
        }, { once: true });
        cancel.onclick = () => dialog.close();
        start.onclick = () => {
            if (start.disabled) return;
            cancel.disabled = true;
            refreshShareLimits();
            void (async () => {
                let applied = false;
                await perform(button("screen"), async () => {
                    await media.setScreenShareEnabled(true, {
                        audio: draft.audio,
                        codec: draft.codec,
                        fps: draft.fps,
                        bitrate: draft.bitrate,
                        width: draft.width,
                        height: draft.height,
                        update: edit,
                    });
                    applied = true;
                });
                if (applied && media.snapshot().screenSharing) {
                    Object.assign(screenOptions,draft);
                    savePreference("screen-settings",screenOptions);
                    dialog.close();
                } else {
                    cancel.disabled = false;
                    refreshShareLimits();
                }
            })();
        };
        dialog.addEventListener("click", event => {
            if (event.target === dialog) dialog.close();
        });
        dialog.showModal();
    }

    function setSelfVoiceMode(mode: "active" | "muted" | "deafened") {
        selfVoiceMode = mode;
        try { localStorage.setItem(modePreference, mode); } catch { /* Browser storage can be disabled. */ }
        refreshAlerts();
        const state = media.snapshot();
        if (state.connected) void perform(button(mode === "deafened" ? "deafen" : "mic"), () => media.setVoiceMode(mode));
        else void media.setVoiceMode(mode).then(() => render(media.snapshot()))
            .catch(cause => error(cause instanceof Error ? cause.message : "Не удалось изменить режим голоса."));
    }
    function openMediaMenu(event: MouseEvent, identity: string, kind: "participant" | "stream",
                           anchor = event.currentTarget as HTMLElement) {
        event.preventDefault();
        const person = media.snapshot().participants.find(candidate => candidate.identity === identity);
        const stream = kind === "stream";
        if (!person || (stream && !person.screenSharing)) return false;
        const local = person.local;
        const user = !stream && /^[1-9]\d*$/.test(identity);
        const inMainWindow = (action: () => void) => () => {
            if (anchor.ownerDocument !== document) renderVideos.restore();
            action();
        };
        const soundKind = stream ? "screen" : "voice";
        const currentSound = () => sound(identity, soundKind);
        const watch = stream && !local && !watching.has(identity);
        const watchError = (cause: unknown) =>
            error(cause instanceof Error ? cause.message : "Не удалось изменить просмотр трансляции.");
        menu.open(event, anchor.ownerDocument, {
            id: identity, stream,
            profile: user && voiceActions.profile ? inMainWindow(() => voiceActions.profile?.(identity, anchor)) : undefined,
            watch: watch ? () => { void renderVideos.switchStream(identity).catch(watchError); } : undefined,
            alongside: watch ? () => { void watchScreen(identity, true).catch(watchError); } : undefined,
            poke: user && !local && voiceActions.poke ? inMainWindow(() => voiceActions.poke?.(identity)) : undefined,
            canPoke: () => !!voiceActions.canPoke?.(identity),
            volume: !local ? {
                read: () => currentSound().volume,
                set: volume => peerSound(identity, soundKind, { volume }),
            } : undefined,
            mute: !local ? {
                checked: () => currentSound().muted,
                toggle: () => peerSound(identity, soundKind, { muted: !currentSound().muted }),
            } : undefined,
            soundboard: user && !local && voiceActions.muteSoundboard && voiceActions.soundboardMuted ? {
                checked: () => !!voiceActions.soundboardMuted?.(identity),
                toggle: () => voiceActions.muteSoundboard?.(identity, !voiceActions.soundboardMuted?.(identity)),
            } : undefined,
            video: !stream && !local ? {
                checked: () => hiddenCameras.has(identity),
                toggle: () => toggleCamera(identity),
            } : undefined,
            microphone: local && !stream ? {
                enabled: () => canSpeak,
                checked: () => selfVoiceMode !== "active",
                toggle: () => setSelfVoiceMode(selfVoiceMode === "active" ? "muted" : "active"),
            } : undefined,
            headphones: local && !stream ? {
                checked: () => selfVoiceMode === "deafened",
                toggle: () => setSelfVoiceMode(selfVoiceMode === "deafened" ? "active" : "deafened"),
            } : undefined,
            stats: stream ? { checked: () => showStreamStats, toggle: toggleStreamStats } : undefined,
            kick: user && !local && voiceActions.kick ? inMainWindow(() => voiceActions.kick?.(identity)) : undefined,
            canKick: () => !!voiceActions.canKick?.(identity),
            leave: stream && !local && !watch ? () => { void watchScreen(identity, false).catch(watchError); } : undefined,
            stop: stream && local ? () => { void perform(button("screen"), () => media.setScreenShareEnabled(false)); } : undefined,
        });
        return true;
    }
    openParticipantMenu = (event, identity, anchor) => openMediaMenu(event, identity, "participant", anchor);
    closeParticipantMenu = menu.close;

    let statsTimer = 0;
    let statsGeneration = 0;
    const voiceStats = mountVoiceStats(button("voice-stats"), {
        onOpenChanged(open) {
            const generation = ++statsGeneration;
            clearTimeout(statsTimer);
            if (open) void poll();
            async function poll() {
                const stats = await media.voiceConnectionStats().catch(() => undefined);
                if (generation !== statsGeneration) return;
                voiceStats.update(stats?.valid
                    ? { ...stats, voiceServerRegion: stats.roomRegion }
                    : { rttHistory: [] });
                statsTimer = window.setTimeout(poll, 2000);
            }
        },
    });

    // A media snapshot can still describe the previous transport during a rejoin.
    // Only expose live stats while both the call and its media are connected.
    let callConnected = button("voice-stats").closest("#voice-status")!.classList.contains("connected");
    let mediaConnected = false;
    setCallConnected = connected => {
        callConnected = connected;
        voiceStats.setConnected(callConnected && mediaConnected);
    };

    function sound(id: string, kind: "voice" | "screen") {
        const key = `${id}:${kind}`;
        let value = soundSettings.get(key);
        if (!value) {
            value = { volume: 1, muted: false };
            soundSettings.set(key, value);
        }
        return value;
    }

    function openStreamPicture(identity: string) {
        const person = media.snapshot().participants.find(candidate => candidate.identity === identity);
        if (!person || !watching.has(identity)) return;
        const key = /^\d+$/.test(identity) ? `u:${identity}` : `p:${identity}`;
        // Both views must update the same subscriptions and per-person volume.
        const opened = media.openPictureInPicture(key, {
            label: "Трансляция %1".replace("%1", () => participantName(person)),
            onError: () => error("Не удалось открыть PiP."),
            setSound: (volume, muted) => peerSound(identity, "screen", {volume, muted}),
            stop: () => {
                void watchScreen(identity, false).catch(() => error("Не удалось изменить просмотр трансляции."));
            },
            returnToCall: () => {
                voiceActions.returnToCall?.();
                renderVideos.broadcast(identity);
            },
        });
        if (opened) renderVideos.exitFullscreen();
        else error("Не удалось открыть PiP.");
    }

    function peerSound(id: string, kind: "voice" | "screen", change: Partial<{ volume: number; muted: boolean }>) {
        const value = { ...sound(id, kind), ...change };
        soundSettings.set(`${id}:${kind}`, value);
        menu.refresh();
        media.setPeerSound(id, kind, value.volume, value.muted);
        return value;
    }

    function toggleCamera(id: string) {
        if (hiddenCameras.has(id)) hiddenCameras.delete(id);
        else hiddenCameras.add(id);
        media.setCameraDisabled(id, hiddenCameras.has(id));
        render(media.snapshot());
    }

    function renderDesktopParticipants(state: Snapshot) {
        const cameraParticipants = new Set([...videos.querySelectorAll<HTMLElement>("figure[data-source='camera']")]
            .map(card => card.dataset.identity!).filter(Boolean));
        const existing = new Map(Array.from(people.children, node => [(node as HTMLElement).dataset.id!, node as HTMLElement]));
        for (const person of state.participants) {
            if (cameraParticipants.has(person.identity)) continue;
            let tile = existing.get(person.identity);
            if (!tile) {
                tile = document.createElement("div");
                tile.className = "media-participant-tile";
                tile.dataset.id = person.identity;
                tile.dataset.identity = person.identity;
                tile.setAttribute("role", "listitem");
                const avatar = document.createElement("span");
                avatar.className = "media-participant-avatar";
                const name = document.createElement("span");
                name.className = "media-participant-name";
                tile.append(avatar, name);
                people.append(tile);
                renderVideos.attachTile(tile, person.identity);
            }
            existing.delete(person.identity);
            tile.dataset.local = String(person.local);
            tile.dataset.source = person.camera ? "camera" : "participant";
            tile.classList.toggle("speaking", person.speaking);
            tileAvatar(tile.querySelector<HTMLElement>(".media-participant-avatar")!, person);
            const name = participantName(person);
            tileLabel(tile.querySelector(".media-participant-name")!, name, person.local, person.voice);
            tile.setAttribute("aria-label", `${name}${person.speaking ? ", говорит" : ""}`);
        }
        for (const tile of existing.values()) tile.remove();
        people.hidden = !state.participants.length;
    }

    type StreamStatView = {
        outgoing:boolean; title:HTMLElement; measured:HTMLElement; chart:SVGSVGElement;
        chartLines:Map<string,SVGPolylineElement>;
        rows:Map<string,{label:string;output:HTMLOutputElement}>;
        copy:HTMLButtonElement;
    };
    const streamStatViews=new WeakMap<HTMLElement,StreamStatView>();
    const streamStatHistory=new Map<string,{videoActual:number|undefined;videoTarget:number|undefined;audioActual:number|undefined}[]>();
    const statTemplate=(template:string,value:string)=>template.replace("%1",value);
    const statRate=(value:unknown)=>typeof value==="number"&&Number.isFinite(value)&&value>=0
        ? value>=10?String(Math.round(value)):value.toFixed(1) : "-";
    const statPair=(a:unknown,b:unknown)=>`${statRate(a)} / ${statRate(b)}`;
    const statMs=(value:unknown)=>typeof value==="number"&&Number.isFinite(value)&&value>=0?statTemplate("%1 мс",String(Math.round(value))):"-";
    const statFixed=(value:unknown,decimals:number)=>typeof value==="number"&&Number.isFinite(value)&&value>=0?value.toFixed(decimals):"-";
    const statSize=(w:unknown,h:unknown)=>typeof w==="number"&&w>0&&typeof h==="number"&&h>0?`${Math.round(w)} × ${Math.round(h)}`:"-";
    function createStreamStatView(overlay:HTMLElement,outgoing:boolean):StreamStatView{
        const title=document.createElement("strong");title.className="media-stream-stats-title";
        title.textContent=outgoing?"ВАША ТРАНСЛЯЦИЯ":"ТРАНСЛЯЦИЯ";
        const measured=document.createElement("strong");measured.className="media-stream-stats-measured";measured.textContent="- кбит/с";
        const chart=document.createElementNS("http://www.w3.org/2000/svg","svg");
        chart.classList.add("media-stream-stats-chart");
        chart.setAttribute("viewBox","0 0 304 52");
        chart.setAttribute("preserveAspectRatio","none");
        chart.setAttribute("role","img");chart.setAttribute("aria-label","История задержки аудио и видео");chart.toggleAttribute("hidden",outgoing);
        const grid=document.createElementNS(chart.namespaceURI,"g");grid.classList.add("media-stream-stats-grid");
        for (const y of [0,26,52]) {
            const line = document.createElementNS(chart.namespaceURI,"line");
            line.setAttribute("x1","0");
            line.setAttribute("x2","304");
            line.setAttribute("y1",String(y));
            line.setAttribute("y2",String(y));
            grid.append(line);
        }
        chart.append(grid);
        const scale = document.createElementNS(chart.namespaceURI,"text");
        scale.setAttribute("x","4");
        scale.setAttribute("y","10");
        chart.append(scale);
        const chartLines=new Map<string,SVGPolylineElement>();
        for(const [key,color] of [["videoTarget","var(--brand,#7584e8)"],["videoActual","var(--yellow,#e7b84b)"],["audioActual","var(--green,#43b581)"]]){
            const line=document.createElementNS("http://www.w3.org/2000/svg","polyline") as SVGPolylineElement;
            line.setAttribute("fill","none");line.setAttribute("stroke",color);
            line.setAttribute("stroke-width","2");line.setAttribute("vector-effect","non-scaling-stroke");chartLines.set(key,line);chart.append(line);
        }
        const details=document.createElement("div");details.className="media-stream-stats-details";
        const rows=new Map<string,{label:string;output:HTMLOutputElement}>();
        const add=(key:string,label:string)=>{
            const row=document.createElement("div");row.className="media-stream-stat-row";
            const name=document.createElement("span");name.textContent=label;
            const output=document.createElement("output");output.textContent="-";row.append(name,output);details.append(row);rows.set(key,{label,output});
        };
        if(outgoing){
            add("packets","Пакеты видео / аудио - с⁻¹");add("codec","Кодек");
            add("encoder","Кодировщик");add("encoding","Кодирование");add("capture","Захват / кадр/с");
            add("encoded","Размер кодированного видео / кадр/с");add("limitation","Ограничение");
            add("encodedSent","Закодировано / отправлено - с⁻¹");add("encodeTime","Время кодирования");add("target","Целевой битрейт");
        }else{
            add("videoDelay","Видео: джиттер-буфер / цель");add("audioDelay","Аудио: джиттер-буфер / цель");
            add("videoLoss","Потери / пропуски видео - с⁻¹");add("audioLoss","Маскирование / потери аудио - с⁻¹");
            add("receivedSize","Полученный размер");add("decodedSize","Декодированный размер");
            add("receiveDecode","Приём / декодирование видео, кадр/с");add("keyframes","Ключевые кадры видео - с⁻¹");
            add("decoder","Локальный декодер");add("decodeTime","Время декодирования");
            add("packets","Пакеты видео / аудио - с⁻¹");add("codec","Кодек");
        }
        const copy=document.createElement("button");copy.type="button";copy.className="media-stream-stats-copy";copy.textContent="Скопировать";details.append(copy);
        copy.setAttribute("aria-label","Скопировать статистику трансляции");
        const heading = document.createElement("div");
        heading.className = "media-stream-stats-heading";
        heading.append(title,measured,copy);
        overlay.classList.toggle("outgoing",outgoing);
        overlay.replaceChildren(heading,chart,details);
        return {outgoing,title,measured,chart,chartLines,rows,copy};
    }
    function updateStreamStatsChart(view:StreamStatView,id:string,video:Record<string,unknown>,audio?:Record<string,unknown>){
        if(view.outgoing)return;
        const sample={
            videoActual:typeof video.actualDelayMs==="number"&&video.actualDelayMs>=0?video.actualDelayMs:undefined,
            videoTarget:typeof video.targetDelayMs==="number"&&video.targetDelayMs>=0?video.targetDelayMs:undefined,
            audioActual:typeof audio?.actualDelayMs==="number"&&audio.actualDelayMs>=0?audio.actualDelayMs:undefined,
        };
        const capacity = 48; // kScreenStatsHistory in media_config.hpp
        const history = streamStatHistory.get(id) ?? [];
        history.push(sample);
        if (history.length > capacity) history.shift();
        streamStatHistory.set(id,history);
        const values = history.flatMap(item=>[item.videoActual,item.videoTarget,item.audioActual]
            .filter((v):v is number=>typeof v==="number" && Number.isFinite(v)));
        const maximum = Math.ceil(Math.max(80,...values)/50)*50;
        view.chart.querySelector("text")!.textContent = "%1 мс".replace("%1",String(maximum));
        for (const [key,line] of view.chartLines) {
            const points = history.map((item,index)=>{
                const value = item[key as keyof typeof item];
                if (value === undefined || !Number.isFinite(value)) return "";
                const x = index*304/(capacity-1);
                const y = 52 - Math.min(1,value/maximum)*52;
                return x + "," + y;
            });
            line.setAttribute("points",points.filter(Boolean).join(" "));
        }
    }
    function toggleStreamStats() {
        showStreamStats = !showStreamStats;
        renderVideos.layout();
    }
    function updateStreamFocus(tile?: HTMLElement) {
        statsAction.hidden = !tile;
        statsAction.setAttribute("aria-pressed", String(showStreamStats));
        const target = showStreamStats ? tile : undefined;
        if (target === statsTarget) return;
        statsTarget?.querySelector(".media-stream-stats")?.remove();
        streamStatHistory.clear();
        statsTarget = target;
        statsRequestedAt = 0;
        renderStreamStats();
    }
    function renderStreamStats() {
        const card = statsTarget;
        const id = card?.dataset.identity;
        if (!card?.isConnected || !id || Date.now() - statsRequestedAt < 1000) return;
        statsRequestedAt = Date.now();
        let overlay=card.querySelector<HTMLElement>(".media-stream-stats");
        if(!overlay){overlay=document.createElement("div");overlay.className="media-stream-stats";overlay.textContent="Сбор статистики…";card.append(overlay);}
        void media.screenStreamStats(id,id).then(result=>{
            if(!overlay?.isConnected)return;
            const video=result.video;
            if(!result.valid||!video){overlay.textContent="Статистика недоступна";streamStatViews.delete(overlay);return;}
            const outgoing=!!result.outgoing;
            let view=streamStatViews.get(overlay);if(!view||view.outgoing!==outgoing)view=createStreamStatView(overlay,outgoing);streamStatViews.set(overlay,view);
            const audio=result.audio;
            view.measured.textContent=typeof result.measuredKbps==="number"&&Number.isFinite(result.measuredKbps)
                ? statTemplate("%1 кбит/с",result.measuredKbps.toFixed(1)):"- кбит/с";
            const values=new Map<string,string>([["packets",statPair(video.packetsPerSecond,audio?.packetsPerSecond)],
                ["codec",typeof video.codec==="string"&&video.codec?video.codec:"-"]]);
            if(outgoing){
                const encoder=typeof video.encoder==="string"&&video.encoder?video.encoder:"-";
                const hardware=typeof video.encoderHardware==="boolean"
                    ? video.encoderHardware?"GPU (аппаратное ускорение)":"CPU (программно)":"-";
                const limitation=video.transmitting===false?"Видеокадры не отправляются":
                    typeof video.limitation==="string"&&video.limitation?({none:"Нет",cpu:"CPU",bandwidth:"Пропускная способность",other:"Другое"} as Record<string,string>)[video.limitation]||"-":"-";
                values.set("encoder",encoder);values.set("encoding",encoder==="-"?"-":hardware);
                values.set("capture",`${statSize(video.sourceWidth,video.sourceHeight)} / ${statFixed(video.sourceFps,1)}`);
                values.set("encoded",`${statSize(video.width,video.height)} / ${statFixed(video.fps,1)}`);
                values.set("limitation",limitation);values.set("encodedSent",statPair(video.framesEncodedPerSecond,video.framesSentPerSecond));
                values.set("encodeTime",typeof video.encodeMs==="number"&&Number.isFinite(video.encodeMs)&&video.encodeMs>=0
                    ? statTemplate("%1 мс/кадр",video.encodeMs.toFixed(2)):"-");
                values.set("target",typeof video.targetKbps==="number"&&Number.isFinite(video.targetKbps)?`${Math.round(video.targetKbps)} кбит/с`:"-");
            }else{
                values.set("videoDelay",`${statMs(video.actualDelayMs)} / ${statMs(video.targetDelayMs)}`);
                values.set("audioDelay",`${statMs(audio?.actualDelayMs)} / ${statMs(audio?.targetDelayMs)}`);
                values.set("videoLoss",statPair(video.packetsLostPerSecond,video.framesDroppedPerSecond));
                values.set("audioLoss",statPair(audio?.concealedSamplesPerSecond,audio?.packetsLostPerSecond));
                values.set("receivedSize","-");values.set("decodedSize",statSize(video.width,video.height));
                values.set("receiveDecode",statPair(video.framesReceivedPerSecond,video.framesDecodedPerSecond));
                values.set("keyframes",typeof video.framesDecodedPerSecond==="number"&&video.framesDecodedPerSecond>=0?statRate(video.keyFramesPerSecond):"-");
                const decoder=typeof video.decoder==="string"&&video.decoder?video.decoder:"-";
                const decoderHardware=typeof video.decoderHardware==="boolean"
                    ? statTemplate(video.decoderHardware?"%1 (аппаратно)":"%1 (программно)",decoder):"-";
                values.set("decoder",decoder==="-"?decoder:decoderHardware);
                values.set("decodeTime",typeof video.decodeMs==="number"&&Number.isFinite(video.decodeMs)&&video.decodeMs>=0
                    ? statTemplate("%1 мс/кадр",video.decodeMs.toFixed(2)):"-");
                updateStreamStatsChart(view,id,video,audio);
            }
            for (const [key,value] of values) {
                const row = view.rows.get(key);
                if (row) row.output.title = row.output.textContent = value;
            }
            view.copy.onclick=event=>{
                event.stopPropagation();if(!navigator.clipboard)return;
                const lines=[view.title.textContent||"ТРАНСЛЯЦИЯ",view.measured.textContent||"-",...[...view.rows.values()].map(row=>`${row.label}: ${row.output.textContent||"-"}`)];
                void navigator.clipboard.writeText(lines.join("\n")).catch(()=>error("Не удалось скопировать статистику."));
            };
        }).catch(()=>{if(overlay?.isConnected){overlay.textContent="Статистика недоступна";streamStatViews.delete(overlay);}});
    }
    function render(state: Snapshot) {
        const previous = activeParticipants;
        activeParticipants = state.participants;
        overlay?.refresh();
        menu.refresh(activeParticipants);
        if (previous.length !== activeParticipants.length || activeParticipants.some((person, i) =>
            person.identity !== previous[i].identity || person.watching !== previous[i].watching ||
            person.screenSharing !== previous[i].screenSharing)) voiceActions.activityChanged?.();
        updateCallActionBar?.(state);
        mediaConnected = state.connected;
        voiceStats.setConnected(callConnected && mediaConnected);
        const microphone = button("mic");
        const headphones = button("deafen");
        microphone.setAttribute("aria-pressed", String(selfVoiceMode === "active"));
        microphone.title = microphone.ariaLabel = selfVoiceMode === "active" ? "Выключить микрофон" : "Включить микрофон";
        headphones.setAttribute("aria-pressed", String(selfVoiceMode === "deafened"));
        headphones.title = headphones.ariaLabel = selfVoiceMode === "deafened" ? "Включить звук" : "Отключить звук";
        microphone.disabled = busy.has(microphone);
        headphones.disabled = busy.has(headphones);
        const camera = button("camera");
        const screen = button("screen");
        camera.setAttribute("aria-pressed", String(state.cameraEnabled));
        camera.title = camera.ariaLabel = state.cameraEnabled ? "Выключить камеру" : "Включить камеру";
        camera.disabled = !state.connected || busy.has(camera) || (!state.cameraEnabled && !navigator.mediaDevices?.getUserMedia);
        screen.setAttribute("aria-pressed", String(state.screenSharing));
        const source = document.getElementById("stream-source")!;
        const label = document.getElementById("stream-state")!;
        const surface = state.sharingSurface === "browser" ? "Вкладка" : state.sharingSurface === "window" ? "Окно" : "Экран";
        const title = state.sharingSource || "";
        source.textContent = source.title = title && !/^[a-zA-Z0-9+/_=-]{20,}$/.test(title) ? title : surface;
        const paused = state.sharingPaused || state.participants.some(person => person.local && person.screenPaused);
        const limit = Math.min(state.sharingMaxFps || 0, screenOptions.fps);
        label.classList.toggle("limited", !paused && limit > 0);
        label.textContent = paused ? "Пауза" : limit > 0
            ? "В эфире, до %1 кадр/с".replace("%1",String(limit)) : "В эфире";
        screen.title = screen.ariaLabel = state.screenSharing ? "Остановить трансляцию" : "Показать экран";
        screen.disabled = !state.connected || busy.has(screen) || (!state.screenSharing && !navigator.mediaDevices?.getDisplayMedia);
        const resume = document.getElementById("resume") as HTMLButtonElement | null;
        if (resume) resume.hidden = !state.connected || !state.audioPlaybackBlocked;

        if (state.connected && state.voiceMode !== selfVoiceMode && !applyingVoiceMode) {
            applyingVoiceMode = true;
            void media.setVoiceMode(selfVoiceMode).catch(cause => error(cause instanceof Error ? cause.message : "Не удалось изменить режим голоса."))
                .finally(() => { applyingVoiceMode = false; });
        }
        if (state.connection === "disconnected") restoreWatch = true;
        if (state.connection === "disconnected" && cameraDialog?.open) cameraDialog.close();
        if (!state.screenSharing && shareDialog?.dataset.edit === "true") shareDialog.close();
        if (state.connected && restoreWatch) {
            restoreWatch = false;
            for (const id of hiddenCameras) media.setCameraDisabled(id, true);
            for (const id of watching)
                void watchScreen(id, true).catch(cause => error(cause instanceof Error ? cause.message : "Не удалось восстановить трансляцию."));
        }
        if (state.connected) streams.reconcile(state.participants, () => error("Не удалось обновить список просмотров."));
        renderVideos(state);
        renderDesktopParticipants(state);
        renderVideos.layout();
    }

    async function perform(control: HTMLButtonElement, action: () => Promise<unknown>) {
        busy.add(control);
        control.disabled = true;
        try {
            await action();
        } catch (cause) {
            if (cause instanceof DOMException && cause.name === "NotAllowedError")
                error(control.id === "screen" ? "Показ экрана отменён или запрещён." : "Браузер не разрешил доступ к устройству.");
            else error(cause instanceof Error ? cause.message : "Устройство недоступно");
        } finally {
            busy.delete(control);
            control.disabled = false;
            render(media.snapshot());
        }
    }

    button("mic").onclick = () => setSelfVoiceMode(selfVoiceMode === "active" ? "muted" : "active");
    button("deafen").onclick = () => setSelfVoiceMode(selfVoiceMode === "deafened" ? "active" : "deafened");
    button("camera").onclick = () => media.snapshot().cameraEnabled
        ? perform(button("camera"), () => media.setCameraEnabled(false))
        : openCameraDialog();
    button("screen").onclick = () => media.snapshot().screenSharing
        ? perform(button("screen"), () => media.setScreenShareEnabled(false))
        : openShareDialog();
    const streamSettingsButton = document.getElementById("stream-settings") as HTMLButtonElement | null;
    if (streamSettingsButton) streamSettingsButton.onclick = () => {
        if (media.snapshot().screenSharing) openShareDialog(true);
    };
    const resumeButton = document.getElementById("resume") as HTMLButtonElement | null;
    if (resumeButton) resumeButton.onclick = () => perform(resumeButton, () => media.startAudio());

    const callActionBar = document.createElement("div");
    callActionBar.className = "call-action-bar";
    callActionBar.setAttribute("role", "group");
    callActionBar.setAttribute("aria-label", "Управление звонком");
    const addActionBarButton = (control: string, iconName: string, label: string, action: () => void) => {
        const actionButton = document.createElement("button");
        actionButton.type = "button";
        actionButton.className = "call-action-button";
        actionButton.dataset.control = control;
        actionButton.title = actionButton.ariaLabel = label;
        const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
        svg.setAttribute("aria-hidden", "true");
        const use = document.createElementNS(svg.namespaceURI!, "use");
        use.setAttribute("href", `#i-${iconName}`);
        svg.append(use);
        actionButton.append(svg);
        actionButton.onclick = action;
        callActionBar.append(actionButton);
        return actionButton;
    };
    addActionBarButton("mic", "mic", "Выключить микрофон", () => button("mic").click());
    addActionBarButton("deafen", "headphones", "Отключить звук собеседников", () => button("deafen").click());
    const soundboardButton = addActionBarButton("soundboard", "voice", "Звуковая панель",
        () => voiceActions.soundboard?.(callActionBar.ownerDocument));
    const statsAction = addActionBarButton("stats", "signal", "Статистика трансляции", toggleStreamStats);
    statsAction.hidden = true;
    const moreButton = addActionBarButton("more", "more-horizontal", "Ещё", () => openCallMore());
    moreButton.setAttribute("aria-haspopup", "dialog");
    const disconnectButton = addActionBarButton("disconnect", "x", "Отключиться", () => {
        renderVideos.exitFullscreen();
        button("leave").click();
    });
    disconnectButton.classList.add("danger");
    const cameraAction = addActionBarButton("camera", "camera", "Включить камеру", () => {
        if (!media.snapshot().cameraEnabled) {
            renderVideos.exitFullscreen();
            renderVideos.restore();
        }
        button("camera").click();
    });
    soundboardButton.before(cameraAction);
    const returnAction = addActionBarButton("return", "arrow-left", "Вернуться к звонку", renderVideos.returnToCall);
    disconnectButton.before(returnAction);
    const callHost = document.getElementById("call")!;
    const stage = document.getElementById("call-stage")!;
    callHost.append(callActionBar);

    const callMoreDialog = document.createElement("dialog");
    callMoreDialog.className = "call-more-dialog";
    const callMoreActions = document.createElement("div");
    callMoreActions.className = "call-more-actions";
    callMoreDialog.append(callMoreActions);
    document.body.append(callMoreDialog);
    // Fullscreen only paints descendants of the stage. Reuse the live controls
    // so the normal, fullscreen and detached bars share mute and device state.
    stage.addEventListener("fullscreenchange", () => {
        if (callMoreDialog.open) callMoreDialog.close();
        (document.fullscreenElement === stage ? stage : callHost).append(callActionBar);
    });
    function openCallMore() {
        callMoreActions.replaceChildren();
        const addMoreAction = (label: string, action: () => void, disabled = false) => {
            const item = document.createElement("button");
            item.type = "button";
            item.className = "call-more-action";
            item.textContent = label;
            item.disabled = disabled;
            item.onclick = () => { callMoreDialog.close(); action(); };
            callMoreActions.append(item);
        };
        addMoreAction(cameraAction.title, () => cameraAction.click(), cameraAction.disabled);
        if (!statsAction.hidden) addMoreAction("Статистика трансляции", toggleStreamStats);
        if (document.fullscreenElement === stage)
            addMoreAction("Выйти из полноэкранного режима", renderVideos.exitFullscreen);
        addMoreAction("Закрыть", () => {});
        callMoreDialog.showModal();
    }
    updateCallActionBar = state => {
        const mic = callActionBar.querySelector<HTMLButtonElement>('[data-control="mic"]')!;
        const deafen = callActionBar.querySelector<HTMLButtonElement>('[data-control="deafen"]')!;
        mic.disabled = !canSpeak;
        mic.setAttribute("aria-pressed", String(selfVoiceMode === "active"));
        mic.title = mic.ariaLabel = selfVoiceMode === "active" ? "Выключить микрофон" : "Включить микрофон";
        deafen.setAttribute("aria-pressed", String(selfVoiceMode === "deafened"));
        mic.querySelector("use")?.setAttribute("href", selfVoiceMode === "active" ? "#i-mic" : "#i-mic-off");
        deafen.querySelector("use")?.setAttribute("href", selfVoiceMode === "deafened" ? "#i-headphones-off" : "#i-headphones");
        cameraAction.title = cameraAction.ariaLabel = state.cameraEnabled ? "Выключить камеру" : "Включить камеру";
        cameraAction.querySelector("use")!.setAttribute("href", state.cameraEnabled ? "#i-video-off" : "#i-camera");
        cameraAction.setAttribute("aria-pressed", String(state.cameraEnabled));
        cameraAction.disabled = !state.cameraEnabled && !activeMediaLimits.canVideo;
        soundboardButton.hidden = button("soundboard").hidden;
        soundboardButton.disabled = !state.connected;
        disconnectButton.disabled = false;
    };
    window.addEventListener("driscord-media-state", event => render((event as CustomEvent<Snapshot>).detail));
    refreshParticipants = () => {
        const state = media.snapshot();
        if (state.participants.length) render(state);
    };
    render(media.mount(videos));
    refreshMediaLimitViews = () => {
        refreshCameraDialog?.();
        refreshShareDialog?.();
        render(media.snapshot());
    };
    window.setInterval(renderStreamStats, 1000);
    mounted = true;
}
