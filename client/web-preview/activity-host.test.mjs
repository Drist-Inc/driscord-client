import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import vm from "node:vm";

const hostSource = readFileSync(new URL("./activity-host.js", import.meta.url), "utf8");
const plain = value => JSON.parse(JSON.stringify(value));

function makeStyle() {
    const props = new Map();
    return {
        cssText: "",
        left: "",
        top: "",
        width: "",
        height: "",
        clipPath: "",
        colorScheme: "",
        setProperty(name, value) { props.set(name, String(value)); },
        getPropertyValue(name) { return props.get(name) ?? ""; },
        _props: props,
    };
}

class FakeElement extends EventTarget {
    constructor(tagName, ownerDocument) {
        super();
        this.tagName = tagName.toUpperCase();
        this.ownerDocument = ownerDocument;
        this.attributes = new Map();
        this.children = [];
        this.parentNode = null;
        this.style = makeStyle();
        this.dataset = {};
        this.hidden = false;
        this.disabled = false;
        this.inert = false;
        this.tabIndex = 0;
        this.title = "";
        this.className = "";
        this.id = "";
        this.textContent = "";
        this.src = "";
        this.allow = "";
        this.value = "0";
        this.min = "0";
        this.max = "100";
        this.step = "1";
        this.type = "";
        this.width = 0;
        this.height = 0;
        this.ariaLabel = "";
        this.focused = false;
        this.blurred = 0;
        this.contentDocument = null;
        this.contentWindow = tagName.toLowerCase() === "iframe"
            ? {
                posted: [],
                postMessage(data, origin) { this.posted.push({ data, origin }); },
            }
            : null;
        this.classList = {
            _set: new Set(),
            add(name) { this._set.add(name); },
            remove(name) { this._set.delete(name); },
            contains(name) { return this._set.has(name); },
        };
        this.drawn = [];
    }

    get isConnected() {
        let node = this;
        while (node.parentNode) node = node.parentNode;
        return node === this.ownerDocument.body || node === this.ownerDocument.root;
    }

    setAttribute(name, value) { this.attributes.set(name, String(value)); }
    getAttribute(name) { return this.attributes.has(name) ? this.attributes.get(name) : null; }
    removeAttribute(name) { this.attributes.delete(name); }
    hasAttribute(name) { return this.attributes.has(name); }

    append(...nodes) {
        for (const node of nodes) {
            if (node.parentNode) node.remove();
            node.parentNode = this;
            this.children.push(node);
        }
    }

    replaceChildren(...nodes) {
        for (const child of [...this.children]) child.parentNode = null;
        this.children = [];
        this.append(...nodes);
    }

    remove() {
        if (!this.parentNode) return;
        const siblings = this.parentNode.children;
        const index = siblings.indexOf(this);
        if (index >= 0) siblings.splice(index, 1);
        this.parentNode = null;
    }

    focus() {
        this.focused = true;
        this.ownerDocument.activeElement = this;
    }

    blur() {
        this.blurred++;
        if (this.ownerDocument.activeElement === this) this.ownerDocument.activeElement = null;
    }

    contains(node) {
        let current = node;
        while (current) {
            if (current === this) return true;
            current = current.parentNode;
        }
        return false;
    }

    matches() { return false; }

    cloneNode() {
        const copy = new FakeElement(this.tagName, this.ownerDocument);
        copy.className = this.className;
        return copy;
    }

    getContext(kind) {
        if (kind !== "2d") return null;
        return {
            drawImage: (bitmap, x, y) => this.drawn.push({ bitmap, x, y }),
        };
    }

    click() {
        this.onclick?.();
        this.dispatchEvent(new Event("click"));
    }
}

class FakeDocument extends EventTarget {
    constructor() {
        super();
        this.root = new FakeElement("html", this);
        this.documentElement = this.root;
        this.body = new FakeElement("body", this);
        this.root.append(this.body);
        this.elementsById = new Map();
        this.activeElement = null;
        this.fullscreenElement = null;
        this.hidden = false;
        this.title = "";
        this.adoptedStyleSheets = [];
        this.exitFullscreenCalls = 0;
    }

