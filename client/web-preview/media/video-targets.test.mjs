import assert from "node:assert/strict";
import { test } from "node:test";
import { createTracks } from "./tracks.js";
import { createVideoTargets, participantKey } from "./video-targets.js";

const savedGlobalsByTest = new WeakMap();
function setGlobal(t, key, value) {
    let saved = savedGlobalsByTest.get(t);
    if (!saved) {
        saved = new Map();
        savedGlobalsByTest.set(t, saved);
        t.after(() => {
            for (const [prop, descriptor] of saved) {
                if (descriptor) Object.defineProperty(globalThis, prop, descriptor);
                else delete globalThis[prop];
            }
        });
    }
    if (!saved.has(key)) saved.set(key, Object.getOwnPropertyDescriptor(globalThis, key));
    Object.defineProperty(globalThis, key, { configurable: true, writable: true, value });
}

class FakeElement extends EventTarget {
    constructor(tagName, ownerDocument) {
        super();
        this.tagName = tagName.toUpperCase();
        this.ownerDocument = ownerDocument;
        this.attributes = new Map();
        this.children = [];
        this.parentNode = null;
        this.style = { cssText: "" };
        this.dataset = {};
        this.hidden = false;
        this.autoplay = false;
        this.playsInline = false;
        this.muted = false;
        this.volume = 1;
        this.srcObject = null;
        this.textContent = "";
    }

    get isConnected() {
        let node = this;
        while (node.parentNode) node = node.parentNode;
        return node === this.ownerDocument.body;
    }

    setAttribute(name, value) { this.attributes.set(name, String(value)); }
    getAttribute(name) { return this.attributes.get(name) ?? null; }

    append(...nodes) {
        for (const node of nodes) {
            if (node.parentNode) node.remove();
            node.parentNode = this;
            this.children.push(node);
        }
    }

    remove() {
        if (!this.parentNode) return;
        const idx = this.parentNode.children.indexOf(this);
        if (idx >= 0) this.parentNode.children.splice(idx, 1);
        this.parentNode = null;
    }
}

function installFakeDom(t) {
    const doc = {
        body: null,
        pictureInPictureEnabled: false,
        pictureInPictureElement: null,
        createElement(tag) { return new FakeElement(tag, doc); },
    };
    doc.body = new FakeElement("body", doc);
    setGlobal(t, "document", doc);
    setGlobal(t, "window", {});
    return doc;
}

function makeVideoTrack(id) {
    const attached = [];
    const detached = [];
    return {
        id,
        kind: "video",
        attached,
        detached,
        attach(element) { attached.push(element); },
        detach(element) { detached.push(element); },
    };
}

test("participantKey classifies numeric user IDs vs non-numeric participant IDs", () => {
    assert.equal(participantKey("0"), "u:0");
    assert.equal(participantKey("42"), "u:42");
    assert.equal(participantKey("1234567890"), "u:1234567890");
    assert.equal(participantKey("guest-1"), "p:guest-1");
    assert.equal(participantKey("42a"), "p:42a");
    assert.equal(participantKey("-1"), "p:-1");
    assert.equal(participantKey(""), "p:");
});

test("createVideoTargets creates hidden offscreen video host and empty sink/preview state", t => {
    installFakeDom(t);
    const targets = createVideoTargets();
    assert.equal(targets.videoHost.tagName, "DIV");
    assert.equal(targets.videoHost.getAttribute("aria-hidden"), "true");
    assert.ok(targets.videoHost.style.cssText.includes("position:fixed"));
    assert.ok(targets.videoHost.style.cssText.includes("left:-20000px"));
    assert.ok(targets.videoHost.style.cssText.includes("pointer-events:none"));
    assert.equal(targets.videoOutput, null);
    assert.ok(targets.screenPreviews instanceof Set);
    assert.equal(targets.screenPreviews.size, 0);
});

