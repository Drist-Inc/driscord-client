import assert from "node:assert/strict";
import { webcrypto } from "node:crypto";
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { test } from "node:test";
import { pathToFileURL } from "node:url";
import vm from "node:vm";
import { loadEsbuild } from "../web-preview/bundle-media.mjs";

// Node 18 on release runners exposes Web Crypto through node:crypto.
globalThis.crypto ??= webcrypto;
const realSetTimeout = globalThis.setTimeout;

const runtime = resolve(process.env.DRISCORD_WEB_RUNTIME ?? ".builds/web/runtime");
const readRuntime = name => readFileSync(resolve(runtime, name));
const browserSessionSource = readFileSync(resolve(runtime, "browser-session.js"), "utf8");
const { default: createClient } = await import(pathToFileURL(resolve(runtime, "driscord_web.js")));
const wasmBinary = readRuntime("driscord_web.wasm");

async function loadNotices() {
    const source = readFileSync(new URL("./ui/notices.ts", import.meta.url), "utf8");
    const { code } = loadEsbuild().transformSync(source, { loader: "ts", format: "esm" });
    return import("data:text/javascript;base64," + Buffer.from(code).toString("base64"));
}
const { failureText } = await loadNotices();

function saved(storage, id = 7) {
    return JSON.parse(storage.getItem("driscord-sessions-v2"))?.accounts[id]?.token;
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

async function assertLockReleased(locks, name = "driscord-remembered-session") {
    let acquired = false;
    await locks.request(name, () => { acquired = true; });
    assert.equal(acquired, true, `Expected Web Lock ${name} to be released`);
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

function makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage, persistent = true }) {
    const globals = {
        crypto: webcrypto,
        TextEncoder,
        TextDecoder,
        atob,
        structuredClone,
    };
    if (persistent) {
        globals.localStorage = localStorage;
        globals.navigator = { locks };
        globals.sessionStorage = sessionStorage;
        globals.BroadcastChannel = BroadcastChannel;
    }
    const context = vm.createContext(globals);
    vm.runInContext(browserSessionSource, context, { filename: "browser-session.js" });
    return context.driscordBrowserSession;
}

function makeRefreshToken(userId, jti, exp = 2000000000) {
    const header = Buffer.from(JSON.stringify({ alg: "HS256", typ: "JWT" })).toString("base64url");
    const payload = Buffer.from(JSON.stringify({
        type: "refresh",
        sub: String(userId),
        sid: `fam-${userId}`, exp,
        jti,
    })).toString("base64url");
    return `${header}.${payload}.sig-${jti}`;
}

function makeAccessToken(userId, expSeconds, tag = "acc") {
    const header = Buffer.from(JSON.stringify({ alg: "HS256", typ: "JWT" })).toString("base64url");
    const payload = Buffer.from(JSON.stringify({
        type: "access",
        sub: String(userId),
        exp: expSeconds,
        tag,
    })).toString("base64url");
    return `${header}.${payload}.sig-${tag}`;
}

function storedSessionJson(userId, username, token) {
    return JSON.stringify({ token, username, user: String(userId) });
}

function decodeBody(options) {
    return options?.body ? JSON.parse(new TextDecoder().decode(options.body)) : null;
}

async function waitFor(check, label, timeoutMs = 5000) {
    const deadline = performance.now() + timeoutMs;
    while (performance.now() < deadline) {
        if (await check()) return;
        await new Promise(resolve => realSetTimeout(resolve, 2));
    }
    assert.fail(`Timed out waiting for ${label}`);
}

function installFakeTimers(t) {
    let now = Date.UTC(2026, 6, 1);
    let nextId = 0;
    const timeouts = new Map();
    const intervals = new Set();

    t.mock.method(Date, "now", () => now);
    t.mock.method(globalThis, "setTimeout", (callback, delay = 0) => {
        const id = ++nextId;
        timeouts.set(id, { callback, deadline: now + Math.max(0, Number(delay) || 0), delay: Number(delay) || 0 });
        return id;
    });
    t.mock.method(globalThis, "clearTimeout", id => {
        timeouts.delete(id);
    });
    t.mock.method(globalThis, "setInterval", () => {
        const id = ++nextId;
        intervals.add(id);
        return id;
    });
    t.mock.method(globalThis, "clearInterval", id => {
        intervals.delete(id);
    });

    const advance = async ms => {
        now += ms;
        let fired = true;
        while (fired) {
            fired = false;
            for (const [id, entry] of [...timeouts]) {
                if (entry.deadline > now) continue;
                timeouts.delete(id);
                fired = true;
                entry.callback();
            }
            await new Promise(resolve => setImmediate(resolve));
        }
    };
    return { advance, timeouts, now: () => now };
}