    createElement(tag) { return new FakeElement(tag, this); }
    createElementNS(_ns, tag) {
        const element = new FakeElement(tag, this);
        element.namespaceURI = "http://www.w3.org/2000/svg";
        return element;
    }
    getElementById(id) { return this.elementsById.get(id) ?? null; }
    querySelector() { return null; }
    exitFullscreen() {
        this.exitFullscreenCalls++;
        this.fullscreenElement = null;
        return Promise.resolve();
    }
}

class FakePort {
    constructor() {
        this.onmessage = null;
        this.posted = [];
        this.closed = false;
    }

    postMessage(data) {
        if (this.closed) throw new Error("Port is closed");
        this.posted.push(data);
    }

    close() { this.closed = true; }
}

class FakeImageBitmap {
    constructor(width, height) {
        this.width = width;
        this.height = height;
        this.closed = false;
    }

    close() { this.closed = true; }
}

function makeFakePiPWindow(closed = false) {
    const target = new EventTarget();
    const doc = new FakeDocument();
    const timers = new Map();
    let nextTimer = 1;
    const view = {
        document: doc,
        closed,
        closeCalls: 0,
        CSSStyleSheet: class {
            replaceSync(text) { this.text = text; }
        },
        addEventListener: target.addEventListener.bind(target),
        removeEventListener: target.removeEventListener.bind(target),
        dispatchEvent: target.dispatchEvent.bind(target),
        setTimeout(fn, ms) {
            const id = nextTimer++;
            timers.set(id, { fn, ms });
            return id;
        },
        clearTimeout(id) { timers.delete(id); },
        close() {
            this.closeCalls++;
            this.closed = true;
        },
        timers,
    };
    return view;
}

function createHostHarness({ origin = "https://app.driscord.test", withPiP = true, withScreen = true, userActive = true } = {}) {
    const windowTarget = new EventTarget();
    const document = new FakeDocument();
    let screen = null;
    if (withScreen) {
        screen = document.createElement("div");
        screen.id = "activity-screen";
        document.body.append(screen);
        document.elementsById.set("activity-screen", screen);
    }

    let nowMs = 1000;
    let nextTimerId = 1;
    const timeouts = new Map();
    const pipRequests = [];
    const windowFocusCalls = [];

    const windowObj = {
        location: new URL(origin),
        document,
        focus() { windowFocusCalls.push(nowMs); },
        matchMedia: () => ({ matches: false }),
        addEventListener: windowTarget.addEventListener.bind(windowTarget),
        removeEventListener: windowTarget.removeEventListener.bind(windowTarget),
        dispatchEvent: windowTarget.dispatchEvent.bind(windowTarget),
    };
    if (withPiP) {
        windowObj.documentPictureInPicture = {
            requestWindow(options) {
                return new Promise((resolve, reject) => {
                    pipRequests.push({ options, resolve, reject });
                });
            },
        };
    }

    const navigatorObj = {
        language: "en-US",
        userActivation: { get isActive() { return userActive; } },
    };

    const globals = {
        window: windowObj,
        document,
        navigator: navigatorObj,
        URL,
        Event,
        AbortController,
        ImageBitmap: FakeImageBitmap,
        performance: { now: () => nowMs },
        getComputedStyle: () => ({
            fontSize: "14px",
            fontFamily: "sans-serif",
            getPropertyValue: () => "",
        }),
        setTimeout(fn, delay = 0) {
            const id = nextTimerId++;
            timeouts.set(id, { fn, deadline: nowMs + delay });
            return id;
        },
        clearTimeout(id) { timeouts.delete(id); },
    };
    const context = vm.createContext(globals);
    vm.runInContext(hostSource, context, { filename: "activity-host.js" });

    function advance(ms) {
        nowMs += ms;
        for (const [id, entry] of [...timeouts]) {
            if (entry.deadline > nowMs) continue;
            timeouts.delete(id);
            entry.fn();
        }
    }

    function sendWindowMessage({ data, origin: msgOrigin, source, ports = [] }) {
        const event = new Event("message");
        event.data = data;
        event.origin = msgOrigin;
        event.source = source;
        event.ports = ports;
        windowObj.dispatchEvent(event);
    }

    return {
        host: windowObj.driscordActivityHost,
        window: windowObj,
        document,
        screen,
        timeouts,
        pipRequests,
        windowFocusCalls,
        setUserActive(value) { userActive = value; },
        advance,
        sendWindowMessage,
    };
}

