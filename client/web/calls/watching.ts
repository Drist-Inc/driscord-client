type Peer = {identity: string; sid?: string; screenSharing: boolean};
type WatchMedia = {
    snapshot(): {connected: boolean; participants: readonly Peer[]};
    pictureInPictureActive(identity: string): boolean;
    setViewport(identity: string, source: "screen_share", width: number, height: number): void;
    watch(identity: string, enabled: boolean): Promise<void>;
};

// Mirror Session::watch and reconcile_streams. LiveKit changes subscriptions
// synchronously, then awaits the roster attribute write. Never let a late
// reply from another selection or room undo the current one.
export function streamWatches(watching: Set<string>, media: WatchMedia, leave: (id: string) => void) {
    const requests = new Map<string, object>();
    const sessions = new Map<string, string>();

    async function watch(id: string, enabled: boolean, ended = false) {
        const request = {};
        requests.set(id, request);
        if (enabled) {
            watching.add(id);
            const sid = media.snapshot().participants.find(person => person.identity === id)?.sid;
            if (sid) sessions.set(id, sid);
        } else {
            watching.delete(id);
            if (!ended) {
                sessions.delete(id);
                leave(id);
            }
        }
        // Screen subscription only needs visibility until the first frame.
        media.setViewport(id, "screen_share", +enabled, +enabled);
        try {
            await media.watch(id, enabled);
        } catch (cause) {
            if (requests.get(id) !== request) return;
            if (enabled) {
                watching.delete(id);
                sessions.delete(id);
                leave(id);
                media.setViewport(id, "screen_share", 0, 0);
                // setAttributes can fail after both video and audio were enabled.
                void media.watch(id, false).catch(() => {});
            }
            throw cause;
        } finally {
            if (requests.get(id) === request) requests.delete(id);
        }
    }

    async function switchTo(id: string) {
        const changes = [];
        for (const prior of sessions.keys()) if (!watching.has(prior)) sessions.delete(prior);
        for (const other of [...watching]) {
            if (other !== id && !media.pictureInPictureActive(other)) changes.push(watch(other, false));
        }
        if (!watching.has(id)) changes.push(watch(id, true));
        await Promise.all(changes);
    }

    function reconcile(peers: readonly Peer[], fail: () => void) {
        for (const peer of peers) {
            if (!peer.screenSharing || !peer.sid) continue;
            const old = sessions.get(peer.identity);
            if (watching.has(peer.identity)) sessions.set(peer.identity, peer.sid);
            else if (old) {
                // Restarting a stopped share in the same session only rejoins
                // the focused tile. A returning participant gets a new SID.
                sessions.delete(peer.identity);
                if (old !== peer.sid) void watch(peer.identity, true).catch(fail);
            }
        }
        for (const id of watching) {
            if (peers.some(person => person.identity === id && person.screenSharing)) continue;
            // LiveKit unpublishes tracks synchronously before a room disconnect.
            const request = requests.get(id);
            queueMicrotask(() => {
                if (!watching.has(id) || requests.get(id) !== request) return;
                const current = media.snapshot();
                if (current.connected && !current.participants.some(person => person.identity === id && person.screenSharing))
                    void watch(id, false, true).catch(fail);
            });
        }
    }

    function reset() {
        requests.clear();
        sessions.clear();
        watching.clear();
    }
    return {watch, switchTo, reconcile, reset};
}