function setGlobal(t, key, value) {
    const original = Object.getOwnPropertyDescriptor(globalThis, key);
    Object.defineProperty(globalThis, key, { configurable: true, writable: true, value });
    t.after(() => {
        if (original) Object.defineProperty(globalThis, key, original);
        else delete globalThis[key];
    });
}

async function createWasmHarness(t, { browserSession, fetchHandler }) {
    const origin = "http://127.0.0.1:8080";
    const events = new EventTarget();
    const updates = [];
    const nativeLogs = [];
    const consoleLogs = [];
    const requests = [];
    let pendingFetches = 0;

    setGlobal(t, "location", new URL(origin));
    setGlobal(t, "window", globalThis);
    setGlobal(t, "localStorage", makeStorage());
    setGlobal(t, "sessionStorage", makeStorage());
    setGlobal(t, "driscordBrowserSession", browserSession);
    setGlobal(t, "driscordTelemetryChoice", () => false);
    setGlobal(t, "driscordMedia", { snapshot: () => ({ voiceMode: "muted" }), command() {} });
    setGlobal(t, "WebSocket", class {
        send() {}
        close() {}
    });
    for (const name of ["addEventListener", "removeEventListener", "dispatchEvent"]) {
        setGlobal(t, name, events[name].bind(events));
    }

    for (const method of ["log", "warn", "error", "info", "debug"]) {
        t.mock.method(console, method, (...args) => {
            consoleLogs.push(args.map(arg => (typeof arg === "string" ? arg : JSON.stringify(arg))).join(" "));
        });
    }

    t.mock.method(globalThis, "fetch", async (url, options) => {
        const body = decodeBody(options);
        requests.push({ pathname: url.pathname, method: options?.method ?? "GET", headers: options?.headers ?? {}, body });
        pendingFetches++;
        try {
            return await fetchHandler(url, options, body);
        } finally {
            pendingFetches--;
        }
    });

    const client = await createClient({
        print: text => nativeLogs.push(String(text)),
        printErr: text => nativeLogs.push(String(text)),
        wasmBinary,
        failureText,
        onUpdate: (type, data) => updates.push([type, data]),
    });

    return {
        client,
        updates,
        nativeLogs,
        consoleLogs,
        requests,
        pendingFetches: () => pendingFetches,
    };
}

function defaultAuthedRoutes(pathname) {
    switch (pathname) {
        case "/users/7":
            return Response.json({ id: 7, username: "tester", display_name: "Tester", avatar_url: null });
        case "/users/8":
            return Response.json({ id: 8, username: "second", display_name: "Second", avatar_url: null });
        case "/users/me":
            return Response.json({ id: 7, username: "tester", display_name: "Tester", avatar_url: null });
        case "/servers":
            return Response.json([]);
        case "/users/me/blocks":
            return Response.json([]);
        case "/users/me/conversations":
            return Response.json([]);
        case "/users/me/directs":
            return Response.json([]);
        case "/users/me/telemetry-token":
            return new Response(null, { status: 401 });
        case "/auth/password/reset/email/confirm":
            return Response.json({ code: "invalid_recovery_proof", message: "Proof" }, { status: 400 });
        default:
            return new Response(null, { status: 404 });
    }
}