function findElementById(root, id) {
    if (!root) return null;
    if (root.id === id) return root;
    for (const child of root.children ?? []) {
        const match = findElementById(child, id);
        if (match) return match;
    }
    return null;
}

function validDescriptor(overrides = {}) {
    return {
        layout: "audio",
        token: "tok-1",
        mediaId: "track-42",
        title: "Test Track",
        artist: "Test Artist",
        backgroundColor: "#112233",
        actions: [
            { id: "prev", label: "Previous", enabled: true, icon: "skip-back" },
            { id: "toggle", label: "Pause", enabled: true, icon: "pause" },
            { id: "next", label: "Next", enabled: false, icon: "skip-forward" },
        ],
        timeline: { duration: 180, position: 30, rate: 1, seekable: true },
        volume: { maximum: 100, value: 80, muted: false },
        ...overrides,
    };
}

test("open validates launch URLs, origin isolation, sandbox attributes, and one-use ticket loading", () => {
    const h = createHostHarness({ origin: "https://app.driscord.test" });
    const rejectedUrls = [
        "not-a-url",
        "javascript:alert(1)",
        "data:text/html,<h1>x</h1>",
        "file:///etc/passwd",
        "http://activity.example.com/launch",
        "https://app.driscord.test/same-origin",
        "https://user:pass@activity.example.com/launch",
        "https://activity.example.com/launch?ticket=1",
        "https://activity.example.com/launch#frag",
    ];
    for (const bad of rejectedUrls) {
        assert.equal(h.host.open("h1", bad, "Bad", 5000, () => {}, () => {}), false, `Must reject ${bad}`);
    }
    assert.equal(h.screen.children.length, 0);

    // Mismatched expectedOrigin is rejected.
    assert.equal(
        h.host.open("h1", "https://activity.example.com/run/1", "App", 5000, () => {}, () => {}, false, "https://other.example.com"),
        false,
    );

    // HTTP loopback cross-origin is allowed.
    let failedLoopback = 0;
    assert.equal(
        h.host.open("loop", "http://127.0.0.1:9000/ticket/abc", "Local App", 5000, () => { failedLoopback++; }, () => {}, true, "http://127.0.0.1:9000"),
        true,
    );
    // Duplicate handle is rejected.
    assert.equal(
        h.host.open("loop", "http://127.0.0.1:9000/ticket/def", "Dup", 5000, () => {}, () => {}),
        false,
    );

    const frame = h.screen.children[0];
    assert.equal(frame.tagName, "IFRAME");
    assert.equal(frame.title, "Local App");
    assert.equal(frame.hidden, true);
    assert.equal(frame.src, "http://127.0.0.1:9000/ticket/abc");
    assert.equal(frame.getAttribute("sandbox"), "allow-scripts allow-same-origin");
    assert.equal(frame.getAttribute("referrerpolicy"), "no-referrer");
    assert.equal(frame.allow, "fullscreen 'src'; picture-in-picture 'src'; autoplay 'src'");

    // First cross-origin load succeeds, clears timeout, announces mute state and PiP availability.
    frame.dispatchEvent(new Event("load"));
    assert.equal(h.timeouts.size, 0);
    assert.deepEqual(plain(frame.contentWindow.posted), [
        { data: { source: "driscord-web-activity-host", type: "webAudioMuted", muted: true }, origin: "http://127.0.0.1:9000" },
        { data: { source: "driscord-web-activity-host", type: "audioPictureInPictureAvailable" }, origin: "http://127.0.0.1:9000" },
    ]);

    // Second load event on the same frame fails (one-use launch URL cannot be loaded twice).
    frame.dispatchEvent(new Event("load"));
    assert.equal(failedLoopback, 1);
    assert.equal(h.screen.children.length, 0);

    // Non-null contentDocument (same-origin leak) on first load immediately fails and removes frame.
    let failedLeak = 0;
    assert.equal(
        h.host.open("leak", "https://activity.example.com/ticket/2", "Leak", 5000, () => { failedLeak++; }, () => {}),
        true,
    );
    const leakFrame = h.screen.children[0];
    leakFrame.contentDocument = {};
    leakFrame.dispatchEvent(new Event("load"));
    assert.equal(failedLeak, 1);
    assert.equal(h.screen.children.length, 0);

    // Timeout before load fires failed() and removes frame.
    let failedTimeout = 0;
    assert.equal(
        h.host.open("slow", "https://activity.example.com/ticket/3", "Slow", 1500, () => { failedTimeout++; }, () => {}),
        true,
    );
    h.advance(1499);
    assert.equal(failedTimeout, 0);
    h.advance(1);
    assert.equal(failedTimeout, 1);
    assert.equal(h.screen.children.length, 0);
});

