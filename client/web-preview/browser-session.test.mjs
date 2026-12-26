import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { join } from "node:path";
import test from "node:test";
import vm from "node:vm";
import { webcrypto } from "node:crypto";

const source = await readFile(process.env.DRISCORD_WEB_RUNTIME
    ? join(process.env.DRISCORD_WEB_RUNTIME, "browser-session.js")
    : new URL("./browser-session.js", import.meta.url), "utf8");

class FakeRequest {
    result;
    error;
    onsuccess;
    onerror;

    succeed(value) {
        this.result = value;
        queueMicrotask(() => this.onsuccess?.());
    }
}

class FakeTransaction {
    oncomplete;
    onabort;
    onerror;
    pending = 0;
    completed = false;

    constructor(store) {
        this.store = store;
    }

    objectStore() {
        const run = (action) => {
            const request = new FakeRequest();
            this.pending++;
            queueMicrotask(() => {
                try {
                    request.succeed(action());
                } catch (error) {
                    request.error = error;
                    request.onerror?.();
                    this.onerror?.();
                    this.onabort?.();
                } finally {
                    this.pending--;
                    queueMicrotask(() => {
                        if (!this.pending && !this.completed) {
                            this.completed = true;
                            this.oncomplete?.();
                        }
                    });
                }
            });
            return request;
        };
        return {
            get: key => run(() => this.store.get(key)),
            getAll: () => run(() => [...this.store.values()]),
            put: (value, key) => run(() => { this.store.set(key, value); return key; }),
            delete: key => run(() => { this.store.delete(key); return undefined; }),
        };
    }
}

class FakeDatabase {
    values = new Map();
    objectStoreNames = { contains: name => name === "vault" };
    createObjectStore() {}
    transaction() { return new FakeTransaction(this.values); }
    close() {}
}

class FakeIndexedDB {
    database = new FakeDatabase();

    open() {
        const request = new FakeRequest();
        queueMicrotask(() => {
            request.result = this.database;
            request.onupgradeneeded?.();
            request.onsuccess?.();
        });
        return request;
    }
}

function makeLocks() {
    const queues = new Map();
    return {
        request(name, callback) {
            const previous = queues.get(name) ?? Promise.resolve();
            const current = previous.then(() => callback({ name }));
            queues.set(name, current.catch(() => {}));
            return current;
        },
    };
}

function makeBroadcastBus() {
    const channels = new Map();
    return class FakeBroadcastChannel {
        onmessage;

        constructor(name) {
            this.name = name;
            const members = channels.get(name) ?? new Set();
            members.add(this);
            channels.set(name, members);
        }

        postMessage(data) {
            for (const channel of channels.get(this.name) ?? []) {
                if (channel !== this)
                    queueMicrotask(() => channel.onmessage?.({ data: structuredClone(data) }));
            }
        }

        close() { channels.get(this.name)?.delete(this); }
    };
}

function makeStorage(seed = new Map()) {
    return {
        getItem(key) { return seed.has(key) ? seed.get(key) : null; },
        setItem(key, value) { seed.set(key, String(value)); },
        removeItem(key) { seed.delete(key); },
        values: seed,
    };
}

function makeWorld() {
    const indexedDB = new FakeIndexedDB();
    const localStorage=makeStorage();
    const locks = makeLocks();
    const BroadcastChannel = makeBroadcastBus();
    const tab = (sessionStorage = makeStorage()) => {
        const context = vm.createContext({
            crypto: webcrypto,
            indexedDB,
            localStorage, navigator: { locks },
            sessionStorage,
            BroadcastChannel,
            TextEncoder,
            TextDecoder,
            atob,
            structuredClone,
        });
        vm.runInContext(source, context, { filename: "browser-session.js" });
        return { api: context.driscordBrowserSession, sessionStorage };
    };
    return { indexedDB, localStorage, BroadcastChannel, tab };
}

function session(user, jti = "refresh-1", exp = 100) {
    const claims = Buffer.from(JSON.stringify({ type: "refresh", sub: String(user), sid: `family-${user}`, jti, exp }))
        .toString("base64url");
    return JSON.stringify({ token: `header.${claims}.signature`, username: `user-${user}`, user: String(user) });
}