test("compiled WASM retries offline and 5xx failures and recovers across reload", async t => {
    const timers = installFakeTimers(t);
    const localStorage = makeStorage();
    const sharedLocks = makeLocks();
    const BroadcastChannel = makeBroadcastBus();
    const tabStorage = makeStorage();

    const t1 = makeRefreshToken(7, "stable", 2000000001);
    const t2 = makeRefreshToken(7, "stable", 2000000002);
    const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-2");

    const session1 = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: tabStorage });
    assert.equal(await session1.save(storedSessionJson(7, "tester", t1)), true);

    let refreshAttempts = 0;
    const harness1 = await createWasmHarness(t, {
        browserSession: session1,
        fetchHandler: async (url) => {
            if (url.pathname === "/auth/refresh") {
                refreshAttempts++;
                if (refreshAttempts === 1) throw new TypeError("Failed to fetch");
                if (refreshAttempts === 2) return new Response(null, { status: 503 });
                return new Response(null, { status: 502 });
            }
            return defaultAuthedRoutes(url.pathname);
        },
    });

    harness1.client.restore();
    await waitFor(
        () => harness1.requests.some(req => req.pathname === "/auth/refresh")
            && harness1.pendingFetches() === 0
            && timers.timeouts.size === 1,
        "first refresh attempt and single retry timer"
    );
    await assertLockReleased(sharedLocks);

    const firstRefresh = harness1.requests.find(req => req.pathname === "/auth/refresh");
    assert.equal(firstRefresh.body.refresh_token, t1);
    assert.equal(firstRefresh.body.rotation_id, undefined);
    assert.equal(saved(localStorage), t1);
    await timers.advance(5000);
    await waitFor(
        () => harness1.requests.filter(req => req.pathname === "/auth/refresh").length === 2
            && harness1.pendingFetches() === 0
            && timers.timeouts.size === 1,
        "second refresh attempt after offline backoff"
    );
    await timers.advance(10000);
    await waitFor(
        () => harness1.requests.filter(req => req.pathname === "/auth/refresh").length === 3
            && harness1.pendingFetches() === 0
            && timers.timeouts.size === 1,
        "third refresh attempt after 503 backoff"
    );
    await assertLockReleased(sharedLocks);

    for (const req of harness1.requests.filter(r => r.pathname === "/auth/refresh")) {
        assert.equal(req.body.refresh_token, t1);
        assert.equal(req.body.rotation_id, undefined);
    }

    const session2 = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: tabStorage });
    const harness2 = await createWasmHarness(t, {
        browserSession: session2,
        fetchHandler: async (url) => {
            if (url.pathname === "/auth/refresh") {
                return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
            }
            return defaultAuthedRoutes(url.pathname);
        },
    });

    harness2.client.restore();
    await waitFor(
        () => harness2.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
        "recovered sign-in after reload"
    );
    await assertLockReleased(sharedLocks);

    const reloadRefresh = harness2.requests.find(req => req.pathname === "/auth/refresh");
    assert.equal(reloadRefresh.body.refresh_token, t1);
    assert.equal(saved(localStorage), t2);
});