test("message boundary enforces exact origin, event.source, loaded active frame, and single MessagePort", () => {
    const h = createHostHarness();
    assert.equal(
        h.host.open("a1", "https://music.example.com/ticket/1", "Music", 5000, () => {}, () => {}, false, "https://music.example.com"),
        true,
    );
    const frame = h.screen.children[0];

    // Before load: probe and connect are rejected and any transferred port is closed.
    const preLoadPort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [preLoadPort],
    });
    assert.equal(preLoadPort.closed, true);
    assert.equal(preLoadPort.posted.length, 0);

    // Load the frame.
    frame.dispatchEvent(new Event("load"));
    frame.contentWindow.posted.length = 0;

    // Wrong origin with right source -> rejected and port closed.
    const wrongOriginPort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://evil.example.com",
        source: frame.contentWindow,
        ports: [wrongOriginPort],
    });
    assert.equal(wrongOriginPort.closed, true);

    // Right origin with spoofed window source -> rejected and port closed.
    const wrongSourcePort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: { postMessage() {} },
        ports: [wrongSourcePort],
    });
    assert.equal(wrongSourcePort.closed, true);

    // Passive (background) frame cannot probe or connect.
    h.host.setBackground("a1", true);
    const passivePort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "probeAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [],
    });
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [passivePort],
    });
    assert.equal(frame.contentWindow.posted.length, 0);
    assert.equal(passivePort.closed, true);

    // Returning to foreground re-announces PiP availability.
    h.host.setBackground("a1", false);
    assert.equal(frame.contentWindow.posted.length, 1);
    assert.equal(frame.contentWindow.posted[0].data.type, "audioPictureInPictureAvailable");
    frame.contentWindow.posted.length = 0;

    // Probe carrying unexpected ports is rejected and closes transferred ports.
    const unexpectedPort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "probeAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [unexpectedPort],
    });
    assert.equal(unexpectedPort.closed, true);
    assert.equal(frame.contentWindow.posted.length, 0);

    // Valid probe with 0 ports succeeds.
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "probeAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [],
    });
    assert.equal(frame.contentWindow.posted.length, 1);

    // Connect with 2 ports is rejected and closes both ports.
    const extra1 = new FakePort();
    const extra2 = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [extra1, extra2],
    });
    assert.equal(extra1.closed, true);
    assert.equal(extra2.closed, true);

    // Valid single-port connect succeeds and posts ready.
    const port = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [port],
    });
    assert.equal(port.closed, false);
    assert.deepEqual(plain(port.posted), [{ type: "ready" }]);

    // Second connect while port is already bound is rejected and closes the new port.
    const duplicatePort = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [duplicatePort],
    });
    assert.equal(duplicatePort.closed, true);
    assert.equal(duplicatePort.posted.length, 0);
});