function sessionUser(raw) {
    return raw ? JSON.parse(raw).user : null;
}

async function waitFor(check, label) {
    for (let attempt = 0; attempt < 100; attempt++) {
        if (await check()) return;
        await new Promise(resolve => setTimeout(resolve, 2));
    }
    assert.fail(`Timed out waiting for ${label}`);
}

test("account selection stays local to the tab, while add-account keeps other tabs on their account", async () => {
    const { tab } = makeWorld();
    const firstStorage = makeStorage();
    const first = tab(firstStorage);
    const secondStorage = makeStorage();
    const second = tab(secondStorage);

    assert.equal(first.api.persistent(), true);
    assert.equal(await first.api.save(session("101")), true);
    assert.equal(sessionUser(await second.api.load()), "101");

    assert.equal(await first.api.save(session("202")), true);
    assert.equal(sessionUser(await second.api.load()), "101");

    let accounts = JSON.parse(await first.api.accounts());
    assert.deepEqual(accounts.map(account => account.id), ["101", "202"]);
    assert.deepEqual(accounts.map(account => account.name), ["user-101", "user-202"]);
    assert.equal(JSON.stringify(accounts).includes("refresh-"), false);

    const reloadedSecond = tab(secondStorage);
    assert.equal(sessionUser(await reloadedSecond.api.load()), "101",
        "A tab reload should keep its own selected user after another tab adds an account");

    assert.equal(await first.api.select("202"), true);
    assert.equal(sessionUser(await first.api.load()), "202");
    assert.equal(sessionUser(await second.api.load()), "101",
        "An explicit account switch must not change another tab's selected account");
    const reloadedFirst = tab(firstStorage);
    assert.equal(sessionUser(await reloadedFirst.api.load()), "202");
});

test("logout removes only the current account and reload stays signed out", async () => {
    const { tab } = makeWorld();
    const currentStorage = makeStorage();
    const current = tab(currentStorage);
    await current.api.save(session("301"));
    const other = tab();
    assert.equal(sessionUser(await other.api.load()), "301");
    await current.api.save(session("302"));
    assert.equal(await current.api.select("302"), true);
    assert.equal(sessionUser(await current.api.load()), "302");

    assert.equal(await current.api.clear(), true);
    assert.equal(sessionUser(await current.api.load()), null);
    assert.equal(sessionUser(await other.api.load()), "301",
        "Logging out one account must leave another tab's different account active");
    const accounts = JSON.parse(await current.api.accounts());
    assert.deepEqual(accounts.map(account => account.id), ["301"]);

    const reloadedCurrent = tab(currentStorage);
    assert.equal(await reloadedCurrent.api.load(), null,
        "Logout must not fall through to another saved account after reload");
    const freshTab = tab();
    assert.equal(await freshTab.api.load(), null,
        "A fresh tab must not pick a different account after the active account logs out");
});

test("signed-out latch ignores a later sign-in for a different account", async () => {
    const { tab } = makeWorld();
    const first = tab();
    const second = tab();
    await first.api.save(session("401"));
    await second.api.load();
    const events = [];
    second.api.watch(event => events.push(event));

    await first.api.clear();
    await waitFor(() => events.includes("signedOut"), "signed-out broadcast");

    assert.equal(await first.api.save(session("999")), true);
    await new Promise(resolve => setTimeout(resolve, 10));
    assert.equal(events.includes("signedIn"), false);
    assert.equal(await second.api.load(), null);
});

test("renewal preserves selection, ignores stale replies and cannot recreate a logout", async () => {
    const world = makeWorld();
    const a = world.tab().api, b = world.tab().api;
    await a.save(session(7));
    await b.load();
    await a.renew(session(7, "refresh-1", 300));
    await b.renew(session(7, "refresh-1", 200));
    assert.equal(await b.load(), session(7, "refresh-1", 300));
    assert.equal(await a.renew(session(7, "wrong", 400)), false);
    await a.clear();
    assert.equal(await b.renew(session(7, "refresh-1", 500)), false);
    assert.equal(await world.tab().api.load(), null);
});

