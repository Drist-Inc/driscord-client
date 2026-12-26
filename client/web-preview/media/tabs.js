const transferTimeoutMs = 5000;

export function createCallTabs(session, clearPeerSounds) {
    let callTabs = null;
    let callClaim = null;

    function publishTabCall(detail, force = false) {
        const lease = callTabs?.lease;
        if (!lease) return;
        detail ??= session.snapshot();
        const state = {
            ...lease.place,
            connection: detail.connection === "disconnected" ? "connecting" : detail.connection,
            voiceMode: detail.voiceMode,
            screenSharing: detail.screenSharing,
            cameraEnabled: detail.cameraEnabled,
        };
        const serialized = JSON.stringify(state);
        if (force || serialized !== lease.lastState) {
            lease.lastState = serialized;
            callTabs.channel.postMessage({ owner: lease.id, state });
        }
    }

    function releaseTabCall() {
        callClaim?.controller?.abort();
        callClaim = null;
        clearPeerSounds();
        const tabs = callTabs;
        const lease = tabs?.lease;
        if (!lease) return;
        tabs.lease = null;
        session.afterDisconnect(() => {
            if (callTabs === tabs)
                tabs.channel.postMessage({ owner: lease.id, state: null });
            lease.release();
        });
    }

    function watchTabCalls(account, notify, transfer) {
        if (callTabs?.account === account) {
            callTabs.transfer = transfer;
            return;
        }
        if (callTabs) {
            session.disconnectMedia();
            releaseTabCall();
            callTabs.observer?.abort();
            callTabs.channel.close();
            callTabs = null;
        }
        if (!account || !navigator.locks || typeof BroadcastChannel !== "function") return;

        const name = `driscord-call:${account}`;
        let channel;
        try { channel = new BroadcastChannel(name); }
        catch { return; }
        const tabs = { account, name, channel, notify, transfer, lease: null, owner: null, observer: null };
        callTabs = tabs;
        function clear() {
            tabs.owner = null;
            tabs.observer?.abort();
            tabs.observer = null;
            notify(null);
            channel.postMessage({ request: "state" });
        }
        channel.onmessage = ({ data }) => {
            if (data?.request === "state") {
                publishTabCall(null, true);
                return;
            }
            if (data?.request === "transfer") {
                // A frozen tab may receive this message after the other tab has given up.
                if (data.expiresAt !== undefined && data.expiresAt <= Date.now()) return;
                const lease = tabs.lease;
                if (lease && data.owner === lease.id && !lease.transferring) {
                    lease.transferring = true;
                    tabs.transfer();
                }
                return;
            }
            if (tabs.lease || !data?.owner) return;
            if (!data.state) {
                if (tabs.owner === data.owner) clear();
                return;
            }
            if (tabs.owner !== data.owner) {
                tabs.observer?.abort();
                tabs.owner = data.owner;
                tabs.observer = new AbortController();
                // This settles when the owner leaves, including a tab that closes without a message.
                navigator.locks.request(name, { mode: "shared", signal: tabs.observer.signal }, () => {
                    if (callTabs === tabs && tabs.owner === data.owner) clear();
                }).catch(() => {});
            }
            notify(data.state);
            requestTabTransfer(tabs);
        };
        notify(null);
        channel.postMessage({ request: "state" });
    }

    function requestTabTransfer(tabs) {
        const claim = callClaim;
        if (!claim?.controller) return;
        if (!tabs.owner) {
            tabs.channel.postMessage({ request: "state" });
        } else if (claim.requestedOwner !== tabs.owner) {
            claim.requestedOwner = tabs.owner;
            tabs.channel.postMessage({ request: "transfer", owner: tabs.owner, expiresAt: claim.expiresAt });
        }
    }

    function acquireTabCall(tabs, claim, place, options) {
        return new Promise(resolve => {
            navigator.locks.request(tabs.name, options, lock => {
                if (!lock || options.signal?.aborted || callTabs !== tabs || callClaim !== claim) {
                    resolve(false);
                    return;
                }
                return new Promise(release => {
                    callClaim = null;
                    tabs.lease = { id: crypto.randomUUID(), place, release, lastState: "", transferring: false };
                    tabs.observer?.abort();
                    tabs.observer = null;
                    tabs.owner = null;
                    tabs.notify(null);
                    publishTabCall();
                    resolve(true);
                });
            }).catch(() => resolve(false));
        });
    }

    async function claimTabCall(request) {
        callClaim?.controller?.abort();
        const claim = { controller: null, requestedOwner: null };
        callClaim = claim;
        await session.disconnectWork;
        if (callClaim !== claim) return false;
        const tabs = callTabs;
        if (tabs?.account !== request.account) return !tabs;
        const place = { server: request.server, channel: request.channel };
        if (tabs.lease) {
            if (tabs.lease.transferring) return false;
            callClaim = null;
            tabs.lease.place = place;
            publishTabCall();
            return true;
        }
        if (await acquireTabCall(tabs, claim, place, { ifAvailable: true })) return true;
        if (callClaim !== claim || !request.transfer) return false;

        claim.controller = new AbortController();
        // A frozen owner cannot answer. Cancel the queued lock before allowing a retry.
        claim.expiresAt = Date.now() + transferTimeoutMs;
        const timer = setTimeout(() => claim.controller.abort(), transferTimeoutMs);
        try {
            const queued = acquireTabCall(tabs, claim, place, { signal: claim.controller.signal });
            requestTabTransfer(tabs);
            return await queued;
        } finally {
            clearTimeout(timer);
            if (callClaim === claim) {
                callClaim = null;
                claim.controller.abort();
            }
        }
    }

    function watchCall(account, transfer) {
        watchTabCalls(account, () => {}, transfer);
    }

    function claimCall(request) {
        return claimTabCall(request);
    }

    return {
        publishTabCall, releaseTabCall, watchTabCalls, claimTabCall, watchCall, claimCall,
    };
}