test("compiled WASM preserves session across HTTP 426 on restore and mid-session action without overwriting update notice", async t => {
    const timers = installFakeTimers(t);
    const localStorage = makeStorage();
    const sharedLocks = makeLocks();
    const BroadcastChannel = makeBroadcastBus();
    const tabStorage = makeStorage();

    const t1 = makeRefreshToken(7, "stable", 2000000001);
    const t2 = makeRefreshToken(7, "stable", 2000000002);
    const t3 = makeRefreshToken(7, "stable", 2000000003);
    const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-426-2");
    const access3 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-426-3");

    const session1 = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: tabStorage });
    assert.equal(await session1.save(storedSessionJson(7, "tester", t1)), true);

    // Phase 1: 426 client_update_required during startup restore.
    const harness1 = await createWasmHarness(t, {
        browserSession: session1,
        fetchHandler: async (url) => {
            if (url.pathname === "/auth/refresh") {
                return Response.json(
                    {
                        detail: "Client update required",
                        code: "client_update_required",
                        message: "Для входа обновите клиент.",
                        minimum_version: "2.0.0",
                    },
                    { status: 426 }
                );
            }
            return defaultAuthedRoutes(url.pathname);
        },
    });

    harness1.client.restore();
    await waitFor(
        () => harness1.updates.some(([type, data]) => type === "account" && data.updateRequired === true)
            && harness1.pendingFetches() === 0,
        "updateRequired account state on restore"
    );
    await assertLockReleased(sharedLocks);

    const restore426Req = harness1.requests.find(req => req.pathname === "/auth/refresh");
    assert.equal(restore426Req.body.refresh_token, t1);
    const lastAccount1 = harness1.updates.filter(([type]) => type === "account").at(-1)[1];
    assert.equal(lastAccount1.state, "out", "Mandatory update must project state=out so UI closes open dialogs");
    assert.equal(lastAccount1.updateRequired, true);
    assert.equal(lastAccount1.formError, false);
    assert.equal(lastAccount1.error, "Для входа обновите клиент.");
    assert.equal(harness1.requests.some(req => req.pathname === "/auth/logout"), false);
    assert.equal(timers.timeouts.size, 0, "426 must not schedule a retry timer");

    assert.equal(saved(localStorage), t1);

    // Independent password-recovery error after mandatory 426 must NOT be overwritten by updateRequired.
    harness1.client.confirmPasswordReset("tester@example.invalid", "00000000", "new-password");
    await waitFor(
        () => harness1.updates.some(([type, data]) => type === "accountAction" && data.action === "confirmPasswordReset" && data.state === "error"),
        "confirmPasswordReset error preserved after 426"
    );
    const recoveryAction = harness1.updates.filter(([type]) => type === "accountAction").at(-1)[1];
    assert.match(recoveryAction.message, /Адрес электронной почты или код/);

    // An unrelated account signedIn broadcast must NOT restart the 426-blocked restore.
    const otherTab = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: makeStorage() });
    assert.equal(await otherTab.save(storedSessionJson(8, "second", makeRefreshToken(8, "jti-8-other"))), true);
    for (let turn = 0; turn < 4; turn++) await Promise.resolve();
    assert.equal(harness1.requests.filter(req => req.pathname === "/auth/refresh").length, 1,
        "Unrelated sign-in broadcast must not trigger unsolicited refresh after 426");

    // Phase 2: Reload recovers with the saved refresh token, then concurrent updateProfile() is held in flight
    // while emailVerificationStatus() hits 401 -> refresh 426; releasing updateProfile() MUST preserve update notice.
    const session2 = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: tabStorage });
    let refreshCount2 = 0;
    let releaseProfile;
    const harness2 = await createWasmHarness(t, {
        browserSession: session2,
        fetchHandler: async (url) => {
            if (url.pathname === "/auth/refresh") {
                refreshCount2++;
                if (refreshCount2 === 1) {
                    return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
                }
                return Response.json(
                    {
                        detail: "Client update required",
                        code: "client_update_required",
                        message: "Для входа обновите клиент.",
                        minimum_version: "2.1.0",
                    },
                    { status: 426 }
                );
            }
            if (url.pathname === "/users/me") {
                await new Promise(resolve => { releaseProfile = resolve; });
                return Response.json({ detail: "Expired" }, { status: 401 });
            }
            if (url.pathname === "/users/me/email/verification") {
                return Response.json({ detail: "Expired" }, { status: 401 });
            }
            return defaultAuthedRoutes(url.pathname);
        },
    });

    harness2.client.restore();
    await waitFor(
        () => harness2.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
        "restore after first update"
    );

    const recoveredReq = harness2.requests.find(req => req.pathname === "/auth/refresh");
    assert.equal(recoveredReq.body.refresh_token, t1);


    // Start updateProfile() and hold its HTTP reply while emailVerificationStatus() triggers 401 -> refresh 426.
    harness2.client.updateProfile("New Name", "online");
    await waitFor(() => typeof releaseProfile === "function", "updateProfile held in flight");
    harness2.client.emailVerificationStatus();
    await waitFor(
        () => harness2.updates.some(([type, data]) => type === "accountAction" && data.action === "emailVerificationStatus" && data.state === "error"),
        "emailVerificationStatus completed after 426 refresh"
    );
    releaseProfile();
    await waitFor(
        () => harness2.updates.some(([type, data]) => type === "accountAction" && data.action === "updateProfile" && data.state === "error")
            && harness2.pendingFetches() === 0,
        "held updateProfile completion after 426 refresh"
    );
    await assertLockReleased(sharedLocks);

    const midSessionReq = harness2.requests.filter(req => req.pathname === "/auth/refresh")[1];
    assert.equal(midSessionReq.body.refresh_token, t2);
    const lastAccount2 = harness2.updates.filter(([type]) => type === "account").at(-1)[1];
    assert.equal(lastAccount2.state, "out");
    assert.equal(lastAccount2.updateRequired, true);
    assert.equal(lastAccount2.formError, false);
    assert.equal(lastAccount2.error, "Для входа обновите клиент.");

    // Both the triggering action AND the late concurrent updateProfile() MUST carry the mandatory update message.
    const lastAction = harness2.updates.filter(([type]) => type === "accountAction").at(-1)[1];
    assert.equal(lastAction.action, "updateProfile");
    assert.equal(lastAction.state, "error");
    assert.equal(lastAction.message, "Для входа обновите клиент.");
    assert.equal(lastAction.formError, false);
    assert.equal(harness2.requests.some(req => req.pathname === "/auth/logout"), false);

    assert.equal(saved(localStorage), t2);

    const session3 = makeBrowserSession({ localStorage, locks: sharedLocks, BroadcastChannel, sessionStorage: tabStorage });
    const harness3 = await createWasmHarness(t, {
        browserSession: session3,
        fetchHandler: async (url) => {
            if (url.pathname === "/auth/refresh") {
                return Response.json({ user_id: 7, access_token: access3, refresh_token: t3 });
            }
            return defaultAuthedRoutes(url.pathname);
        },
    });

    harness3.client.restore();
    await waitFor(
        () => harness3.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
        "restore after mid-session 426 update"
    );
    await assertLockReleased(sharedLocks);

    const finalRefresh = harness3.requests.find(req => req.pathname === "/auth/refresh");
    assert.equal(finalRefresh.body.refresh_token, t2);
    assert.equal(saved(localStorage), t3);
});