test("MessagePort presentation, artwork bounds, PiP toggle, and closed-window deadlock regression", async () => {
    const h = createHostHarness();
    assert.equal(
        h.host.open("m1", "https://music.example.com/ticket/2", "Music", 5000, () => {}, () => {}),
        true,
    );
    const frame = h.screen.children[0];
    frame.dispatchEvent(new Event("load"));

    const port = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://music.example.com",
        source: frame.contentWindow,
        ports: [port],
    });
    port.posted.length = 0;

    // Invalid descriptors (control chars and duplicate action IDs) are ignored, so toggle returns ok: false.
    h.host.resize("m1", 0, 0, 1, 1, 0, 0, 0, 0);
    h.host.focus("m1");
    port.onmessage({ data: { type: "presentation", descriptor: validDescriptor({ title: "bad\u0007title" }) } });
    port.onmessage({ data: { type: "toggle", requestId: "req-bad-desc" } });
    await Promise.resolve();
    assert.deepEqual(plain(port.posted.at(-1)), { type: "result", requestId: "req-bad-desc", ok: false });

    port.onmessage({
        data: {
            type: "presentation",
            descriptor: validDescriptor({
                actions: [
                    { id: "dup", label: "First", enabled: true, icon: "play" },
                    { id: "dup", label: "Second", enabled: true, icon: "pause" },
                ],
            }),
        },
    });
    port.onmessage({ data: { type: "toggle", requestId: "req-dup-action" } });
    await Promise.resolve();
    assert.deepEqual(plain(port.posted.at(-1)), { type: "result", requestId: "req-dup-action", ok: false });

    // Valid descriptor, but without user activation -> toggle returns ok: false.
    port.onmessage({ data: { type: "presentation", descriptor: validDescriptor() } });
    h.setUserActive(false);
    port.onmessage({ data: { type: "toggle", requestId: "req-no-gesture" } });
    await Promise.resolve();
    assert.deepEqual(plain(port.posted.at(-1)), { type: "result", requestId: "req-no-gesture", ok: false });
    assert.equal(h.pipRequests.length, 0);

    // Rejected requestWindow clears floating state and returns ok: false.
    h.setUserActive(true);
    port.onmessage({ data: { type: "toggle", requestId: "req-rejected" } });
    assert.equal(h.pipRequests.length, 1);
    h.pipRequests.shift().reject(new Error("user dismissed"));
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(plain(port.posted.at(-1)), { type: "result", requestId: "req-rejected", ok: false });

    // Regression: if requestWindow resolves to an already-closed window, floating state must clear
    // so subsequent toggles are not permanently deadlocked.
    port.onmessage({ data: { type: "toggle", requestId: "req-already-closed" } });
    assert.equal(h.pipRequests.length, 1);
    const closedView = makeFakePiPWindow(true);
    h.pipRequests.shift().resolve(closedView);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(closedView.closeCalls, 1);
    assert.deepEqual(plain(port.posted.at(-1)), { type: "result", requestId: "req-already-closed", ok: false });

    // Subsequent toggle succeeds and opens the PiP window.
    port.onmessage({ data: { type: "toggle", requestId: "req-open" } });
    assert.equal(h.pipRequests.length, 1);
    assert.deepEqual(plain(h.pipRequests[0].options), { width: 384, height: 128 });
    const liveView = makeFakePiPWindow(false);
    h.pipRequests.shift().resolve(liveView);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(plain(port.posted.slice(-2)), [
        { type: "window", open: true },
        { type: "result", requestId: "req-open", ok: true },
    ]);

    const artworkCanvas = findElementById(liveView.document.body, "driscord-pip-cover-image");
    assert.ok(artworkCanvas, "PiP controls must create artwork canvas");
    assert.equal(artworkCanvas.hidden, true);
    assert.equal(artworkCanvas.drawn.length, 0);

    // Artwork bounds and token/mediaId matching: rejected bitmaps must NOT draw and must still close.
    const rejectedCases = [
        { token: "tok-1", mediaId: "track-42", bitmap: new FakeImageBitmap(257, 128) },
        { token: "tok-1", mediaId: "track-42", bitmap: new FakeImageBitmap(128, 257) },
        { token: "tok-1", mediaId: "track-42", bitmap: new FakeImageBitmap(0, 128) },
        { token: "tok-1", mediaId: "track-42", bitmap: new FakeImageBitmap(128, 0) },
        { token: "wrong-token", mediaId: "track-42", bitmap: new FakeImageBitmap(64, 64) },
        { token: "tok-1", mediaId: "wrong-media", bitmap: new FakeImageBitmap(64, 64) },
    ];
    for (const item of rejectedCases) {
        port.onmessage({ data: { type: "artwork", ...item } });
        assert.equal(item.bitmap.closed, true);
    }
    assert.equal(artworkCanvas.drawn.length, 0);
    assert.equal(artworkCanvas.hidden, true);

    // Valid artwork (128x128 and exact 256x256 limit) draws to canvas, reveals artwork, and closes bitmap.
    const validArt = new FakeImageBitmap(128, 128);
    port.onmessage({ data: { type: "artwork", token: "tok-1", mediaId: "track-42", bitmap: validArt } });
    assert.equal(validArt.closed, true);
    assert.equal(artworkCanvas.drawn.length, 1);
    assert.equal(artworkCanvas.drawn[0].bitmap, validArt);
    assert.equal(artworkCanvas.width, 128);
    assert.equal(artworkCanvas.height, 128);
    assert.equal(artworkCanvas.hidden, false);

    const exactLimitArt = new FakeImageBitmap(256, 256);
    port.onmessage({ data: { type: "artwork", token: "tok-1", mediaId: "track-42", bitmap: exactLimitArt } });
    assert.equal(exactLimitArt.closed, true);
    assert.equal(artworkCanvas.drawn.length, 2);
    assert.equal(artworkCanvas.drawn[1].bitmap, exactLimitArt);
    assert.equal(artworkCanvas.width, 256);
    assert.equal(artworkCanvas.height, 256);

    // Toggling while open closes the floating window cleanly.
    port.onmessage({ data: { type: "toggle", requestId: "req-close" } });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(liveView.closeCalls, 1);
    assert.deepEqual(plain(port.posted.slice(-2)), [
        { type: "window", open: false },
        { type: "result", requestId: "req-close", ok: true },
    ]);

    // Stale pending request resolving after a newer attempt owns floating must close the stale view
    // without disrupting the newer active PiP window.
    port.onmessage({ data: { type: "toggle", requestId: "req-superseded" } });
    assert.equal(h.pipRequests.length, 1);
    const supersededReq = h.pipRequests.shift();
    // Clearing descriptor cancels floating attempt without closing port, allowing a newer toggle once descriptor returns.
    port.onmessage({ data: { type: "presentation", descriptor: null } });
    port.onmessage({ data: { type: "presentation", descriptor: validDescriptor({ mediaId: "track-99" }) } });
    port.onmessage({ data: { type: "toggle", requestId: "req-winner" } });
    assert.equal(h.pipRequests.length, 1);
    const winnerView = makeFakePiPWindow(false);
    h.pipRequests.shift().resolve(winnerView);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(winnerView.closed, false);

    const lateSupersededView = makeFakePiPWindow(false);
    supersededReq.resolve(lateSupersededView);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(lateSupersededView.closeCalls, 1);
    assert.equal(winnerView.closeCalls, 0);
    assert.equal(winnerView.closed, false);

    // Host must still own winnerView so a subsequent toggle closes it instead of opening a new window.
    port.onmessage({ data: { type: "toggle", requestId: "req-close-winner" } });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(h.pipRequests.length, 0);
    assert.equal(winnerView.closeCalls, 1);
    assert.deepEqual(plain(port.posted.slice(-2)), [
        { type: "window", open: false },
        { type: "result", requestId: "req-close-winner", ok: true },
    ]);
});