test("video target attachment, sink switching, preview routing, container mounting, and removal cleanup", t => {
    const doc = installFakeDom(t);
    const targets = createVideoTargets();
    const room = { state: "connected", remoteParticipants: new Map() };
    let changed = 0;
    let reconciledPreviews = 0;
    const session = {
        room,
        manualSubscriptions: false,
        watching: new Set(),
        voiceMode: "active",
        changed() { changed++; },
        snapshot() { return { count: targets.videoHost.children.length }; },
        reconcileSubscriptions() {},
    };
    const previewEl = doc.createElement("video");
    const joinedPreviewEl = doc.createElement("video");
    const camPreviewEl = doc.createElement("video");
    const previews = {
        detachedScreenPreviews: new Map([["h1", { sinkId: "preview:PA_1", element: previewEl }]]),
        joinedScreenPreviews: new Map([["99", { sinkId: "preview:u:99", element: joinedPreviewEl }]]),
        reconcileJoinedScreenPreviews() { reconciledPreviews++; },
    };
    const camera = { cameraPreview: { element: camPreviewEl } };
    const audioIO = { masterVolume: 1, audioOutputDevice: "default" };
    const tracks = createTracks(session, targets, audioIO, previews, camera);

    const sinkA = [];
    const sinkB = [];
    const outputA = (id, el, localScreen, preview) => sinkA.push({ id, el, localScreen, preview });
    const outputB = (id, el, localScreen, preview) => sinkB.push({ id, el, localScreen, preview });

    // Register initial videoOutput -> immediately exposes camera preview and active previews.
    tracks.setVideoOutput(outputA);
    assert.deepEqual(
        sinkA.map(item => [item.id, item.el]),
        [
            ["cam:preview", camPreviewEl],
            ["preview:PA_1", previewEl],
            ["preview:u:99", joinedPreviewEl],
        ],
    );
    assert.equal(tracks.videoElement("cam:preview"), camPreviewEl);

    // Attach local camera, remote camera, and local screen share tracks.
    const localCamTrack = makeVideoTrack("local-cam");
    const remoteCamTrack = makeVideoTrack("remote-cam");
    const localScreenTrack = makeVideoTrack("local-screen");

    tracks.attachTrack(room, localCamTrack, { trackSid: "TR_LC", source: "camera" }, { identity: "7", name: "Me" }, true);
    tracks.attachTrack(room, remoteCamTrack, { trackSid: "TR_RC", source: "camera" }, { identity: "guest-1", name: "Guest" }, false);
    tracks.attachTrack(room, localScreenTrack, { trackSid: "TR_LS", source: "screen_share" }, { identity: "7", name: "Me" }, true);

    assert.equal(targets.videoHost.isConnected, true);
    assert.equal(targets.videoHost.children.length, 3);
    assert.equal(localCamTrack.attached.length, 1);
    assert.equal(remoteCamTrack.attached.length, 1);
    assert.equal(localScreenTrack.attached.length, 1);

    const localCamEl = tracks.videoElement("cam:self");
    const remoteCamEl = tracks.videoElement("cam:p:guest-1");
    const localScreenEl = tracks.videoElement("u:7");
    assert.ok(localCamEl);
    assert.ok(remoteCamEl);
    assert.ok(localScreenEl);
    assert.equal(sinkA.some(item => item.id === "cam:self" && item.el === localCamEl), true);
    assert.equal(sinkA.some(item => item.id === "cam:p:guest-1" && item.el === remoteCamEl), true);
    assert.equal(sinkA.some(item => item.id === "u:7" && item.el === localScreenEl && item.localScreen === true), true);

    // Enable local screen preview -> exposes preview:u:7 and reconciles joined previews.
    tracks.setScreenPreview("7", true);
    assert.equal(targets.screenPreviews.has("7"), true);
    assert.equal(reconciledPreviews, 1);
    assert.equal(sinkA.at(-1).id, "preview:u:7");
    assert.equal(sinkA.at(-1).el, localScreenEl);
    assert.equal(sinkA.at(-1).preview, true);

    // Switching videoOutput target detaches every sink from outputA (null) and re-attaches them to outputB.
    sinkA.length = 0;
    tracks.setVideoOutput(outputB);
    assert.deepEqual(
        sinkA.filter(item => item.el === null).map(item => item.id),
        ["cam:preview", "cam:self", "cam:p:guest-1", "u:7", "preview:u:7", "preview:PA_1", "preview:u:99"],
    );
    assert.deepEqual(
        sinkB.map(item => [item.id, item.el]),
        [
            ["cam:preview", camPreviewEl],
            ["cam:self", localCamEl],
            ["cam:p:guest-1", remoteCamEl],
            ["u:7", localScreenEl],
            ["preview:u:7", localScreenEl],
            ["preview:PA_1", previewEl],
            ["preview:u:99", joinedPreviewEl],
        ],
    );

    // Mounting into an explicit container moves existing cards off targets.videoHost.
    const customContainer = doc.createElement("div");
    doc.body.append(customContainer);
    tracks.mount(customContainer);
    assert.equal(targets.videoHost.children.length, 0);
    assert.equal(customContainer.children.length, 3);

    // Removing local screen track detaches track, clears both u:7 and preview:u:7 outputs, and removes its card.
    sinkB.length = 0;
    tracks.removeTrack("TR_LS");
    assert.equal(localScreenTrack.detached.length, 1);
    assert.deepEqual(sinkB.map(item => [item.id, item.el]), [["u:7", null], ["preview:u:7", null]]);
    assert.equal(tracks.videoElement("u:7"), null);
    assert.equal(customContainer.children.length, 2);

    // Replacing an existing trackSid cleans up the previous track before attaching the replacement.
    const replacementCamTrack = makeVideoTrack("remote-cam-2");
    tracks.attachTrack(room, replacementCamTrack, { trackSid: "TR_RC", source: "camera" }, { identity: "guest-1", name: "Guest" }, false);
    assert.equal(remoteCamTrack.detached.length, 1);
    assert.equal(replacementCamTrack.attached.length, 1);
    assert.equal(tracks.videoElement("cam:p:guest-1"), replacementCamTrack.attached[0]);

    // Clearing all tracks detaches remaining tracks and clears all video outputs.
    sinkB.length = 0;
    tracks.clearTracks();
    assert.equal(localCamTrack.detached.length, 1);
    assert.equal(replacementCamTrack.detached.length, 1);
    assert.equal(customContainer.children.length, 0);
    assert.equal(tracks.tracks.size, 0);
    assert.ok(sinkB.some(item => item.id === "cam:self" && item.el === null));
    assert.ok(sinkB.some(item => item.id === "cam:p:guest-1" && item.el === null));

    // Clearing videoOutput to null detaches previews cleanly.
    sinkB.length = 0;
    tracks.setVideoOutput(null);
    assert.deepEqual(
        sinkB.map(item => [item.id, item.el]),
        [["cam:preview", null], ["preview:PA_1", null], ["preview:u:99", null]],
    );
    assert.ok(changed >= 3);
});