test("compiled WASM handles 401/403 clear, account mismatch clear, ambiguous 426 preserve, memory-only retry, and log redaction", async t => {
    // 1. Definitive 401 clears stored session and redacts credentials and untrusted fields from logs.
    await t.test("definitive 401 clears stored session and redacts logs", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();
        const sensitiveRefresh = makeRefreshToken(7, "sensitive-jti-401");
        const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session.save(storedSessionJson(7, "tester", sensitiveRefresh)), true);

        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    return Response.json(
                        { code: "private-code", detail: "private-detail", message: "private-message" },
                        { status: 401 }
                    );
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "out")
                && harness.pendingFetches() === 0,
            "signed out after 401 restore"
        );
        await assertLockReleased(locks);

        const refreshReq = harness.requests.find(req => req.pathname === "/auth/refresh");
        assert.equal(refreshReq.body.rotation_id, undefined);
        assert.equal(saved(localStorage), undefined);
        assert.equal(timers.timeouts.size, 0);

        const allLogs = [...harness.nativeLogs, ...harness.consoleLogs].join("\n");
        assert.ok(allLogs.includes("stage=refresh reason=unauthorized status=401 retry=0"));
        assert.equal(allLogs.includes(sensitiveRefresh), false, "Refresh token must never be logged");

        assert.equal(allLogs.includes("private-code"), false, "Untrusted auth error code must never be logged");
        assert.equal(allLogs.includes("private-detail"), false, "Untrusted auth error detail must never be logged");
        assert.equal(allLogs.includes("private-message"), false, "Untrusted auth error message must never be logged");
    });

    // 2. Definitive 403 on mid-session refresh clears stored session without retry.
    await t.test("definitive 403 on mid-session refresh clears stored session without retry", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();
        const t1 = makeRefreshToken(7, "stable", 2000000001);
        const t2 = makeRefreshToken(7, "stable", 2000000002);
        const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-403-2");
        const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session.save(storedSessionJson(7, "tester", t1)), true);

        let refreshCalls = 0;
        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    refreshCalls++;
                    if (refreshCalls === 1) {
                        return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
                    }
                    return Response.json({ detail: "Revoked" }, { status: 403 });
                }
                if (url.pathname === "/users/me/email/verification") {
                    return Response.json({ detail: "Expired" }, { status: 401 });
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
            "ready before 403 refresh"
        );
        harness.client.emailVerificationStatus();
        await waitFor(
            () => harness.updates.filter(([type]) => type === "account").at(-1)?.[1]?.state === "out"
                && harness.pendingFetches() === 0,
            "signed out after 403 mid-session refresh"
        );
        await waitFor(() => !Boolean(saved(localStorage)), "session/7 removed on 403");
        await assertLockReleased(locks);
        assert.equal(Boolean(JSON.parse(localStorage.getItem("driscord-sessions-v2")).active), false);
        await timers.advance(10000);
        assert.equal(harness.requests.filter(req => req.pathname === "/auth/refresh").length, 2);
    });

    // 3. Account mismatch clears stored session consistently on BOTH restore and mid-session refresh.
    for (const mode of ["restore", "mid-session"]) {
        await t.test(`account mismatch clears stored session on ${mode}`, async st => {
            const timers = installFakeTimers(st);
            const localStorage = makeStorage();
            const locks = makeLocks();
            const BroadcastChannel = makeBroadcastBus();
            const tabStorage = makeStorage();
            const t1 = makeRefreshToken(7, "stable", 2000000001);
            const t2 = makeRefreshToken(7, "stable", 2000000002);
            const wrongToken = makeRefreshToken(8, `jti-mismatch-${mode}-wrong`);
            const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-mm");
            const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
            assert.equal(await session.save(storedSessionJson(7, "tester", t1)), true);

            let calls = 0;
            const harness = await createWasmHarness(st, {
                browserSession: session,
                fetchHandler: async (url) => {
                    if (url.pathname === "/auth/refresh") {
                        calls++;
                        if (mode === "mid-session" && calls === 1) {
                            return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
                        }
                        return Response.json({ user_id: 8, access_token: "wrong-acc", refresh_token: wrongToken });
                    }
                    if (url.pathname === "/users/me/email/verification") {
                        return Response.json({ detail: "Expired" }, { status: 401 });
                    }
                    return defaultAuthedRoutes(url.pathname);
                },
            });

            harness.client.restore();
            if (mode === "mid-session") {
                await waitFor(
                    () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
                    "ready before mid-session mismatch"
                );
                harness.client.emailVerificationStatus();
            }
            await waitFor(
                () => harness.updates.filter(([type]) => type === "account").at(-1)?.[1]?.state === "out"
                    && harness.pendingFetches() === 0,
                `signed out after ${mode} account mismatch`
            );
            await assertLockReleased(locks);
            assert.equal(Boolean(saved(localStorage)), false,
                `Account mismatch on ${mode} must clear session/7`);
            assert.equal(Boolean(saved(localStorage, 8)), false);
            const expectedRefreshes = mode === "mid-session" ? 2 : 1;
            await timers.advance(10000);
            assert.equal(harness.requests.filter(req => req.pathname === "/auth/refresh").length, expectedRefreshes);
        });
    }

    // 4. Ambiguous 426 without code=client_update_required keeps the session without updateRequired flag.
    await t.test("ambiguous 426 without client_update_required preserves credentials without updateRequired", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();
        const token = makeRefreshToken(7, "jti-426-other");
        const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session.save(storedSessionJson(7, "tester", token)), true);

        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    return Response.json({ code: "maintenance" }, { status: 426 });
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "out")
                && harness.pendingFetches() === 0,
            "out state after non-update 426"
        );
        await assertLockReleased(locks);

        assert.equal(harness.updates.some(([type, data]) => type === "account" && data.updateRequired), false);
        assert.equal(saved(localStorage), token);
        assert.equal(timers.timeouts.size, 0);
    });

    await t.test("memory-only session retries 502 without logging tokens", async st => {
        const timers = installFakeTimers(st);
        const sensitiveAccess = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "ephemeral-secret-access");
        const sensitiveRefresh = makeRefreshToken(7, "ephemeral-secret-jti");
        const session = makeBrowserSession({ persistent: false });

        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/login") {
                    return Response.json({ user_id: 7, access_token: sensitiveAccess, refresh_token: sensitiveRefresh });
                }
                if (url.pathname === "/users/me/email/verification") {
                    return Response.json({ detail: "Expired" }, { status: 401 });
                }
                if (url.pathname === "/auth/refresh") {
                    return new Response(null, { status: 502 });
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.login("tester", "test-password");
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
            "ephemeral login ready"
        );

        harness.client.emailVerificationStatus();
        await waitFor(() => harness.requests.some(r => r.pathname === "/auth/refresh") && !harness.pendingFetches() && timers.timeouts.size > 0, "retry scheduled");
        await timers.advance(5000);
        await waitFor(() => harness.requests.filter(r => r.pathname === "/auth/refresh").length === 2, "ephemeral retry");
        assert.equal(harness.updates.filter(([type]) => type === "account").at(-1)[1].state, "ready");

        const allLogs = [...harness.nativeLogs, ...harness.consoleLogs].join("\n");
        assert.equal(allLogs.includes(sensitiveAccess), false, "Access token must never be logged");
        assert.equal(allLogs.includes(sensitiveRefresh), false, "Refresh token must never be logged");
    });
});

