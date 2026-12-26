// Only UI preferences can fall back to tab memory. Diagnostics require readable storage.
const memory = new Map<string, string | null>();
export const preferences = {
    getItem(key: string) {
        if (memory.has(key)) return memory.get(key)!;
        try { return localStorage.getItem(key); }
        catch { return null; }
    },
    setItem(key: string, value: string | null) {
        try {
            if (value === null) localStorage.removeItem(key);
            else localStorage.setItem(key, value);
            memory.delete(key);
        } catch { memory.set(key, value); }
    },
    removeItem(key: string) { preferences.setItem(key, null); },
};

const disabled = new Set<string>();

function telemetryKey(user: string, media: boolean) {
    return (media ? "driscord-media-telemetry:" : "driscord-telemetry:") + user;
}

export function telemetryChoice(user?: string, media = false) {
    try {
        if (!user || location.protocol !== "https:" || sessionStorage.getItem("DRISCORD_API_DIAGNOSTICS") === "0")
            return undefined;
        const key = telemetryKey(user, media);
        const saved = localStorage.getItem(key);
        return (saved === null || saved === "true") && !disabled.has(key) && sessionStorage.getItem(key) !== "false";
    } catch { return undefined; }
}

export function setTelemetryChoice(user: string, enabled: boolean, media = false) {
    if (enabled && telemetryChoice(user, media) === undefined) return undefined;
    const key = telemetryKey(user, media);
    try {
        if (enabled) sessionStorage.removeItem(key);
        localStorage.setItem(key, String(enabled));
        disabled.delete(key);
    } catch {
        // Keep this tab disabled across reloads if the account setting could not be saved.
        disabled.add(key);
        try { sessionStorage.setItem(key, "false"); } catch { /* Keep the in-memory veto. */ }
        return undefined;
    }
    return telemetryChoice(user, media) === true;
}
