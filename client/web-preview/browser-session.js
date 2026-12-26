globalThis.driscordBrowserSession = (() => {
    const key = 'driscord-sessions-v2';
    const selectionKey = 'driscord-session-user';
    const signedOut = 'logged-out';
    const listeners = new Set();
    let selected, binding, channel, migration;
    let generation = 0;

    function persistent() {
        try {
            return Boolean(globalThis.localStorage && globalThis.crypto?.getRandomValues);
        } catch {
            return false;
        }
    }

    function newEpoch() {
        return Array.from(crypto.getRandomValues(new Uint8Array(16)), byte => byte.toString(16).padStart(2, '0')).join('');
    }

    function parse(raw) {
        try {
            const { token, username, user } = JSON.parse(raw);
            if (typeof token !== 'string' || token.length > 65536 || typeof username !== 'string'
                || typeof user !== 'string' || !/^[1-9]\d*$/.test(user)) return null;
            // Local binding only. The API verifies the signed credential.
            const claims = JSON.parse(atob(token.split('.')[1].replace(/-/g, '+').replace(/_/g, '/')));
            if (claims.type !== 'refresh' || claims.sub !== user || !claims.sid || !claims.jti
                || typeof claims.sid !== 'string' || typeof claims.jti !== 'string') return null;
            return { user, username, token, sid: claims.sid, jti: claims.jti, exp: claims.exp };
        } catch {
            return null;
        }
    }

    function serialize({ user, username, token }) {
        return JSON.stringify({ token, username, user });
    }

    function read() {
        const raw = localStorage.getItem(key);
        if (raw === null) return { accounts: {}, active: null };
        const state = JSON.parse(raw);
        if (!state?.accounts || typeof state.accounts !== 'object' || Array.isArray(state.accounts)
            || (state.active !== null && typeof state.active !== 'string'))
            throw Error('Invalid session store');
        return state;
    }

    function account(state, user) {
        const entry = state.accounts[user];
        const session = entry && parse(JSON.stringify(entry));
        return session?.user === user && typeof entry?.epoch === 'string' ? session : null;
    }

    function write(state) {
        localStorage.setItem(key, JSON.stringify(state));
    }

    function selection() {
        if (selected !== undefined) return selected;
        try { return globalThis.sessionStorage?.getItem(selectionKey); } catch { return null; }
    }

    function choose(user) {
        selected = user;
        try { globalThis.sessionStorage?.setItem(selectionKey, user); } catch {}
    }

    // Only serialize local mutations. HTTP requests never hold a browser lock.
    function exclusive(work) {
        return globalThis.navigator?.locks
            ? navigator.locks.request('driscord-remembered-session', work) : work();
    }

    async function migrate() {
        if (localStorage.getItem(key) !== null || !globalThis.indexedDB || !globalThis.crypto?.subtle) return;
        const db = await new Promise((resolve, reject) => {
            const request = indexedDB.open('driscord-session', 1);
            request.onupgradeneeded = () => request.result.createObjectStore('vault');
            request.onsuccess = () => resolve(request.result);
            request.onerror = request.onblocked = () => reject(Error('Session database unavailable'));
        });
        try {
            const record = (mode, action) => new Promise((resolve, reject) => {
                const tx = db.transaction('vault', mode);
                const result = action(tx.objectStore('vault'));
                tx.oncomplete = () => resolve(result?.result);
                tx.onabort = () => reject(tx.error);
            });
            const master = await record('readonly', store => store.get('key'));
            if (!master) return;
            const state = read();
            const imported = [];
            let complete = true;
            const active = await record('readonly', store => store.get('active'));
            const single = await record('readonly', store => store.get('session'));
            const entries = await record('readonly', store => store.getAll());
            for (const entry of [single, ...entries.filter(value => value?.user || value?.pendingRotation)]) {
                if (!entry) continue;
                const data = entry.pendingRotation ?? entry;
                if (!data.iv || !data.bytes || entry.rotationPending) {
                    complete = false;
                    continue;
                }
                let session;
                try {
                    const plain = await crypto.subtle.decrypt({ name: 'AES-GCM', iv: data.iv }, master, data.bytes);
                    session = parse(new TextDecoder().decode(plain));
                } catch {}
                if (!session || (entry.user && entry.user !== session.user)) {
                    complete = false;
                    continue;
                }
                state.accounts[session.user] = { ...session, epoch: data.epoch || newEpoch() };
                imported.push(entry === single ? 'session' : 'session/' + session.user);
                if (entry === single) state.active = session.user;
            }
            if (active) state.active = active;
            if (!imported.length || localStorage.getItem(key) !== null) return;
            write(state);
            await record('readwrite', store => {
                for (const name of imported) store.delete(name);
                if (complete) {
                    store.delete('active');
                    store.delete('key');
                }
            });
        } finally {
            db.close();
        }
    }

    async function access(work, fallback) {
        try {
            migration ??= Promise.resolve().then(() => exclusive(migrate)).catch(() => { migration = undefined; });
            await migration;
            return await exclusive(() => work(read()));
        } catch {
            return fallback;
        }
    }

    function sync() {
        let state;
        try { state = read(); } catch { return; }
        if (binding && state.accounts[binding.user]?.epoch !== binding.epoch) {
            ++generation;
            binding = undefined;
            choose(signedOut);
            for (const listener of listeners) listener('signedOut');
        } else if (!binding && selection() !== signedOut && account(state, selection() ?? state.active)) {
            for (const listener of listeners) listener('signedIn');
        }
    }

    function announce() {
        channel?.postMessage({ event: 'changed' });
    }

    function watchStorage(event) {
        if (event.key === key || event.key === null) sync();
    }

    try {
        channel = new BroadcastChannel('driscord-auth-state');
        channel.onmessage = sync;
    } catch {}
    globalThis.addEventListener?.('storage', watchStorage);

    return {
        persistent,
        watch(callback) {
            listeners.add(callback);
            return () => listeners.delete(callback);
        },
        load() {
            const revision = ++generation;
            return access(state => {
                const user = selection() ?? state.active;
                const current = account(state, user);
                if (!current || revision !== generation) return null;
                binding = { user, epoch: state.accounts[user].epoch };
                choose(user);
                return serialize(current);
            }, null);
        },
        accounts() {
            return access(state => JSON.stringify(Object.keys(state.accounts).flatMap(id => {
                const current = account(state, id);
                return current ? [{ id, name: current.username }] : [];
            })), '[]');
        },
        select(user) {
            const revision = ++generation;
            for (const listener of listeners) listener('selecting');
            return access(state => {
                if (revision !== generation || !account(state, user)) return false;
                state.active = user;
                write(state);
                choose(user);
                binding = undefined;
                return true;
            }, false);
        },
        async save(raw) {
            const session = parse(raw);
            if (!session) return false;
            const revision = ++generation;
            binding = undefined;
            choose(session.user);
            return access(state => {
                if (generation !== revision) return false;
                const epoch = newEpoch();
                state.accounts[session.user] = { ...session, epoch };
                state.active = session.user;
                write(state);
                binding = { user: session.user, epoch };
                announce();
                return true;
            }, false);
        },
        renew(raw) {
            const session = parse(raw);
            const expected = binding;
            return access(state => {
                if (!expected || expected !== binding || session?.user !== expected.user) return false;
                const current = account(state, session.user);
                if (!current || state.accounts[session.user].epoch !== expected.epoch
                    || current.sid !== session.sid || current.jti !== session.jti) return false;
                if (Number.isFinite(current.exp) && (!Number.isFinite(session.exp) || current.exp >= session.exp))
                    return true;
                state.accounts[session.user] = { ...session, epoch: expected.epoch };
                write(state);
                return true;
            }, false);
        },
        clear() {
            ++generation;
            const current = binding;
            binding = undefined;
            choose(signedOut);
            return access(state => {
                if (!current || state.accounts[current.user]?.epoch !== current.epoch) return true;
                delete state.accounts[current.user];
                if (state.active === current.user) state.active = null;
                write(state);
                announce();
                return true;
            }, false);
        },
    };
})();