test("compiled WASM retries only profile fetch on /users/{id} outage and switches accounts cleanly during RestoreBackoff", async t => {
    // 1. Profile outage retries only /users/7 without refreshing again.
    await t.test("profile outage retries only /users/7", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();

        const t1 = makeRefreshToken(7, "stable", 2000000001);
        const t2 = makeRefreshToken(7, "stable", 2000000002);
        const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-profile-2");

        const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session.save(storedSessionJson(7, "tester", t1)), true);

        let profileCalls = 0;
        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
                }
                if (url.pathname === "/users/7") {
                    profileCalls++;
                    if (profileCalls === 1) return new Response(null, { status: 503 });
                    return Response.json({ id: 7, username: "tester", display_name: "Tester", avatar_url: null });
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => profileCalls === 1 && harness.pendingFetches() === 0 && timers.timeouts.size === 1,
            "initial failed profile fetch and retry timer"
        );
        assert.equal(saved(localStorage), t2);
        assert.equal(harness.requests.filter(req => req.pathname === "/auth/refresh").length, 1);

        await timers.advance(5000);
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
            "signed in after profile retry"
        );
        assert.equal(harness.requests.filter(req => req.pathname === "/auth/refresh").length, 1);
        assert.equal(profileCalls, 2);
    });

    // 2. Switching accounts during RestoreBackoff (both refresh-503 and profile-503 variants) restores account 8.
    for (const failedStage of ["refresh", "profile"]) {
        await t.test(`account switch during ${failedStage} RestoreBackoff restores selected account`, async st => {
            const timers = installFakeTimers(st);
            const localStorage = makeStorage();
            const locks = makeLocks();
            const BroadcastChannel = makeBroadcastBus();
            const tabStorage = makeStorage();

            const t7a = makeRefreshToken(7, "stable", 2000000001);
            const t7b = makeRefreshToken(7, "stable", 2000000002);
            const t8a = makeRefreshToken(8, "stable", 2000000001);
            const t8b = makeRefreshToken(8, "stable", 2000000002);
            const access7 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-7");
            const access8 = makeAccessToken(8, Math.floor(timers.now() / 1000) + 3600, "acc-8");

            const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
            assert.equal(await session.save(storedSessionJson(8, "second", t8a)), true);
            assert.equal(await session.save(storedSessionJson(7, "tester", t7a)), true);

            const harness = await createWasmHarness(st, {
                browserSession: session,
                fetchHandler: async (url, _options, body) => {
                    if (url.pathname === "/auth/refresh") {
                        if (body.refresh_token === t7a) {
                            if (failedStage === "refresh") return new Response(null, { status: 503 });
                            return Response.json({ user_id: 7, access_token: access7, refresh_token: t7b });
                        }
                        if (body.refresh_token === t8a) {
                            return Response.json({ user_id: 8, access_token: access8, refresh_token: t8b });
                        }
                    }
                    if (url.pathname === "/users/7" && failedStage === "profile") {
                        return new Response(null, { status: 503 });
                    }
                    return defaultAuthedRoutes(url.pathname);
                },
            });

            const failedPath = failedStage === "refresh" ? "/auth/refresh" : "/users/7";
            harness.client.restore();
            await waitFor(
                () => harness.requests.some(req => req.pathname === failedPath)
                    && harness.pendingFetches() === 0
                    && timers.timeouts.size === 1,
                `RestoreBackoff entered after ${failedStage} 503`
            );

            // Hold the shared Web Lock while vault.select("8") starts, then advance the retry clock
            // BEFORE releasing the lock (proving selection cancels account 7's backoff synchronously!).
            let releaseLock;
            const lockHeld = locks.request("driscord-remembered-session", () => new Promise(resolve => {
                releaseLock = resolve;
            }));
            await waitFor(() => typeof releaseLock === "function", "shared Web Lock held");

            const selectPromise = session.select("8");
            assert.equal(timers.timeouts.size, 0, "vault.select() must cancel RestoreBackoff timer immediately");
            await timers.advance(10000);
            releaseLock();
            await lockHeld;
            assert.equal(await selectPromise, true);
            harness.client.restore();

            await waitFor(
                () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "8"),
                `account 8 signed in after switching during ${failedStage} RestoreBackoff`
            );

            // Advance clock again to confirm account 7's cancelled retry never fires or overwrites account 8.
            await timers.advance(10000);
            const lastAccount = harness.updates.filter(([type]) => type === "account").at(-1)[1];
            assert.equal(lastAccount.state, "ready");
            assert.equal(lastAccount.id, "8");
            assert.equal(harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"), false);
        });
    }

    // 3. Unrelated account signedIn broadcast must NOT bypass Retry-After backoff for account 7.
    await t.test("unrelated account sign-in broadcast preserves 429 Retry-After backoff", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();

        const t7 = makeRefreshToken(7, "stable", 2000000001);
        const session1 = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session1.save(storedSessionJson(7, "tester", t7)), true);

        const harness = await createWasmHarness(st, {
            browserSession: session1,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    return Response.json({ detail: "Slow down" }, { status: 429, headers: { "Retry-After": "60" } });
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => harness.requests.some(req => req.pathname === "/auth/refresh")
                && harness.pendingFetches() === 0
                && timers.timeouts.size === 1,
            "429 Retry-After backoff scheduled"
        );
        const [retryEntry] = [...timers.timeouts.values()];
        assert.ok(retryEntry.delay >= 60000);

        const otherTab = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: makeStorage() });
        assert.equal(await otherTab.save(storedSessionJson(8, "second", makeRefreshToken(8, "jti-429-8"))), true);
        for (let turn = 0; turn < 6; turn++) await Promise.resolve();

        assert.equal(harness.requests.filter(req => req.pathname === "/auth/refresh").length, 1,
            "Unrelated sign-in must not bypass 60s Retry-After backoff");
        assert.equal(timers.timeouts.size, 1);
    });
});

