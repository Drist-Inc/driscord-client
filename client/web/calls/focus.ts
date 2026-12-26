type Peer = {identity: string; local: boolean; screenSharing: boolean};

// FocusPolicy follows roster identities. A video element can disappear during
// track replacement without the participant having left the room.
export function callFocus() {
    let identity = "";
    let stream = false;
    let local = false;
    let restore = "";

    function select(id: string, screen: boolean, own = false) {
        identity = id;
        local = own;
        stream = screen && !!id;
        restore = "";
    }
    function matches(id: string, screen: boolean) {
        return identity === id && stream === screen;
    }
    function clear() { select("", false); }
    function toggle(id: string, screen: boolean, own: boolean) {
        if (matches(id, screen)) clear();
        else select(id, screen, own);
    }
    function switchStream(id: string) {
        restore = "";
        if (stream && identity !== id) clear();
    }
    function leaveStream(id: string) {
        if (restore === id || matches(id, true)) clear();
    }
    function leaveFullscreen() { restore = ""; }

    function reconcile(peers: readonly Peer[], watching: ReadonlySet<string>, fullscreen: boolean) {
        if (!fullscreen) leaveFullscreen();
        if (restore) {
            if (watching.has(restore) && peers.some(peer =>
                peer.identity === restore && !peer.local && peer.screenSharing)) select(restore, true);
            return;
        }
        if (!identity) return;
        const peer = peers.find(person => person.identity === identity);
        if (!peer) {
            if (fullscreen && stream && !local) restore = identity;
            identity = "";
            stream = false;
        } else if (stream && peer.local && !peer.screenSharing) clear();
    }

    return {get selected() { return !!identity; }, matches, select, toggle, clear,
        switchStream, leaveStream, leaveFullscreen, reconcile};
}
