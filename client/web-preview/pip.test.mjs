import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { setImmediate } from "node:timers/promises";

const source = readFileSync(new URL("./media/picture-in-picture.js", import.meta.url));
const { createScreenPictureInPicture, toggleScreenMute } = await import("data:text/javascript;base64," + source.toString("base64"));

function fixture(t) {
    const requests = [];
    globalThis.window = { documentPictureInPicture: {
        requestWindow(size) {
            assert.deepEqual(size, {width:480, height:270});
            return new Promise((resolve, reject) => requests.push({resolve, reject}));
        }
    }};
    t.after(() => { delete globalThis.window; });
    const pip = createScreenPictureInPicture();
    const events = [];
    const options = {
        sound: {volume:0.74, muted:false},
        onClosed: () => events.push("closed"),
        onFallback: error => events.push(error.message)
    };
    return {pip, events, requests, options};
}

test("unmuting a silent broadcast restores its last audible volume", () => {
    const muted = toggleScreenMute({volume:0.74, muted:false});
    assert.deepEqual(muted, {volume:0.74, muted:true, lastAudibleVolume:0.74});
    assert.deepEqual(toggleScreenMute({...muted, volume:0}), {...muted, muted:false});
    assert.equal(toggleScreenMute({volume:0, muted:false}).volume, 1);
});

test("dismissing a pending window closes its eventual result once", async t => {
    const {pip, requests, options, events} = fixture(t);
    const entry = {participant:{identity:"a"}};
    assert.ok(pip.open(entry, options));
    pip.updateSound("a", 0.41, true);
    assert.ok(pip.isActive(entry));
    assert.ok(pip.open(entry, options));
    assert.equal(pip.isActive(entry), false);
    requests[0].resolve({close: () => events.push("discarded")});
    await setImmediate();
    assert.deepEqual(events, ["closed","discarded"]);
});

test("an old request cannot open native PiP over a newer stream", async t => {
    const {pip, requests, options, events} = fixture(t);
    const first = {participant:{identity:"a"}};
    const second = {participant:{identity:"b"}};
    pip.open(first, options);
    pip.open(second, options);
    pip.close(first);
    requests[0].reject(new Error("stale"));
    await setImmediate();
    assert.ok(pip.isActive(second));
    assert.deepEqual(events, ["closed"]);
    requests[1].reject(new Error("unsupported"));
    await setImmediate();
    assert.deepEqual(events, ["closed","closed","unsupported"]);
    assert.equal(pip.isActive(second), false);
});

test("a missing Document PiP API leaves the native video path available", t => {
    const {pip, options, events} = fixture(t);
    delete window.documentPictureInPicture;
    assert.equal(pip.supported(), false);
    assert.equal(pip.open({participant:{identity:"a"}}, options), false);
    assert.deepEqual(events, []);
});