test("close, resize, fullscreen exit, audio mute, and pagehide tear down cleanly and reject stale messages", async () => {
    const h = createHostHarness();
    let failedCalls = 0;
    const fullscreenStates = [];
    assert.equal(
        h.host.open("a1", "https://games.example.com/ticket/9", "Games", 5000, () => { failedCalls++; }, state => fullscreenStates.push(state)),
        true,
    );
    const frame = h.screen.children[0];
    frame.dispatchEvent(new Event("load"));

    // Resize with clip hole sets geometry and clipPath; hiding exits fullscreen and blurs focus.
    h.host.resize("a1", 0.1, 0.2, 0.8, 0.6, 0.2, 0.2, 0.3, 0.3);
    assert.equal(frame.hidden, false);
    assert.equal(frame.style.left, "10%");
    assert.equal(frame.style.width, "80%");
    assert.ok(frame.style.clipPath.includes("polygon(evenodd"));

    h.host.focus("a1");
    assert.equal(h.document.activeElement, frame);
    h.document.fullscreenElement = frame;
    h.document.dispatchEvent(new Event("fullscreenchange"));
    assert.deepEqual(fullscreenStates, [true]);

    h.host.resize("a1", 0, 0, 0, 0, 0, 0, 0, 0);
    assert.equal(frame.hidden, true);
    assert.equal(h.document.exitFullscreenCalls, 1);
    assert.equal(h.document.activeElement, null);

    // setAudioMuted deduplicates unchanged values.
    frame.contentWindow.posted.length = 0;
    h.host.setAudioMuted("a1", true);
    h.host.setAudioMuted("a1", true);
    h.host.setAudioMuted("a1", false);
    assert.deepEqual(
        frame.contentWindow.posted.map(item => item.data.muted),
        [true, false],
    );

    // Connect a port, start a pending PiP request, then close() before it resolves.
    h.host.resize("a1", 0, 0, 1, 1, 0, 0, 0, 0);
    h.host.focus("a1");
    const port = new FakePort();
    h.sendWindowMessage({
        data: { source: "driscord-activity-app", type: "connectAudioPictureInPicture" },
        origin: "https://games.example.com",
        source: frame.contentWindow,
        ports: [port],
    });
    port.onmessage({ data: { type: "presentation", descriptor: validDescriptor() } });
    port.onmessage({ data: { type: "toggle", requestId: "req-stale" } });
    assert.equal(h.pipRequests.length, 1);

    h.host.close("a1");
    assert.equal(port.closed, true);
    assert.equal(h.screen.children.length, 0);

    // Stale requestWindow resolution closes the late PiP window and never writes to the closed port.
    const lateView = makeFakePiPWindow(false);
    h.pipRequests.shift().resolve(lateView);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(lateView.closeCalls, 1);

    // Stale port messages and fullscreen/load events after close are ignored.
    const postedBefore = port.posted.length;
    port.onmessage({ data: { type: "presentation", descriptor: validDescriptor({ title: "Late" }) } });
    frame.dispatchEvent(new Event("load"));
    h.document.dispatchEvent(new Event("fullscreenchange"));
    assert.equal(port.posted.length, postedBefore);
    assert.equal(failedCalls, 0);
    assert.deepEqual(fullscreenStates, [true]);

    // pagehide with persisted=true preserves open frames; persisted=false closes all open frames.
    assert.equal(
        h.host.open("b1", "https://games.example.com/ticket/10", "Games 2", 5000, () => {}, () => {}),
        true,
    );
    const persistedHide = new Event("pagehide");
    persistedHide.persisted = true;
    h.window.dispatchEvent(persistedHide);
    assert.equal(h.screen.children.length, 1);

    const terminalHide = new Event("pagehide");
    terminalHide.persisted = false;
    h.window.dispatchEvent(terminalHide);
    assert.equal(h.screen.children.length, 0);
});