test("stale clear preserves a replacement login even without a broadcast", async () => {
    const world = makeWorld();
    const a = world.tab().api, b = world.tab().api;
    await a.save(session(7));
    await b.load();
    await a.save(session(7, "changed"));
    await b.clear();
    assert.equal(await world.tab().api.load(), session(7, "changed"));
});

test("blocked storage is memory only", async () => {
    const context = vm.createContext({ crypto: webcrypto, atob });
    vm.runInContext(source, context);
    const api = context.driscordBrowserSession;
    assert.equal(api.persistent(), false);
    assert.equal(await api.save(session(7)), false);
    assert.equal(await api.load(), null);
    assert.equal(await api.accounts(), "[]");
});

test("legacy encrypted session migrates without discarding it when decryption fails", async () => {
    const world = makeWorld();
    const key = await webcrypto.subtle.generateKey({ name: "AES-GCM", length: 256 }, false, ["encrypt", "decrypt"]);
    const iv = webcrypto.getRandomValues(new Uint8Array(12));
    const raw = session("601", "legacy-token");
    const bytes = await webcrypto.subtle.encrypt({ name: "AES-GCM", iv }, key, new TextEncoder().encode(raw));
    world.indexedDB.database.values.set("key", key);
    world.indexedDB.database.values.set("session", { iv, bytes, epoch: "legacy-epoch" });
    const browser = world.tab();

    assert.equal(sessionUser(await browser.api.load()), "601");
    assert.equal(world.indexedDB.database.values.has("session"), false);
    assert.equal(await world.tab().api.load(), raw);
    assert.equal(world.indexedDB.database.values.has("key"), false);

    const broken = makeWorld();
    broken.indexedDB.database.values.set("key", key);
    broken.indexedDB.database.values.set("session", { iv, bytes: new Uint8Array([1, 2, 3]) });
    const brokenBrowser = broken.tab();
    assert.equal(await brokenBrowser.api.load(), null);
    assert.equal(broken.indexedDB.database.values.has("session"), true,
        "An unreadable legacy record should remain available for recovery");
});

test("multi-account migration imports pending encrypted records and keeps the selected user", async () => {
    const world = makeWorld();
    const vault = world.indexedDB.database.values;
    const key = await webcrypto.subtle.generateKey({ name: "AES-GCM", length: 256 }, false, ["encrypt", "decrypt"]);
    vault.set("key", key);
    vault.set("active", "8");
    for (const user of ["7", "8"]) {
        const iv = webcrypto.getRandomValues(new Uint8Array(12));
        const bytes = await webcrypto.subtle.encrypt({ name: "AES-GCM", iv }, key, new TextEncoder().encode(session(user)));
        const entry = { user, iv, bytes, epoch: "old-" + user };
        vault.set("session/" + user, user === "7" ? entry : { user, pendingRotation: entry });
    }
    const { api } = world.tab();
    assert.equal(await api.load(), session("8"));
    assert.equal(await api.select("7"), true);
    assert.equal(await api.load(), session("7"));
    assert.equal(vault.size, 0);
});

test("quota failure preserves the previous token and does not change account selection", async () => {
    const world = makeWorld();
    const { api } = world.tab();
    assert.equal(await api.save(session(7)), true);
    world.localStorage.setItem = () => { throw Error("quota exceeded"); };
    assert.equal(await api.renew(session(7, "refresh-1", 500)), false);
    assert.equal(await world.tab().api.load(), session(7));
});

test("storage events alone propagate logout without browser locks or IndexedDB", async () => {
    const localStorage = makeStorage();
    let changed;
    const context = vm.createContext({
        crypto: webcrypto, localStorage, atob, sessionStorage: makeStorage(),
        addEventListener(name, callback) { if (name === "storage") changed = callback; },
    });
    vm.runInContext(source, context);
    const api = context.driscordBrowserSession;
    assert.equal(await api.save(session(7)), true);
    const events = [];
    api.watch(event => events.push(event));
    localStorage.removeItem("driscord-sessions-v2");
    changed({ key: "driscord-sessions-v2" });
    assert.deepEqual(events, ["signedOut"]);
    assert.equal(await api.load(), null);
});