test("compiled WASM ignores a late refresh after logout", async t => {
    await t.test("authenticated mid-session logout during in-flight refresh erases localStorage immediately", async st => {
        const timers = installFakeTimers(st);
        const localStorage = makeStorage();
        const locks = makeLocks();
        const BroadcastChannel = makeBroadcastBus();
        const tabStorage = makeStorage();

        const t1 = makeRefreshToken(7, "stable", 2000000001);
        const t2 = makeRefreshToken(7, "stable", 2000000002);
        const t3 = makeRefreshToken(7, "stable", 2000000003);
        const access2 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-logout-2");
        const access3 = makeAccessToken(7, Math.floor(timers.now() / 1000) + 3600, "acc-logout-3");

        const session = makeBrowserSession({ localStorage, locks, BroadcastChannel, sessionStorage: tabStorage });
        assert.equal(await session.save(storedSessionJson(7, "tester", t1)), true);

        let refreshCalls = 0;
        let releaseRefresh;
        const harness = await createWasmHarness(st, {
            browserSession: session,
            fetchHandler: async (url) => {
                if (url.pathname === "/auth/refresh") {
                    refreshCalls++;
                    if (refreshCalls === 1) {
                        return Response.json({ user_id: 7, access_token: access2, refresh_token: t2 });
                    }
                    await new Promise(resolve => { releaseRefresh = resolve; });
                    return Response.json({ user_id: 7, access_token: access3, refresh_token: t3 });
                }
                if (url.pathname === "/users/me/email/verification") {
                    return Response.json({ detail: "Expired" }, { status: 401 });
                }
                if (url.pathname === "/auth/logout") {
                    throw new TypeError("Offline during logout");
                }
                return defaultAuthedRoutes(url.pathname);
            },
        });

        harness.client.restore();
        await waitFor(
            () => harness.updates.some(([type, data]) => type === "account" && data.state === "ready" && data.id === "7"),
            "ready before mid-session logout"
        );

        harness.client.emailVerificationStatus();
        await waitFor(() => typeof releaseRefresh === "function", "mid-session refresh request in flight");

        harness.client.logout();
        await waitFor(() => !Boolean(saved(localStorage)), "session/7 immediately erased on logout");
        await waitFor(() => harness.requests.some(req => req.pathname === "/auth/logout"), "/auth/logout requested");
        assert.equal(Boolean(JSON.parse(localStorage.getItem("driscord-sessions-v2")).active), false);

        // A brand-new tab opened while the first tab's refresh is still in flight must stay signed out.
        const freshTab = makeBrowserSession({ localStorage, locks: makeLocks(), BroadcastChannel, sessionStorage: makeStorage() });
        assert.equal(await freshTab.load(), null);

        // Even if the in-flight refresh completes later, it must not resurrect session/7.
        releaseRefresh();
        await waitFor(() => harness.pendingFetches() === 0, "late refresh settled");
        await assertLockReleased(locks);
        assert.equal(Boolean(saved(localStorage)), false);
        assert.equal(await freshTab.load(), null);
    });
});
