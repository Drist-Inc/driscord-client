// Each open tab receives the same event. Let the active tab claim it even
// when it suppresses the toast because the user is already reading that chat.
const key = "driscord.notification-tabs.v1";
const retentionMs = 15_000;
const maxEntries = 96;

export function messageNotificationsForTabs() {
    const seen = new Map<string, number>();
    function claimInStorage(id: string) {
        const now = Date.now();
        for (const [entry, expires] of seen) {
            if (expires <= now || expires > now + retentionMs) seen.delete(entry);
        }
        try {
            const recent: unknown = JSON.parse(localStorage.getItem(key) ?? "[]");
            if (Array.isArray(recent)) {
                for (const entry of recent.slice(-maxEntries)) {
                    if (Array.isArray(entry) && typeof entry[0] === "string" && typeof entry[1] === "number" &&
                        entry[1] > now && entry[1] <= now + retentionMs) seen.set(entry[0], entry[1]);
                }
            }
        } catch { /* Storage may be disabled in this browser context. */ }
        const first = !seen.has(id);
        if (first) seen.set(id, now + retentionMs);
        while (seen.size > maxEntries) seen.delete(seen.keys().next().value!);
        if (first) {
            // Only account/message identifiers and expiry times, never chat content.
            try { localStorage.setItem(key, JSON.stringify([...seen])); }
            catch { /* Keep deduplicating within this tab. */ }
        }
        return first;
    }
    return async (account: string, message: string, focused: boolean) => {
        if (!account || !message) return false;
        const id = account + ":" + message;
        const arrived = Date.now();
        const locks = globalThis.navigator?.locks;
        if (!focused) {
            // Add jitter only for browsers without cross-tab mutual exclusion.
            const wait = locks ? 120 : 120 + Math.random() * 80;
            await new Promise(resolve => setTimeout(resolve, wait));
            if (Date.now() - arrived >= retentionMs) return false;
        }
        if (!locks) return claimInStorage(id);
        // Releasing a lock after writing localStorage is racy: another renderer
        // may not see the write yet. Keep the claim itself for the delivery window.
        return new Promise<boolean>(resolve => {
            locks.request(key + ":" + id, {ifAvailable:true}, lock => {
                resolve(!!lock);
                if (lock) return new Promise<void>(release => setTimeout(release, retentionMs));
            }).catch(() => resolve(claimInStorage(id)));
        });
    };
}
