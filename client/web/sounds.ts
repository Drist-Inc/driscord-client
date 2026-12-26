// The same lazy-loaded PCM clips as the native notification player.
type Cue = "message" | "ring" | "calling";
const clips = { message: "message", ring: "call_ringing", calling: "call_calling" };
const active = new Map<Cue, HTMLAudioElement>();
let incoming = "";
let outgoingUntil = "";
let incomingPending = false;
let ringTimer: number | undefined;
let outgoingTimer: number | undefined;

function stop(cue: Cue) {
    if (cue === "ring") clearTimeout(ringTimer);
    const audio = active.get(cue);
    if (!audio) return;
    active.delete(cue);
    audio.pause();
}

function volume(cue: Cue) {
    const preference = cue === "message" ? "message" : "ring";
    try {
        if (localStorage.getItem("driscord-" + preference) === "false" ||
            localStorage.getItem("driscord-voice-mode") === "deafened") return 0;
        const value = Number(localStorage.getItem("driscord-notification-volume") ?? 60);
        return Number.isFinite(value) ? Math.min(1, Math.max(0, value / 100)) : .6;
    } catch { return 0; }
}

function route(audio: HTMLAudioElement) {
    if (!audio.setSinkId) return;
    try {
        const output = JSON.parse(localStorage.getItem("driscord.media-devices") ?? "{}").output;
        return audio.setSinkId(output && output !== "default" ? output : "");
    } catch { /* Invalid device preferences fall back to the browser default. */ }
}

export function refreshAlerts() {
    for (const [cue, audio] of active) {
        audio.volume = volume(cue);
        if (!audio.volume) stop(cue);
        else void route(audio)?.catch(() => {});
    }
}

export async function playAlert(cue: Cue, repeat = false) {
    stop(cue);
    const level = volume(cue);
    if (!level) return;
    const audio = new Audio("/" + clips[cue] + ".wav");
    active.set(cue, audio);
    audio.volume = level;
    audio.loop = cue === "calling";
    let onceMore = repeat;
    audio.onended = () => {
        if (active.get(cue) !== audio) return;
        if (!onceMore) return stop(cue);
        onceMore = false;
        void audio.play().catch(() => { if (active.get(cue) === audio) stop(cue); });
    };
    try {
        await route(audio)?.catch(() => {});
        if (active.get(cue) === audio) await audio.play();
    } catch {
        // Autoplay can be blocked before the first user gesture.
        if (active.get(cue) === audio) stop(cue);
    }
}

export function incomingRinging(id: string, pending = !!id) {
    if (pending !== incomingPending) {
        incomingPending = pending;
        syncOutgoing();
    }
    if (id === incoming) return;
    incoming = id;
    stop("ring");
    if (id) {
        void playAlert("ring", true);
        ringTimer = window.setTimeout(() => stop("ring"), 12000);
    }
}

export function outgoingRinging(until: string) {
    if (outgoingUntil === until) return;
    outgoingUntil = until;
    syncOutgoing();
}

function syncOutgoing() {
    clearTimeout(outgoingTimer);
    const remaining = Date.parse(outgoingUntil) - Date.now();
    if (incomingPending || !(remaining > 0)) {
        stop("calling");
        return;
    }
    // A group name update must not restart the clip or extend the invitation.
    if (!active.has("calling")) void playAlert("calling");
    outgoingTimer = window.setTimeout(() => stop("calling"), Math.min(remaining, 0x7fffffff));
}

window.addEventListener("pagehide", () => {
    outgoingRinging("");
    for (const cue of active.keys()) stop(cue);
});