test("manualSubscriptions keeps unwatched remote screen cards unmounted until watched, and ignores stale rooms", t => {
    installFakeDom(t);
    const targets = createVideoTargets();
    const room = { state: "connected", remoteParticipants: new Map() };
    const staleRoom = { state: "disconnected", remoteParticipants: new Map() };
    const session = {
        room,
        manualSubscriptions: true,
        watching: new Set(),
        voiceMode: "active",
        changed() {},
        reconcileSubscriptions() {},
    };
    const tracks = createTracks(
        session,
        targets,
        { masterVolume: 1, audioOutputDevice: "default" },
        { detachedScreenPreviews: new Map(), joinedScreenPreviews: new Map(), reconcileJoinedScreenPreviews() {} },
        { cameraPreview: null },
    );

    // Track from a stale room is ignored.
    const staleTrack = makeVideoTrack("stale");
    tracks.attachTrack(staleRoom, staleTrack, { trackSid: "TR_STALE", source: "screen_share" }, { identity: "42" }, false);
    assert.equal(tracks.tracks.size, 0);
    assert.equal(staleTrack.attached.length, 0);

    // Unwatched remote screen track stays unmounted until watch is enabled.
    const screenTrack = makeVideoTrack("remote-screen");
    tracks.attachTrack(room, screenTrack, { trackSid: "TR_SCR", source: "screen_share" }, { identity: "42", name: "Alice" }, false);
    assert.equal(targets.videoHost.children.length, 0);

    session.watching.add("42");
    tracks.updateWatch("42");
    assert.equal(targets.videoHost.children.length, 1);

    session.watching.delete("42");
    tracks.updateWatch("42");
    assert.equal(targets.videoHost.children.length, 0);
});
