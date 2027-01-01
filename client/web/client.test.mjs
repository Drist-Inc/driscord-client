import assert from "node:assert/strict";
import { createHash, webcrypto } from "node:crypto";
import { readFileSync, readdirSync, statSync } from "node:fs";
import { spawnSync } from "node:child_process";
import { resolve } from "node:path";
import { test } from "node:test";
import { loadEsbuild } from "../web-preview/bundle-media.mjs";
import { pathToFileURL } from "node:url";
import { brotliDecompressSync, gunzipSync } from "node:zlib";

// Node 18 on the release runner exposes Web Crypto through node:crypto.
globalThis.crypto ??= webcrypto;

// Drive deadlines and timeout cancellation together, including on the Node 18 runner.
function mockClock(t) {
    let now = Date.UTC(2026, 0, 1);
    let nextId = 0;
    const pending = new Map();
    t.mock.method(Date, "now", () => now);
    t.mock.method(globalThis, "setTimeout", (callback, delay) => {
        pending.set(++nextId, {callback, deadline:now + delay});
        return nextId;
    });
    t.mock.method(globalThis, "clearTimeout", id => pending.delete(id));
    return ms => {
        now += ms;
        for (const [id, timer] of pending) {
            if (timer.deadline > now) continue;
            pending.delete(id);
            timer.callback();
        }
    };
}

const runtime = resolve(process.env.DRISCORD_WEB_RUNTIME ?? ".builds/web/runtime");
const file = name => readFileSync(resolve(runtime, name));

async function importTypeScript(path) {
    const source = readFileSync(new URL(path, import.meta.url), "utf8");
    const { code } = loadEsbuild().transformSync(source, { loader: "ts", format: "esm" });
    return import("data:text/javascript;base64," + Buffer.from(code).toString("base64"));
}

test("Spaces cache rejects corrupt, oversized and mismatched catalog images", async () => {
    const {validSpaceImage} = await importTypeScript("./space/image-cache.ts");
    const bytes = Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=", "base64");
    const digest = () => createHash("sha256").update(bytes).digest("hex");
    const png = () => new Blob([bytes], {type: "image/png"});
    const hash = digest();
    assert.ok(await validSpaceImage(png(), hash, bytes.length));
    assert.equal(await validSpaceImage(png(), hash, bytes.length + 1), false);
    assert.equal(await validSpaceImage(new Blob([bytes]), hash, bytes.length), false);
    bytes[bytes.length - 1] ^= 1;
    assert.equal(await validSpaceImage(png(), hash, bytes.length), false);
    bytes.writeUInt32BE(2049, 16);
    assert.equal(await validSpaceImage(png(), digest(), bytes.length), false);
    bytes.writeUInt32BE(1, 16);
    bytes[0] = 0;
    assert.equal(await validSpaceImage(png(), digest(), bytes.length), false);
});

test("joined voice roster supersedes delayed presence without depending on subscriptions", async () => {
    const {updateJoinedRoom,projectVoiceRooms} = await importTypeScript("./calls/voice-roster.ts");
    const self = {identity:"42",local:true,name:"Self",voice:"active"};
    const other = {identity:"43",local:false,name:"Peer",voice:"muted",screenSharing:false,camera:true};
    const snapshot = {connected:true,room:"beta:104",participants:[self,other],roomStartedAtMs:100};
    const joined = updateJoinedRoom(undefined,snapshot,"104","42",200);
    const stale = {id:"104",elapsed:150,members:[{id:"43",name:"Alex",avatar:"avatar",screen:true}]};
    const elsewhere = {id:"105",members:[{id:"44"}]};
    const project = state => projectVoiceRooms([stale,elsewhere],state,new Map(),250);
    const [active,untouched] = project(joined);
    assert.equal(untouched,elsewhere);
    assert.deepEqual(active.members.map(p=>p.id),["42","43"]);
    assert.equal(active.members[1].avatar,"avatar");
    assert.equal(active.members[1].name,"Alex");
    assert.equal(active.members[1].screen,false);
    assert.equal(active.members[1].camera,true);
    assert.equal(active.members[1].muted,true);
    assert.equal(projectVoiceRooms([],joined,new Map(),250)[0].elapsed,150);
    const change = patch => updateJoinedRoom(joined,{...snapshot,...patch},"104","42",350);
    assert.equal(change({participants:[self,{...other,speaking:true}]}),joined);
    assert.equal(change({participants:[]}),joined);
    assert.equal(change({connected:false,participants:[self]}),joined);
    for (const room of ["105","call:104","space:104:1","beta:call:104"])
        assert.equal(change({room,participants:[self]}),joined);
    assert.equal(change({participants:[{...self,identity:"99"}]}),joined);
    const left = change({room:"104",participants:[self]});
    assert.deepEqual(project(left)[0].members.map(p=>p.id),["42"]);
    assert.equal(project(undefined)[0],stale);
    assert.equal(stale.members[0].screen,true);
    assert.equal(project(updateJoinedRoom(left,snapshot,"104","42",500))[0].members.length,2);
});

test("last navigation is account scoped and restores only a saved text channel", async () => {
    const {
        clearServerPreference, clearTextChannelPreference, readNavigationPreference,
        readTextChannelPreference, saveHomePreference, saveServerPreference,
        saveTextChannelPreference,
    } = await importTypeScript("./chat/navigation-preferences.ts");
    const values = new Map();
    const storage = {
        getItem:key=>values.get(key) ?? null,
        setItem:(key,value)=>value === null ? values.delete(key) : values.set(key,value),
    };
    assert.equal(readNavigationPreference(storage,"7"),undefined);
    saveServerPreference(storage,"7","42");
    saveTextChannelPreference(storage,"7","42","general");
    assert.deepEqual(readNavigationPreference(storage,"7"),{kind:"server",serverId:"42"});
    assert.equal(readTextChannelPreference(storage,"7","42"),"general");
    assert.equal(readNavigationPreference(storage,"8"),undefined);
    assert.equal(readTextChannelPreference(storage,"8","42"),"");
    saveHomePreference(storage,"7");
    assert.deepEqual(readNavigationPreference(storage,"7"),{kind:"home"});
    clearServerPreference(storage,"7");
    clearTextChannelPreference(storage,"7","42");
    assert.equal(readNavigationPreference(storage,"7"),undefined);
    assert.equal(readTextChannelPreference(storage,"7","42"),"");
});

test("Spaces uses the network when persistent storage is blocked", async t => {
    const {cachedSpaceImages} = await importTypeScript("./space/image-cache.ts");
    const original = Object.getOwnPropertyDescriptor(globalThis, "indexedDB");
    Object.defineProperty(globalThis, "indexedDB", {
        configurable: true, get() { throw new DOMException("Blocked", "SecurityError"); },
    });
    t.after(() => {
        if (original) Object.defineProperty(globalThis, "indexedDB", original);
        else delete globalThis.indexedDB;
    });
    assert.deepEqual(await cachedSpaceImages({["a".repeat(64)]: 100}), {});
});

test("call latency matches QML when reports are missing or the graph is empty", async () => {
    const {latencySummary} = await importTypeScript("./calls/latency.ts");
    assert.deepEqual(latencySummary([]), { average: -1, last: -1, maximum: 60, points: "" });
    assert.equal(latencySummary([0]).average, 0);
    const history = latencySummary([41, 46, -1]);
    assert.equal(history.average, 43);
    assert.equal(history.last, -1);
    assert.equal(history.points.split(" ").at(-1), "384,56");
    assert.equal(latencySummary([34, 82]).maximum, 100);
    assert.equal(latencySummary([-1, -1]).average, -1);
});

test("link confirmation only highlights the validated host inside the original authority", async () => {
    const {linkHostAt} = await importTypeScript("./chat/excerpt.ts");
    assert.equal(linkHostAt("https://Example.org:8443/path", "example.org"), 8);
    assert.equal(linkHostAt("https://demo@example.org:8080/a@b", "example.org"), 13);
    for (const url of ["https://example.org@other.org", "https://other.org/example.org",
            "https://other.org?example.org", "https://other.org#example.org"])
        assert.equal(linkHostAt(url, "example.org"), -1);
    assert.equal(linkHostAt("https://пример.рф", "xn--e1afmkfd.xn--p1ai"), -1);
    assert.equal(linkHostAt("https://example.org", ""), -1);
});

test("thread actions use the QML menu and accessibility labels", async () => {
    const {threadLabel} = await importTypeScript("./chat/excerpt.ts");
    assert.equal(threadLabel(1,"ru",true),"Открыть ветку (1 ответ)");
    assert.equal(threadLabel(3,"ru",true),"Открыть ветку (3 ответа)");
    assert.equal(threadLabel(11,"ru",true),"Открыть ветку (11 ответов)");
    assert.equal(threadLabel(21,"ru",false),"Открыть ветку с 21 ответом");
    assert.equal(threadLabel(111,"ru",false),"Открыть ветку с 111 ответами");
    assert.equal(threadLabel(1,"en",true),"Open thread (1 reply)");
    assert.equal(threadLabel(2,"en",false),"Open thread with 2 replies");
});

test("message deletion warns about the replies that will also disappear", async () => {
    const {deletionWarning} = await importTypeScript("./chat/excerpt.ts");
    for (const count of [undefined, -1, 0]) assert.doesNotMatch(deletionWarning(count), /ответ/);
    for (const [count, noun] of [[1,"ответ"], [3,"ответа"], [11,"ответов"], [14,"ответов"], [21,"ответ"]])
        assert.ok(deletionWarning(count).includes(count + " " + noun + " в ветке"));
    assert.match(deletionWarning(1,"en"), /1 thread reply\./);
    assert.match(deletionWarning(21,"en"), /21 thread replies\./);
});

function withTestGlobals(t, environment) {
    for (const [key, value] of Object.entries(environment)) {
        const original = Object.getOwnPropertyDescriptor(globalThis, key);
        Object.defineProperty(globalThis, key, {configurable:true, value});
        t.after(() => {
            if (original) Object.defineProperty(globalThis, key, original);
            else delete globalThis[key];
        });
    }
}

test("outgoing audio follows the original deadline, yields to incoming calls and cancels pending playback", async t => {
    const tick = mockClock(t);
    const events = [];
    class Audio {
        constructor(src) { this.src = src; }
        async play() { events.push(["play", this.src]); }
        pause() { events.push(["pause", this.src]); }
    }
    const environment = {window:{setTimeout, addEventListener() {}}, localStorage:{getItem:()=>null}, Audio};
    withTestGlobals(t, environment);
    const {incomingRinging, outgoingRinging} = await importTypeScript("./sounds.ts");
    const until = new Date(Date.now() + 3000).toISOString();
    const clip = "/call_calling.wav";
    outgoingRinging(until);
    await Promise.resolve();
    tick(1000);
    outgoingRinging(until);
    assert.deepEqual(events, [["play", clip]]);
    incomingRinging("", true);
    assert.deepEqual(events.at(-1), ["pause", clip]);
    tick(1000);
    incomingRinging("");
    await Promise.resolve();
    assert.deepEqual(events.at(-1), ["play", clip]);
    tick(1000);
    assert.deepEqual(events.at(-1), ["pause", clip]);
    outgoingRinging("");
    outgoingRinging(until);
    outgoingRinging(new Date(Date.now() + 1000).toISOString());
    outgoingRinging("");
    await Promise.resolve();
    assert.equal(events.filter(([kind])=>kind==="play").length, 2);
});

test("optional translations never prevent web startup", async () => {
    const html = readFileSync(new URL("./driscord_web.html", import.meta.url), "utf8");
    const [, source] = html.match(/<script type="module">([\s\S]*?)<\/script>/);
    const AsyncFunction = Object.getPrototypeOf(async () => {}).constructor;
    const start = new AsyncFunction("document", "window", "load", "setTimeout", source.replaceAll("import(", "load("));
    for (const mode of ["ru", "en", "failed", "stalled"]) {
        const document = { documentElement: { lang: mode === "ru" ? "ru" : "en" } };
        const loaded = [];
        await start(document, {}, async name => {
            loaded.push(name);
            if (name === "./english.js" && mode === "failed") throw Error("offline");
            if (name === "./english.js" && mode === "stalled") return new Promise(() => {});
        }, reject => { if (mode === "stalled") reject(); });
        assert.deepEqual(loaded, mode === "ru" ? ["./app.js"] : ["./english.js", "./app.js"]);
        assert.equal(document.documentElement.lang, mode === "en" ? "en" : "ru");
    }
});

test("private call banner follows QML ringing priority independently of the outgoing tone", async () => {
    const {voiceBanner} = await importTypeScript("./chat/private-call.ts");
    const call = {id:"9007199254740993", title:"Alice", ringing:true, outgoingUntil:"deadline"};
    const banner = (state, online = true, active = call) => voiceBanner({state,channel:"call:" + call.id},active,online);
    for (const state of ["joining","connected","reconnecting"]) {
        assert.deepEqual(banner(state), {title:"Alice",status:"Вызов…",outgoingUntil:state === "reconnecting" ? "" : "deadline"});
        assert.equal(banner(state,false).outgoingUntil, "");
        assert.equal(banner(state,true,{...call,outgoingUntil:""}).outgoingUntil, "");
    }
    const answered = {...call,ringing:false};
    assert.deepEqual(banner("connected",true,answered),
        {title:"Alice",status:"Голосовое соединение установлено",outgoingUntil:""});
    assert.equal(banner("reconnecting",true,answered).status, "Повторное подключение…");
    assert.equal(banner("joining",true,{...answered,title:""}).title, "Личный звонок");
    assert.deepEqual(banner("off"), {title:undefined,status:"",outgoingUntil:""});
    for (const channel of ["42","call:9007199254740992"]) {
        assert.deepEqual(voiceBanner({channel,state:"joining"},call,true),
            {title:undefined,status:"Подключение…",outgoingUntil:""});
    }
});

test("private call chat follows the active group or peer and rejects stale voice sessions", async () => {
    const {privateCallChats} = await importTypeScript("./chat/private-call.ts");
    const state = {id:"9007199254740993", conversation:"9", peers:["43","44"], pending:false, ringing:false};
    const voice = "call:" + state.id;
    const groups = [{id:"dm:43"},{id:"group:9"}];
    assert.deepEqual(privateCallChats(state,voice,groups), ["group:9"]);
    assert.deepEqual(privateCallChats(state,voice,[{id:"group:10"}]), ["dm:43","dm:44"]);
    assert.deepEqual(privateCallChats({...state, peers:[]},voice,[]), []);
    assert.deepEqual(privateCallChats(state,"call:9007199254740992",groups), []);
    assert.deepEqual(privateCallChats(state,"9",groups), []);
    assert.deepEqual(privateCallChats(undefined,voice,groups), []);
    assert.deepEqual(privateCallChats({pending:true,ringing:false},voice,groups), []);
});

test("screen share presets follow Qt physical display fitting and channel limits", async () => {
    const {shareQualities} = await importTypeScript("./calls/share-options.ts");
    assert.deepEqual(shareQualities({width:1920,height:1080},1,720), [
        {id:"1920x1080",name:"1080p",disabled:true},
        {id:"1280x720",name:"720p",disabled:false},
        {id:"854x480",name:"480p",disabled:false},
        {id:"640x360",name:"360p",disabled:false},
    ]);
    assert.deepEqual(shareQualities({width:1280,height:720},2,0).map(option=>option.id),
        ["2560x1440","1920x1080","1280x720","854x480","640x360"]);
    assert.deepEqual(shareQualities({width:1920,height:1080,isExtended:true},1,0).map(option=>option.id),
        ["3840x2160","2560x1440","1920x1080","1280x720","854x480","640x360"]);
    assert.deepEqual(shareQualities({width:320,height:200},1,0),
        [{id:"640x360",name:"360p",disabled:false}]);
});

test("browser share frame rates cap at 60 FPS and preserve per-quality rates", async () => {
    const {shareFrameRates,shareRate} = await importTypeScript("./calls/share-options.ts");
    assert.deepEqual(shareFrameRates("3840x2160",30), [
        {id:"60",name:"60",disabled:true}, {id:"30",name:"30",disabled:false},
        {id:"15",name:"15",disabled:false},
    ]);
    assert.deepEqual(shareFrameRates("854x480",0).map(option=>option.id), ["60","30","15"]);
    assert.deepEqual(shareFrameRates("640x360",0).map(option=>option.id), ["30","15"]);
    assert.equal(shareRate(shareFrameRates("1920x1080",0),45),"30");
    assert.equal(shareRate(shareFrameRates("1920x1080",15),60),"15");
    assert.equal(shareRate(shareFrameRates("640x360",0),60),"30");
});

test("screen share default keeps permitted saved quality or chooses the highest fitting preset", async () => {
    const {defaultShareQuality,shareQualities} = await importTypeScript("./calls/share-options.ts");
    const screen = {width:1920,height:1080};
    const options = shareQualities(screen,1,1080);
    assert.equal(defaultShareQuality(options,"1280x720"),"1280x720");
    assert.equal(defaultShareQuality(options,"3840x2160"),"1920x1080");
    const unknown = shareQualities({width:0,height:0},1,0);
    assert.equal(defaultShareQuality(unknown,""),"640x360");
    const extended = shareQualities({width:1920,height:1080,isExtended:true},1,1440);
    assert.equal(defaultShareQuality(extended,""),"2560x1440");
});

test("mobile navigation follows MainScreen depth for chats, calls and server content", async () => {
    const {navigationDepth} = await importTypeScript("./chat/mobile-navigation.ts");
    assert.equal(navigationDepth("home", "", false, false), 0);
    assert.equal(navigationDepth("server", "10", false, false), 1);
    assert.equal(navigationDepth("content", "", false, false), 1);
    assert.equal(navigationDepth("content", "10", false, true), 1);
    assert.equal(navigationDepth("content", "10", false, false), 2);
    assert.equal(navigationDepth("content", "10", true, false), 3);
});

test("mobile members drawer respects the scaled edge and settles a swipe in either direction", async () => {
    const {withinMembersEdge, settleMembersDrag} = await importTypeScript("./chat/members-drawer.ts");
    assert.equal(withinMembersEdge(326, 390, 1), true);
    assert.equal(withinMembersEdge(325, 390, 1), false);
    assert.equal(withinMembersEdge(294, 390, 1.5), true);
    assert.equal(withinMembersEdge(119, 180, 1), false);
    assert.equal(withinMembersEdge(120, 180, 1), true);
    assert.equal(settleMembersDrag(0.1, 0, false), false);
    assert.equal(settleMembersDrag(0.9, 0, true), true);
    assert.equal(settleMembersDrag(0.5, 0, false), true);
    assert.equal(settleMembersDrag(0.5, 0, true), false);
    assert.equal(settleMembersDrag(0.15, -0.5, false), true);
    assert.equal(settleMembersDrag(0.85, 0.5, true), false);
});

test("lightbox arrows and swipes only visit pictures and silent animations", async () => {
    const {lightboxPictures} = await importTypeScript("./chat/lightbox.ts");
    const items = [
        {id:"1", kind:"image"}, {id:"2", kind:"video"}, {id:"3", kind:"audio"}, {id:"4", kind:"file"},
        {id:"5", kind:"image", autoPlayLimit:1024}, {id:"6", kind:"video", autoPlayLimit:0},
    ];
    assert.deepEqual(lightboxPictures(items), [items[0], items[4], items[5]]);
    assert.deepEqual(lightboxPictures(items.slice(1,4)), []);
});

test("composer and viewer show the same localized attachment size at each unit boundary", async () => {
    const {formatAttachmentSize} = await importTypeScript("./chat/lightbox.ts");
    assert.equal(formatAttachmentSize(5, "ru"), "5 Б");
    assert.equal(formatAttachmentSize(1023, "en"), "1,023 B");
    assert.equal(formatAttachmentSize(1024, "ru"), "1 КБ");
    assert.equal(formatAttachmentSize(1536, "en"), "2 KB");
    assert.equal(formatAttachmentSize(1048576, "ru"), "1,0 МБ");
    assert.equal(formatAttachmentSize(1572864, "en"), "1.5 MB");
});

test("lightbox and upload names keep the extension and do not split graphemes", async () => {
    const {middleElide} = await importTypeScript("./chat/lightbox.ts");
    const fits = name => [...new Intl.Segmenter(undefined, {granularity:"grapheme"}).segment(name)].length <= 9;
    assert.equal(middleElide("каталог-2026.png", fits), "ката….png");
    assert.equal(middleElide("abc👩‍💻-file-2026.gif", fits), "abc👩‍💻….gif");
    assert.equal(middleElide("малое.png", fits), "малое.png");
    assert.equal(middleElide("photo.png", value => value.length <= 1), "…");
});

test("chat attachments reserve one player, including pending and paused manual selections", async () => {
    const {AttachmentPlayer} = await importTypeScript("./chat/attachment-player.ts");
    const player = new AttachmentPlayer();
    const log = [];
    const video = {ownerDocument:{}, contains:()=>false, querySelector:()=>({pause:()=>log.push("pause")})};
    const track = {};
    assert.equal(player.select(video, false, () => log.push("release preview")),true);
    player.leaveViewport(video);
    assert.deepEqual(log, ["release preview"]);
    assert.equal(player.select(track, true, () => log.push("release song")),true);
    assert.equal(player.select(video, false, () => assert.fail()),false);
    assert.equal(player.select(video, true, () => log.push("release video")),true);
    player.leaveViewport(track);
    player.leaveViewport(video);
    assert.equal(player.select(track, false, () => assert.fail()),false);
    video.contains = () => true;
    player.leaveViewport(video);
    player.close();
    player.close();
    assert.deepEqual(log, ["release preview", "release song", "pause", "release video"]);
    assert.equal(player.busy,false);
});

test("automatic chat videos mute separately and ignore stale volume events after a switch", async () => {
    const {AttachmentPlayer} = await importTypeScript("./chat/attachment-player.ts");
    const player = new AttachmentPlayer();
    const open = manual => {
        const row = {}, output = new EventTarget();
        assert.equal(player.select(row,manual,()=>{}),true);
        player.bind(row,output);
        return {row,output};
    };
    const song = open(true);
    song.output.volume = .35;
    song.output.dispatchEvent(new Event("volumechange"));
    player.close();
    const clip = open(false);
    assert.ok(clip.output.muted && clip.output.loop);
    song.output.volume = .8;
    song.output.dispatchEvent(new Event("volumechange"));
    clip.output.dispatchEvent(new Event("volumechange"));
    assert.equal(player.isManual(clip.row),false);
    player.close();
    const second = open(true);
    assert.equal(second.output.volume,.35);
    assert.equal(second.output.muted,false);
    second.output.muted = true;
    second.output.dispatchEvent(new Event("volumechange"));
    assert.equal(open(true).output.muted,true);
    player.close();
    const preview = open(false);
    preview.output.muted = false;
    preview.output.dispatchEvent(new Event("volumechange"));
    assert.equal(player.isManual(preview.row),true);
    assert.equal(preview.output.loop,false);
    assert.equal(open(true).output.muted,false);
});

test("detached chat restores only the call width after mixed edge and divider drags", async () => {
    const {resizeDetachedChat} = await importTypeScript("./chat/pane.ts");
    let size = {closedWidth:380, chatWidth:360};
    function drag(delta, left) {
        size = resizeDetachedChat(size.closedWidth, size.chatWidth, delta, left);
        return size;
    }
    assert.deepEqual(drag(40, 0), {closedWidth:380, chatWidth:400});
    assert.deepEqual(drag(-60, 1), {closedWidth:380, chatWidth:340});
    assert.deepEqual(drag(30, -29), {closedWidth:410, chatWidth:340});
    size.chatWidth = 315;
    assert.deepEqual(drag(-100, 98), {closedWidth:340, chatWidth:315});
});

test("voice chat keeps the QML stage minimum and fits browser-limited popouts", async () => {
    const {voiceChatWidths} = await importTypeScript("./chat/pane.ts");
    assert.deepEqual(voiceChatWidths(1138, 1450), {minimum:280, maximum:798, defaultWidth:360});
    assert.deepEqual(voiceChatWidths(840), {minimum:280, maximum:500, defaultWidth:360});
    assert.deepEqual(voiceChatWidths(652), {minimum:280, maximum:312, defaultWidth:360});
    for (const width of [620, 480, 390, 320, 281]) {
        const {minimum, maximum} = voiceChatWidths(width);
        assert.ok(minimum > 0 && minimum <= maximum && maximum <= width / 2);
    }
});

test("the call popout follows the active viewer row and returns to the backdrop", async t => {
    const {document} = createTestDom('<body><div id="call-backdrop"><div id="call-stage">' +
        '<figure><div class="media-stream-controls"></div></figure><figure></figure></div></div></body>');
    const window = Object.assign(new EventTarget(), {documentPictureInPicture:{}});
    withTestGlobals(t, {window, document, MutationObserver:class {}});
    const {callPopOut} = await importTypeScript("./calls/popout.ts");
    const stage = document.getElementById("call-stage");
    const popout = callPopOut(stage, () => {}, assert.fail, () => {}, () => {});
    const button = document.getElementById("call-popout");
    const [share, camera] = stage.querySelectorAll("figure");
    const row = share.querySelector(".media-stream-controls");
    popout.placeButton(share);
    assert.equal(button.parentElement, row);
    popout.placeButton();
    assert.equal(button.parentElement, stage.parentElement);
    popout.placeButton(share);
    popout.placeButton(camera);
    assert.equal(button.parentElement, stage.parentElement);
    share.classList.add("ended");
    popout.placeButton(share);
    assert.equal(button.parentElement, row);
    share.classList.remove("ended");
    button.hidden = true;
    popout.placeButton(share);
    assert.equal(button.parentElement, stage.parentElement);
});

test("stream statistics follow the focused share and require its current video track", async () => {
    const {focusedStream} = await importTypeScript("./calls/tile.ts");
    const tracks = [{identity:"a",source:"screen_share",sid:"s1"}, {identity:"a",source:"camera",sid:"c1"},
        {identity:"b",source:"screen_share",sid:"s2"}];
    const tile = ({identity,source,sid}) => ({dataset:{identity,source},querySelector:() => sid ? {dataset:{trackSid:sid}} : null});
    assert.equal(focusedStream(undefined, tracks), undefined);
    assert.equal(focusedStream(tile(tracks[0]), tracks), "a");
    assert.equal(focusedStream(tile(tracks[1]), tracks), undefined);
    assert.equal(focusedStream(tile(tracks[2]), tracks), "b");
    assert.equal(focusedStream(tile({...tracks[0],sid:undefined}), tracks), undefined);
    assert.equal(focusedStream(tile({...tracks[0],sid:"s2"}), tracks), undefined);
    assert.equal(focusedStream(tile(tracks[0]), tracks.slice(1)), undefined);
});

test("clipboard prefers image bytes over text and keeps local files intact", async () => {
    const {clipboardAttachment} = await importTypeScript("./chat/clipboard.ts");
    const png = {name:"image.png",type:"image/png"};
    const photo = {name:"picture.jpg",type:"image/jpeg"};
    const data = (files, ...types) => ({files,types,items:[]});
    assert.equal(clipboardAttachment(data([], "text/plain")), undefined);
    assert.equal(clipboardAttachment(data([], "text/plain","text/html")), undefined);
    assert.equal(clipboardAttachment(data([], "text/uri-list")), undefined);
    assert.deepEqual(clipboardAttachment(data([png],"Files","text/plain")), {kind:"image",image:png});
    assert.deepEqual(clipboardAttachment(data([png],"Files","text/html","text/plain")), {kind:"image",image:png});
    assert.deepEqual(clipboardAttachment(data([png],"Files")), {kind:"image",image:png});
    assert.deepEqual(clipboardAttachment(data([photo],"Files")), {kind:"files",files:[photo]});
    assert.deepEqual(clipboardAttachment(data([png],"Files","text/uri-list","text/plain")), {kind:"files",files:[png]});
    assert.deepEqual(clipboardAttachment(data([png,photo],"Files")), {kind:"files",files:[png,photo]});
    const text = {kind:"string",type:"text/html"};
    const missing = {kind:"file",type:"image/png",getAsFile:()=>null};
    const image = {kind:"file",type:"image/jpeg",getAsFile:()=>photo};
    const mixed = {files:[],types:["Files","text/html","text/plain"]};
    assert.equal(clipboardAttachment({...mixed,items:[text,missing]}), undefined);
    assert.deepEqual(clipboardAttachment({...mixed,items:[text,missing,image]}), {kind:"image",image:photo});
    assert.deepEqual(clipboardAttachment({...mixed,files:[png],items:[image]}), {kind:"image",image:png});
});

test("Web Locks reserve a message for one renderer even without shared storage", async t => {
    const {messageNotificationsForTabs} = await importTypeScript("./chat/notification-tabs.ts");
    const nav = Object.getOwnPropertyDescriptor(globalThis, "navigator");
    const locks = new Set();
    Object.defineProperty(globalThis, "navigator", {configurable:true, value:{locks:{
        async request(name, options, callback) {
            if (locks.has(name)) return callback(null);
            locks.add(name);
            try { await callback({name}); }
            finally { locks.delete(name); }
        }
    }}});
    t.after(() => {
        if (nav) Object.defineProperty(globalThis, "navigator", nav);
        else delete globalThis.navigator;
    });
    const first = messageNotificationsForTabs(), second = messageNotificationsForTabs();
    const timers = [];
    t.mock.method(globalThis, "setTimeout", cb => timers.push(cb));
    assert.deepEqual(await Promise.all([first("42","1",true),second("42","1",true)]),[true,false]);
    assert.equal(await second("43","1",true),true);
    assert.equal(locks.size,2);
    for (const release of timers) release();
    await Promise.resolve();
    assert.equal(locks.size,0);
});

test("only one tab notifies, with priority for the focused chat and separate accounts", async t => {
    const nav = Object.getOwnPropertyDescriptor(globalThis, "navigator");
    Object.defineProperty(globalThis, "navigator", {configurable:true, value:{}});
    t.after(() => {
        if (nav) Object.defineProperty(globalThis, "navigator", nav);
        else delete globalThis.navigator;
    });
    const {messageNotificationsForTabs} = await importTypeScript("./chat/notification-tabs.ts");
    const storage = Object.getOwnPropertyDescriptor(globalThis, "localStorage");
    let records = null;
    Object.defineProperty(globalThis, "localStorage", {configurable:true, value:{
        getItem:() => records, setItem:(_, value) => { records = value; },
    }});
    t.after(() => {
        if (storage) Object.defineProperty(globalThis, "localStorage", storage);
        else delete globalThis.localStorage;
    });
    const first = messageNotificationsForTabs();
    const second = messageNotificationsForTabs();
    const id = "9007199254740993";
    assert.deepEqual(await Promise.all([first("42",id,false), second("42",id,true)]), [false,true]);
    assert.equal(await first("43",id,true), true);
    const claims = await Promise.all([first("42","2",false), second("42","2",false)]);
    assert.equal(claims.filter(Boolean).length, 1);
    records = "invalid";
    assert.equal(await first("42","3",true), true);
    for (let n = 4; n < 110; n++) await first("42",String(n),true);
    assert.ok(JSON.parse(records).length <= 96);
    Object.defineProperty(globalThis, "localStorage", {configurable:true, get(){ throw Error("blocked"); }});
    assert.equal(await second("42","9",true), true);
    assert.equal(await second("42","9",true), false);
});

test("desktop message notifications use the target title, plain excerpt and a direct-only avatar", async () => {
    const {notificationCopy} = await importTypeScript("./chat/excerpt.ts");
    const direct = {notificationType:"direct", author:"Ira", avatar:"/users/1/avatar", notificationText:"  hi\n  there  "};
    assert.deepEqual(notificationCopy(direct), {title:"Ira", body:"hi there", photo:direct.avatar});
    const group = {...direct, notificationType:"group", notificationTitle:"Friends", notificationPreview:"gif"};
    assert.deepEqual(notificationCopy(group), {title:"Friends", body:"Ira: Отправил GIF", photo:undefined});
    const channel = {...direct, notificationType:"channel", notificationTitle:"Lab - #general", notificationText:" "};
    assert.deepEqual(notificationCopy(channel), {title:"Lab - #general", body:"Ira: Отправил вложение", photo:undefined});
    assert.equal(notificationCopy({...direct, author:""}).title,"Новое сообщение");
    for (const n of [199,200,201]) {
        const notificationText = "x".repeat(n);
        assert.equal(notificationCopy({...channel, notificationText}).body,
            "Ira: " + (n > 200 ? "x".repeat(199) + "…" : notificationText));
    }
    assert.equal(notificationCopy({...direct,notificationText:"x".repeat(198)+"😀 y"}).body, "x".repeat(198)+"…");
});

test("QML emoji picker keeps the anchor and reserves the scrollbar only for overflowing results", async () => {
    const {pickerGeometry} = await importTypeScript("./chat/emoji-grid.ts");
    const anchor = {x:1190, y:840};
    assert.deepEqual(pickerGeometry(1450,900,1914,true,anchor,true),
        {width:398, height:424, x:792, y:416, columns:9, rows:213});
    assert.deepEqual(pickerGeometry(1450,900,2,true,anchor,true),
        {width:376, height:424, x:814, y:416, columns:9, rows:1});
    assert.deepEqual(pickerGeometry(1450,900,1914,false,{x:480,y:240},false),
        {width:398, height:384, x:480, y:240, columns:9, rows:213});
    assert.deepEqual(pickerGeometry(390,360,1914,true,{x:390,y:360},true),
        {width:358, height:344, x:24, y:8, columns:8, rows:240});
    assert.equal(pickerGeometry(1450,900,63,true,anchor,true).width,376);
    assert.equal(pickerGeometry(1450,900,64,true,anchor,true).width,398);
});

test("mobile emoji cells fit between safe insets and stay aligned after scrolling", async () => {
    const {pickerGeometry, visibleCells, mobileCell} = await importTypeScript("./chat/emoji-grid.ts");
    const safe = {left:0,top:24,right:0,bottom:16};
    const anchor = {x:298,y:620};
    const picker = pickerGeometry(320,640,1914,true,anchor,true,true,safe);
    assert.deepEqual(picker,{width:278,height:520,x:21,y:96,columns:5,rows:383});
    assert.equal(mobileCell,48);
    assert.deepEqual(visibleCells(96,336,picker.columns,1914,mobileCell),{first:5,end:50});
    const rotated = pickerGeometry(640,320,1914,true,anchor,true,true,safe);
    assert.equal(rotated.y,32);
    assert.equal(rotated.y+rotated.height,296);
});

test("GIF rows preserve aspect ratios, fill complete rows and cap the last row like GifPicker.qml", async () => {
    const {fitGifs} = await importTypeScript("./chat/gif-panel.ts");
    const square = {width:64,height:64};
    const wide = {width:128,height:64};
    assert.deepEqual(fitGifs([],382),{height:0,widths:[]});
    assert.deepEqual(fitGifs([square],0),{height:0,widths:[]});
    assert.deepEqual(fitGifs([square,square,square],382),{height:125,widths:[124,124,126]});
    assert.deepEqual(fitGifs([wide,square,{}],382),{height:94,widths:[187,93,94]});
    assert.deepEqual(fitGifs([square,{width:0,height:28}],382),{height:125,widths:[124,124]});
    assert.deepEqual(fitGifs([wide,wide],382),{height:95,widths:[189,189]});
});

test("emoji viewport retains a row on either side and stops at the last matching cell", async () => {
    const {visibleCells} = await importTypeScript("./chat/emoji-grid.ts");
    assert.deepEqual(visibleCells(0,280,9,1914),{first:0,end:72});
    assert.deepEqual(visibleCells(85,280,9,1914),{first:9,end:99});
    assert.deepEqual(visibleCells(8240,280,9,1914),{first:1845,end:1914});
    assert.deepEqual(visibleCells(0,280,9,2),{first:0,end:2});
    assert.deepEqual(visibleCells(0,280,9,0),{first:0,end:0});
});

test("GIF upload distinguishes transfer, server processing and validation errors", async () => {
    const {uploadStatus} = await importTypeScript("./chat/gif-panel.ts");
    const status = (state,progress=0) => uploadStatus({state,progress,maxMiB:50});
    assert.equal(status("uploading"),"Загрузка…");
    assert.equal(status("uploading",0.421),"Загрузка… 42%");
    assert.equal(status("uploading",1),"Обработка анимации…");
    assert.equal(status("tooLarge"),"Размер файлов не должен превышать 50 МБ");
    assert.equal(status("unsupported"),"Выберите файл GIF или MP4");
    assert.notEqual(status("quota"),status("full"));
    assert.equal(status("idle"),uploadStatus());
});

test("member list hoists present users by role and preserves separate unknown and offline sections", async () => {
    const {memberSections} = await importTypeScript("./chat/member-sections.ts");
    const role = {sectionRole:"17", roleLabel:"Editors", sectionPosition:4};
    const sections = memberSections([
        {id:"2", name:"Beta", status:"dnd", ...role},
        {id:"3", name:"dev", status:"offline", ...role},
        {id:"4", name:"test", status:"online", sectionRole:"18", roleLabel:"Admins", sectionPosition:6},
        {id:"5", name:"peer", online:true},
        {id:"6", name:"pending", status:"unknown", ...role},
        {id:"7", name:"alpha", status:"online", ...role},
        {id:"8", name:"away", status:"invisible"}
    ]);
    assert.deepEqual(sections.map(s => [s.name, s.members.map(m => m.id)]), [
        ["Admins", ["4"]], ["Editors", ["7","2"]], ["В сети", ["5"]],
        ["Участники", ["6"]], ["Не в сети", ["8","3"]]
    ]);
});

test("avatar reel metadata validates the packed atlas descriptor", async () => {
    const {parseAvatarReel}=await importTypeScript("./ui/avatar-reel.ts");
    const digest="a".repeat(64);
    const poster="https://web.example.org/users/7/avatar?v=3";
    assert.deepEqual(parseAvatarReel(poster+"#reel=24,12,/users/7/avatar-animation/"+digest),{
        posterUrl:poster,url:"/users/7/avatar-animation/"+digest,frames:24,fps:12,
    });
    assert.equal(parseAvatarReel(poster),undefined);
    assert.equal(parseAvatarReel(poster+"#reel=65,12,/users/7/avatar-animation/"+digest),undefined);
    assert.equal(parseAvatarReel(poster+"#reel=24,12,https://other.example/reel"),undefined);
});

test("media worker reads only requested bytes from the owning tab and leaves other requests alone", async t => {
    const origin = "https://web.example.org", key = "12345678-9abc-4def-8123-456789abcdef";
    const path = origin + "/_driscord-media/" + key;
    const handlers = {}, blocks = [], size = 800000;
    const tab = {
        postMessage(message, [port]) {
            assert.deepEqual(message, {type:"driscord-media", key});
            port.onmessage = ({ data }) => {
                if (data === null) return port.close();
                const {start, end} = data;
                blocks.push([start, end]);
                port.postMessage(Uint8Array.from({ length:end - start + 1 }, (_, index) => (start + index) % 251));
            };
            port.postMessage({ size, mime:"video/webm" });
        },
    };
    const previous = globalThis.self;
    globalThis.self = {
        location:new URL(origin),
        clients:{get:async id => id === "playing" ? tab : undefined},
        addEventListener:(type, handler) => { handlers[type] = handler; },
    };
    t.after(() => {
        if (previous === undefined) delete globalThis.self;
        else globalThis.self = previous;
    });
    await importTypeScript("./media-worker.ts");
    function request(range, url = path, clientId = "playing", destination = "video") {
        let reply;
        const request = new Request(url, {headers:range ? {Range:range} : {}});
        Object.defineProperty(request, "destination", { value:destination });
        handlers.fetch({request, clientId, respondWith:result => { reply = result; }});
        return reply;
    }
    assert.equal(request(null, origin + "/users/me"), undefined);
    assert.equal(request(null, "https://other.example.org/_driscord-media/" + key), undefined);
    assert.equal((await request(null, path, "another")).status, 404);
    assert.equal((await request(null, path, "playing", "document")).status, 404);
    for (const range of ["bytes=800000-", "bytes=-0", "bytes=6-5", "bytes=1-2,3-4"]) {
        const response = await request(range);
        assert.equal(response.status, 416);
        assert.equal(response.headers.get("Content-Range"), "bytes */800000");
    }
    assert.deepEqual(blocks, []);
    const response = await request("bytes=320000-620001");
    assert.equal(response.status, 206);
    assert.equal(response.headers.get("Content-Range"), "bytes 320000-620001/800000");
    assert.equal(response.headers.get("Content-Type"), "video/webm");
    assert.equal(response.headers.get("Cache-Control"), "no-store");
    const bytes = new Uint8Array(await response.arrayBuffer());
    assert.equal(bytes.length, 300002);
    assert.equal(bytes.at(0), 320000 % 251);
    assert.equal(bytes.at(-1), 620001 % 251);
    assert.deepEqual(blocks, [[320000,582143], [582144,620001]]);
    const tail = await request("bytes=-32");
    assert.equal(tail.headers.get("Content-Length"), "32");
    await tail.arrayBuffer();
    assert.deepEqual(blocks.at(-1), [799968,799999]);
    const full = await request(null);
    assert.equal(full.status, 200);
    const reader = full.body.getReader();
    await reader.read();
    await reader.cancel();
    assert.equal(blocks.length, 4);
    assert.deepEqual(blocks.at(-1), [0,262143]);
});

test("Space monitor surfaces preserve the QML plane and letterbox each video once", async () => {
    const {screenMatrix,screenFit} = await importTypeScript("./space/monitor-surface.ts");
    assert.deepEqual(screenFit(1920,1080),[0,0,640,360]);
    assert.deepEqual(screenFit(800,600),[80,0,480,360]);
    assert.deepEqual(screenFit(1280,360),[0,90,640,180]);
    const quad = [{x:0,y:0},{x:1,y:.25},{x:1,y:1},{x:0,y:.75}];
    assert.deepEqual(screenMatrix(quad,320,240),[.5,.09375,0,.5,0,0]);
    const reflected = [quad[1],quad[0],quad[3],quad[2]];
    assert.deepEqual(screenMatrix(reflected,320,240),[-.5,-.09375,0,.5,320,60]);
});

test("Space monitor caps the video raster while preserving its aspect ratio", async () => {
    const {screenRaster} = await importTypeScript("./space/monitor-surface.ts");
    assert.deepEqual(screenRaster(700,440,1), {width:700,height:440});
    // A 700 x 440 sprite is limited by the 720 pixel video buffer height.
    const {width,height} = screenRaster(700,440,2);
    assert.deepEqual([width,height], [1146,720]);
});

test("Space monitors hand off a moving preview only to their own first live frame", async t => {
    const {monitorVideos} = await importTypeScript("./space/monitor-surface.ts");
    const previous = globalThis.document;
    const elements = [];
    globalThis.document = {createElement(tag) {
        assert.equal(tag, "video");
        const video = Object.assign(new EventTarget(), {
            readyState:0, videoWidth:0, paused:true,
            async play() { this.paused = false; },
            pause() { this.paused = true; },
            frame() {
                this.readyState = 2;
                this.videoWidth = 640;
                this.dispatchEvent(new Event("loadeddata"));
            },
        });
        elements.push(video);
        return video;
    }};
    t.after(() => { if (previous === undefined) delete globalThis.document; else globalThis.document = previous; });

    let updates = 0;
    const videos = monitorVideos(() => ++updates);
    const preview = {}, stream = {};
    const first = videos.select(1, null, () => preview);
    videos.finish();
    assert.equal(videos.select(1, stream, () => preview), first);
    const live = elements.at(-1);
    const other = videos.select(2, stream, () => preview);
    const pending = elements.find(video => video !== live && video.srcObject === stream);
    videos.finish();
    assert.notEqual(other, first);
    assert.equal(other.srcObject, preview);
    assert.equal(first.paused, false);
    assert.equal(live.paused, false);
    assert.equal(live.muted, true);
    live.frame();
    assert.equal(updates, 1);
    assert.equal(videos.select(1, stream, () => assert.fail("live frame already available")), live);
    assert.equal(videos.select(2, stream, () => preview), other);
    videos.finish();
    assert.equal(first.srcObject, null);
    assert.equal(other.srcObject, preview);

    const replacement = {}, second = {};
    const next = videos.select(1, replacement, () => second);
    videos.finish();
    assert.equal(live.srcObject, null);
    assert.equal(next.srcObject, second);
    assert.equal(other.srcObject, null);
    pending.frame();
    assert.equal(updates, 1, "late frame from a hidden monitor was dropped");
    videos.finish();
    assert.ok(elements.every(video => video.paused && video.srcObject === null));
});

test("Space monitor fallback follows playback and releases the pending frame", async t => {
    const {observeMonitorVideo} = await importTypeScript("./space/monitor-surface.ts");
    const pending = new Map();
    let next = 0, draws = 0;
    for (const [name, callback] of Object.entries({
        requestAnimationFrame(fn) { pending.set(++next, fn); return next; },
        cancelAnimationFrame(id) { pending.delete(id); },
    })) {
        const original = Object.getOwnPropertyDescriptor(globalThis, name);
        t.after(() => original ? Object.defineProperty(globalThis, name, original) : delete globalThis[name]);
        globalThis[name] = callback;
    }
    const media = Object.assign(new EventTarget(), { paused: true, ended: false });
    const dispose = observeMonitorVideo(media, {isConnected:true}, () => ++draws);
    const emit = name => media.dispatchEvent(new Event(name));
    emit("loadeddata");
    assert.equal(draws, 2);
    media.paused = false;
    emit("play");
    emit("playing");
    assert.equal(pending.size, 1);
    const [id, frame] = pending.entries().next().value;
    pending.delete(id);
    frame();
    assert.equal(draws, 3);
    assert.equal(pending.size, 1);
    media.paused = true;
    emit("pause");
    assert.equal(pending.size, 0);
    media.paused = false;
    emit("play");
    assert.equal(pending.size, 1);
    dispose();
    const previous = draws;
    emit("seeked");
    emit("playing");
    assert.equal(pending.size, 0);
    assert.equal(draws, previous);
});

test("member role chips fit two rows with the QML gap, overflow chip and add button", async () => {
    const {visibleRoleCount} = await importTypeScript("./chat/member-role-layout.ts");
    assert.equal(visibleRoleCount(100, [48, 48, 48, 48], () => 24, false), 4);
    assert.equal(visibleRoleCount(100, [48, 48, 48, 48], () => 24, true), 2);
    assert.equal(visibleRoleCount(100, [100, 100, 100], () => 24, false), 1);
    assert.equal(visibleRoleCount(100, [40, 40, 40, 40], hidden => hidden === 1 ? 32 : 40, true), 2);
    let overflowCalls = 0;
    assert.equal(visibleRoleCount(100, [20], () => { ++overflowCalls; return 24; }, true), 1);
    assert.equal(overflowCalls, 0);
    assert.equal(visibleRoleCount(20, [], () => 24, true), 0);
});

test("Space picking removes map centering, floor displacement and zoom", async () => {
    const {scenePoint} = await importTypeScript("./space/picking.ts");
    const layer = {getBoundingClientRect:()=>({left:120,top:200})};
    const origin = {x:-64,y:32};
    assert.deepEqual(scenePoint({clientX:96,clientY:218},layer,origin,1.5),{x:48,y:-20});
});

test("Space monitor target respects the shared per-pixel mask", async t => {
    const {monitorTargets} = await importTypeScript("./space/monitor-surface.ts");
    let target, clicks=0;
    const previous=globalThis.document;
    globalThis.document={createElement:()=>({style:{},remove(){target=undefined;}})};
    t.after(()=>{globalThis.document=previous;});
    const mark={style:{zIndex:"140"},parentElement:{append(node){target=node;}},
        getBoundingClientRect:()=>({left:10,top:15,width:200,height:100})};
    const remove=monitorTargets(mark,[[{x:0,y:0},{x:1,y:0},{x:1,y:1},{x:0,y:1}]],
        ()=>++clicks,[{contains:(x,y)=>x>.5 && y<.5}]);
    assert.equal(target.style.zIndex,"141");
    for(const clientX of [30,180]) target.onclick({clientX,clientY:20,stopPropagation(){}});
    assert.equal(clicks,1);
    remove();
    assert.equal(target,undefined);
});

test("Space walls snap diagonals to QPainter pixels and shade from the original texture", async t => {
    const {wallPainter} = await importTypeScript("./space/wall-painter.ts");
    const previous = {document:globalThis.document, Image:globalThis.Image};
    t.after(() => {
        for (const [key, value] of Object.entries(previous)) {
            if (value === undefined) delete globalThis[key];
            else globalThis[key] = value;
        }
    });
    let paths = [], samples = [];
    const ctx = {
        scale() {}, clearRect() {}, beginPath() {}, createPattern:() => null,
        drawImage(image, ...args) { if (args.length === 8) samples.push(args); },
        getImageData:() => ({data:[160,191,42,255]}),
        rect(...args) { paths.push(args.map(x => x * 2)); },
        fill() { fills.push([this.fillStyle, paths]); paths = []; },
    };
    const fills = [];
    const canvas = () => ({isConnected:true, getContext:() => ctx});
    globalThis.document = {createElement:canvas};
    globalThis.Image = class {
        naturalWidth = 64;
        naturalHeight = 32;
        async decode() {}
    };
    const shape = {width:6, height:4, transform:[1,0,0,1,0,0], face:[0,0,2,2],
        end:[[2,0,4,0,4,2,2,2]], top:[[2,2,4,1,6,2,4,3]], edges:[]};
    wallPainter()(canvas(), shape, "blob:wall", "");
    assert.equal(fills[1][0], "rgba(172,169,162,1)");
    assert.deepEqual(fills[2], ["rgba(236,232,222,1)", [[7,2,2,1],[5,3,6,1],[5,4,6,1],[7,5,2,1]]]);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(samples, [[32,16,1,1,0,0,1,1]]);
    assert.equal(fills[4][0], "rgba(128,153,34,1)");
    assert.equal(fills[5][0], "rgba(176,210,46,1)");
});

test("Space picking reads only the translucent pixels requested by the shared renderer", async () => {
    const {occluded} = await importTypeScript("./space/picking.ts");
    const reads = [];
    const sample = async (...args) => { reads.push(args); return args[1] === 7; };
    let fallbacks = 0;
    const fallback = async () => { ++fallbacks; return true; };
    const hit = {blocked:false, pixels:[["a",2,3]], checkSprites:false};
    assert.equal(await occluded({...hit,blocked:true},sample,fallback),true);
    assert.equal(await occluded(undefined,sample,fallback),true);
    assert.deepEqual(reads,[]);
    assert.equal(await occluded(hit,sample,fallback),false);
    assert.deepEqual(reads,[["a",2,3]]);
    assert.equal(await occluded({...hit,pixels:[["b",7,1]]},sample,fallback),true);
    assert.equal(fallbacks,0);
    assert.equal(await occluded({...hit,checkSprites:true},sample,fallback),true);
    assert.equal(fallbacks,1);
});

test("Space markers use room presence, live overrides and floor-scoped speaking", async () => {
    const {spaceRoster} = await importTypeScript("./space/voice-rooms.ts");
    const state = {server:"1",channel:"2",selfRoom:4,floor:1,
        rooms:[{id:4,voiceChannel:"a"},{id:5,voiceChannel:"b"},{id:6,voiceChannel:"all",global:true}],
        occupants:[{id:"me",room:4,floor:1},{id:"peer",room:4,floor:1,voice:"muted"},
            {id:"far",room:5,floor:1},{id:"up",room:4,floor:2}]};
    const remote = {server:"1",channel:"2",members:[
        {id:"me",room:4,screen:true},{id:"peer",room:4,screen:true,camera:true},
        {id:"far",room:5,screen:true},{id:"up",room:6,screen:true}]};
    const live = new Map(state.occupants.map(({id}) => [id, {speaking:true,screenSharing:false,camera:false}]));
    const roster = (channel, presence=remote) => spaceRoster(state,channel,presence,live,"me").people;
    assert.deepEqual(roster("").map(p=>p.screen), [false,true,true,true]);
    assert.deepEqual(roster("a").map(p=>[p.screen,p.audible,p.camera]),
        [[false,true,false],[false,false,false],[true,false,false],[true,false,false]]);
    assert.deepEqual(roster("all").map(p=>p.voiceRoom), [6,6,6,6]);
    assert.deepEqual(roster("all").map(p=>p.audible), [true,false,true,true]);
    live.get("me").voice = "deafened";
    assert.equal(roster("a")[0].audible, false);
    for (const other of [{server:"7"},{channel:"9"}])
        assert.equal(roster("",{...remote,...other}).some(p=>p.screen), false);
    state.occupants[2].room = 4;
    assert.equal(roster("")[2].screen, false);
});

test("Space keeps tools and history available during a full save and blocks duplicate saves", async () => {
    const {editorControls} = await importTypeScript("./space/editor-controls.ts");
    const editor = {enabled: true, canEdit: true, dirty: true};
    const ready = {phase: "ready", editor};
    const controls = editorControls(ready);
    assert.equal(controls.history, true);
    assert.equal(controls.save, true);
    assert.equal(editorControls({...ready, editor: {...editor, dirty: false}}).save, false);
    assert.equal(controls.section, true);
    const saving = editorControls({phase:"saving", editor:{...editor, editingDuringSave:true}});
    assert.equal(saving.history && saving.section, true);
    assert.equal(saving.save, false);
    for (const state of [{phase:"entering", editor}, {phase:"saving", editor},
        {phase:"ready", editor:{...editor, resourcesBusy:true}}, {phase:"ready"}]) {
        const locked = editorControls(state);
        assert.equal(locked.history || locked.save || locked.section, false);
    }
});

test("Space room exit detects local edits even before the service has a dirty document", async () => {
    const {roomFieldsChanged} = await importTypeScript("./space/editor-controls.ts");
    const room = {name:"Studio", voice:true, color:0, fillOpacity:0};
    const changed = (...values) => roomFieldsChanged(room, ...values);
    assert.equal(changed("Studio", true, 0, 0), false);
    assert.equal(changed("Studio 2", true, 0, 0), true);
    assert.equal(changed("Studio", false, 0, 0), true);
    assert.equal(changed("Studio", true, 0xffffff, 0), true);
    assert.equal(changed("Studio", true, 0, 20), true);
    assert.equal(roomFieldsChanged({name:"Studio"}, "Studio", false, 0x5865f2, 20), false);
});

test("Space room status follows draft changes without announcing selection or presence", async () => {
    const {roomEditStatus} = await importTypeScript("./space/editor-controls.ts");
    const room = {id: 1, name: "Studio"};
    const state = {channel: "12", rooms: [room], editor: {enabled:true, selectedRoom:1, pendingRoomDeletions:0, connections:[]}};
    assert.equal(roomEditStatus(state, {...state, occupants:[{id:"82"}]}), undefined);
    const removed = {...state, rooms:[], editor:{...state.editor, selectedRoom:0, pendingRoomDeletions:1}};
    assert.match(roomEditStatus(state, removed), /удалена/);
    assert.match(roomEditStatus(removed, {...state, editor:{...state.editor, canRedo:true}}), /отменено/);
    assert.match(roomEditStatus(state, {...state, rooms:[{...room, voice:true}]}), /Правила/);
    const withMonitor = id => ({...state, editor:{...state.editor, connections:[{monitors:[id]}]}});
    assert.match(roomEditStatus(withMonitor(7), withMonitor(9)), /монитора/);
    assert.equal(roomEditStatus(withMonitor(7), withMonitor(7)), undefined);
});

test("Space popups follow depth and broadcast changes, replace by kind and expire independently", async t => {
    const {avatarPopups} = await importTypeScript("./space/avatars.ts");
    const advance = mockClock(t);
    const original = globalThis.window;
    globalThis.window = globalThis;
    t.after(() => { globalThis.window = original; });
    const children = [];
    const layer = avatarPopups({children, insertBefore(node, next) {
        children.splice(next ? children.indexOf(next) : children.length, 0, node);
    }});
    const badge = () => ({dataset:{}, style:{}, classList:{add(){}},
        remove() { children.splice(children.indexOf(this), 1); }});
    const self = badge(), note = badge(), other = badge();
    layer.show("42", "soundboard", self, 100);
    layer.show("7", "soundboard", badge(), 50);
    layer.show("7", "dice", other, 100);
    layer.show("7", "soundboard", note, 200);
    advance(50);
    assert.deepEqual(children, [other, note, self]);
    layer.position("7", 30, 40, 4, 1);
    layer.position("42", 30, 40, 4, 1);
    layer.streaming("7", true);
    assert.equal(note.style.marginTop, "-27px");
    layer.streaming("7", false);
    layer.position("7", 15, 22, 8, .5);
    assert.deepEqual(note.style, {left:"15px",top:"22px",zIndex:"8",opacity:"0.5",marginTop:""});
    assert.equal(self.style.zIndex, "4");
    layer.position("7", 0, 0, 0, 0);
    layer.retain(new Map([["7", {}]]));
    assert.deepEqual(children, [other, note]);
    advance(50);
    layer.position("7", 90, 90, 10, 1);
    assert.deepEqual(children, [note]);
    assert.equal(note.style.opacity, "1");
    advance(100);
    assert.deepEqual(children, []);
});

test("Space avatars track jumps across hidden floors and drop stale motion on departure", async () => {
    const {AvatarPositions, avatarFrame} = await importTypeScript("./space/avatars.ts");
    const state = new AvatarPositions();
    const maps = [0,2].map(floor => ({floor, width:1, height:1, originX:2, originY:-1, tiles:[{elevation:floor}]}));
    const person = floor => ({id:"user", x:2, y:-1, floor});
    const jump = {sample:(_m,_from,_to,t)=>({floor:2-2*t}), id:"user", kind:"jump", fromFloor:2, toFloor:0, fromX:2, fromY:-1, toX:2, toY:-1, duration:400};
    state.update([person(2)], maps, null, 0);
    state.update([person(0)], maps, jump, 50);
    state.update([person(0)], maps, jump, 90);
    state.update([person(0)], maps, null, 100);
    const track = state.motions.get("user");
    assert.equal(track.start, 50);
    assert.equal(track.from, 2);
    assert.equal(avatarFrame(track, 250, 30, 40).floor, 1);
    state.update([person(2)], maps, {...jump, fromFloor:0, toFloor:2, kind:"teleport"}, 300);
    assert.equal(state.motions.size, 0);
    state.update([person(0)], maps, jump, 500);
    state.update([], maps, null, 520);
    assert.equal(state.motions.size, 0);
    assert.equal(state.cells.size, 0);
});

test("SpaceView eases the camera and self independently without restarting on presence updates", async () => {
    const {FloorPosition} = await importTypeScript("./space/avatars.ts");
    const camera = new FloorPosition(), self = new FloorPosition();
    for (const track of [camera, self]) {
        track.move(2, 100, 450);
        for (const [elapsed, value] of [[0,0], [112.5,.125], [225,1], [337.5,1.875], [450,2]]) {
            track.move(2, 100 + elapsed, 450);
            track.advance(100 + elapsed);
            assert.equal(track.value, value);
            assert.equal(track.blocksInput, elapsed < 450);
        }
        assert.equal(track.running, false);
    }
    self.move(-1, 600, 450);
    self.advance(825);
    assert.equal(self.value, .5);
    assert.equal(camera.value, 2);
    self.move(1, 825, 450);
    self.advance(825);
    assert.equal(self.value, .5);
    self.advance(1050);
    assert.equal(self.value, .75);
    // A native walk or jump supplies its own visual floor and takes over immediately.
    self.move(1, 1050, 0);
    assert.equal(self.value, 1);
    assert.equal(self.running || self.blocksInput, false);
});

test("Space passes elapsed time and both elevations to the WASM motion sampler", async () => {
    const {avatarFrame} = await importTypeScript("./space/avatars.ts");
    const movement = {duration:400, sample:(motion,...args)=>[motion===movement,...args]};
    const track = {movement,start:100,from:1,to:2};
    assert.deepEqual(avatarFrame(track,200,30,40),[true,1,2,.25,30,40]);
    movement.duration=0;
    assert.deepEqual(avatarFrame(track,100,30,40),[true,1,2,1,30,40]);
});

test("Space captures each drag once across cell replacements, cancellations and focus changes", async t => {
    const {trackStroke} = await importTypeScript("./space/strokes.ts");
    const viewport = new EventTarget(), view = new EventTarget();
    const actions = [];
    let captured, tool = "raise";
    const original = { window:globalThis.window, document:globalThis.document };
    t.after(() => {
        for (const [name, value] of Object.entries(original)) {
            if (value === undefined) delete globalThis[name];
            else globalThis[name] = value;
        }
    });
    globalThis.window = new EventTarget();
    globalThis.document = {elementFromPoint:x => x < 0 ? null : {closest:() => ({x})}};
    Object.assign(view, {
        focus() {},
        setPointerCapture:id => { captured = id; },
        hasPointerCapture:id => id === captured,
        releasePointerCapture:() => { captured = undefined; },
    });
    viewport.contains = cell => cell.x < 10;
    trackStroke(view, viewport, (...args) => actions.push(args), () => tool, (cell, event) => String(cell === viewport ? event.clientX : cell.x));
    const send = (type, x, id = 1) => {
        const target = type === "pointerdown" ? viewport : view;
        target.dispatchEvent(Object.assign(new Event(type), {
            isPrimary:true, pointerId:id, clientX:x, clientY:0, button:0, buttons:type === "pointerup" ? 0 : 1,
        }));
    };
    send("pointerdown", 1);
    assert.equal(captured, 1);
    send("pointermove", 1);
    send("pointermove", 2, 9);
    send("pointermove", 12);
    send("pointermove", 3);
    send("pointerup", -1);
    send("lostpointercapture", -1);
    assert.equal(captured, undefined);
    assert.deepEqual(actions, [
        ["space.edit.stroke.begin", "raise", "1"],
        ["space.edit.stroke.sample", "raise", "3"],
        ["space.edit.stroke.end"],
    ]);
    actions.length = 0;
    tool = "paint";
    send("pointerdown", -2);
    send("pointermove", -1);
    send("pointermove", 0);
    send("pointerup", 0);
    assert.deepEqual(actions, [
        ["space.edit.stroke.begin", "paint", "-2"],
        ["space.edit.stroke.sample", "paint", "-1"],
        ["space.edit.stroke.sample", "paint", "0"],
        ["space.edit.stroke.end"],
    ]);
    for (const end of ["pointercancel", "lostpointercapture", "blur", "change"]) {
        actions.length = 0;
        tool = "draw";
        send("pointerdown", -1);
        send("pointermove", 4);
        if (end === "change") { tool = "eraseWall"; send("pointermove", 5); }
        else if (end === "blur") window.dispatchEvent(new Event("blur"));
        else send(end, 4);
        send("pointerup", 5);
        assert.deepEqual(actions, [["space.edit.stroke.begin", "draw", "4"], ["space.edit.stroke.end"]]);
    }
});

test("chat previews share the desktop excerpt rules and message jump timings", async () => {
    const { summary, replyExcerpt, flashTiming } = await importTypeScript("./chat/excerpt.ts");
    const original = { id:"7", authorId:"1", author:"Иван", text:"" };
    for (const [attachment,label] of Object.entries({
        image:"Фото", gif:"GIF", animation:"GIF", video:"Видео", audio:"Аудио", file:"Файл", unknown:"Файл",
    })) {
        assert.equal(summary({...original, attachment}), label);
        assert.equal(replyExcerpt({...original, attachment}), label);
    }
    const url = "https://example.test/a.gif";
    assert.equal(summary({...original, source:url, linked:{url}}), "GIF");
    assert.equal(replyExcerpt({...original, text:url, still:""}), "GIF");
    assert.equal(replyExcerpt({...original, system:"leave", groupEvent:true}), "Иван покинул группу.");
    assert.equal(replyExcerpt({id:"7"}), "Исходное сообщение удалено");
    assert.equal(replyExcerpt({...original, quoted:true, text:"  a\nb "}), "  a\nb ");
    assert.equal(summary({...original, text:"<@&1>  hi", plain:"@role  hi"}), "@role hi");
    assert.equal(summary({...original, text:"x".repeat(200)}), "x".repeat(200));
    assert.equal(summary({...original, text:"x".repeat(201)}), "x".repeat(199)+"…");
    assert.equal(summary({...original, text:"x".repeat(198)+"🙌!"}), "x".repeat(198)+"…");
    assert.deepEqual(flashTiming(100,900,600), {duration:1600, visibleAt:0.0625, fadeAt:0.625});
    assert.deepEqual(flashTiming(0,900,600), {duration:1500, visibleAt:0, fadeAt:0.6});
    assert.doesNotMatch(file("conversation.js").toString(), /from\s*["']\.\/chat\//);
});

test("CallStage keeps each screen next to its participant when video tracks arrive out of order", async () => {
    const { orderTiles } = await importTypeScript("./calls/tile.ts");
    const tile = (identity, source) => ({dataset:{identity,source}});
    const a = tile("alice","participant"), b = tile("bob","camera"), c = tile("chris","participant");
    const aScreen = tile("alice","screen_share"), bScreen = tile("bob","screen_share");
    const tiles = [bScreen, b, aScreen, a, c];
    orderTiles(tiles, [a.dataset,b.dataset,c.dataset]);
    assert.deepEqual(tiles, [a,aScreen,b,bScreen,c]);
    orderTiles(tiles, [c.dataset,b.dataset,a.dataset]);
    assert.deepEqual(tiles, [c,b,bScreen,a,aScreen]);
});

test("MediaTile requests physical pixels and keeps a screen at least display-sized", async () => {
    const {videoViewport} = await importTypeScript("./calls/stream-zoom.ts");
    const view = {devicePixelRatio:1.5, screen:{width:1280, height:720}};
    assert.deepEqual(videoViewport(161, 90, 1, view, false), {width:242, height:135});
    assert.deepEqual(videoViewport(640, 360, 1, view, true), {width:1920, height:1080});
    assert.deepEqual(videoViewport(640, 360, 3, view, true), {width:2880, height:1620});
});

test("ZoomArea pans precise wheel input and scales notches around a letterboxed frame", async () => {
    const {streamWheel, clampPan} = await importTypeScript("./calls/stream-zoom.ts");
    for (const [amount, mode] of [[-120,0],[-100,0],[-3,1],[-1,2]])
        assert.equal(streamWheel(0, amount, mode, false).factor, Math.pow(1.0015, 120));
    assert.deepEqual(streamWheel(10, -5, 0, false), {dx:-10, dy:5, factor:1});
    assert.deepEqual(streamWheel(0, 3, 0, false), {dx:-0, dy:-3, factor:1});
    assert.ok(streamWheel(0, -5, 0, true).factor > 1);
    assert.equal(clampPan(70, 300, 100, 2), -150);
    assert.equal(clampPan(20, 320, 320, 2), -0);
    assert.equal(clampPan(-400, 320, 320, 2), -320);
});

test("A pinch continues as a one-finger pan without a jump or click at 150% UI scale", async () => {
    const {streamZoom} = await importTypeScript("./calls/stream-zoom.ts");
    const pill = {};
    const card = Object.assign(new EventTarget(), {
        clientWidth:320, clientHeight:180,
        ownerDocument:{createElement:()=>pill}, append(){}, setPointerCapture(){},
        classList:{contains:()=>true, toggle(){}}, closest:()=>null,
        getBoundingClientRect:()=>({left:10, top:15, width:480, height:270})
    });
    const video = Object.assign(new EventTarget(), {videoWidth:640, videoHeight:360, style:{}});
    const zoom = streamZoom(card, video, () => {});
    function pointer(type, pointerId, x) {
        card.dispatchEvent(Object.assign(new Event(type), {
            pointerId, pointerType:"touch", button:0, clientX:10 + x * 1.5, clientY:150
        }));
    }
    pointer("pointerdown", 1, 120);
    pointer("pointerdown", 2, 200);
    pointer("pointermove", 1, 80);
    pointer("pointermove", 2, 240);
    assert.equal(zoom.scale, 2);
    assert.equal(video.style.transform, "translate3d(-160px,-90px,0) scale(2)");
    pointer("pointerup", 2, 240);
    pointer("pointermove", 1, 102);
    pointer("pointerup", 1, 102);
    assert.equal(video.style.transform, "translate3d(-138px,-90px,0) scale(2)");
    assert.ok(zoom.moved);
    pointer("pointerdown", 3, 110);
    pointer("pointerup", 3, 110);
    assert.ok(!zoom.moved);
    zoom.reset();
    assert.ok(pill.hidden);
    assert.equal(video.style.transform, "");
});

test("Fullscreen grid retains desktop margins and fills the mobile host", async () => {
    const {callLayout} = await importTypeScript("./calls/layout.ts");
    const at = mobile => callLayout(800, 360, 2, -1, false, mobile, null, true).slots;
    assert.equal(at(false)[0].x, 16);
    assert.equal(at(true)[0].x, 0);
    assert.equal(at(true)[1].x + at(true)[1].width, 800);
});

test("CallStage positions desktop, mobile and detached participants", async () => {
    const { callLayout } = await importTypeScript("./calls/layout.ts");
    const grid = callLayout(968, 548, 3, -1, true, false, null);
    assert.deepEqual(grid.slots.map(({x, y, width, height}) => [x, y, width, height]),
        [[0, 0, 480, 270], [488, 0, 480, 270], [244, 278, 480, 270]]);
    assert.equal(grid.column, null);
    const open = callLayout(960, 600, 3, 1, true, false, null);
    assert.equal(open.slots[1].height, 472);
    assert.equal(open.toggle.y, 432);
    assert.equal(open.slots[0].y, 480);
    const closed = callLayout(960, 600, 3, 1, false, false, null);
    assert.deepEqual(closed.slots.map(slot => slot.hidden), [true, false, true]);
    assert.equal(closed.slots[1].height, 540);
    assert.equal(closed.toggle.rotation, 180);
    const full = callLayout(800, 360, 4, 1, true, true, null, true);
    assert.deepEqual(full.slots.filter(slot => !slot.hidden), [{x:0, y:0, width:800, height:360, hidden:false}]);
    assert.equal(full.toggle,null);
    assert.equal(full.side,null);
    const all = callLayout(800, 360, 4, -1, true, false, null, true);
    assert.ok(all.slots.every(slot => !slot.hidden && slot.x >= 16 && slot.y >= 16 &&
        slot.x + slot.width <= 784 && slot.y + slot.height <= 344));
    const mobile = callLayout(800, 360, 4, 1, true, true, null);
    assert.deepEqual(mobile.side, {x: 674, y: 52, width: 126, height: 308});
    assert.equal(mobile.slots[1].width, 666);
    assert.equal(mobile.toggle.rotation, 270);
    const column = callLayout(464, 324, 5, 1, true, false, 9);
    assert.equal(column.first, 2);
    assert.equal(column.column.horizontal, false);
    assert.deepEqual(column.slots.map(slot => slot.hidden), [true, true, false, false, false]);
    assert.equal(column.slots[2].y, 2 * (column.slots[2].height + 8));
    assert.equal(column.column.trackOffset, column.first * (column.slots[2].height + 8));
    assert.equal(column.column.x, (464 - column.column.width) / 2);
    assert.equal(column.column.y, (324 - column.column.height) / 2);
    assert.equal(column.toggle, null);
    assert.deepEqual(callLayout(464, 324, 5, 3, true, false, 2).slots,
        callLayout(464, 324, 5, -1, true, false, 2).slots);
    assert.equal(callLayout(0, 0, 0, -1, false, false, 3).first, 0);
    assert.ok(callLayout(50, 80, 20, 2, true, true, null).slots.every(slot => slot.width >= 0));
    const columnCss = file("media-settings.css").toString();
    assert.match(columnCss, /call-column-track\s*\{[^}]*transition:transform var\(--anim-normal\) var\(--ease-standard\)/);
    assert.doesNotMatch(columnCss, /column-mode[^\n]*transition:top/);
    const voice = file("voice.js").toString();
    assert.doesNotMatch(voice, /from\s*["']\.\/calls\//);
    assert.match(voice, /documentPictureInPicture/);
});

test("A short detached CallStage fits one row above 16:9 and clamps the first participant on resize", async () => {
    const {callLayout} = await importTypeScript("./calls/layout.ts");
    const detached = (width, height, first = 0, previous) =>
        callLayout(width, height, 7, -1, true, false, first, false, previous);
    assert.equal(detached(480, 270).column.horizontal, false);
    assert.equal(detached(481, 270).column.horizontal, true);
    const row = detached(792, 180, 2);
    assert.equal(row.first, 2);
    assert.equal(row.last, 3);
    assert.deepEqual(row.column, {x: 0, y: 36, width: 792, height: 108, trackOffset: 400, horizontal: true, columns: 4});
    assert.deepEqual(row.slots.map(slot => slot.hidden), [true, true, false, false, false, false, true]);
    assert.deepEqual(row.slots[2], {x: 400, y: 0, width: 192, height: 108, hidden: false});
    assert.equal(detached(464, 324, row.first, row.column).first, 0);
    const wide = detached(1080, 90, row.first, row.column);
    assert.equal(wide.first, 1);
    assert.equal(wide.column.x, 40);
    assert.equal(wide.column.y, 0);
    assert.deepEqual(wide.slots.map(slot => slot.hidden), [true, false, false, false, false, false, false]);
    assert.equal(detached(1600, 180, wide.first).last, 0);
    assert.equal(detached(150, 70).last, 6);
});

test("Detached CallStage picks the largest fitting grid and centers incomplete rows", async () => {
    const {callLayout} = await importTypeScript("./calls/layout.ts");
    const detached = (width, height, count) => callLayout(width, height, count, -1, true, false, 0);
    assert.equal(detached(519, 296, 3).column.columns, 1);
    assert.equal(detached(520, 295, 3).column.columns, 1);
    const grid = detached(520, 296, 3);
    assert.equal(grid.last, 0);
    assert.deepEqual(grid.slots.map(({x, y, width, height}) => [x, y, width, height]),
        [[0, 0, 256, 144], [264, 0, 256, 144], [132, 152, 256, 144]]);
    // Both arrangements yield 480 x 270. Break the tie in favor of fewer columns.
    assert.equal(detached(968, 548, 2).column.columns, 1);
    const wide = detached(968, 548, 3);
    assert.equal(wide.column.columns, 2);
    assert.equal(wide.slots[2].x, 244);
    assert.equal(wide.slots[2].width, 480);
});

test("Detached CallStage scrolls full rows and resets after changing the column count", async () => {
    const {callLayout} = await importTypeScript("./calls/layout.ts");
    const page = (width, first, previous) => callLayout(width, 296, 9, -1, true, false, first, false, previous);
    const grid = page(520, 1);
    assert.equal(grid.last, 3);
    assert.equal(grid.column.trackOffset, 152);
    assert.deepEqual(grid.slots.flatMap((slot, i) => slot.hidden ? [] : [i]), [2, 3, 4, 5]);
    const end = page(520, 10, grid.column);
    assert.equal(end.first, 3);
    assert.deepEqual(end.slots.flatMap((slot, i) => slot.hidden ? [] : [i]), [6, 7, 8]);
    assert.deepEqual(end.slots[8], {x: 132, y: 608, width: 256, height: 144, hidden: false});
    assert.equal(page(525, end.first, end.column).first, 3);
    const resized = page(792, end.first, end.column);
    assert.equal(resized.first, 0);
    assert.equal(resized.last, 1);
    assert.equal(resized.column.columns, 4);
    assert.equal(resized.column.horizontal, false);
    assert.equal(resized.slots[8].x, 300);
});

test("Detached CallStage wheel steps respect zoom and limit touchpad bursts", async () => {
    const {detachedWheel} = await importTypeScript("./calls/layout.ts");
    const step = detachedWheel();
    const event = {timeStamp: 0, deltaX: 0, deltaY: 20, deltaMode: 0, preventDefault() {}};
    assert.equal(step({...event, ctrlKey: true}, false), 0);
    assert.equal(step({...event, defaultPrevented: true}, false), 0);
    assert.equal(step(event, false), 0);
    assert.equal(step({...event, timeStamp: 10}, false), 1);
    assert.equal(step({...event, timeStamp: 30, deltaY: 120}, false), 0);
    assert.equal(step({...event, timeStamp: 200, deltaX: -50}, true), -1);
    assert.equal(step({...event, timeStamp: 220, deltaY: -3, deltaMode: 1}, false), -1);
});

test("Detached CallStage keeps outgoing videos active until a scroll settles or the axis changes", async () => {
    const {callLayout, columnMotion} = await importTypeScript("./calls/layout.ts");
    let motion;
    const track = {style: {}, getAnimations: () => motion ? [motion] : []};
    const view = {getComputedStyle: () => ({transform: "none"})};
    const stage = {
        querySelector: name => name === ".call-column-track" ? track : {style: {}},
        ownerDocument: {defaultView: view},
    };
    const scroll = columnMotion(stage, () => {});
    scroll.position(callLayout(440, 180, 5, -1, true, false, 0).column);
    let cancelled = false;
    motion = {transitionProperty: "transform", finished: new Promise(() => {}), cancel() { cancelled = true; }};
    const row = callLayout(440, 180, 5, -1, true, false, 1);
    scroll.position(row.column);
    assert.equal(track.style.transform, "translateX(-224px)");
    assert.deepEqual(row.slots.map(slot => scroll.hidden(slot, row.column)), [false, false, false, true, true]);
    const column = callLayout(340, 216, 5, -1, true, false, 2);
    scroll.position(column.column);
    assert.equal(track.style.transform, "translateY(-224px)");
    assert.ok(cancelled);
    assert.deepEqual(column.slots.map(slot => scroll.hidden(slot, column.column)), [true, true, false, false, true]);
});

test("VoiceOverlay persists size, resets dragged position with the corner and never restores editing", async t => {
    const window = new EventTarget();
    let saved = JSON.stringify({editing:true,corner:"unknown",position:{x:-1,y:0.5},viewportSize:{width:200,height:0}});
    const environment = {window, localStorage:{getItem:()=>saved, setItem:(_, value)=>{saved=value;}}};
    withTestGlobals(t, environment);
    const {overlaySettings, setOverlaySettings} = await importTypeScript("./calls/overlay-settings.ts");
    assert.deepEqual(overlaySettings(), {enabled:false, onlySpeaking:false, editing:false, corner:"topLeft"});
    let updates = 0;
    window.addEventListener("driscord-overlay-settings", () => updates++);
    const viewportSize = {width:320,height:220};
    setOverlaySettings({enabled:true,editing:true,viewportSize,position:{x:0.35,y:0.45}});
    assert.equal(overlaySettings().editing, true);
    assert.equal("editing" in JSON.parse(saved), false);
    setOverlaySettings({corner:"topLeft"});
    assert.equal(overlaySettings().position, undefined);
    assert.deepEqual(JSON.parse(saved), {enabled:true, onlySpeaking:false, corner:"topLeft", viewportSize});
    assert.equal(updates, 2);
});

test("VoiceOverlay leaves another PiP alone and closes its own late window after hangup", async t => {
    let enter, resolve, requests = 0;
    const existing = {closed:false};
    const api = {window:existing, requestWindow:() => {
        requests++;
        return new Promise(finish => { resolve=finish; });
    }};
    const mediaSession = {setActionHandler:(name, handler) => {
        assert.equal(name,"enterpictureinpicture");
        enter = handler;
    }};
    withTestGlobals(t, {window:{documentPictureInPicture:api}, navigator:{mediaSession}, document:{}});
    const {overlayWindow} = await importTypeScript("./calls/overlay-window.ts");
    const pip = overlayWindow(() => assert.fail("stale PiP was shown"));
    pip.update(true, {width:240,height:100});
    await enter();
    assert.equal(requests, 0);
    api.window = null;
    const pending = enter();
    await enter();
    assert.equal(requests, 1);
    pip.update(false, null);
    assert.equal(enter, null);
    let closed = false;
    resolve({close:()=>{closed=true;}});
    await pending;
    assert.equal(closed, true);
    assert.equal(existing.closed, false);
});

test("VoiceOverlay PiP follows the exact classic theme even when its base palette stays dark", async t => {
    let enter;
    const document = {
        documentElement:{dataset:{theme:"dark",themeId:"classic-98-graphite"},style:{}},
        body:{className:"classic-chrome"}, querySelectorAll:()=>[], querySelector:()=>null,
    };
    const child = {documentElement:{dataset:{},style:{}}, body:{}};
    const api = {requestWindow:async()=>({document:child, addEventListener(){}})};
    const mediaSession = {setActionHandler:(_, handler)=>{enter=handler;}};
    withTestGlobals(t, {window:{documentPictureInPicture:api}, navigator:{mediaSession}, document});
    const {overlayWindow} = await importTypeScript("./calls/overlay-window.ts");
    const pip = overlayWindow(() => {});
    pip.update(true, {width:240,height:100});
    await enter();
    assert.equal(child.documentElement.dataset.themeId, "classic-98-graphite");
    for (const id of ["classic-hl1","classic-98","dark"]) {
        document.documentElement.dataset.themeId = id;
        document.body.className = id === "dark" ? "" : "classic-chrome";
        pip.syncTheme();
        assert.equal(child.documentElement.dataset.themeId, id);
        assert.equal(child.body.className, document.body.className);
    }
});

test("VoiceOverlay HUD metrics follow QML scaling and overflow rules", async () => {
    const {measureOverlayHud} = await importTypeScript("./calls/overlay-geometry.ts");
    const base = {areaHeight:600, boundsHeight:568, participantCount:3, disconnected:false, editing:false, handleAbove:false};
    const normal = measureOverlayHud({...base, viewportWidth:240, viewportHeight:200});
    assert.deepEqual([normal.scale, normal.rowHeight, normal.spacing, normal.hudHeight], [1, 32, 4, 104]);
    const wide = measureOverlayHud({...base, viewportWidth:720, viewportHeight:600});
    assert.deepEqual([wide.scale, wide.rowHeight, wide.spacing, wide.hudHeight], [3, 96, 12, 312]);
    const overflow = measureOverlayHud({...base, viewportWidth:240, viewportHeight:100, participantCount:10, disconnected:true});
    assert.deepEqual([overflow.rows, overflow.hiddenCount, overflow.overflowVisible, overflow.hudHeight], [1, 9, true, 88]);
});

test("VoiceOverlay restores corner and saved normalized geometry within the work area", async () => {
    const {cornerPosition, restoreOverlayGeometry, saveOverlayPosition} = await importTypeScript("./calls/overlay-geometry.ts");
    const area = {x:100, y:50, width:800, height:600};
    const base = {area, participantCount:2, disconnected:false, editing:false};
    assert.deepEqual(cornerPosition("topLeft"), {x:0, y:0});
    assert.deepEqual(cornerPosition("topRight"), {x:1, y:0});
    assert.deepEqual(cornerPosition("bottomLeft"), {x:0, y:1});
    assert.deepEqual(cornerPosition("bottomRight"), {x:1, y:1});
    const bottomRight = restoreOverlayGeometry({...base, corner:"bottomRight"});
    assert.deepEqual([bottomRight.x, bottomRight.y, bottomRight.width, bottomRight.height], [644, 566, 240, 68]);
    const saved = restoreOverlayGeometry({...base, corner:"topLeft", position:{x:0.25, y:0.75}, viewportSize:{width:320, height:120}});
    // At 320 px each row is round(32 * 4/3) with a 5 px gap.
    assert.deepEqual([saved.x, saved.y, saved.width, saved.height], [228, 424, 320, 91]);
    assert.deepEqual(saveOverlayPosition({x:644, y:566}, bottomRight.bounds, {width:240, height:68}), {x:1, y:1});
    assert.ok(bottomRight.x >= area.x && bottomRight.y >= area.y);
    assert.ok(bottomRight.x + bottomRight.width <= area.x + area.width);
    assert.ok(bottomRight.y + bottomRight.height <= area.y + area.height);
    const editor = restoreOverlayGeometry({
        ...base, corner:"bottomRight", viewportSize:{width:240, height:100}, editing:true, handleAbove:true,
        participantCount:0,
    });
    assert.deepEqual([editor.x, editor.y, editor.width, editor.height, editor.hud.y, editor.metrics.hudHeight],
        [640, 494, 248, 144, 108, 32]);
});

test("VoiceOverlay move and resize clamp to work-area and window limits", async () => {
    const {constrainOverlayMove, constrainOverlayResize} = await importTypeScript("./calls/overlay-geometry.ts");
    const bounds = {x:100, y:50, width:800, height:600};
    const rect = {x:120, y:80, width:240, height:120};
    const limits = {minimum:{width:160, height:80}, maximum:{width:800, height:600}};
    assert.deepEqual(constrainOverlayMove(rect, {x:-1000, y:1000}, bounds), {x:100, y:530, width:240, height:120});
    assert.deepEqual(constrainOverlayResize(rect, {x:1000, y:0}, {left:true}, bounds, limits),
        {x:200, y:80, width:160, height:120});
    assert.deepEqual(constrainOverlayResize(rect, {x:1000, y:0}, {right:true}, bounds, limits),
        {x:120, y:80, width:780, height:120});
    assert.deepEqual(constrainOverlayResize(rect, {x:0, y:1000}, {bottom:true}, bounds, limits),
        {x:120, y:80, width:240, height:570});
});

test("the staged modules parse after localization", () => {
    for (const name of readdirSync(runtime).filter(path => /\.m?js$/.test(path))) {
        const check = spawnSync(process.execPath, ["--input-type=module", "--check"], {
            input: file(name), encoding: "utf8", windowsHide: true,
        });
        assert.equal(check.status, 0, name + "\n" + check.stderr);
    }
});

test("desktop icons retain their viewBox, fills and stroke widths when tinted", () => {
    const html = file("driscord_web.html").toString();
    const icons = new Map([...html.matchAll(/<symbol id="i-([^"]+)"([^>]*)>([\s\S]*?)<\/symbol>/g)]
        .map(([,name,attrs,body]) => [name, { attrs, body }]));
    for (const name of ["pin", "more-horizontal", "play", "pause"]) {
        assert.match(icons.get(name).attrs, /fill="currentColor"/, name);
        assert.match(icons.get(name).attrs, /stroke="none"/, name);
    }
    assert.match(icons.get("check").attrs, /stroke-width="3"/);
    assert.match(icons.get("server-tag-pomegranate").attrs, /viewBox="0 0 512 512"/);
    assert.match(icons.get("server-tag-pomegranate").attrs, /stroke-width="26"/);
    assert.match(icons.get("server-tag-menorah").body, /stroke="currentColor"/);
    assert.doesNotMatch(icons.get("server-tag-menorah").body, /stroke="white"/);
});

test("message word selection keeps UTF-16 offsets across punctuation and emoji", async () => {
    const {wordSpan} = await importTypeScript("./chat/text-selection.ts");
    const text = "Привет, мир 👋🏾 שלום";
    const part = index => {
        const {start,end} = wordSpan(text,index);
        return text.slice(start,end);
    };
    assert.equal(part(5),"Привет");
    assert.equal(part(6),",");
    assert.equal(part(8),"мир");
    assert.equal(part(13),"👋🏾");
    assert.equal(part(text.length),"שלום");
    assert.equal(wordSpan("",0),undefined);
    assert.equal(wordSpan(text,-1),undefined);
});

test("fullscreen waits for the same participant's watched screen, independently of camera frames", async () => {
    const {callFocus} = await importTypeScript("./calls/focus.ts");
    const focus = callFocus();
    const bob = {identity:"bob",local:false,screenSharing:true};
    const carol = {...bob,identity:"carol"};
    const watching = new Set(["bob"]);
    focus.select("bob",true);
    focus.reconcile([{...bob,screenSharing:false}], watching, true);
    assert.ok(focus.matches("bob",true), "a stopped screen keeps its ended tile");
    focus.reconcile([], watching, true);
    assert.ok(!focus.selected);
    focus.reconcile([carol,{...bob,screenSharing:false}], new Set(["carol"]), true);
    assert.ok(!focus.selected);
    focus.reconcile([bob,carol], new Set(["carol"]), true);
    assert.ok(!focus.selected);
    focus.leaveStream("carol");
    focus.reconcile([bob],watching,true);
    assert.ok(focus.matches("bob",true));
    focus.reconcile([],watching,false);
    focus.reconcile([bob],watching,false);
    assert.ok(!focus.selected, "windowed rejoin keeps the grid");
    focus.select("bob",true,true);
    focus.reconcile([{...bob,local:true,screenSharing:false}],watching,true);
    assert.ok(!focus.selected, "ending a local share closes its tile");
});

test("exiting fullscreen, ending a watch or selecting another tile cancels pending focus", async () => {
    const {callFocus} = await importTypeScript("./calls/focus.ts");
    const peer = {identity:"bob",local:false,screenSharing:true};
    const watching = new Set(["bob"]);
    const focus = callFocus();
    for (const cancel of [focus.clear, focus.leaveFullscreen, () => focus.leaveStream("bob"),
        () => focus.switchStream("carol"), () => focus.toggle("carol",false,false)]) {
        focus.select("bob",true);
        focus.reconcile([],watching,true);
        cancel();
        focus.reconcile([peer,{...peer,identity:"carol"}],watching,true);
        assert.ok(!focus.matches("bob",true));
    }
    assert.ok(focus.matches("carol",false));
    focus.switchStream("bob");
    assert.ok(focus.matches("carol",false), "a watch switch leaves participant focus alone");
    focus.select("bob",true);
    focus.reconcile([{...peer,screenSharing:false}],watching,true);
    focus.switchStream("carol");
    assert.ok(!focus.selected, "a switch also closes a previously ended stream");
});

test("stream selection preserves pinned screens and compensates a failed join", async () => {
    const {streamWatches} = await importTypeScript("./calls/watching.ts");
    const peers = ["pinned","other","new"].map(identity => ({identity,sid:identity,screenSharing:true}));
    const calls = [], left = [], watching = new Set(["pinned","other"]);
    let release;
    const pending = new Promise((resolve,reject) => { release = resolve; });
    const media = {
        snapshot: () => ({connected:true,participants:peers}),
        pictureInPictureActive: id => id === "pinned",
        setViewport() {},
        async watch(id, enabled) {
            calls.push([id,enabled]);
            if (id === "other") await pending;
            if (id === "new" && enabled) throw new Error("attributes rejected");
        },
    };
    const streams = streamWatches(watching, media, id => left.push(id));
    const operation = streams.switchTo("new");
    assert.deepEqual(calls, [["other",false],["new",true]]);
    await assert.rejects(operation,/attributes rejected/);
    release();
    assert.deepEqual(calls.at(-1), ["new",false]);
    assert.deepEqual(left, ["other","new"]);
    assert.deepEqual([...watching], ["pinned"]);
});

test("remote return rejoins only the new session, old requests cannot affect the next room", async () => {
    const {streamWatches} = await importTypeScript("./calls/watching.ts");
    const calls = [], watching = new Set();
    let online = true, peers = [{identity:"sender",sid:"first",screenSharing:true}];
    let release;
    const pending = new Promise((resolve,reject) => { release = reject; });
    const media = {
        snapshot: () => ({connected:online,participants:peers}),
        setViewport() {},
        async watch(id, enabled) {
            calls.push([id,enabled]);
            if (calls.length === 1) await pending;
        },
    };
    const streams = streamWatches(watching, media, () => assert.fail("unexpected leave"));
    const first = streams.watch("sender",true);
    const refresh = async (participants) => {
        peers = participants;
        streams.reconcile(peers, () => assert.fail("unexpected watch error"));
        await Promise.resolve();
    };
    await refresh([]);
    await refresh([{identity:"sender",sid:"second",screenSharing:true}]);
    assert.deepEqual(calls,[["sender",true],["sender",false],["sender",true]]);
    online = false;
    await refresh([]);
    assert.ok(watching.has("sender"));
    online = true;
    await refresh([]);
    await refresh([{identity:"sender",sid:"second",screenSharing:true}]);
    assert.equal(watching.size,0);
    streams.reset();
    await streams.watch("sender",true);
    release(new Error("stale"));
    await first;
    assert.ok(watching.has("sender"));
    assert.equal(calls.length,5);
});

test("a stationary primary mouse hold opens the tile menu without activating the tile", async t => {
    const {holdMenu} = await importTypeScript("./chat/hold-menu.ts");
    const tick = mockClock(t);
    const tile = Object.assign(new EventTarget(),{isConnected:true,contains:()=>true});
    const mouse = {button:0,isPrimary:true,pointerType:"mouse",clientX:12,clientY:14,target:{},
        preventDefault(){},stopPropagation(){}};
    let menus = 0;
    holdMenu(tile,()=>true,()=>++menus,true);
    tile.onpointerdown(mouse);
    tile.onpointermove({...mouse,clientX:45});
    tick(900);
    assert.equal(menus,0);
    tile.onpointerdown(mouse);
    tick(800);
    const click = Object.assign(new Event("click",{cancelable:true}),{detail:1});
    tile.dispatchEvent(click);
    assert.equal(menus,1);
    assert.ok(click.defaultPrevented);
    tile.onpointerdown(mouse);
    tile.onpointerup();
    tick(900);
    assert.equal(menus,1);
});

test("mobile message holds consume the synthetic menu but keep mouse actions independent", async t => {
    const {holdMenu} = await importTypeScript("./chat/hold-menu.ts");
    const tick = mockClock(t);
    const root = Object.assign(new EventTarget(),{isConnected:true,contains:()=>true});
    const event = {isPrimary:true,clientX:12,clientY:14,target:{},preventDefault(){},stopPropagation(){}};
    const touch = {...event,pointerType:"touch"};
    const mouse = {...event,pointerType:"mouse"};
    const actions = [];
    holdMenu(root,()=>true,(_,held)=>actions.push(held));
    root.onpointerdown(touch);
    root.oncontextmenu(event);
    tick(799);
    assert.deepEqual(actions,[]);
    tick(1);
    root.onpointerdown(mouse);
    root.oncontextmenu(mouse);
    root.onpointerdown(touch);
    root.onpointercancel();
    tick(850);
    assert.deepEqual(actions,[true,false]);
});

test("mobile chat restores an excerpt only when visible, allowing tall selections", async () => {
    const {selectionVisible} = await importTypeScript("./chat/text-selection.ts");
    const box = (top,bottom)=>({top,bottom,height:bottom-top});
    const viewport = box(56,560);
    assert.ok(selectionVisible(box(56,560), viewport));
    assert.ok(selectionVisible(box(318,338), viewport));
    assert.ok(!selectionVisible(box(55,74), viewport));
    assert.ok(!selectionVisible(box(541,561), viewport));
    assert.ok(!selectionVisible(box(0,0), viewport));
    assert.ok(!selectionVisible(box(40,70), box(55,55)));
    assert.ok(selectionVisible(box(-500,57), viewport));
    assert.ok(selectionVisible(box(559,1070), viewport));
    assert.ok(!selectionVisible(box(-500,56), viewport));
    assert.ok(!selectionVisible(box(560,1070), viewport));
});

test("mobile chat keeps selection scoped to the unchanged message and cancels pending focus on Back", async t => {
    const {mountMessageSelection} = await importTypeScript("./chat/text-selection.ts");
    const tick = mockClock(t);
    const mobile = Object.assign(new EventTarget(),{matches:true});
    const host = Object.assign(new EventTarget(),{matchMedia:()=>mobile});
    let active;
    const selection = {
        get isCollapsed(){return !active;},get rangeCount(){return active ? 1 : 0;},
        addRange(range){active=range;},removeAllRanges(){active=undefined;},getRangeAt(){return active;},
    };
    let lookups=0;
    const doc = Object.assign(new EventTarget(),{
        defaultView:host,body:{},getSelection:()=>selection,hasFocus:()=>true,
        createRange:()=>({selectNodeContents(){},setEnd(){},toString:()=>""}),
        querySelector:()=>null,
        getElementById(id) {
            assert.equal(id,"msg-77");
            ++lookups;
            return {querySelector:()=>paragraph};
        },
    });
    const view = Object.assign(new EventTarget(),{ownerDocument:doc,contains:()=>true});
    const paragraph = {
        ownerDocument:doc, textContent:"hello world",getClientRects:()=>[{}],contains:()=>true,
        closest:()=>({id:"msg-77"}),removeAttribute(){},
        focus(options){assert.equal(options.preventScroll,true);doc.activeElement=this;},
        blur(){doc.activeElement=doc.body;},
    };
    const controller = mountMessageSelection(view,"(max-width: 820px)");
    const scroll = ()=>view.dispatchEvent(new Event("scroll"));
    controller.select(paragraph);
    active.toString=()=>"hello";
    scroll();
    assert.equal(doc.activeElement,doc.body);
    tick(100);
    scroll();
    tick(119);
    assert.equal(lookups,0);
    assert.equal(controller.release(),true);
    tick(500);
    assert.equal(lookups,0);
    assert.equal(controller.release(),false);

    controller.select(paragraph);
    active.toString=()=>"hello";
    controller.beforeRemove({contains:()=>true});
    paragraph.textContent="edited";
    tick(120);
    assert.equal(lookups,1);
    assert.equal(controller.release(),false);
    assert.equal(doc.activeElement,doc.body);
    assert.equal(active,undefined);
    mobile.matches=false;
    controller.select(paragraph);
    assert.equal(controller.release(),false);
});

test("holding a reaction consumes the finger release, tapping and scrolling do not", async t => {
    const {reactionMenu} = await importTypeScript("./chat/hold-menu.ts");
    const tick = mockClock(t);
    const strip = Object.assign(new EventTarget(),{isConnected:true,contains:()=>true});
    const press = {
        pointerType:"touch",isPrimary:true,clientX:21,clientY:100,
        target:{closest:()=>({dataset:{emoji:"👍"}})},
        preventDefault(){},stopPropagation(){},
    };
    const opens = [];
    reactionMenu(strip,(...args)=>opens.push(args));
    const release = ()=>strip.dispatchEvent(new Event("touchend",{cancelable:true}));
    strip.onpointerdown(press);
    strip.onpointerup();
    assert.equal(release(),true);
    strip.onpointerdown(press);
    strip.onpointermove({...press,clientY:120});
    tick(1000);
    assert.equal(release(),true);
    assert.equal(opens.length,0);
    strip.onpointerdown(press);
    tick(1000);
    strip.oncontextmenu(press);
    assert.deepEqual(opens,[["👍",21,100]]);
    assert.equal(release(),false);
    strip.onpointerdown(press);
    strip.onpointerup();
    assert.equal(release(),true);
});

test("open reaction menus follow people, profiles and emoji without reloading on receipts", async () => {
    const {reactionUpdates} = await importTypeScript("./chat/reaction-people.ts");
    const alice = {id:"7",name:"Alice",emojis:["👍","🔥"]};
    const bob = {id:"8",name:"",emojis:["👍"]};
    let people = [];
    const snapshots = [];
    let requests = 0;
    const update = reactionUpdates(load => {
        if (load && people.some(p=>!p.name)) ++requests;
        return structuredClone(people);
    },(rows,count)=>snapshots.push([rows.map(p=>p.id),count]));
    assert.equal(update(),false);
    people = [alice,bob];
    assert.equal(update(),true);
    update();
    assert.equal(requests,1);
    bob.name = "Bob";
    update();
    bob.avatar = "avatar-8";
    update();
    alice.emojis[1] = "😂";
    update();
    people = [bob,alice];
    update();
    people = [alice];
    update();
    people = [];
    assert.equal(update(),false);
    assert.deepEqual(snapshots,[
        [[],0],[["7","8"],3],[["7","8"],3],[["7","8"],3],
        [["7","8"],3],[["8","7"],3],[["7"],2],[[],0],
    ]);
    assert.equal(requests,1);
});

test("emoji sheets contain each desktop graphic once and quick reactions use the first sheet", () => {
    const source = file("emoji.js").toString();
    const choices = JSON.parse(source.match(/^const emojiChoices = (.*);/m)[1]);
    const aliases = JSON.parse(source.match(/^const emojiAliases = (.*);/m)[1]);
    const sheetSize = Number(source.match(/^const emojiSheetSize = (\d+);/m)[1]);
    const ids = new Map(aliases);
    for (const [emoji, , , id] of choices) ids.set(emoji, id);
    const graphics = new Map();
    const catalog = readFileSync(new URL("../resources/emoji/emoji.tsv", import.meta.url), "utf8");
    for (const line of catalog.trimEnd().split(/\r?\n/)) {
        const [emoji, graphic] = line.split("\t");
        if (line.startsWith("# ") || ["©","®","™"].includes(emoji)) continue;
        const id = ids.get(emoji);
        assert.ok(Number.isInteger(id), emoji);
        if (graphics.has(graphic)) assert.equal(graphics.get(graphic), id);
        graphics.set(graphic, id);
    }
    for (const emoji of ["❤️","👍","😂","🔥","😀"]) assert.ok(ids.get(emoji) < sheetSize, emoji);
    const symbols = new Set();
    for (let sheet=0; sheet<32; ++sheet) {
        const name = "emoji-" + sheet + ".svg";
        const svg = file(name);
        assert.deepEqual(brotliDecompressSync(file(name + ".br")), svg);
        assert.deepEqual(gunzipSync(file(name + ".gz")), svg);
        for (const [,id] of svg.toString().matchAll(/<symbol id="e(\d+)"/g)) {
            assert.equal(Math.floor(Number(id)/sheetSize), sheet);
            symbols.add(Number(id));
        }
    }
    assert.equal(symbols.size, graphics.size);
    for (const id of graphics.values()) assert.ok(symbols.has(id));
    assert.ok(file("LICENSE-TWEMOJI-GRAPHICS.txt").length > 0);
});

test("login is present before WASM with the same fields and locale as the mounted account", () => {
    const html = file("driscord_web.html").toString();
    const restore = html.match(/<div id="session-restore"[^>]*>/)?.[0];
    const authSection = html.match(/<section id="auth"[^>]*>/)?.[0];
    assert.match(restore ?? "", /role="progressbar"/);
    assert.match(authSection ?? "", /\shidden(?:\s|>)/);
    assert.ok(html.indexOf('id="session-restore"') < html.indexOf('id="auth"'));
    const auth = html.match(/<section id="auth"[\s\S]*?<\/section>/)?.[0];
    assert.ok(auth);
    assert.doesNotMatch(auth, /id="register-(name|password)"/);
    for (const id of ["login-tab", "register-tab", "username", "password", "submit", "register-email", "register-invite", "reset-password"])
        assert.equal(auth.split('id="' + id + '"').length, 2, id);
    assert.ok(html.indexOf('href="account.css"') < html.indexOf("</head>"));
    assert.match(auth, /Добро пожаловать\. Снова\./);
    assert.doesNotMatch(html, /Welcome\. Again\./);
    assert.doesNotMatch(file("account.js").toString(), /account\.css/);
});

test("emoji choices come from the desktop catalog and load on demand", () => {
    const entries = file("emoji.js").toString().match(/^const emojiChoices = (.*);/);
    assert.ok(entries);
    const choices = JSON.parse(entries[1]);
    assert.ok(choices.length > 1000);
    assert.ok(choices.some(([emoji]) => emoji === "😀"));
    assert.ok(choices.some(([emoji]) => emoji.startsWith("#")));
    assert.ok(!choices.some(([, name]) => name.includes("skin tone")));
    assert.doesNotMatch(file("driscord_web.html").toString(), /emoji\.js/);
    assert.doesNotMatch(file("extras.js").toString(), /^import .*from ".*emoji\.js"/m);
});

test("the web sprite exposes the full desktop server tag catalog exactly once", () => {
    const icons = readdirSync(new URL("../resources/icons/", import.meta.url))
        .filter(name => name.startsWith("server-tag-") && name.endsWith(".svg"))
        .map(name => "i-" + name.slice(0, -4));
    const sprite = [...file("driscord_web.html").toString().matchAll(/<symbol id="([^"]+)"/g)].map(m => m[1]);
    assert.ok(icons.length);
    assert.equal(new Set(sprite).size, sprite.length);
    assert.deepEqual(sprite.filter(id => id.startsWith("i-server-tag-")).sort(), icons.sort());
});

test("the local server and package include the modules used by the app", () => {
    const manifests = ["../../scripts/package_web_client.sh", "../web-preview/localproxy/main.go"]
        .map(path => readFileSync(new URL(path, import.meta.url), "utf8"));
    const assets = new Set();
    for (const name of readdirSync(runtime).filter(path => /\.(js|html)$/.test(path))) {
        const source = file(name).toString();
        const refs = name.endsWith(".html") ? /(?:href|src)="([\w-]+\.(?:css|js))"/g
            : /(?:from\s*|import\s*\(\s*)["']\.\/([\w-]+\.js)["']/g;
        for (const match of source.matchAll(refs)) assets.add(match[1]);
    }
    assert.ok(assets.has("mobile.js"));
    assert.ok(assets.has("sounds.js"));
    for (const name of assets) {
        assert.ok(file(name).length > 0, name);
        for (const manifest of manifests) assert.ok(manifest.includes(name), name);
    }
});

test("public invitations offer both clients without booting the full application", () => {
    const html = file("invite.html").toString();
    assert.match(html, /id="open-app" class="primary"/);
    assert.ok(html.indexOf('id="open-app"') < html.indexOf('id="open-web"'));
    assert.match(html, /src="\/invite.js"/);
    assert.doesNotMatch(html, /app\.js|\.wasm|browser-session/);
    const script = file("invite.js").toString();
    assert.match(script, /https:\/\/web\.driscord\.org/);
    assert.doesNotMatch(script, /\/accept|acceptInvite/);
});

test("desktop notification WAVs and their attribution metadata ship without compression", () => {
    const cmake = readFileSync(new URL("../../cmake/NotificationSounds.cmake", import.meta.url), "utf8");
    const names = cmake.match(/foreach\(name IN ITEMS([\s\S]*?)\)/)?.[1].trim().split(/\s+/);
    assert.equal(names?.length, 13);
    const manifests = ["../../scripts/package_web_client.sh", "../web-preview/localproxy/main.go"]
        .map(path => readFileSync(new URL(path, import.meta.url), "utf8"));
    for (const name of names) {
        assert.ok(file(name + ".wav").length > 0, name + ".wav");
        for (const manifest of manifests) assert.ok(manifest.includes(name + ".wav"), name + ".wav");
        assert.equal(readdirSync(runtime).includes(name + ".wav.br"), false, name + ".wav.br");
        assert.equal(readdirSync(runtime).includes(name + ".wav.gz"), false, name + ".wav.gz");
    }
    assert.ok(file("sources.json").length > 0);
    assert.ok(file("sounds.js").length > 0);
    for (const manifest of manifests) assert.ok(manifest.includes("sources.json"));
});

test("entry points resolve their private modules from the staged runtime", () => {
    // A type-checked relative import can still reference an unpackaged file.
    loadEsbuild().buildSync({
        absWorkingDir: runtime, entryPoints: ["app.js"], bundle: true, write: false,
        format: "esm", platform: "browser", logLevel: "silent", external: ["./driscord_web.js"]
    });
});

test("web runtime has lossless encodings and defers the media libraries and mobile UI", () => {
    for (const name of readdirSync(runtime).filter(path => /\.(?:m?js|wasm|html|css|dseg)$/.test(path))) {
        const original = file(name);
        const modified = path => statSync(resolve(runtime, path), { bigint: true }).mtimeNs;
        for (const suffix of [".br", ".gz"])
            assert.ok(modified(name + suffix) >= modified(name), "Proxy would skip " + name + suffix);
        assert.ok(brotliDecompressSync(file(name + ".br")).equals(original), name);
        assert.ok(gunzipSync(file(name + ".gz")).equals(original), name);
    }
    const html = file("driscord_web.html").toString();
    assert.doesNotMatch(html, /qtloader|livekit|(?:voice|mobile)\.js/);
    const settings = file("settings.js").toString();
    for (const entry of [file("app.js").toString(), settings])
        assert.doesNotMatch(entry, /import\s*\{[^}]*\}\s*from\s*["']\.\/(?:voice|livekit-media|mobile)\.js["']/);
    assert.match(settings, /import\s*\(\s*["']\.\/voice\.js["']\s*\)/);
});

test("compiled client restores without credentials, signs in, preserves mute and rejects stale call events", async t => {
    const { default: createClient } = await import(pathToFileURL(resolve(runtime, "driscord_web.js")));
    const updates = [];
    const joins = [];
    const requests = [];
    const origin = "http://127.0.0.1:8080";
    globalThis.location = new URL(origin);
    globalThis.window = globalThis;
    const groupStorage = new Map([["driscord-cleared-groups-7", '{"33":"31"}']]);
    globalThis.localStorage = {
        getItem: key => groupStorage.get(key) ?? null,
        setItem: (key, value) => groupStorage.set(key, value),
    };
    t.after(() => { delete globalThis.localStorage; });
    let groupReads = 0;
    let resetRequests = 0;
    let emailRequests = 0;
    let diagnosticPlan = null;
    let deleteChannelPlan = "forbidden";
    let forwardPlan = "success";
    const forwardWire = [];
    const channelMediaRequests = [];
    const serverSummary = () => ({
        id: 1, name: "Fixture server", role: "owner", avatar_url: null, version: 1,
        permissions: ["manage_channels"],
    });
    const otherServer = {...serverSummary(),id:42,name:"Another server"};
    const serverDocument = () => ({
        id: 1, name: "Fixture server", description: "", role: "owner", owner_id: 7,
        created_at: "2026-12-15T00:00:00Z", avatar_url: null, version: 1,
        permissions: ["manage_channels"], channels: [{
            id: 2, name: "Voice", kind: "voice", position: 0,
            permissions: ["view_channel", "connect", "manage_channels"],
            voice_region: "eu", media: {voice_bitrate: 64, stream_audio_bitrate: 128},
        }], members: [{
            user: {id: 7, username: "tester", display_name: null, avatar_url: null, version: 1},
            role: "owner", joined_at: "2026-12-15T00:00:00Z",
        }],
    });
    const diagnosticWire = [];
    const diagnosticResults = [];
    let cleared = 0;
    globalThis.driscordBrowserSession = {
        watch() { return () => {}; }, async load() { return null; },
        async save() { return true; }, async clear() { ++cleared; return true; },
    };
    const gatewayCreated = new Promise(resolve => {
        globalThis.WebSocket = class {
            constructor() { resolve(this); }
            send() {}
            close() {}
        };
    });
    globalThis.driscordMedia = {
        snapshot: () => ({ voiceMode: "muted" }),
        command(handle, request, report) {
            if (request.name === "join") joins.push({ request, report });
        },
    };
    // A fake transport keeps this test independent of accounts, devices and external services.
    t.mock.method(globalThis, "fetch", async (url, options) => {
        requests.push({ url, options });
        switch (url.pathname) {
            case "/users/me/telemetry-token": return new Response(null, {status:401});
            case "/users/me/email/verification/request":
                return ++emailRequests === 1
                    ? Response.json({code:"rate_limited",message:"Wait"}, {status:429,headers:{"Retry-After":"4"}})
                    : new Response(null, {status:202,headers:{"Retry-After":"16"}});
            case "/users/me/telegram":
                return options.method === "DELETE" ? new Response(null,{status:204}) :
                    Response.json({username:"fixture_user",linked_at:"2026-03-16T01:02:03.456Z"});
            case "/users/me":
                return Response.json({id:7,username:"tester",display_name:null,avatar_url:null});
            case "/users/search": {
                if (!diagnosticPlan) return Response.json([]);
                const body = JSON.parse(new TextDecoder().decode(options.body));
                diagnosticWire.push({kind:"search",url,options,body});
                if (diagnosticPlan.fail === "network-search") throw new TypeError("Failed to fetch");
                if (diagnosticPlan.fail === "search")
                    return Response.json({detail:"Lookup failed",code:diagnosticPlan.code,message:diagnosticPlan.message},
                        {status:diagnosticPlan.status});
                if (diagnosticPlan.admin === false) return Response.json([]);
                return Response.json([{id:9,username:"admin",display_name:null,avatar_url:null,version:1}]);
            }
            case "/users/me/log-reports": {
                if (!diagnosticPlan) return new Response(null,{status:404});
                const part = options.body.get("file");
                const bytes = new Uint8Array(await part.arrayBuffer());
                diagnosticWire.push({kind:"upload",url,options,filename:part.name,mime:part.type,bytes});
                if (diagnosticPlan.fail === "network-upload") throw new TypeError("Failed to fetch");
                if (diagnosticPlan.fail === "upload")
                    return Response.json({detail:"Upload rejected",code:diagnosticPlan.code,message:diagnosticPlan.message},
                        {status:diagnosticPlan.status});
                return Response.json({id:44,kind:"file",filename:"driscord-logs.zip",size:bytes.length},{status:201});
            }
            case "/users/me/blocks": return Response.json([8]);
            case "/users/8/block": return new Response(null, {status:204});
            case "/users/8/dm/messages/history": return Response.json({messages:[
                {id:64,author_id:8,recipient_id:7,content:origin+"/servers/42/channels/14",
                    attachments:[],created_at:"2026-12-15T00:01:00Z"},
                {id:63,author_id:8,recipient_id:7,content:origin+"/servers/1/channels/2",
                    attachments:[],created_at:"2026-12-15T00:00:00Z"},
            ],has_more:false});
            case "/users/8/dm/messages": {
                const {content} = JSON.parse(new TextDecoder().decode(options.body));
                if (content === "refused") return Response.json({detail:"Refused"}, {status:403});
                return Response.json({id:1002,author_id:7,recipient_id:8,content,attachments:[],
                    created_at:"2026-12-15T00:00:00Z"}, {status:201});
            }
            case "/users/me/messages/forward": {
                const body = JSON.parse(new TextDecoder().decode(options.body));
                forwardWire.push({url,options,body});
                if (forwardPlan === "forbidden")
                    return Response.json({detail:"Destination no longer available"}, {status:403});
                return Response.json({messages:[]}, {status:201});
            }
            case "/users/9/dm/messages": {
                if (!diagnosticPlan) return Response.json({detail:"Invitation refused"}, {status:403});
                const body = JSON.parse(new TextDecoder().decode(options.body));
                diagnosticWire.push({kind:"dm",url,options,body});
                if (diagnosticPlan.fail === "dm")
                    return Response.json({detail:"Direct message refused",code:diagnosticPlan.code,message:diagnosticPlan.message},
                        {status:diagnosticPlan.status});
                const upload = diagnosticWire.findLast(item=>item.kind==="upload");
                return Response.json({id:1001,author_id:7,content:body.content,created_at:"2026-12-15T00:00:00Z",
                    attachments:[{id:44,kind:"file",filename:"driscord-logs.zip",size:upload.bytes.length}]},{status:201});
            }
            case "/auth/password/reset/email/request":
                return ++resetRequests === 1
                    ? Response.json({ code: "rate_limited", message: "Wait" }, { status: 429, headers: { "Retry-After": "9" } })
                    : new Response(null, { status: 202, headers: { "Retry-After": "60" } });
            case "/auth/password/reset/email/confirm":
            case "/auth/password/reset/recovery-code":
                return Response.json({ code: "invalid_recovery_proof", message: "Proof" }, { status: 400 });
            case "/auth/login": return Response.json({ user_id: 7, access_token: "access", refresh_token: "refresh" });
            case "/users/7": return Response.json({ id: 7, username: "tester", display_name: null, avatar_url: null });
            case "/servers": return Response.json([serverSummary(),otherServer]);
            case "/servers/42": return Response.json({...serverDocument(),...otherServer,
                channels:[{...serverDocument().channels[0],id:14,name:"Lounge"}]});
            case "/servers/1": return Response.json(serverDocument());
            case "/servers/voice-regions": return Response.json({regions: ["eu", "us"]});
            case "/servers/1/channels/2":
                if (options.method === "PATCH") {
                    channelMediaRequests.push(JSON.parse(new TextDecoder().decode(options.body)));
                    return Response.json(serverDocument());
                }
                if (options.method === "DELETE") {
                    if (deleteChannelPlan === "forbidden")
                        return Response.json({code: "forbidden", message: "Fixture refusal"}, {status: 403});
                    return new Response(null, {status: 204});
                }
                return new Response(null, {status: 404});
            case "/users/me/conversations/42/messages/history":
                if (++groupReads === 1) return new Response(null, {status: 404});
                return Response.json({messages: [], has_more: false});
            case "/invites/Expired1/preview":
                return Response.json({detail:"invalid",code:"invite_expired"},{status:404});
            case "/invites/Used0001/preview":
                return Response.json({detail:"invalid",code:"invite_exhausted"},{status:404});
            case "/invites/Service1/preview": return new Response(null,{status:503});
            case "/invites/Test0000/preview": return Response.json({
                server_name:"Demo", server_description:"Team", avatar_url:"/servers/1/avatar/test",
                appearance_accent:"#123456", appearance_effect:"stars", appearance_frame:"tech",
                appearance_font:"serif", greeting:"Hello", cover_url:"/invites/Test0000/cover/abc",
                member_count:5, online_count:2,
            });
            case "/servers/1/channels/2/activities":
                if (options.method === "POST") {
                    const { app_id, expected_activity_id } = JSON.parse(new TextDecoder().decode(options.body));
                    return Response.json({activity_id:expected_activity_id, app_id, app_name:app_id,
                        origin:"https://activity.example.org", url:"https://activity.example.org/" + app_id, sdk_version:1});
                }
                return Response.json({apps:[], activity:null, activities:[]});
            case "/servers/1/channels/2/livekit-token": return Response.json({ url: "wss://example.invalid", token: "room" });
            case "/servers/1/channels/3/space/rooms/5/livekit-token":
                return Response.json({ url: "wss://example.invalid", token: "space" });
            case "/auth/logout": return new Response(null, { status: 204 });
            default: return new Response(null, { status: 404 });
        }
    });
    // The browser session listens for storage and diagnostics changes for the lifetime of the tab.
    const events = new EventTarget();
    for (const name of ["addEventListener", "removeEventListener", "dispatchEvent"]) {
        const original = Object.getOwnPropertyDescriptor(globalThis, name);
        Object.defineProperty(globalThis, name, {configurable:true, value:events[name].bind(events)});
        t.after(() => original ? Object.defineProperty(globalThis, name, original) : delete globalThis[name]);
    }
    const intervals = new Set();
    const interval = globalThis.setInterval;
    t.mock.method(globalThis, "setInterval", (...args) => {
        const handle = interval(...args);
        intervals.add(handle);
        return handle;
    });
    t.after(() => { for (const handle of intervals) clearInterval(handle); });
    const timer = globalThis.setTimeout;
    t.mock.method(globalThis, "setTimeout", (fn, delay, ...args) => timer(fn, delay, ...args).unref());
    globalThis.driscordTelemetryChoice = (await importTypeScript("./settings/preferences.ts")).telemetryChoice;
    t.after(() => { delete globalThis.driscordTelemetryChoice; });
    const nativeOutput = [];
    const client = await createClient({
        print: text => nativeOutput.push(text),
        printErr: text => nativeOutput.push(text),
        wasmBinary: file("driscord_web.wasm"),
        failureText: (await importTypeScript("./ui/notices.ts")).failureText,
        onUpdate: (event, data) => updates.push([event, data]),
    });
    const flush = () => new Promise(resolve => setImmediate(resolve));
    await t.test("Spaces uses the shared room outline and jump depth in the compiled client", () => {
        assert.deepEqual(client.spaceRoomSegment(16, 8, 16, 40), [16,8,48,24,16,40]);
        const jump = {kind:"jump",fromX:0,fromY:0,fromFloor:0,toX:1,toY:1,toFloor:1};
        const frame = client.sampleSpaceMotion(jump, 0, 2, .25, 20, 84);
        assert.equal(frame.floor, .15625);
        assert.equal(frame.depth, 30);
        assert.equal(frame.finished, false);
        assert.equal(client.sampleSpaceMotion(jump, 0, 2, 1, 20, 84).depth, 84);
    });
    const {name, ...limits} = client.accountLimits();
    assert.deepEqual(limits, { username: 32, description: 256, email: 255, invite: 64, password: 72, minimum: 6 });
    assert.equal(client.canCreateServer("Сервер", "", "ab"), false);
    assert.equal(client.canCreateServer("Сервер", "я".repeat(limits.description), "team_42"), true);
    assert.equal(client.canCreateServer("Сервер", "я".repeat(limits.description + 1), ""), false);
    assert.equal(client.canAcceptInvite("bad/link"), false);
    assert.equal(client.canAcceptInvite(origin + "/invites/Test0000"), true);
    assert.equal(client.validName("  "), false);
    assert.equal(client.validName("Ж".repeat(name)), true);
    assert.equal(client.validName("Ж".repeat(name+1)), false);
    assert.equal(client.maskedEmail("пример@example.invalid"), "******@example.invalid");
    assert.equal(client.passwordChangeHint("current", "🙂".repeat(5)), "shortPassword");
    assert.equal(client.passwordChangeHint("я".repeat(37), "123456"), "longPassword");
    assert.equal(client.passwordChangeHint("current", "🙂".repeat(6)), "");
    assert.deepEqual(client.accountForm(false, "abc", "", "1", ""), { ready: true, hint: "" });
    assert.deepEqual(client.accountForm(true, "abc", "", "secret", " "), { ready: true, hint: "" });
    assert.equal(client.accountForm(true, "abc", "@", "secret", "a").hint, "invalidEmail");
    for (const [password, hint] of [["🙂".repeat(5), "shortPassword"], ["🙂".repeat(6), ""], ["я".repeat(37), "longPassword"]]) {
        assert.deepEqual(client.accountForm(true, "abc", "", password, "example"), { ready: !hint, hint });
        assert.equal(client.canResetPassword(password), !hint);
    }
    client.restore();
    await flush();
    assert.equal(updates.at(-1)[1].state, "out");
    assert.equal(requests.length, 0);
    await t.test("password recovery carries server cooldowns and distinguishes invalid proofs", async () => {
        for (const [state, seconds] of [["error", 9], ["done", 60]]) {
            client.requestPasswordReset("test@example.invalid");
            assert.equal(updates.at(-1)[1].state, "pending");
            await flush();
            const [event, data] = updates.at(-1);
            assert.equal(event, "accountAction");
            assert.equal(data.action, "requestPasswordReset");
            assert.equal(data.state, state);
            assert.equal(data.retryAfter, seconds);
        }
        client.confirmPasswordReset("test@example.invalid", "00000000", "new-password");
        await flush();
        assert.match(updates.at(-1)[1].message, /Адрес электронной почты или код/);
        client.resetPasswordWithRecoveryCode("tester", "abcd-efgh " + "A".repeat(18), "new-password");
        await flush();
        assert.match(updates.at(-1)[1].message, /Имя пользователя или код восстановления/);
        const sent = JSON.parse(new TextDecoder().decode(requests.at(-1).options.body));
        assert.equal(sent.recovery_code, "ABCDEFGH" + "A".repeat(18));
    });
    client.login("tester", "test-password");
    await flush();
    assert(updates.some(([event, data]) => event === "account" && data.state === "ready" && data.id === "7"));
    assert(requests.every(({url}) => url.origin === origin));
    assert.equal(requests.find(({url}) => url.pathname === "/users/7").options.headers.Authorization, "Bearer access");
    await t.test("web diagnostics default on over HTTPS, respect opt-outs and never print correlation IDs", async t => {
        const startRequest = requests.length;
        const secureOrigin = "https://127.0.0.1:8080";
        const original = Object.getOwnPropertyDescriptor(globalThis, "sessionStorage");
        const storage = new Map();
        Object.defineProperty(globalThis, "sessionStorage", {configurable: true, value: {
            getItem: key => storage.get(key) ?? null,
            setItem: (key, value) => storage.set(key, value),
            removeItem: key => storage.delete(key),
        }});
        t.after(() => {
            groupStorage.delete("driscord-telemetry:7");
            groupStorage.delete("driscord-media-telemetry:7");
            globalThis.location = new URL(origin);
            events.dispatchEvent(new Event("driscord-telemetry-changed"));
            if (original) Object.defineProperty(globalThis, "sessionStorage", original);
            else delete globalThis.sessionStorage;
            // Keep this test's second, simulated HTTPS origin out of the HTTP fixture.
            for (const {url} of requests.splice(startRequest)) assert.ok([origin, secureOrigin].includes(url.origin));
        });
        function traced({options}) {
            return Object.keys(options.headers).some(key => /^x-ya(trace|span)id$/i.test(key));
        }
        assert.equal(requests.some(traced), false);
        async function readAccount() {
            events.dispatchEvent(new Event("driscord-telemetry-changed"));
            const start = requests.length;
            client.action("accountSettings", "open", "");
            await flush();
            client.action("accountSettings", "close", "");
            assert.ok(requests.length > start);
            return requests.slice(start).some(traced);
        }
        assert.equal(await readAccount(), false);
        assert.equal(globalThis.driscordMediaTelemetry, undefined);
        globalThis.location = new URL(secureOrigin);
        const clearsBefore = cleared;
        assert.equal(await readAccount(), true);
        assert.equal(typeof globalThis.driscordMediaTelemetry, "function");
        events.dispatchEvent(new Event("driscord-telemetry-changed"));
        await flush();
        const grants = () => requests.filter(({url}) => url.pathname === "/users/me/telemetry-token");
        assert.equal(grants().length, 1);
        assert.equal(traced(grants()[0]), false);
        assert.equal(requests.some(({url}) => url.pathname === "/auth/refresh"), false);
        assert.equal(cleared, clearsBefore);
        assert.ok(storage.has("driscord-telemetry-queue:7"));
        storage.set("DRISCORD_API_DIAGNOSTICS", "0");
        assert.equal(await readAccount(), false);
        assert.equal(globalThis.driscordMediaTelemetry, undefined);
        assert.equal(storage.has("driscord-telemetry-queue:7"), false);
        storage.delete("DRISCORD_API_DIAGNOSTICS");
        groupStorage.set("driscord-telemetry:7", "false");
        groupStorage.set("driscord-media-telemetry:7", "false");
        assert.equal(await readAccount(), false);
        assert.equal(grants().length, 1);
        assert.equal(requests.at(-1).options.headers.Authorization, "Bearer access");
        assert.equal(globalThis.driscordMediaTelemetry, undefined);
        groupStorage.set("driscord-media-telemetry:7", "true");
        assert.equal(await readAccount(), false);
        const report = globalThis.driscordMediaTelemetry;
        const watch = {call:1, stream:2, event:"watch", source:"screen", direction:"in"};
        report(watch);
        events.dispatchEvent(new Event("driscord-telemetry-changed"));
        await flush();
        const [batch] = JSON.parse(storage.get("driscord-telemetry-queue:7"));
        assert.equal(batch.schema_version, 2);
        assert.deepEqual(batch.events, []);
        assert.equal(batch.media[0].sample.event, "watch");
        assert.equal(batch.media[0].sample.stream, 2);
        groupStorage.set("driscord-media-telemetry:7", "false");
        events.dispatchEvent(new Event("driscord-telemetry-changed"));
        assert.equal(globalThis.driscordMediaTelemetry, undefined);
        report(watch);
        assert.equal(storage.has("driscord-telemetry-queue:7"), false);
        assert.doesNotMatch(nativeOutput.join("\n"), /api\.(attempt|operation)|(?:trace|span|request)_id=|Bearer access/);
    });
    await t.test("Account observes Telegram, clears a server tag and respects email cooldowns", async () => {
        client.action("accountSettings", "open", "");
        await flush();
        const latest = type => updates.findLast(([event]) => event === type)?.[1];
        assert.equal(latest("telegram").username, "fixture_user");
        assert.deepEqual(latest("accountSettings").blocked, []);
        client.action("unlinkTelegram", "", "");
        await flush();
        assert.equal(latest("telegram"), null);
        for (const id of ["1","0"]) {
            client.action("accountTag",id,"");
            await flush();
            const call = requests.findLast(({url}) => url.pathname === "/users/me");
            assert.equal(call.options.method,"PATCH");
            assert.deepEqual(JSON.parse(new TextDecoder().decode(call.options.body)), {server_tag_server_id: Number(id)||null});
            assert.equal(latest("accountSettings").saving, false);
        }
        client.action("accountSettings", "close", "");
        for (const [state, seconds] of [["error",4],["done",16]]) {
            client.requestEmailChange("user@example.invalid", "current");
            await flush();
            const result = latest("accountAction");
            assert.equal(result.action, "requestEmailChange");
            assert.equal(result.state, state);
            assert.equal(result.retryAfter, seconds);
        }
    });
    // The access token callback is deferred through an Emscripten timer.
    // Wait for socket construction even when setImmediate runs first.
    let deadline;
    const gateway = await Promise.race([
        gatewayCreated,
        new Promise((_, reject) => {
            deadline = timer(() => reject(new Error("Gateway socket was not created")), 5000);
        }),
    ]).finally(() => clearTimeout(deadline));
    gateway.onopen();
    gateway.onmessage({data: JSON.stringify({
        type: "ready", self: {id: 7, username: "tester", display_name: null, avatar_url: null},
        servers: [serverSummary(),otherServer], presence: [], conversations: [
            {id: 42, user_ids: [7, 8, 9], name: "Group", last_message_id: 57, last_read_id: 13, version: 1},
            {id: 43, user_ids: [7, 8], peer_id: 8, last_message_id: 63, last_read_id: 0, version: 1},
        ],
    })});
    await flush();
    client.selectServer("1");
    gateway.onmessage({data: JSON.stringify({type: "server", server: serverDocument()})});
    await flush();
    const adminAction = (name, value = null, extra = {}) => client.action(
        "admin", name, JSON.stringify({server: "1", role: "", user: "", channel: "", value, ...extra}),
    );
    adminAction("describe");
    const latestUpdate = type => updates.findLast(([event]) => event === type)?.[1];
    assert.equal(latestUpdate("regions").regionsLoading, true);
    await flush();
    assert.deepEqual(latestUpdate("regions"), {
        regions: ["eu", "us"], regionsLoading: false, regionsAvailable: true,
    });
    adminAction("media", null, {channel: "2", region: "us"});
    await flush();
    assert.deepEqual(channelMediaRequests.at(-1), {voice_region: "us"});
    adminAction("media", {voice_bitrate: 96, stream_audio_bitrate: 192}, {channel: "2"});
    await flush();
    assert.deepEqual(channelMediaRequests.at(-1), {
        media: {voice_bitrate: 96, stream_audio_bitrate: 192},
    });
    assert.equal(Object.hasOwn(channelMediaRequests.at(-1), "voice_region"), false);
    const failedDeleteStart = updates.length;
    client.action("deleteChannel", "2", "");
    assert.equal(latestUpdate("channelDeletion").channelDeleting, true);
    await flush();
    assert.ok(updates.slice(failedDeleteStart).some(([event, data]) =>
        event === "channelDeletion" && data.channelDeleting,
    ));
    assert.equal(latestUpdate("channelDeletion").channelDeleting, false);
    assert.notEqual(latestUpdate("channelDeletion").channelDeleteError, "");
    deleteChannelPlan = "success";
    const successfulDeleteStart = updates.length;
    client.action("deleteChannel", "2", "");
    assert.equal(latestUpdate("channelDeletion").channelDeleting, true);
    await flush();
    assert.ok(updates.slice(successfulDeleteStart).some(([event, data]) =>
        event === "channelDeletion" && data.channelDeleting,
    ));
    assert.equal(latestUpdate("channelDeletion").channelDeleting, false);
    assert.equal(updates.some(([event, value]) => event === "channelDeleted" && value === "2"), true);
    await t.test("diagnostic reports use multipart upload, preserve errors and can retry", async () => {
        const previous = globalThis.driscordDiagnosticResult;
        globalThis.driscordDiagnosticResult = (...args) => diagnosticResults.push(args);
        t.after(() => {
            diagnosticPlan = null;
            if (previous === undefined) delete globalThis.driscordDiagnosticResult;
            else globalThis.driscordDiagnosticResult = previous;
        });
        const archive = Uint8Array.from([0x50,0x4b,0x05,0x06,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]);
        const encoded = Buffer.from(archive).toString("base64");
        const description = "The audio stopped";
        const submit = async plan => {
            const resultIndex = diagnosticResults.length;
            const wireIndex = diagnosticWire.length;
            diagnosticPlan = plan;
            client.action("diagnosticReport",description,encoded);
            for (let count=0;count<100 && diagnosticResults.length===resultIndex;count++) await flush();
            assert.equal(diagnosticResults.length,resultIndex+1,"report completion callback");
            return {result:diagnosticResults.at(-1),wire:diagnosticWire.slice(wireIndex)};
        };

        const rejected413 = await submit({fail:"upload",status:413,code:"log_report_too_large",message:"Too large"});
        assert.deepEqual(rejected413.result,[false,"log_report_too_large","Too large",413,"refused"]);
        assert.equal(rejected413.wire.some(item=>item.kind==="dm"),false);

        const retry = await submit({});
        assert.equal(retry.result[0],true);
        assert.equal(retry.wire.filter(item=>item.kind==="search").length,1);
        assert.equal(retry.wire.filter(item=>item.kind==="upload").length,1);
        assert.equal(retry.wire.filter(item=>item.kind==="dm").length,1);
        const searchRequest = retry.wire.find(item=>item.kind==="search");
        assert.equal(searchRequest.url.origin,origin);
        assert.equal(searchRequest.url.pathname,"/users/search");
        assert.equal(searchRequest.options.method,"POST");
        assert.deepEqual(searchRequest.body,{query:"admin",limit:100});
        const upload = retry.wire.find(item=>item.kind==="upload");
        assert.equal(upload.url.origin,origin);
        assert.equal(upload.url.pathname,"/users/me/log-reports");
        assert.equal(upload.options.method,"POST");
        assert.ok(upload.options.body instanceof FormData);
        assert.equal(upload.options.headers["Content-Type"],undefined);
        assert.equal(upload.filename,"driscord-logs.zip");
        assert.equal(upload.mime,"application/zip");
        assert.deepEqual(upload.bytes,archive);
        const dm = retry.wire.find(item=>item.kind==="dm");
        assert.equal(dm.url.origin,origin);
        assert.equal(dm.url.pathname,"/users/9/dm/messages");
        assert.equal(dm.options.method,"POST");
        assert.deepEqual(dm.body,{content:description,attachment_ids:[44]});

        const rejected429 = await submit({fail:"upload",status:429,code:"rate_limited",message:"Wait"});
        assert.deepEqual(rejected429.result,[false,"rate_limited","Wait",429,"refused"]);
        assert.equal(rejected429.wire.some(item=>item.kind==="dm"),false);

        const refused403 = await submit({fail:"dm",status:403,code:"direct_message_refused",message:"Blocked"});
        assert.deepEqual(refused403.result,[false,"direct_message_refused","Blocked",403,"forbidden"]);
        assert.equal(refused403.wire.filter(item=>item.kind==="dm").length,1);

        const offline = await submit({fail:"network-upload"});
        assert.equal(offline.result[0],false);
        assert.equal(offline.result[3],0);
        assert.equal(offline.result[4],"offline");
        assert.equal(offline.wire.some(item=>item.kind==="dm"),false);

        const missingAdmin = await submit({admin:false});
        assert.deepEqual(missingAdmin.result.slice(0,2),[false,"log_report_admin_missing"]);
        assert.equal(missingAdmin.wire.filter(item=>item.kind==="upload").length,0);
        assert.equal(missingAdmin.wire.filter(item=>item.kind==="dm").length,0);
        assert.ok(requests.every(({url})=>url.origin===origin));
    });
    await t.test("GIF multipart keeps the file intact and retries only a rejected unknown length", async t => {
        const original = Object.getOwnPropertyDescriptor(globalThis,"isSecureContext");
        Object.defineProperty(globalThis,"isSecureContext",{value:true,configurable:true});
        t.after(() => {
            if (original) Object.defineProperty(globalThis,"isSecureContext",original);
            else delete globalThis.isSecureContext;
        });
        t.mock.method(performance,"getEntriesByType",() => [{nextHopProtocol:"h2"}]);
        const uploads = [];
        const blob = new Blob([new Uint8Array(10003).fill(42)],{type:"image/gif"});
        client.files = new Map([["file:gif:1",blob]]);
        const state = () => updates.findLast(([name]) => name === "gifUpload")?.[1].state;
        const fetchOther = globalThis.fetch;
        t.mock.method(globalThis,"fetch",async (url,options) => {
            if (url.pathname !== "/users/me/gifs" || options.method !== "POST") return fetchOther(url,options);
            const streamed = options.body instanceof ReadableStream;
            const form = streamed ? await new Response(options.body,{headers:options.headers}).formData() : options.body;
            const data = await form.get("file").arrayBuffer();
            uploads.push({streamed, data, options});
            return new Response(null,{status:streamed ? 411 : 415});
        });
        assert.equal(client.uploadGif("file:1","demo.gif",blob.size),false);
        assert.equal(client.uploadGif("file:gif:1","demo.txt",blob.size),false);
        assert.equal(state(),"unsupported");
        for (const count of [2,3]) {
            assert.equal(client.uploadGif("file:gif:1","demo.gif",blob.size),true);
            assert.equal(client.uploadGif("file:gif:1","again.gif",blob.size),false);
            for (let i=0; i<100 && state()==="uploading"; ++i) await flush();
            assert.equal(state(),"unsupported");
            assert.equal(uploads.length,count);
        }
        assert.deepEqual(uploads.map(call => call.streamed),[true,false,false]);
        for (const {data,options} of uploads) {
            assert.equal(options.credentials,"omit");
            assert.equal(options.redirect,"error");
            assert.deepEqual(data,await blob.arrayBuffer());
        }
        assert.ok(updates.some(([event,data]) => event==="gifUpload" && data.state==="uploading" && data.progress===1));
        client.files.clear();
    });
    const requestCount = requests.length;
    const link = "https://example.org@actual.example.com/path";
    client.action("link", "", link);
    client.action("link", "", "javascript:void(0)");
    assert.deepEqual(updates.filter(([type]) => type === "link"), [
        ["link", {host:"actual.example.com", url:link}],
    ]);
    client.action("poke", "7", "");
    assert.deepEqual(updates.at(-1), ["pokeResult", false]);
    assert.equal(requests.length, requestCount);
    const lastUpdate = name => updates.findLast(([type]) => type === name)?.[1];
    const group = lastUpdate("directs").find(item => item.id === "group:42");
    assert.equal(group.groupName, "Group");
    assert.equal(group.groupSaving, false);
    assert.equal(group.members.length, 3);
    // Clear is a device-local cutoff for group conversations. A failed
    // request must leave the previous cutoff intact and allow a retry.
    client.action("clearGroupHistory", "43", "");
    client.action("clearGroupHistory", "99", "");
    await flush();
    assert.equal(requests.length, requestCount);
    client.action("clearGroupHistory", "42", "");
    assert.deepEqual(lastUpdate("groupHistory"), {clearing: true, failed: false});
    client.action("clearGroupHistory", "42", "");
    await flush();
    assert.equal(groupReads, 1);
    const failedHistory = lastUpdate("groupHistory");
    assert.equal(failedHistory.clearing,false);
    assert.equal(failedHistory.failed,true);
    assert.match(failedHistory.message,/^Не удалось очистить историю\. Попробуйте ещё раз\./);
    assert.equal(groupStorage.get("driscord-cleared-groups-7"), '{"33":"31"}');
    client.action("clearGroupHistory", "42", "");
    await flush();
    assert.equal(groupReads, 2);
    assert.deepEqual(lastUpdate("groupHistory"), {clearing: false, failed: false});
    assert.deepEqual(JSON.parse(groupStorage.get("driscord-cleared-groups-7")), {33:"31", 42:"57"});
    assert.equal(groupStorage.size, 1);
    client.action("inviteCard", "Test0000", "");
    await flush();
    assert.deepEqual(lastUpdate("inviteCards"), [{
        code:"Test0000", state:"ready", name:"Demo", description:"Team", avatar:"/servers/1/avatar/test",
        accent:"#123456", profileEffect:"stars", profileFrame:"tech", displayNameFont:"serif",
        greeting:"Hello", cover:"/invites/Test0000/cover/abc", members:5, online:2,
    }]);
    client.action("inviteCard", "Test0000", "");
    await flush();
    assert.equal(requests.filter(({url}) => url.pathname === "/invites/Test0000/preview").length, 1);

    for (const [code, problem] of [["Bad00000","invalid"], ["Expired1","expired"], ["Used0001","exhausted"], ["Service1","unavailable"]]) {
        client.action("previewInvite", "", code);
        assert.equal(lastUpdate("invitePreview").loading, true);
        await flush();
        assert.deepEqual(lastUpdate("invitePreview"), {loading:false, problem});
    }
    client.action("previewInvite", "", "Test0000");
    await flush();
    assert.equal(lastUpdate("invitePreview").name, "Demo");
    assert.equal(lastUpdate("invitePreview").problem, undefined);
    client.action("previewInvite", "", "");
    assert.deepEqual(lastUpdate("invitePreview"), {loading:false});
    const beforeCall = requests.length;
    const sent = () => requests.slice(beforeCall).filter(({url,options}) => url.pathname.endsWith("/dm/messages") && options.method === "POST");
    client.action("inviteToCall", "9", "");
    assert.equal(sent().length, 0);
    client.join("1", "2");
    await flush();
    assert.equal(joins.length, 1);
    for (const [id,start,end] of [["bogus",0,15],["7",0,524288],["7",0.5,2],["7",-1,3],["7",0,32]]) {
        const bytes = await new Promise(done => client.mediaRange(id, start, end, done));
        assert.equal(bytes, null);
    }
    assert.ok(!requests.some(({options}) => options.headers?.Range));
    const { request, report } = joins[0];
    assert.equal(request.options.microphone, false);
    assert.equal(request.options.voiceMode, "muted");
    assert.deepEqual(request.options.localScreenPreviewLimits, { width:1280, height:720 });
    assert.deepEqual(request.options.screenPreviewLimits, { width:960, height:540, fps:15, leaseMs:3000 });
    report(request.generation, { connection: "connected" });
    assert.equal(lastUpdate("voice").state, "connected");
    assert.equal(lastUpdate("activity").voiceReady, true);

    // The test server has no soundboard route. A failed refresh must still release the controls.
    const soundStart = updates.length;
    client.action("sounds", "", "");
    assert.equal(lastUpdate("sounds").busy, true);
    await flush();
    const soundEvents = updates.slice(soundStart).filter(([type]) => type === "sounds");
    assert.deepEqual(soundEvents.map(([, state]) => state.busy), [true, false]);
    assert.deepEqual(lastUpdate("sounds").sounds, []);
    assert.ok(updates.slice(soundStart).some(([type, error]) => type === "soundError" && error.length > 0));

    const availableActivity = (app_id, audio) => ({
        activity_id:"instance-" + app_id, app_id, app_name:app_id, participant_count:1,
        participant_user_ids:[9], preview:{title:app_id, audio},
    });
    const running = [availableActivity("music", true), availableActivity("video", true),
        availableActivity("board", false)];
    const publishActivities = (channel, activities) => gateway.onmessage({data:JSON.stringify({
        type:"activity_update", server_id:1, channel_id:channel, activity:activities[0] ?? null, activities,
    })});
    const listeners = () => lastUpdate("activity").background.map(item => item.appId).sort();
    const activityJoins = () => requests.filter(({url,options}) =>
        url.pathname.endsWith("/activities") && options.method === "POST")
        .map(({options}) => JSON.parse(new TextDecoder().decode(options.body)));
    publishActivities(2, running);
    await flush();
    assert.deepEqual(lastUpdate("activity").sessions.find(item => item.appId === "music").participantIds, ["9"]);
    assert.deepEqual(activityJoins(), []);
    client.action("rooms:activity.autoListen", "", "true");
    await flush();
    assert.deepEqual(listeners(), ["music", "video"]);
    for (const join of activityJoins()) {
        assert.equal(join.listener, true);
        assert.equal(join.expected_activity_id, "instance-" + join.app_id);
    }
    publishActivities(2, running);
    publishActivities(3, [availableActivity("elsewhere", true)]);
    await flush();
    assert.equal(activityJoins().length, 2);
    client.action("rooms:activity.join", "music", "");
    await flush();
    assert.equal(lastUpdate("activity").launch.appId, "music");
    assert.deepEqual(listeners(), ["video"]);
    client.action("rooms:activity.join", "video", "");
    await flush();
    assert.equal(lastUpdate("activity").launch.appId, "video");
    assert.deepEqual(listeners(), ["music"]);
    client.action("rooms:activity.join", "music", "");
    await flush();
    assert.equal(lastUpdate("activity").launch.appId, "music");
    assert.equal(activityJoins().length, 4);
    assert.deepEqual(activityJoins().map(join => join.listener), [true, true, false, false]);
    assert.ok(!requests.some(({url,options}) => url.pathname.includes("/activities/") && options.method === "DELETE"));
    client.action("rooms:activity.leave", "", "");
    await flush();
    client.action("rooms:activity.join", "video", "");
    await flush();
    client.action("rooms:activity.leave", "", "");
    await flush();
    publishActivities(2, [running[0]]);
    await flush();
    assert.deepEqual(listeners(), ["music"]);
    client.action("rooms:activity.autoListen", "", "false");
    await flush();
    assert.deepEqual(listeners(), []);
    client.action("direct", "8", "");
    await flush();
    await t.test("forward bridge maps direct, group and channel destinations and allows retry", async () => {
        const results = () => updates.filter(([type]) => type === "forwardResult").map(([, value]) => value);
        const firstResult = results().length;
        forwardPlan = "forbidden";
        client.action("forward", "63,64", "dm:9");
        await flush();
        assert.deepEqual(results().slice(firstResult), [false]);
        assert.deepEqual(forwardWire.at(-1).body, {
            source: {user_id:8}, destination: {user_id:9}, message_ids:[63,64],
        });

        forwardPlan = "success";
        for (const [destination, expected] of [
            ["dm:9", {user_id:9}],
            ["group:42", {conversation_id:42}],
            ["2", {server_id:1,channel_id:2}],
        ]) {
            const before = results().length;
            client.action("forward", "64,63", destination);
            await flush();
            assert.deepEqual(results().slice(before), [true]);
            const request = forwardWire.at(-1);
            assert.equal(request.url.pathname, "/users/me/messages/forward");
            assert.equal(request.options.method, "POST");
            assert.deepEqual(request.body, {
                source: {user_id:8}, destination: expected, message_ids:[63,64],
            });
        }
    });
    const links = lastUpdate("messages").messages.map(message => message.channelLink);
    assert.deepEqual(links.find(link => link?.serverId === "1"),
        {serverId:"1",channelId:"2",roomId:0,floor:0});
    assert.deepEqual(lastUpdate("channelCards"), [{
        serverId:"1",channelId:"2",avatar:"",serverName:"Fixture server",kind:"voice",channelName:"Voice",
        count:0,faces:[],
    }, {
        serverId:"42",channelId:"14",avatar:"",serverName:"Another server",kind:"voice",channelName:"Lounge",
        count:0,faces:[],
    }]);
    assert.equal(requests.filter(({url}) => url.pathname === "/servers/42").length, 1);
    // Opening the same channel from two devices still represents one person on the card.
    const peer = {id:8, username:"peer", display_name:null, avatar_url:null};
    const devices = ["device-a","device-b"].map(id => ({id, user:peer, voice:"active", publishing:[]}));
    gateway.onmessage({data:JSON.stringify({type:"presence",room:{
        server_id:1,channel_id:2,elapsed_ms:12000,peers:devices,
    }})});
    await flush();
    assert.equal(lastUpdate("channelCards")[0].count, 1);
    assert.equal(lastUpdate("channelCards")[0].faces.length, 1);
    const ready = {channel:"dm:8", access:"ready", sending:false, cooling:false};
    assert.deepEqual(lastUpdate("messages").writing, {...ready,access:"blocked"});
    client.action("unblock", "8", "");
    await flush();
    assert.deepEqual(lastUpdate("writing"), ready);
    client.action("inviteToCall", "7", "");
    client.action("inviteToCall", "9", "");
    await flush();
    assert.equal(sent().length, 1);
    assert.equal(sent()[0].url.pathname, "/users/9/dm/messages");
    assert.equal(JSON.parse(new TextDecoder().decode(sent()[0].options.body)).content, origin + "/servers/1/channels/2");
    await t.test("only this editor's send can mark it refused, and a retry enters cooldown", async () => {
        assert.equal(lastUpdate("refused"), undefined);
        client.send("refused", true);
        await flush();
        assert.equal(lastUpdate("refused"), "dm:8");
        assert.deepEqual(lastUpdate("writing"), ready);
        client.send("again", true);
        assert.deepEqual(lastUpdate("writing"), {...ready, sending:true});
        await flush();
        assert.equal(lastUpdate("sent"), "dm:8");
        assert.deepEqual(lastUpdate("writing"), {...ready, cooling:true});
    });
    client.leave();
    assert.equal(lastUpdate("voice").state, "off");
    assert.equal(lastUpdate("activity").voiceReady, false);
    const count = updates.length;
    report(request.generation, { connection: "connected" });
    assert.equal(updates.length, count);
    client.joinSpace("1", "4", "3", 5);
    await flush();
    assert.equal(joins.at(-1).request.access.token, "space");
    assert.equal(lastUpdate("voice").channel, "4");
    assert(!requests.some(({url}) => url.pathname === "/servers/1/channels/4/livekit-token"));
    client.join("1", "2");
    await flush();
    assert.equal(joins.at(-1).request.access.token, "room");
    client.leave();
    assert.equal(client.suspendAccount(), true);
    await flush();
    assert.equal(lastUpdate("account").state, "out");
    assert.equal(client.suspendAccount(), false);
    assert.equal(cleared, 0);
    assert.equal(requests.some(({url}) => url.pathname === "/auth/logout"), false);
    client.login("tester", "secret");
    await flush();
    assert.equal(lastUpdate("account").state, "ready");
    client.logout();
    await flush();
    assert.equal(cleared, 1);
    assert.equal(updates.filter(([type]) => type === "account").at(-1)[1].state, "out");
});

test("only user scrolling defers mobile autoplay through the end of a flick", async t => {
    const tick = mockClock(t);
    const {mountMediaMotion} = await importTypeScript("./chat/media-motion.ts");
    const query = {matches:true};
    const view = Object.assign(new EventTarget(),{ownerDocument:{defaultView:{matchMedia:()=>query}}});
    const touch = (type,x,y) => view.dispatchEvent(Object.assign(new Event(type),{touches:[{clientX:x,clientY:y}]}));
    let resumes = 0;
    const motion = mountMediaMotion(view,"mobile",()=>resumes++);

    view.dispatchEvent(new Event("scroll"));
    touch("touchstart",5,15);
    touch("touchmove",90,18);
    assert.equal(motion.active,false);
    touch("touchmove",7,90);
    assert.equal(motion.active,true);
    view.dispatchEvent(new Event("touchend"));
    tick(80);
    view.dispatchEvent(new Event("scroll"));
    tick(119);
    assert.equal(resumes,0);
    tick(1);
    assert.equal(resumes,1);
    assert.equal(motion.active,false);

    view.dispatchEvent(new Event("wheel"));
    assert.equal(motion.active,true);
    motion.reset();
    tick(120);
    assert.equal(resumes,1);
    query.matches = false;
    view.dispatchEvent(new Event("wheel"));
    tick(120);
    assert.equal(resumes,1);
});

test("call backdrop uses pre-feathered radial glow without live blur and pauses or hides behind active video", async () => {
    const appCss = readFileSync(new URL("./app.css", import.meta.url), "utf8");
    const mediaCss = readFileSync(new URL("./media-settings.css", import.meta.url), "utf8");
    const glowBlock = appCss.match(/:is\(#call-backdrop,#auth\)::before,\s*:is\(#call-backdrop,#auth\)::after\s*\{([^}]+)\}/)?.[1];
    assert.ok(glowBlock, "expected shared backdrop glow rule");
    assert.match(glowBlock, /width:\s*var\(--glow-size\)/);
    assert.match(file("app.css").toString(), /--glow-size:288px/);
    assert.match(glowBlock, /radial-gradient\(/);
    assert.doesNotMatch(glowBlock, /filter\s*:|blur\(/);
    assert.match(appCss, /#call-backdrop\.stream-focused::before[\s\S]*?animation-play-state:\s*paused/);
    assert.match(appCss, /#call-backdrop\.stage-fullscreen::before[\s\S]*?display:\s*none/);

    assert.match(mediaCss, /#videos figure\.media-tile\.expanded\.has-frame\[data-source="screen_share"\]:not\(\.zoomed\)\s*\{\s*border-radius:\s*0\s*!important;\s*overflow:\s*visible\s*!important;\s*\}/);
    assert.match(mediaCss, /#call-stage:fullscreen #videos figure\.media-tile\.expanded\.has-frame:not\(\.zoomed\)\s*\{\s*overflow:\s*visible\s*!important;\s*\}/);
    assert.doesNotMatch(mediaCss, /#call-stage :is\(\.media-tile,\.media-participant-tile\)::before/);
    assert.match(mediaCss, /#call-stage \[data-source="screen_share"\] > \.media-speaking-glow\s*\{\s*display:\s*none;\s*\}/);
    assert.match(mediaCss, /#call-stage \.media-speaking-glow\s*\{[^}]*visibility:\s*hidden/);
    assert.match(mediaCss, /#call-stage :is\(\.media-tile,\.media-participant-tile\)::after\s*\{[^}]*visibility:\s*hidden/);

    const {focusedVideo, syncBackdropVideo} = await importTypeScript("./calls/tile.ts");
    const tracks = [
        {sid:"s1", identity:"alice", source:"screen_share"},
        {sid:"c1", identity:"bob", source:"camera"},
    ];
    const makeTile = ({identity, source, sid}) => ({
        dataset:{identity, source},
        querySelector: selector => selector === "video" && sid ? {dataset:{trackSid:sid}} : null,
    });
    assert.equal(focusedVideo(undefined, tracks), false);
    assert.equal(focusedVideo(makeTile(tracks[0]), tracks), true);
    assert.equal(focusedVideo(makeTile(tracks[1]), tracks), true);
    assert.equal(focusedVideo(makeTile({identity:"alice", source:"screen_share"}), tracks), false);
    assert.equal(focusedVideo(makeTile({identity:"bob", source:"participant", sid:"c1"}), tracks), false);

    const classes = new Set();
    const backdrop = {
        classList: {
            toggle(name, force) { force ? classes.add(name) : classes.delete(name); },
        },
    };
    syncBackdropVideo(backdrop, true, false, false);
    assert.deepEqual([...classes].sort(), ["stream-focused"]);
    syncBackdropVideo(backdrop, false, true, false);
    assert.deepEqual([...classes].sort(), ["stage-fullscreen", "stream-focused"]);
    syncBackdropVideo(backdrop, true, true, true);
    assert.deepEqual([...classes], []);
    syncBackdropVideo(backdrop, false, false, false);
    assert.deepEqual([...classes], []);
});

test("layout viewport reporting and zoom paint reuse computed slots without forcing reflow", async () => {
    const {tileViewport, streamZoom} = await importTypeScript("./calls/stream-zoom.ts");
    const view = {devicePixelRatio:1.5, screen:{width:1280, height:720}};
    let layoutReads = 0;
    const tile = {
        get clientWidth() { ++layoutReads; return 320; },
        get clientHeight() { ++layoutReads; return 180; },
        ownerDocument: {defaultView: view},
    };

    assert.deepEqual(tileViewport(tile, true, 1, false, {width:161, height:90}), {width:242, height:135});
    assert.deepEqual(tileViewport(tile, true, 3, true, {width:640, height:360}), {width:2880, height:1620});
    assert.deepEqual(tileViewport(tile, false, 1, true), {width:0, height:0});
    assert.equal(layoutReads, 0);

    assert.deepEqual(tileViewport(tile, true, 1, false), {width:480, height:270});
    assert.equal(layoutReads, 2);

    let zoomReads = 0;
    const pill = {};
    const card = Object.assign(new EventTarget(), {
        ownerDocument: {createElement: () => pill},
        append() {},
        setPointerCapture() {},
        classList: {contains: () => true, toggle() {}},
        closest: () => null,
        getBoundingClientRect: () => ({left:0, top:0, width:320, height:180}),
    });
    Object.defineProperties(card, {
        clientWidth: { get() { ++zoomReads; return 320; } },
        clientHeight: { get() { ++zoomReads; return 180; } },
    });
    const video = Object.assign(new EventTarget(), {videoWidth:640, videoHeight:360, style:{transform:""}});
    const zoom = streamZoom(card, video, () => {});
    zoom.paint(640, 360);
    assert.equal(zoomReads, 0);
    assert.equal(video.style.transform, "");
    video.dispatchEvent(new Event("resize"));
    assert.equal(zoomReads, 2);
});

let cachedStagedDriscordWebUrl;
function stagedDriscordWebDataUrl() {
    if (cachedStagedDriscordWebUrl) return cachedStagedDriscordWebUrl;
    const driscordWebFileUrl = pathToFileURL(resolve(runtime, "driscord_web.js")).href;
    // Inline as a data: ESM module so Node 18 imports it as ESM without needing a runtime package.json,
    // while preserving file:// resolution for driscord_web.wasm.
    const source = file("driscord_web.js").toString("utf8").replaceAll(
        "import.meta.url",
        JSON.stringify(driscordWebFileUrl),
    );
    cachedStagedDriscordWebUrl = "data:text/javascript;base64," + Buffer.from(source).toString("base64");
    return cachedStagedDriscordWebUrl;
}

let cachedStagedAppBundle;
function stagedAppBundle() {
    if (cachedStagedAppBundle) return cachedStagedAppBundle;
    const built = loadEsbuild().buildSync({
        absWorkingDir: runtime,
        entryPoints: ["app.js"],
        bundle: true,
        write: false,
        format: "esm",
        platform: "browser",
        logLevel: "silent",
        external: ["./driscord_web.js"],
    });
    cachedStagedAppBundle = built.outputFiles[0].text.replace(
        /(["'])\.\/driscord_web\.js\1/g,
        JSON.stringify(stagedDriscordWebDataUrl()),
    );
    return cachedStagedAppBundle;
}

let cachedEnglishSource;
function stagedEnglishSource() {
    if (cachedEnglishSource === undefined) cachedEnglishSource = file("english.js").toString("utf8");
    return cachedEnglishSource;
}

function createTestDom(html, lang = "ru") {
    const voidTags = new Set([
        "area", "base", "br", "col", "embed", "hr", "img", "input", "link",
        "meta", "param", "source", "track", "wbr", "path", "circle", "rect",
        "line", "polygon", "polyline", "use",
    ]);
    const decodeEntities = value => value
        .replaceAll("&amp;", "&")
        .replaceAll("&lt;", "<")
        .replaceAll("&gt;", ">")
        .replaceAll("&quot;", '"')
        .replaceAll("&#39;", "'");
    const camelToKebab = key => key.replace(/[A-Z]/g, ch => "-" + ch.toLowerCase());
    const kebabToCamel = key => key.replace(/-([a-z])/g, (_, ch) => ch.toUpperCase());

    class Node extends EventTarget {
        constructor(nodeType, ownerDocument) {
            super();
            this.nodeType = nodeType;
            this.ownerDocument = ownerDocument;
            this.parentNode = null;
            this.childNodes = [];
        }
        get parentElement() { return this.parentNode?.nodeType === 1 ? this.parentNode : null; }
        get firstChild() { return this.childNodes[0] ?? null; }
        get lastChild() { return this.childNodes.at(-1) ?? null; }
        get isConnected() {
            let current = this;
            while (current) {
                if (current === this.ownerDocument) return true;
                current = current.parentNode;
            }
            return false;
        }
        get nextSibling() {
            if (!this.parentNode) return null;
            const index = this.parentNode.childNodes.indexOf(this);
            return index >= 0 ? (this.parentNode.childNodes[index + 1] ?? null) : null;
        }
        get previousSibling() {
            if (!this.parentNode) return null;
            const index = this.parentNode.childNodes.indexOf(this);
            return index > 0 ? this.parentNode.childNodes[index - 1] : null;
        }
        get nextElementSibling() {
            let next = this.nextSibling;
            while (next && next.nodeType !== 1) next = next.nextSibling;
            return next ?? null;
        }
        get previousElementSibling() {
            let prev = this.previousSibling;
            while (prev && prev.nodeType !== 1) prev = prev.previousSibling;
            return prev ?? null;
        }
        contains(other) {
            let current = other;
            while (current) {
                if (current === this) return true;
                current = current.parentNode;
            }
            return false;
        }
        appendChild(child) {
            if (child.nodeType === 11) {
                for (const item of [...child.childNodes]) this.appendChild(item);
                return child;
            }
            if (child.parentNode) child.parentNode.removeChild(child);
            child.parentNode = this;
            this.childNodes.push(child);
            return child;
        }
        insertBefore(child, reference) {
            if (!reference) return this.appendChild(child);
            if (child.nodeType === 11) {
                for (const item of [...child.childNodes]) this.insertBefore(item, reference);
                return child;
            }
            if (child.parentNode) child.parentNode.removeChild(child);
            const index = this.childNodes.indexOf(reference);
            if (index < 0) return this.appendChild(child);
            child.parentNode = this;
            this.childNodes.splice(index, 0, child);
            return child;
        }
        removeChild(child) {
            const index = this.childNodes.indexOf(child);
            if (index >= 0) {
                this.childNodes.splice(index, 1);
                child.parentNode = null;
            }
            return child;
        }
        remove() { this.parentNode?.removeChild(this); }
        before(...nodes) {
            if (!this.parentNode) return;
            for (const item of nodes) this.parentNode.insertBefore(toNode(item, this.ownerDocument), this);
        }
        after(...nodes) {
            if (!this.parentNode) return;
            const ref = this.nextSibling;
            for (const item of nodes) this.parentNode.insertBefore(toNode(item, this.ownerDocument), ref);
        }
        replaceWith(...nodes) {
            if (!this.parentNode) return;
            const parent = this.parentNode;
            const ref = this.nextSibling;
            parent.removeChild(this);
            for (const item of nodes) parent.insertBefore(toNode(item, this.ownerDocument), ref);
        }
        append(...nodes) {
            for (const item of nodes) this.appendChild(toNode(item, this.ownerDocument));
        }
        prepend(...nodes) {
            const ref = this.firstChild;
            for (const item of nodes) this.insertBefore(toNode(item, this.ownerDocument), ref);
        }
        replaceChildren(...nodes) {
            for (const child of [...this.childNodes]) this.removeChild(child);
            this.append(...nodes);
        }
    }

    class TextNode extends Node {
        constructor(value, ownerDocument) {
            super(3, ownerDocument);
            this.nodeValue = String(value);
        }
        get textContent() { return this.nodeValue; }
        set textContent(value) { this.nodeValue = String(value ?? ""); }
        cloneNode() { return new TextNode(this.nodeValue, this.ownerDocument); }
    }

    class DocumentFragment extends Node {
        constructor(ownerDocument) { super(11, ownerDocument); }
        get children() { return this.childNodes.filter(child => child.nodeType === 1); }
        get childElementCount() { return this.children.length; }
        get firstElementChild() { return this.children[0] ?? null; }
        get lastElementChild() { return this.children.at(-1) ?? null; }
        cloneNode(deep = false) {
            const copy = new DocumentFragment(this.ownerDocument);
            if (deep) for (const child of this.childNodes) copy.appendChild(child.cloneNode(true));
            return copy;
        }
    }

    function toNode(value, ownerDocument) {
        return value instanceof Node ? value : new TextNode(String(value ?? ""), ownerDocument);
    }

    function splitTopLevel(text, separator) {
        const parts = [];
        let depth = 0, quote = "", start = 0;
        for (let i = 0; i < text.length; ++i) {
            const ch = text[i];
            if (quote) { if (ch === quote) quote = ""; continue; }
            if (ch === '"' || ch === "'") { quote = ch; continue; }
            if (ch === "(" || ch === "[") depth++;
            else if (ch === ")" || ch === "]") depth--;
            else if (depth === 0 && ch === separator) {
                parts.push(text.slice(start, i).trim());
                start = i + 1;
            }
        }
        parts.push(text.slice(start).trim());
        return parts.filter(Boolean);
    }

    function tokenizeCompound(compound) {
        const tokens = [];
        let i = 0;
        while (i < compound.length) {
            const ch = compound[i];
            if (ch === "#") {
                let j = i + 1;
                while (j < compound.length && /[\w-]/.test(compound[j])) j++;
                tokens.push({ kind: "id", value: compound.slice(i + 1, j) });
                i = j;
            } else if (ch === ".") {
                let j = i + 1;
                while (j < compound.length && /[\w-]/.test(compound[j])) j++;
                tokens.push({ kind: "class", value: compound.slice(i + 1, j) });
                i = j;
            } else if (ch === "[") {
                let j = i + 1, quote = "";
                while (j < compound.length && (quote || compound[j] !== "]")) {
                    if (quote) { if (compound[j] === quote) quote = ""; }
                    else if (compound[j] === '"' || compound[j] === "'") quote = compound[j];
                    j++;
                }
                const body = compound.slice(i + 1, j).trim();
                const eq = body.indexOf("=");
                if (eq < 0) tokens.push({ kind: "attr", name: body.toLowerCase(), value: null });
                else {
                    const name = body.slice(0, eq).trim().toLowerCase();
                    const raw = body.slice(eq + 1).trim();
                    const value = (raw.startsWith('"') && raw.endsWith('"')) || (raw.startsWith("'") && raw.endsWith("'"))
                        ? raw.slice(1, -1) : raw;
                    tokens.push({ kind: "attr", name, value });
                }
                i = j + 1;
            } else if (ch === ":") {
                let j = i + 1;
                while (j < compound.length && /[\w-]/.test(compound[j])) j++;
                const name = compound.slice(i + 1, j).toLowerCase();
                let arg = null;
                if (compound[j] === "(") {
                    let depth = 1, k = j + 1;
                    while (k < compound.length && depth > 0) {
                        if (compound[k] === "(") depth++;
                        else if (compound[k] === ")") depth--;
                        k++;
                    }
                    arg = compound.slice(j + 1, k - 1).trim();
                    j = k;
                }
                tokens.push({ kind: "pseudo", name, arg });
                i = j;
            } else if (ch === "*") {
                tokens.push({ kind: "any" });
                i++;
            } else {
                let j = i;
                while (j < compound.length && /[\w-]/.test(compound[j])) j++;
                if (j === i) { i++; continue; }
                tokens.push({ kind: "tag", value: compound.slice(i, j).toLowerCase() });
                i = j;
            }
        }
        return tokens;
    }

    function matchesCompound(element, compound, scopeRoot) {
        if (!element || element.nodeType !== 1) return false;
        for (const token of tokenizeCompound(compound)) {
            if (token.kind === "any") continue;
            if (token.kind === "tag" && element.localName !== token.value) return false;
            if (token.kind === "id" && element.id !== token.value) return false;
            if (token.kind === "class" && !element.classList.contains(token.value)) return false;
            if (token.kind === "attr") {
                if (!element.hasAttribute(token.name)) return false;
                if (token.value !== null && element.getAttribute(token.name) !== token.value) return false;
            }
            if (token.kind === "pseudo") {
                if (token.name === "scope") { if (element !== scopeRoot) return false; }
                else if (token.name === "popover-open") { if (!element._popoverOpen) return false; }
                else if (token.name === "focus-visible") { if (element.ownerDocument.activeElement !== element) return false; }
                else if (token.name === "enabled") { if (element.disabled) return false; }
                else if (token.name === "disabled") { if (!element.disabled) return false; }
                else if (token.name === "first-child") {
                    const siblings = element.parentElement?.children ?? [];
                    if (siblings[0] !== element) return false;
                } else if (token.name === "not") {
                    if (matchesSelector(element, token.arg, scopeRoot)) return false;
                } else if (token.name === "is") {
                    if (!matchesSelector(element, token.arg, scopeRoot)) return false;
                }
            }
        }
        return true;
    }

    function parseComplexSelector(selector) {
        const steps = [];
        let i = 0;
        let combinator = null;
        while (i < selector.length) {
            while (i < selector.length && /\s/.test(selector[i])) i++;
            if (i >= selector.length) break;
            if (selector[i] === ">") {
                combinator = ">";
                i++;
                while (i < selector.length && /\s/.test(selector[i])) i++;
            }
            let start = i, depth = 0, quote = "";
            while (i < selector.length) {
                const ch = selector[i];
                if (quote) { if (ch === quote) quote = ""; i++; continue; }
                if (ch === '"' || ch === "'") { quote = ch; i++; continue; }
                if (ch === "(" || ch === "[") depth++;
                else if (ch === ")" || ch === "]") depth--;
                else if (depth === 0 && (/\s/.test(ch) || ch === ">")) break;
                i++;
            }
            const compound = selector.slice(start, i);
            if (compound) {
                steps.push({ compound, combinator });
                combinator = " ";
            }
        }
        return steps;
    }

    function matchesComplex(element, steps, index, scopeRoot) {
        const { compound, combinator } = steps[index];
        if (!matchesCompound(element, compound, scopeRoot)) return false;
        if (index === 0) return true;
        const prevCombinator = steps[index].combinator;
        if (prevCombinator === ">") {
            return matchesComplex(element.parentElement, steps, index - 1, scopeRoot);
        }
        let parent = element.parentElement;
        while (parent) {
            if (matchesComplex(parent, steps, index - 1, scopeRoot)) return true;
            parent = parent.parentElement;
        }
        return false;
    }

    function matchesSelector(element, selector, scopeRoot = null) {
        for (const part of splitTopLevel(selector, ",")) {
            const steps = parseComplexSelector(part);
            if (steps.length && matchesComplex(element, steps, steps.length - 1, scopeRoot)) return true;
        }
        return false;
    }

    function walkElements(root, list = []) {
        for (const child of root.childNodes) {
            if (child.nodeType === 1) {
                list.push(child);
                walkElements(child, list);
            }
        }
        return list;
    }

    class Element extends Node {
        constructor(tagName, ownerDocument, namespaceURI = "http://www.w3.org/1999/xhtml") {
            super(1, ownerDocument);
            this.localName = tagName.toLowerCase();
            this.tagName = namespaceURI === "http://www.w3.org/1999/xhtml" ? tagName.toUpperCase() : tagName;
            this.namespaceURI = namespaceURI;
            this._attrs = new Map();
            this._styleProps = new Map();
            this._popoverOpen = false;
            this._value = "";
            this._checked = false;
            this._open = false;
            this.scrollTop = 0;
            this.scrollLeft = 0;
            this.clientWidth = 1200;
            this.clientHeight = 800;
            this.offsetWidth = 1200;
            this.offsetHeight = 800;
            this.scrollHeight = 800;
            this.offsetTop = 0;
            this.style = new Proxy({}, {
                get: (_target, prop) => {
                    if (prop === "setProperty") return (name, value) => { this._styleProps.set(name, String(value)); };
                    if (prop === "getPropertyValue") return name => this._styleProps.get(name) ?? "";
                    if (prop === "removeProperty") return name => { this._styleProps.delete(name); };
                    if (prop === "cssText") return [...this._styleProps.entries()].map(([k, v]) => `${k}:${v}`).join(";");
                    return this._styleProps.get(camelToKebab(String(prop))) ?? "";
                },
                set: (_target, prop, value) => {
                    if (prop === "cssText") {
                        this._styleProps.clear();
                        for (const decl of String(value).split(";")) {
                            const colon = decl.indexOf(":");
                            if (colon > 0) this._styleProps.set(decl.slice(0, colon).trim(), decl.slice(colon + 1).trim());
                        }
                        return true;
                    }
                    this._styleProps.set(camelToKebab(String(prop)), String(value ?? ""));
                    return true;
                },
            });
            this.classList = {
                add: (...names) => {
                    const set = new Set((this._attrs.get("class") ?? "").split(/\s+/).filter(Boolean));
                    for (const name of names) if (name) set.add(name);
                    this._attrs.set("class", [...set].join(" "));
                },
                remove: (...names) => {
                    const set = new Set((this._attrs.get("class") ?? "").split(/\s+/).filter(Boolean));
                    for (const name of names) set.delete(name);
                    this._attrs.set("class", [...set].join(" "));
                },
                toggle: (name, force) => {
                    const set = new Set((this._attrs.get("class") ?? "").split(/\s+/).filter(Boolean));
                    const next = force === undefined ? !set.has(name) : Boolean(force);
                    if (next) set.add(name); else set.delete(name);
                    this._attrs.set("class", [...set].join(" "));
                    return next;
                },
                contains: name => (this._attrs.get("class") ?? "").split(/\s+/).includes(name),
            };
            this.dataset = new Proxy({}, {
                get: (_target, prop) => this._attrs.get("data-" + camelToKebab(String(prop))),
                set: (_target, prop, value) => {
                    this._attrs.set("data-" + camelToKebab(String(prop)), String(value));
                    return true;
                },
                deleteProperty: (_target, prop) => {
                    this._attrs.delete("data-" + camelToKebab(String(prop)));
                    return true;
                },
                has: (_target, prop) => this._attrs.has("data-" + camelToKebab(String(prop))),
                ownKeys: () => [...this._attrs.keys()].filter(k => k.startsWith("data-")).map(k => kebabToCamel(k.slice(5))),
                getOwnPropertyDescriptor: (_target, prop) => {
                    const key = "data-" + camelToKebab(String(prop));
                    return this._attrs.has(key) ? { enumerable: true, configurable: true, value: this._attrs.get(key) } : undefined;
                },
            });
        }
        get children() { return this.childNodes.filter(child => child.nodeType === 1); }
        get childElementCount() { return this.children.length; }
        get firstElementChild() { return this.children[0] ?? null; }
        get lastElementChild() { return this.children.at(-1) ?? null; }
        get textContent() { return this.childNodes.map(child => child.textContent).join(""); }
        set textContent(value) {
            for (const child of [...this.childNodes]) this.removeChild(child);
            const text = String(value ?? "");
            if (text) this.appendChild(new TextNode(text, this.ownerDocument));
        }
        getAttribute(name) { return this._attrs.get(name.toLowerCase()) ?? null; }
        setAttribute(name, value) { this._attrs.set(name.toLowerCase(), String(value)); }
        removeAttribute(name) { this._attrs.delete(name.toLowerCase()); }
        hasAttribute(name) { return this._attrs.has(name.toLowerCase()); }
        toggleAttribute(name, force) {
            const key = name.toLowerCase();
            const next = force === undefined ? !this._attrs.has(key) : Boolean(force);
            if (next) this._attrs.set(key, "");
            else this._attrs.delete(key);
            return next;
        }
        get id() { return this._attrs.get("id") ?? ""; }
        set id(value) { this._attrs.set("id", String(value)); }
        get className() { return this._attrs.get("class") ?? ""; }
        set className(value) { this._attrs.set("class", String(value)); }
        get hidden() { return this._attrs.has("hidden"); }
        set hidden(value) { if (value) this._attrs.set("hidden", ""); else this._attrs.delete("hidden"); }
        get disabled() { return this._attrs.has("disabled"); }
        set disabled(value) { if (value) this._attrs.set("disabled", ""); else this._attrs.delete("disabled"); }
        get title() { return this._attrs.get("title") ?? ""; }
        set title(value) { this._attrs.set("title", String(value)); }
        get type() { return this._attrs.get("type") ?? (this.localName === "button" ? "submit" : ""); }
        set type(value) { this._attrs.set("type", String(value)); }
        get name() { return this._attrs.get("name") ?? ""; }
        set name(value) { this._attrs.set("name", String(value)); }
        get placeholder() { return this._attrs.get("placeholder") ?? ""; }
        set placeholder(value) { this._attrs.set("placeholder", String(value)); }
        get autocomplete() { return this._attrs.get("autocomplete") ?? ""; }
        set autocomplete(value) { this._attrs.set("autocomplete", String(value)); }
        get pattern() { return this._attrs.get("pattern") ?? ""; }
        set pattern(value) { this._attrs.set("pattern", String(value)); }
        get role() { return this._attrs.get("role") ?? ""; }
        set role(value) { this._attrs.set("role", String(value)); }
        get lang() { return this._attrs.get("lang") ?? ""; }
        set lang(value) { this._attrs.set("lang", String(value)); }
        get popover() { return this._attrs.get("popover") ?? null; }
        set popover(value) { if (value == null) this._attrs.delete("popover"); else this._attrs.set("popover", String(value)); }
        get tabIndex() { return Number(this._attrs.get("tabindex") ?? -1); }
        set tabIndex(value) { this._attrs.set("tabindex", String(value)); }
        get ariaLabel() { return this._attrs.get("aria-label") ?? null; }
        set ariaLabel(value) { if (value == null) this._attrs.delete("aria-label"); else this._attrs.set("aria-label", String(value)); }
        get ariaSelected() { return this._attrs.get("aria-selected") ?? null; }
        set ariaSelected(value) { if (value == null) this._attrs.delete("aria-selected"); else this._attrs.set("aria-selected", String(value)); }
        get ariaBusy() { return this._attrs.get("aria-busy") ?? null; }
        set ariaBusy(value) { if (value == null) this._attrs.delete("aria-busy"); else this._attrs.set("aria-busy", String(value)); }
        get ariaExpanded() { return this._attrs.get("aria-expanded") ?? null; }
        set ariaExpanded(value) { if (value == null) this._attrs.delete("aria-expanded"); else this._attrs.set("aria-expanded", String(value)); }
        get ariaCurrent() { return this._attrs.get("aria-current") ?? null; }
        set ariaCurrent(value) { if (value == null) this._attrs.delete("aria-current"); else this._attrs.set("aria-current", String(value)); }
        get ariaPressed() { return this._attrs.get("aria-pressed") ?? null; }
        set ariaPressed(value) { if (value == null) this._attrs.delete("aria-pressed"); else this._attrs.set("aria-pressed", String(value)); }
        get ariaHidden() { return this._attrs.get("aria-hidden") ?? null; }
        set ariaHidden(value) { if (value == null) this._attrs.delete("aria-hidden"); else this._attrs.set("aria-hidden", String(value)); }
        get value() { return this._value; }
        set value(v) { this._value = String(v ?? ""); }
        get valueAsNumber() { return Number(this._value); }
        get checked() { return this._checked; }
        set checked(v) { this._checked = Boolean(v); }
        get open() { return this._open; }
        set open(v) { this._open = Boolean(v); if (this._open) this._attrs.set("open", ""); else this._attrs.delete("open"); }
        get validity() {
            const pat = this.pattern;
            const valid = !pat || !this._value || new RegExp(`^(?:${pat})$`).test(this._value);
            return { valid };
        }
        matches(selector) { return matchesSelector(this, selector, this); }
        closest(selector) {
            let current = this;
            while (current && current.nodeType === 1) {
                if (matchesSelector(current, selector, current)) return current;
                current = current.parentElement;
            }
            return null;
        }
        querySelector(selector) {
            return walkElements(this).find(el => matchesSelector(el, selector, this)) ?? null;
        }
        querySelectorAll(selector) {
            return walkElements(this).filter(el => matchesSelector(el, selector, this));
        }
        dispatchEvent(event) {
            if (!event.target) Object.defineProperty(event, "target", { configurable: true, value: this });
            const handler = this["on" + event.type];
            if (typeof handler === "function") handler.call(this, event);
            const result = super.dispatchEvent(event);
            if (event.bubbles && this.parentElement) this.parentElement.dispatchEvent(event);
            return result;
        }
        click() {
            if (this.disabled) return;
            const event = new Event("click", { bubbles: true, cancelable: true });
            this.dispatchEvent(event);
            if (!event.defaultPrevented && this.localName === "button" && this.type === "submit") {
                this.closest("form")?.requestSubmit();
            }
        }
        focus() { this.ownerDocument.activeElement = this; }
        blur() { if (this.ownerDocument.activeElement === this) this.ownerDocument.activeElement = this.ownerDocument.body; }
        select() {}
        scrollIntoView() {}
        getAnimations() { return []; }
        animate() { return { finished: Promise.resolve(), cancel() {} }; }
        getBoundingClientRect() { return { left: 0, top: 0, right: 1200, bottom: 800, width: 1200, height: 800, x: 0, y: 0 }; }
        getClientRects() { return [this.getBoundingClientRect()]; }
        showModal() { this.open = true; }
        close() {
            if (!this.open) return;
            this.open = false;
            this.dispatchEvent(new Event("close"));
        }
        showPopover() {
            if (this._popoverOpen) return;
            this._popoverOpen = true;
            this.dispatchEvent(Object.assign(new Event("toggle"), { newState: "open" }));
        }
        hidePopover() {
            if (!this._popoverOpen) return;
            this._popoverOpen = false;
            this.dispatchEvent(Object.assign(new Event("toggle"), { newState: "closed" }));
        }
        reset() {
            for (const el of this.querySelectorAll("input, textarea")) {
                el.value = el.getAttribute("value") ?? "";
                el.checked = el.hasAttribute("checked");
            }
        }
        requestSubmit() {
            this.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true }));
        }
        cloneNode(deep = false) {
            const copy = createElementForTag(this.tagName, this.ownerDocument, this.namespaceURI);
            for (const [k, v] of this._attrs) copy._attrs.set(k, v);
            copy._value = this._value;
            copy._checked = this._checked;
            if (deep) for (const child of this.childNodes) copy.appendChild(child.cloneNode(true));
            return copy;
        }
    }

    class HTMLElement extends Element {}
    class HTMLButtonElement extends HTMLElement {}
    class HTMLInputElement extends HTMLElement {}
    class HTMLTextAreaElement extends HTMLElement {}
    class HTMLFormElement extends HTMLElement {}
    class HTMLDialogElement extends HTMLElement {}
    class HTMLImageElement extends HTMLElement {}
    class HTMLIFrameElement extends HTMLElement {}
    class HTMLVideoElement extends HTMLElement {}
    class HTMLAudioElement extends HTMLElement {}
    class SVGElement extends Element {}
    class HTMLCanvasElement extends HTMLElement {
        getContext() { return null; }
        toDataURL() { return "data:image/png;base64,"; }
    }

    function createElementForTag(tagName, ownerDocument, ns = "http://www.w3.org/1999/xhtml") {
        if (ns !== "http://www.w3.org/1999/xhtml") return new SVGElement(tagName, ownerDocument, ns);
        const lower = tagName.toLowerCase();
        if (lower === "button") return new HTMLButtonElement(lower, ownerDocument);
        if (lower === "input") return new HTMLInputElement(lower, ownerDocument);
        if (lower === "textarea") return new HTMLTextAreaElement(lower, ownerDocument);
        if (lower === "form") return new HTMLFormElement(lower, ownerDocument);
        if (lower === "dialog") return new HTMLDialogElement(lower, ownerDocument);
        if (lower === "img") return new HTMLImageElement(lower, ownerDocument);
        if (lower === "iframe") return new HTMLIFrameElement(lower, ownerDocument);
        if (lower === "video") return new HTMLVideoElement(lower, ownerDocument);
        if (lower === "audio") return new HTMLAudioElement(lower, ownerDocument);
        if (lower === "canvas") return new HTMLCanvasElement(lower, ownerDocument);
        return new HTMLElement(lower, ownerDocument);
    }

    const document = new Node(9, null);
    document.ownerDocument = document;
    document.hidden = false;
    document.fullscreenElement = null;
    document.hasFocus = () => true;
    document.createElement = tag => createElementForTag(tag, document);
    document.createElementNS = (ns, tag) => createElementForTag(tag, document, ns);
    document.createTextNode = text => new TextNode(text, document);
    document.createDocumentFragment = () => new DocumentFragment(document);
    document.createTreeWalker = (root, whatToShow) => {
        const nodes = [];
        const visit = node => {
            for (const child of node.childNodes) {
                if ((whatToShow & 4) && child.nodeType === 3) nodes.push(child);
                if ((whatToShow & 1) && child.nodeType === 1) nodes.push(child);
                visit(child);
            }
        };
        visit(root);
        let index = -1;
        return {
            currentNode: root,
            nextNode() {
                if (++index >= nodes.length) return null;
                this.currentNode = nodes[index];
                return this.currentNode;
            },
        };
    };
    document.getElementById = id => walkElements(document).find(el => el.id === id) ?? null;
    document.querySelector = selector => walkElements(document).find(el => matchesSelector(el, selector, document)) ?? null;
    document.querySelectorAll = selector => walkElements(document).filter(el => matchesSelector(el, selector, document));

    // Parse the staged HTML body & head elements cleanly into the minimal DOM.
    const rootHtml = document.createElement("html");
    rootHtml.lang = lang;
    const head = document.createElement("head");
    const body = document.createElement("body");
    rootHtml.append(head, body);
    document.appendChild(rootHtml);
    document.documentElement = rootHtml;
    document.head = head;
    document.body = body;
    document.activeElement = body;

    const headMatch = html.match(/<head[^>]*>([\s\S]*?)<\/head>/i);
    const bodyMatch = html.match(/<body[^>]*>([\s\S]*?)<\/body>/i);
    function parseInto(container, markup) {
        const cleaned = markup
            .replace(/<!--[\s\S]*?-->/g, "")
            .replace(/<script\b[^>]*>[\s\S]*?<\/script>/gi, "")
            .replace(/<svg\b[^>]*class="icons"[\s\S]*?<\/svg>/i, "");
        const stack = [container];
        const tokenRe = /<(\/?)([a-zA-Z][\w:-]*)((?:\s+[^<>]*?)?)(\/?)>|([^<]+)/g;
        let match;
        while ((match = tokenRe.exec(cleaned))) {
            const [, closing, tag, rawAttrs, selfClosing, text] = match;
            const current = stack.at(-1);
            if (text !== undefined) {
                if (text) current.appendChild(document.createTextNode(decodeEntities(text)));
                continue;
            }
            const lower = tag.toLowerCase();
            if (closing) {
                for (let i = stack.length - 1; i > 0; --i) {
                    if (stack[i].localName === lower) {
                        stack.length = i;
                        break;
                    }
                }
                continue;
            }
            const ns = lower === "svg" || current.namespaceURI === "http://www.w3.org/2000/svg"
                ? "http://www.w3.org/2000/svg" : "http://www.w3.org/1999/xhtml";
            const el = document.createElementNS(ns, tag);
            if (rawAttrs) {
                const attrRe = /([^\s=/>]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'=<>`]+)))?/g;
                let am;
                while ((am = attrRe.exec(rawAttrs))) {
                    const name = am[1].toLowerCase();
                    const val = am[2] ?? am[3] ?? am[4] ?? "";
                    el.setAttribute(name, decodeEntities(val));
                    if (name === "value") el.value = decodeEntities(val);
                    if (name === "checked") el.checked = true;
                }
            }
            current.appendChild(el);
            if (!selfClosing && !voidTags.has(lower)) stack.push(el);
        }
    }
    if (headMatch) parseInto(head, headMatch[1]);
    if (bodyMatch) parseInto(body, bodyMatch[1]);

    return {
        document,
        classes: {
            Node, Element, HTMLElement, HTMLButtonElement, HTMLInputElement,
            HTMLTextAreaElement, HTMLFormElement, HTMLDialogElement, HTMLImageElement,
            HTMLIFrameElement, HTMLVideoElement, HTMLAudioElement, HTMLCanvasElement, SVGElement,
        },
        allElements: () => walkElements(document),
    };
}

let stagedAppInstanceCounter = 0;

async function waitFor(predicate, label, timeoutMs = 3000) {
    const deadline = Date.now() + timeoutMs;
    while (true) {
        if (predicate()) return;
        if (Date.now() >= deadline) {
            throw new Error(`Timed out after ${timeoutMs}ms waiting for: ${label}`);
        }
        await new Promise(resolve => setImmediate(resolve));
    }
}

async function bootStagedWebApp(t, {
    lang = "ru", origin = "http://127.0.0.1:8080", sessionVault, onFetch, hasWakeLock = true, failEnglish = false, failApp = false,
} = {}) {
    const html = file("driscord_web.html").toString("utf8");
    // Start from the HTML's authored default <html lang="ru"> so the real head bootstrap script
    // reads driscord-language from localStorage and switches lang to "en" itself.
    const dom = createTestDom(html, "ru");
    const { document, classes } = dom;
    const storageMap = new Map(lang === "en" ? [["driscord-language", "en"]] : []);
    const sessionMap = new Map();
    const storageOf = map => ({
        getItem: key => map.get(key) ?? null,
        setItem: (key, value) => map.set(key, String(value)),
        removeItem: key => map.delete(key),
        clear: () => map.clear(),
    });

    const intervals = new Set();
    const timeouts = new Set();
    const realSetInterval = globalThis.setInterval;
    const realSetTimeout = globalThis.setTimeout;
    const trackedSetInterval = (...args) => {
        const handle = realSetInterval(...args);
        intervals.add(handle);
        handle.unref?.();
        return handle;
    };
    const trackedSetTimeout = (fn, delay, ...args) => {
        const handle = realSetTimeout(fn, delay, ...args);
        timeouts.add(handle);
        handle.unref?.();
        return handle;
    };

    const CustomEventImpl = globalThis.CustomEvent ?? class CustomEvent extends Event {
        constructor(type, init = {}) {
            super(type, init);
            this.detail = init?.detail ?? null;
        }
    };

    const windowTarget = new EventTarget();
    const matchMedia = () => ({ matches: false, addEventListener() {}, removeEventListener() {} });
    const noopObserver = class { observe() {} unobserve() {} disconnect() {} };
    const FakeImage = class extends classes.HTMLImageElement {
        constructor() { super("img", document); this.naturalWidth = 0; this.naturalHeight = 0; this.complete = false; }
    };
    const mediaJoins = [];
    let mediaConnected = false;
    const media = {
        async ready() {},
        watchCall() {},
        async claimCall() { return true; },
        releaseCall() { mediaConnected = false; },
        snapshot: () => ({
            connected: mediaConnected,
            connection: mediaConnected ? "connected" : "disconnected",
            voiceMode: "muted",
            microphoneEnabled: false, cameraEnabled: false, screenSharing: false,
            audioPlaybackBlocked: false, tracks: [],
            participants: mediaConnected
                ? [{ identity: "7", name: "tester", local: true, speaking: false, camera: false, screenSharing: false, voice: "muted" }]
                : [],
        }),
        mount() { return this.snapshot(); },
        async setVoiceMode() {},
        async setScreenShareEnabled() { return this.snapshot(); },
        async screenEncoderOptions() {
            return { av1: true, h264: true, automatic: "h264", acceleration: { av1: false, h264: true } };
        },
        async setCameraEnabled() { return this.snapshot(); },
        async watch() {},
        setPeerSound() {},
        setCameraDisabled() {},
        setViewport() {},
        async startAudio() {},
        setAudioGains() {},
        setAudioProcessing() {},
        async setNoiseSuppression() {},
        setInputSensitivity() {},
        setNotificationVolume() {},
        observeAudioSettings(cb) {
            cb?.({
                inputs: [{ id: "mic-1", name: "Test Mic" }],
                outputs: [{ id: "spk-1", name: "Test Speaker" }],
                inputDeviceError: false, outputDeviceError: false, microphoneTest: "off",
                connected: mediaConnected, inputLevelDbfs: -100, inputGateOpen: false,
                inputSensitivityDbfs: -50, inputSensitivityAutomatic: true,
                sensitivityGateAvailable: true, testNoiseSuppressionUnavailable: false,
            });
        },
        setAudioInputDevice() {},
        setAudioOutputDevice() {},
        async startMicrophoneTest() {},
        stopMicrophoneTest() {},
        observeCameraSettings(cb) {
            cb?.({
                supported: true, devices: [{ id: "cam-1", name: "Test Camera" }], preview: "off",
                error: "", backgroundSupported: true, backgroundLoading: false, backgroundError: "",
            });
        },
        setCameraDevice() {},
        async openCameraPreview() {},
        closeCameraPreview() {},
        setCameraBackgroundMode() {},
        async setCameraBackgroundImage() {},
        setVideoOutput() {},
        pictureInPictureSupported: () => false,
        pictureInPictureActive: () => false,
        openPictureInPicture: () => false,
        async screenStreamStats() { return { valid: false }; },
        async voiceConnectionStats() { return { valid: false }; },
        setScreenBitrateMode() {},
        setLocalScreenPreviewFps() {},
        setScreenPreview() {},
        screenPreviewElement: () => null,
        async startDetachedScreenPreview() {},
        stopDetachedScreenPreview() {},
        command(_handle, request, report) {
            if (request.name === "join") {
                mediaJoins.push({ request, report });
                queueMicrotask(() => {
                    mediaConnected = true;
                    report(request.generation, { connection: "connected" });
                    windowTarget.dispatchEvent(new CustomEventImpl("driscord-media-state", { detail: media.snapshot() }));
                });
            }
        },
    };
    const defaultVault = {
        persistent: () => true,
        watch() { return () => {}; },
        async accounts() { return "[]"; },
        async select() { return false; },
        async load() { return null; },
        async save() { return true; },
        async clear() { return true; },
        async beginRotate() { return null; },
        async finishRotate() { return true; },
    };
    const vault = { ...defaultVault, ...sessionVault };

    const sockets = [];
    class FakeWebSocket {
        constructor(url) { this.url = url; this.sent = []; this.closed = false; sockets.push(this); }
        send(data) { this.sent.push(data); }
        close() { this.closed = true; }
    }

    const requests = [];
    const fetchStub = async (url, options = {}) => {
        const href = String(url);
        if (href.endsWith("/driscord_web.wasm")) {
            return new Response(file("driscord_web.wasm"), {
                status: 200,
                headers: { "Content-Type": "application/wasm" },
            });
        }
        const parsed = url instanceof URL ? url : new URL(href, origin);
        requests.push({ url: parsed, options });
        if (onFetch) {
            const custom = await onFetch(parsed, options);
            if (custom !== undefined) return custom;
        }
        switch (parsed.pathname) {
            case "/users/customization-catalog":
                return Response.json({ themes: [{ id: "dark", name: "Dark", name_ru: "Тёмная", base: "dark" }], avatar_frames: [], profile_frames: [], profile_effects: [], display_name_styles: [] });
            case "/users/7":
            case "/users/me":
                return Response.json({ id: 7, username: "tester", display_name: "Tester", avatar_url: null });
            case "/users/me/blocks": return Response.json([]);
            case "/users/me/telegram": return new Response(null, { status: 404 });
            case "/servers": return Response.json([]);
            case "/auth/logout": return new Response(null, { status: 204 });
            default: return new Response(null, { status: 404 });
        }
    };

    const navigatorStub = {
        userAgent: "DriscordWebTest",
        clipboard: { writeText: async () => {} },
        ...(hasWakeLock ? { wakeLock: { async request() { return { released: false, async release() {} }; } } } : {}),
    };
    const localStorageStub = storageOf(storageMap);
    const sessionStorageStub = storageOf(sessionMap);

    Object.assign(windowTarget, {
        document,
        location: new URL(origin),
        localStorage: localStorageStub,
        sessionStorage: sessionStorageStub,
        navigator: navigatorStub,
        innerWidth: 1440,
        innerHeight: 900,
        devicePixelRatio: 1,
        screen: { width: 1920, height: 1080, availWidth: 1920, availHeight: 1080 },
        matchMedia,
        getComputedStyle: () => ({ getPropertyValue: () => "" }),
        setTimeout: trackedSetTimeout,
        clearTimeout,
        setInterval: trackedSetInterval,
        clearInterval,
        requestAnimationFrame: fn => trackedSetTimeout(() => fn(performance.now()), 0),
        cancelAnimationFrame: id => clearTimeout(id),
        driscordText: value => value,
        driscordBrowserSession: vault,
        driscordMedia: media,
        ResizeObserver: noopObserver,
        MutationObserver: noopObserver,
        IntersectionObserver: noopObserver,
        Image: FakeImage,
        CSS: { escape: value => String(value) },
        NodeFilter: { SHOW_ELEMENT: 1, SHOW_TEXT: 4 },
        CustomEvent: CustomEventImpl,
        Event: globalThis.Event,
        ...classes,
    });
    windowTarget.window = windowTarget;
    document.defaultView = windowTarget;

    // Install globals and register a single deterministic teardown hook that stops timers/sockets
    // and drains microtasks BEFORE restoring globalThis descriptors (safe under both FIFO and LIFO).
    const environment = {
        window: windowTarget,
        addEventListener: windowTarget.addEventListener.bind(windowTarget),
        removeEventListener: windowTarget.removeEventListener.bind(windowTarget),
        dispatchEvent: windowTarget.dispatchEvent.bind(windowTarget),
        document,
        location: windowTarget.location,
        localStorage: localStorageStub,
        sessionStorage: sessionStorageStub,
        navigator: navigatorStub,
        innerWidth: 1440,
        innerHeight: 900,
        devicePixelRatio: 1,
        screen: windowTarget.screen,
        matchMedia,
        getComputedStyle: windowTarget.getComputedStyle,
        setTimeout: trackedSetTimeout,
        setInterval: trackedSetInterval,
        requestAnimationFrame: windowTarget.requestAnimationFrame,
        cancelAnimationFrame: windowTarget.cancelAnimationFrame,
        ResizeObserver: noopObserver,
        MutationObserver: noopObserver,
        IntersectionObserver: noopObserver,
        Image: FakeImage,
        CSS: { escape: value => String(value) },
        NodeFilter: { SHOW_ELEMENT: 1, SHOW_TEXT: 4 },
        CustomEvent: CustomEventImpl,
        WebSocket: FakeWebSocket,
        fetch: fetchStub,
        driscordBrowserSession: vault,
        driscordMedia: media,
        ...classes,
    };
    const savedDescriptors = [];
    for (const [key, value] of Object.entries(environment)) {
        savedDescriptors.push([key, Object.getOwnPropertyDescriptor(globalThis, key)]);
        Object.defineProperty(globalThis, key, { configurable: true, writable: true, value });
    }
    const savedDriscordText = Object.getOwnPropertyDescriptor(globalThis, "driscordText");
    Object.defineProperty(globalThis, "driscordText", {
        configurable: true,
        get: () => windowTarget.driscordText,
        set: value => { windowTarget.driscordText = value; },
    });
    t.after(async () => {
        for (const socket of sockets) socket.close();
        for (const handle of intervals) clearInterval(handle);
        for (const handle of timeouts) clearTimeout(handle);
        intervals.clear();
        timeouts.clear();
        for (let i = 0; i < 6; ++i) await new Promise(resolve => setImmediate(resolve));
        if (savedDriscordText) Object.defineProperty(globalThis, "driscordText", savedDriscordText);
        else delete globalThis.driscordText;
        for (const [key, original] of savedDescriptors) {
            if (original) Object.defineProperty(globalThis, key, original);
            else delete globalThis[key];
        }
    });

    // Track every visibility transition on #auth from initial HTML parse onwards.
    const auth = document.getElementById("auth");
    const authHiddenHistory = [auth.hidden];
    const hiddenDesc = Object.getOwnPropertyDescriptor(classes.Element.prototype, "hidden");
    Object.defineProperty(auth, "hidden", {
        configurable: true,
        get() { return hiddenDesc.get.call(this); },
        set(value) {
            hiddenDesc.set.call(this, value);
            authHiddenHistory.push(Boolean(value));
        },
    });
    const origSetAttr = auth.setAttribute.bind(auth);
    const origRemoveAttr = auth.removeAttribute.bind(auth);
    const origToggleAttr = auth.toggleAttribute.bind(auth);
    auth.setAttribute = (name, value) => {
        origSetAttr(name, value);
        if (name.toLowerCase() === "hidden") authHiddenHistory.push(true);
    };
    auth.removeAttribute = name => {
        origRemoveAttr(name);
        if (name.toLowerCase() === "hidden") authHiddenHistory.push(false);
    };
    auth.toggleAttribute = (name, force) => {
        const result = origToggleAttr(name, force);
        if (name.toLowerCase() === "hidden") authHiddenHistory.push(result);
        return result;
    };

    const accountEvents = [];
    windowTarget.addEventListener("driscord-account", event => accountEvents.push(event.detail));

    // Execute staged scripts in browser order, including any inline login localization.
    const headInitScript = html.match(/<script>\s*(window\.driscordText\s*=[\s\S]*?)<\/script>/)?.[1];
    assert.ok(headInitScript, "staged driscord_web.html must contain the head preference init script");
    new Function("window", "document", "localStorage", headInitScript)(windowTarget, document, localStorageStub);

    const localeScript = html.match(/<script>(if\(document\.documentElement\.lang==="en"\)[\s\S]*?)<\/script>/)?.[1];
    if (localeScript) new Function("document", "NodeFilter", localeScript)(document, globalThis.NodeFilter);

    const moduleBootstrap = html.match(/<script type="module">([\s\S]*?)<\/script>/)?.[1];
    assert.ok(moduleBootstrap, "staged driscord_web.html must contain the module bootstrap script");
    const AsyncFunction = Object.getPrototypeOf(async () => {}).constructor;
    const runBootstrap = new AsyncFunction(
        "window", "document", "console", "setTimeout", "load",
        moduleBootstrap.replaceAll("import(", "load("),
    );
    const consoleErrors = [];
    const instanceId = ++stagedAppInstanceCounter;
    await runBootstrap(
        windowTarget,
        document,
        { ...console, error: (...args) => consoleErrors.push(args.join(" ")) },
        trackedSetTimeout,
        async specifier => {
            if (specifier === "./english.js") {
                if (failEnglish) throw new Error("Simulated English bundle failure");
                const tag = `// staged-english-instance=${instanceId}\n`;
                return import("data:text/javascript;base64," + Buffer.from(tag + stagedEnglishSource()).toString("base64"));
            }
            if (specifier === "./app.js") {
                if (failApp) throw new Error("Simulated app startup failure");
                const tag = `// staged-app-instance=${instanceId}\n`;
                return import("data:text/javascript;base64," + Buffer.from(tag + stagedAppBundle()).toString("base64"));
            }
            throw new Error(`Unexpected bootstrap import: ${specifier}`);
        },
    );

    return {
        document, window: windowTarget, auth, authHiddenHistory, accountEvents,
        requests, sockets, mediaJoins, consoleErrors, allElements: dom.allElements,
    };
}

function makeRefreshJwt(userId, family = "fam-1", jti = "jti-1") {
    const b64 = obj => Buffer.from(JSON.stringify(obj)).toString("base64url");
    return `${b64({ alg: "HS256", typ: "JWT" })}.${b64({ type: "refresh", sub: String(userId), sid: family, jti })}.sig`;
}

function assertControlInteractive(el, label, { allowDisabled = false } = {}) {
    assert.ok(el, `${label}: element must exist`);
    assert.equal(el.isConnected, true, `${label}: element must be connected to document`);
    for (let cur = el; cur; cur = cur.parentElement) {
        assert.equal(
            cur.hidden,
            false,
            `${label}: element or ancestor <${cur.localName}${cur.id ? "#" + cur.id : ""}> must not be hidden`,
        );
        assert.equal(
            cur.hasAttribute("inert"),
            false,
            `${label}: element or ancestor <${cur.localName}${cur.id ? "#" + cur.id : ""}> must not be inert`,
        );
    }
    if (!allowDisabled) {
        assert.equal(el.disabled, false, `${label}: element must not be disabled`);
        assert.equal(el.getAttribute("aria-disabled") === "true", false, `${label}: element must not be aria-disabled`);
        for (let cur = el.parentElement; cur; cur = cur.parentElement) {
            if (cur.localName === "fieldset" && cur.disabled) {
                const firstLegend = cur.children.find(child => child.localName === "legend");
                const inFirstLegend = firstLegend ? (firstLegend === el || firstLegend.contains(el)) : false;
                assert.equal(
                    inFirstLegend,
                    true,
                    `${label}: element must not be disabled by ancestor <fieldset${cur.id ? "#" + cur.id : ""}>`,
                );
            }
        }
    }
}

test("WEB-01: restored session boot keeps login form hidden without flashing before entering workspace", async t => {
    let refreshEntered = false;
    let releaseRefresh;
    const refreshPending = new Promise(resolve => { releaseRefresh = resolve; });
    const storedRefresh = makeRefreshJwt(7, "fam-restore", "jti-old");
    const rotatedRefresh = makeRefreshJwt(7, "fam-restore", "jti-new");
    const storedRecord = JSON.stringify({
        token: storedRefresh, username: "tester", user: "7",
        rotationId: "0123456789abcdef0123456789abcdef",
    });

    const app = await bootStagedWebApp(t, {
        lang: "ru",
        sessionVault: {
            async load() { return storedRecord; },
            async beginRotate() { return storedRecord; },
            async finishRotate() { return true; },
        },
        async onFetch(url) {
            if (url.pathname === "/auth/refresh") {
                refreshEntered = true;
                await refreshPending;
                return Response.json({ user_id: 7, access_token: "restored-access", refresh_token: rotatedRefresh });
            }
            return undefined;
        },
    });

    await waitFor(
        () => refreshEntered && app.accountEvents.some(detail => detail.state === "pending"),
        "in-flight /auth/refresh and pending account event during restore",
    );
    const restoreSpinner = app.document.getElementById("session-restore");
    const workspace = app.document.getElementById("app");
    // While refresh is in-flight, restore spinner is visible and both #auth and #app stay hidden.
    assert.ok(app.requests.some(({ url }) => url.pathname === "/auth/refresh"), "restore must issue /auth/refresh");
    assert.equal(restoreSpinner.hidden, false, "session-restore spinner must remain visible during in-flight restore");
    assert.equal(app.auth.hidden, true, "login form must remain hidden during in-flight restore");
    assert.equal(workspace.hidden, true, "workspace must remain hidden until restore completes");
    assert.ok(app.authHiddenHistory.every(hidden => hidden === true), "login form must never flash visible during restore");

    releaseRefresh();
    await waitFor(
        () => !workspace.hidden && app.document.getElementById("name").textContent === "Tester",
        "workspace revealed after restored session",
    );

    assert.equal(restoreSpinner.hidden, true, "session-restore spinner must hide after restore succeeds");
    assert.equal(workspace.hidden, false, "workspace must reveal directly after restore succeeds");
    assert.equal(app.auth.hidden, true, "login form must stay hidden after restored session enters workspace");
    assert.equal(app.document.getElementById("name").textContent, "Tester");
    assert.ok(app.authHiddenHistory.every(hidden => hidden === true),
        `login form flashed visible during restored boot: ${JSON.stringify(app.authHiddenHistory)}`);
});

test("WEB-01: unauthenticated boot hides login during restore check, reveals enabled localized controls, and handles bootstrap fallbacks", async t => {
    const expectations = [
        {
            lang: "ru",
            welcome: "Добро пожаловать. Снова.",
            loginTab: "Войти",
            registerTab: "Зарегистрироваться",
            usernamePlaceholder: "Имя пользователя",
            passwordPlaceholder: "Пароль",
            invitePlaceholder: "Код приглашения",
            submit: "Войти",
            resetPassword: "Забыли пароль?",
            startupError: "Не удалось запустить Driscord. Обновите страницу.",
        },
        {
            lang: "en",
            welcome: "Welcome. Again.",
            loginTab: "Log In",
            registerTab: "Register",
            usernamePlaceholder: "Username",
            passwordPlaceholder: "Password",
            invitePlaceholder: "Invite code",
            submit: "Log In",
            resetPassword: "Forgot your password?",
            startupError: "Couldn't start Driscord. Reload the page.",
        },
    ];

    for (const expected of expectations) {
        await t.test(`unauthenticated boot (${expected.lang})`, async st => {
            let loadEntered = false;
            let releaseLoad;
            const loadPending = new Promise(resolve => { releaseLoad = resolve; });
            let loginEntered = false;
            let releaseManualLogin;
            const manualLoginPending = new Promise(resolve => { releaseManualLogin = resolve; });

            const app = await bootStagedWebApp(st, {
                lang: expected.lang,
                sessionVault: {
                    async load() {
                        loadEntered = true;
                        await loadPending;
                        return null;
                    },
                },
                async onFetch(url) {
                    if (url.pathname === "/auth/login") {
                        loginEntered = true;
                        await manualLoginPending;
                        return Response.json({ user_id: 7, access_token: "manual-access", refresh_token: makeRefreshJwt(7) });
                    }
                    return undefined;
                },
            });

            await waitFor(
                () => loadEntered && app.accountEvents.some(detail => detail.state === "pending"),
                `${expected.lang}: in-flight restore load and pending account state`,
            );
            const restoreSpinner = app.document.getElementById("session-restore");
            const workspace = app.document.getElementById("app");
            const loginForm = app.document.getElementById("login");
            const loginPanel = app.document.getElementById("login-panel");
            const loginTab = app.document.getElementById("login-tab");
            const registerTab = app.document.getElementById("register-tab");
            const username = app.document.getElementById("username");
            const password = app.document.getElementById("password");
            const invite = app.document.getElementById("register-invite");
            const email = app.document.getElementById("register-email");
            const submit = app.document.getElementById("submit");
            const forgot = app.document.getElementById("reset-password");

            assert.equal(app.document.documentElement.lang, expected.lang);
            assert.equal(restoreSpinner.hidden, false, `${expected.lang}: spinner visible while restore check is in-flight`);
            assert.equal(app.auth.hidden, true, `${expected.lang}: login must stay hidden while restore check is in-flight`);
            assert.ok(app.authHiddenHistory.every(hidden => hidden === true),
                `${expected.lang}: login must never flash visible before restore concludes`);
            assert.equal(workspace.hidden, true);
            assert.equal(loginForm.ariaBusy, "true");
            assert.equal(submit.disabled, true);
            assert.equal(loginTab.disabled, true);
            assert.equal(registerTab.disabled, true);
            assert.equal(forgot.disabled, true);

            // Conclude initial restore as unauthenticated -> login reveals cleanly with enabled localized fields.
            releaseLoad();
            await waitFor(
                () => !app.auth.hidden && loginForm.ariaBusy === "false",
                `${expected.lang}: login revealed after unauthenticated restore`,
            );

            assert.equal(restoreSpinner.hidden, true, `${expected.lang}: spinner hides once unauthenticated`);
            assert.equal(app.auth.hidden, false, `${expected.lang}: login reveals once unauthenticated`);
            assert.equal(workspace.hidden, true);
            assert.equal(loginForm.ariaBusy, "false");
            assert.equal(loginPanel.disabled, false, `${expected.lang}: login-panel fieldset must not be disabled`);
            assert.equal(app.document.getElementById("welcome").textContent, expected.welcome);
            assert.equal(loginTab.textContent, expected.loginTab);
            assert.equal(registerTab.textContent, expected.registerTab);
            assert.equal(username.placeholder, expected.usernamePlaceholder);
            assert.equal(password.placeholder, expected.passwordPlaceholder);
            assert.equal(invite.placeholder, expected.invitePlaceholder);
            assert.equal(submit.textContent, expected.submit);
            assert.equal(forgot.textContent, expected.resetPassword);
            assertControlInteractive(username, `${expected.lang}: login username`);
            assertControlInteractive(password, `${expected.lang}: login password`);
            assertControlInteractive(loginTab, `${expected.lang}: login tab`);
            assertControlInteractive(registerTab, `${expected.lang}: register tab`);
            assertControlInteractive(forgot, `${expected.lang}: reset-password button`);
            assertControlInteractive(submit, `${expected.lang}: submit button (empty credentials)`, { allowDisabled: true });
            assert.equal(invite.hidden, true);
            assert.equal(invite.disabled, true);
            assert.equal(email.hidden, true);
            assert.equal(email.disabled, true);
            assert.equal(submit.disabled, true, `${expected.lang}: submit stays disabled with empty credentials`);

            // The invite field stays hidden until the server asks for a code.
            registerTab.click();
            assertControlInteractive(username, `${expected.lang}: register username`);
            assert.equal(invite.hidden, true);
            assert.equal(invite.disabled, true);
            assertControlInteractive(email, `${expected.lang}: register email`);
            assertControlInteractive(password, `${expected.lang}: register password`);
            assertControlInteractive(submit, `${expected.lang}: register submit (empty credentials)`, { allowDisabled: true });
            loginTab.click();
            assert.equal(invite.hidden, true);
            assert.equal(invite.disabled, true);
            assert.equal(email.hidden, true);
            assert.equal(email.disabled, true);

            // Entering valid credentials enables submit; manual login keeps #auth visible while pending then enters workspace.
            username.value = "tester";
            password.value = "secret";
            loginForm.dispatchEvent(new Event("input"));
            assertControlInteractive(submit, `${expected.lang}: submit button with credentials`);

            submit.click();
            await waitFor(
                () => loginEntered && loginForm.ariaBusy === "true" && submit.disabled === true,
                `${expected.lang}: manual login entered and pending state`,
            );
            assert.equal(app.auth.hidden, false, `${expected.lang}: manual login keeps login form visible while pending`);

            releaseManualLogin();
            await waitFor(
                () => !workspace.hidden && app.auth.hidden,
                `${expected.lang}: workspace revealed after manual login`,
            );
            assert.equal(app.auth.hidden, true);
            assert.equal(workspace.hidden, false);
        });

        await t.test(`startup failure fallback (${expected.lang})`, async st => {
            const app = await bootStagedWebApp(st, { lang: expected.lang, failApp: true });
            const restoreSpinner = app.document.getElementById("session-restore");
            const loginForm = app.document.getElementById("login");
            const loginError = app.document.getElementById("login-error");
            assert.equal(app.document.documentElement.lang, expected.lang);
            assert.equal(restoreSpinner.hidden, true, `${expected.lang}: spinner hides on startup error`);
            assert.equal(app.auth.hidden, false, `${expected.lang}: auth card reveals on startup error`);
            assert.equal(app.document.getElementById("welcome").textContent, expected.welcome);
            assert.equal(loginForm.ariaBusy, "false");
            assert.equal(loginError.hidden, false);
            assert.equal(loginError.textContent, expected.startupError);
            assert.ok(app.consoleErrors.some(line => line.includes("Driscord could not start")));
        });
    }

    await t.test("failed English bundle reveals a fully Russian login form", async st => {
        const app = await bootStagedWebApp(st, { lang: "en", failEnglish: true });
        const loginForm = app.document.getElementById("login");
        await waitFor(
            () => !app.auth.hidden && loginForm.ariaBusy === "false",
            "login revealed after English bundle fallback",
        );
        assert.equal(app.document.documentElement.lang, "ru");
        assert.equal(app.window.driscordText("Настройки"), "Настройки");
        const ru = expectations[0];
        for (const [id, label] of [["welcome", ru.welcome], ["login-tab", ru.loginTab],
            ["register-tab", ru.registerTab], ["reset-password", ru.resetPassword], ["submit", ru.submit]]) {
            assert.equal(app.document.getElementById(id).textContent, label, id);
        }
        for (const [id, label] of [["username", ru.usernamePlaceholder], ["password", ru.passwordPlaceholder],
            ["register-invite", ru.invitePlaceholder], ["register-email", "Электронная почта (необязательно)"]]) {
            const field = app.document.getElementById(id);
            assert.equal(field.placeholder, label, id);
            assert.equal(field.getAttribute("aria-label"), label, id);
        }
        assertControlInteractive(app.document.getElementById("username"), "fallback login username");
        assertControlInteractive(app.document.getElementById("password"), "fallback login password");
    });
});

test("registration asks for an invite only on invite_required and retries with the same credentials", async t => {
    const attempts = [];
    const app = await bootStagedWebApp(t, {
        async onFetch(url, options) {
            if (url.pathname !== "/auth/register") return;
            const body = JSON.parse(new TextDecoder().decode(options.body));
            attempts.push(body);
            if (attempts.length === 1)
                return Response.json({code:"other", message:"Denied"}, {status:403});
            if (!body.invite_code)
                return Response.json({code:"invite_required", message:"Enter an invite code."}, {status:403});
            if (body.invite_code !== "valid")
                return Response.json({code:"invite_spent", message:"Invalid code."}, {status:403});
            return Response.json({user_id:7, access_token:"access", refresh_token:makeRefreshJwt(7)}, {status:201});
        },
    });
    const field = id => app.document.getElementById(id);
    await waitFor(() => !app.auth.hidden && !field("register-tab").disabled, "registration available");
    field("register-tab").click();
    const invite = field("register-invite");
    const submit = field("submit");
    const error = field("login-error");
    const credentials = {username:"tester", email:"test@example.com", password:"secret"};
    field("username").value = credentials.username;
    field("register-email").value = credentials.email;
    field("password").value = credentials.password;
    field("login").dispatchEvent(new Event("input"));
    submit.click();
    await waitFor(() => error.textContent === "Denied", "unrelated 403");
    assert.equal(invite.hidden, true);
    assert.deepEqual(attempts[0], credentials);
    submit.click();
    await waitFor(() => error.textContent === "Enter an invite code.", "daily quota reached");
    assertControlInteractive(invite, "registration invite");
    assert.equal(app.document.activeElement, invite);
    invite.value = "   ";
    field("login").dispatchEvent(new Event("input"));
    assert.equal(submit.disabled, true);
    invite.value = " wrong ";
    field("login").dispatchEvent(new Event("input"));
    submit.click();
    await waitFor(() => error.textContent === "Invalid code.", "rejected code");
    assert.deepEqual(attempts[2], {...credentials, invite_code:"wrong"});
    assertControlInteractive(invite, "correct rejected invite");
    field("login-tab").click();
    field("register-tab").click();
    assert.equal(invite.hidden, true);
    assert.equal(invite.value, "");
    submit.click();
    await waitFor(() => !invite.hidden, "daily quota still exhausted");
    invite.value = "valid";
    field("login").dispatchEvent(new Event("input"));
    submit.click();
    await waitFor(() => !field("app").hidden, "successful registration");
    assert.deepEqual(attempts.at(-1), {...credentials, invite_code:"valid"});
    assert.equal(invite.value, "");
});

function checkVoiceOverlayStreams(app, lang) {
    const edit = app.document.querySelector(".voice-overlay-edit");
    edit.click();
    const snapshot = app.window.driscordMedia.snapshot();
    const publish = detail => app.window.dispatchEvent(new CustomEvent("driscord-media-state", {detail}));
    const update = (self, peer) => publish({...snapshot, screenSharing:self, participants:[
        {...snapshot.participants[0], screenSharing:self},
        {identity:"8", name:"Peer", local:false, speaking:false, camera:false, screenSharing:peer, voice:"deafened"},
    ]});
    // No subscribed video tracks. The same two rows must follow publication changes.
    update(false, true);
    const [local, remote] = app.document.querySelectorAll(".overlay-person");
    const icons = row => [...row.querySelectorAll("svg")].filter(icon => icon.style.display !== "none")
        .map(icon => icon.querySelector("use").getAttribute("href"));
    assert.deepEqual(icons(local), ["#i-mic-off"]);
    assert.deepEqual(icons(remote), ["#i-screen", "#i-mic-off", "#i-headphones-off"]);
    assert.equal(remote.querySelector('svg[role="img"]').getAttribute("aria-label"),
        lang === "en" ? "Streaming" : "Ведёт трансляцию");
    update(true, false);
    assert.deepEqual(icons(local), ["#i-screen", "#i-mic-off"]);
    assert.deepEqual(icons(remote), ["#i-mic-off", "#i-headphones-off"]);
    publish(snapshot);
    assert.deepEqual(icons(local), ["#i-mic-off"]);
    edit.click();
}

test("WEB-06: negative DOM parity guard proves desktop-only controls never mount across login, workspace, voice, and settings", async t => {
    const forbiddenSettingKeys = new Set([
        "user.advanced.channel",
        "user.advanced.version",
        "user.advanced.update-actions",
        "user.general.keep-awake",
        "user.general.connection-server",
        "user.video.window-capture",
        "user.video.activity-resolution",
        "user.video.activity-size",
        "user.video.activity-fps",
    ]);
    const forbiddenIdentifiers = new Set([
        "updateTrackBox", "automaticUpdatesCheckBox", "releaseBox", "updateActionButton",
        "updateNotesBox", "updateDownloadProgress", "keepSystemAwakeCheckBox", "connectionServerBox",
        "videoEncoderBox", "refreshVideoEncodersButton", "windowCaptureMethodBox",
        "activityVideoResolutionBox", "activityVideoWidth", "activityVideoHeight",
        "applyActivityVideoSize", "activityVideoFpsBox", "cefActivityFileDialog", "cefActivityHost",
    ]);
    const forbiddenTextPatterns = [
        // Native self-updater / release channel / AppImage-NSIS
        /\bCheck for updates\b/i,
        /Проверить обновления/i,
        /\bAutomatic updates\b/i,
        /Автоматические обновления/i,
        /\bRestart and install\b/i,
        /Перезапустить и установить/i,
        /\bBy update channel\b/i,
        /По каналу обновлений/i,
        /\bUpdates are disabled in this build\b/i,
        /\bAppImage\b/i,
        /\bNSIS\b/i,
        // System tray settings (explicit Cyrillic range because JS \w is ASCII-only)
        /\b(?:system|minimize to|close to)\s+tray\b/i,
        /(?:системн[а-яё]+\s+|сворачивать\s+в\s+)тре[йяю]/i,
        // Native GPU adapter / hardware encoder picker & Windows capture methods
        /\bUnavailable;\s*using CPU\b/i,
        /Недоступно;\s*используется CPU/i,
        /\bChoose the GPU for sending video\b/i,
        /Выберите GPU для отправки видео/i,
        /\bWindows Graphics Capture\b/i,
        /\bGDI\s*\(classic\)/i,
        /\b(?:NVENC|VA-API|VAAPI|VideoToolbox|MediaFoundation|D3D11VA)\b/i,
        // CEF activity browser capture settings
        /\bActivity video\b/i,
        /Видео активности/i,
        /\bOutput resolution\b/i,
        /Разрешение вывода/i,
        /\bFrame rate limit\b/i,
        /Ограничение частоты кадров/i,
        /\bCEF\b/,
        // Global OS keybind grabber & click-through desktop overlay / desktop sleep
        /\bwhile Driscord is minimized\b/i,
        /\banother app is active\b/i,
        /Driscord свёрнут/i,
        /активно другое окно/i,
        /\bClicks pass through\b/i,
        /Нажатия проходят сквозь/i,
        /\bKeep device awake\b/i,
        /Не давать устройству засыпать/i,
        /\bConnection server\b/i,
        /Сервер подключения/i,
    ];

    function assertNoDesktopOnlyControls(elementsProvider, stageLabel) {
        for (const el of elementsProvider()) {
            const settingKey = el.dataset?.setting;
            if (settingKey) {
                assert.equal(forbiddenSettingKeys.has(settingKey), false,
                    `${stageLabel}: forbidden desktop-only data-setting "${settingKey}" mounted`);
            }
            const searchKey = el.dataset?.searchKey;
            if (searchKey) {
                assert.equal(forbiddenSettingKeys.has(searchKey), false,
                    `${stageLabel}: forbidden desktop-only data-search-key "${searchKey}" rendered`);
            }
            if (el.id) {
                assert.equal(forbiddenIdentifiers.has(el.id), false,
                    `${stageLabel}: forbidden desktop-only element id "${el.id}" mounted`);
            }
            // Inspect direct text nodes and user-facing attributes (excluding search alias metadata).
            const directText = el.childNodes
                .filter(node => node.nodeType === 3)
                .map(node => node.nodeValue)
                .join(" ")
                .trim();
            const candidates = [
                directText,
                el.getAttribute("aria-label"),
                el.getAttribute("title"),
                el.getAttribute("placeholder"),
            ].filter(Boolean);
            for (const text of candidates) {
                for (const pattern of forbiddenTextPatterns) {
                    assert.doesNotMatch(text, pattern,
                        `${stageLabel}: forbidden desktop-only copy "${text}" matched ${pattern}`);
                }
            }
        }
    }

    // Positive controls proving the detector itself catches both EN and RU desktop-only strings and keys (L2).
    const fakeEl = ({ id = "", setting = "", searchKey = "", text = "" }) => ({
        id,
        dataset: { ...(setting ? { setting } : {}), ...(searchKey ? { searchKey } : {}) },
        childNodes: text ? [{ nodeType: 3, nodeValue: text }] : [],
        getAttribute: () => null,
    });
    for (const sample of [
        { text: "системный трей" },
        { text: "Minimize to tray" },
        { text: "Check for updates" },
        { text: "Проверить обновления" },
        { text: "NVENC" },
        { text: "Windows Graphics Capture" },
        { text: "Activity video" },
        { text: "Clicks pass through to the app below." },
        { text: "while Driscord is minimized" },
        { setting: "user.advanced.channel" },
        { searchKey: "user.video.window-capture" },
        { id: "videoEncoderBox" },
    ]) {
        assert.throws(() => assertNoDesktopOnlyControls(() => [fakeEl(sample)], "detector-positive-control"),
            `detector must reject desktop-only sample ${JSON.stringify(sample)}`);
    }

    const serverSummary = {
        id: 1, name: "Parity Server", role: "owner", avatar_url: null, version: 1,
        permissions: ["manage_channels"],
    };
    const serverDocument = {
        id: 1, name: "Parity Server", description: "", role: "owner", owner_id: 7,
        created_at: "2026-12-20T00:00:00Z", avatar_url: null, version: 1,
        permissions: ["manage_channels"],
        channels: [
            { id: 10, name: "general", kind: "text", position: 0, permissions: ["view_channel", "send_messages"] },
            { id: 11, name: "Voice", kind: "voice", position: 1, permissions: ["view_channel", "connect", "speak"] },
            { id: 12, name: "Office", kind: "space", position: 2, permissions: ["view_channel", "connect"] },
        ],
        members: [{ user: { id: 7, username: "tester", display_name: "Tester", avatar_url: null, version: 1 }, role: "owner", joined_at: "2026-12-20T00:00:00Z" }],
    };

    const requiredControlsByPage = {
        account: ['[data-setting="user.account.display-name"]', '[data-setting="user.account.avatar"]'],
        profile: ['[data-setting="user.account.profile-banner"]'],
        general: ['[data-setting="user.general.scale"]', '[data-setting="user.general.keep-displays-on"]', '[data-setting="user.general.overlay-enabled"]'],
        audio: ['[data-setting="user.audio.input-device"]', '[data-setting="user.audio.noise-suppression"]'],
        camera: ['[data-setting="user.video.camera-background-mode"]', '[data-setting="user.video.bitrate-mode"]', '[data-setting="user.video.acceleration"]', '[data-setting="user.video.local-preview-fps"]'],
        keys: ['[data-setting="user.keybinds/0"]', ".keybinds-help"],
        advanced: ['[data-setting="user.advanced.client-logs"]'],
        spaces: ['[data-setting="user.spaces.monitor-playback"]'],
        appearance: ['[data-setting="user.appearance.theme"]'],
    };

    for (const lang of ["ru", "en"]) {
        await t.test(`rendered Web DOM parity (${lang})`, async st => {
            const app = await bootStagedWebApp(st, {
                lang,
                origin: "https://127.0.0.1:8080",
                hasWakeLock: true,
                async onFetch(url) {
                    switch (url.pathname) {
                        case "/auth/login":
                            return Response.json({ user_id: 7, access_token: "parity-access", refresh_token: makeRefreshJwt(7) });
                        case "/servers":
                            return Response.json([serverSummary]);
                        case "/servers/1":
                            return Response.json(serverDocument);
                        case "/servers/1/channels/10/messages/history":
                            return Response.json({ messages: [], has_more: false });
                        case "/servers/1/channels/11/livekit-token":
                            return Response.json({ url: "wss://example.invalid", token: "voice-token" });
                        default:
                            return undefined;
                    }
                },
            });
            const loginForm = app.document.getElementById("login");
            await waitFor(
                () => !app.auth.hidden && loginForm.ariaBusy === "false",
                `${lang}: login view ready`,
            );

            // 1. Login view (including registration tab).
            assert.equal(app.document.documentElement.lang, lang);
            assert.equal(app.auth.hidden, false, `${lang}: login view must be visible before sign-in`);
            assertNoDesktopOnlyControls(app.allElements, `${lang}/login`);
            app.document.getElementById("register-tab").click();
            assertNoDesktopOnlyControls(app.allElements, `${lang}/register`);
            app.document.getElementById("login-tab").click();

            // 2. Authenticated workspace view (sign in + gateway ready + server channels incl. space).
            app.document.getElementById("username").value = "tester";
            app.document.getElementById("password").value = "secret";
            loginForm.dispatchEvent(new Event("input"));
            app.document.getElementById("submit").click();
            await waitFor(
                () => !app.document.getElementById("app").hidden && app.sockets.length >= 1,
                `${lang}: workspace and gateway ready after login`,
            );

            const gateway = app.sockets.at(-1);
            gateway.onopen?.();
            gateway.onmessage?.({
                data: JSON.stringify({
                    type: "ready",
                    self: { id: 7, username: "tester", display_name: "Tester", avatar_url: null },
                    servers: [serverSummary],
                    presence: [],
                    conversations: [],
                    spaces_enabled: true,
                }),
            });
            await waitFor(
                () => app.document.querySelector('#servers button[data-id="1"]') !== null,
                `${lang}: server button rendered`,
            );
            app.document.querySelector('#servers button[data-id="1"]').click();
            gateway.onmessage?.({ data: JSON.stringify({ type: "server", server: serverDocument }) });
            await waitFor(
                () => app.document.querySelector('#channels button[data-id="11"]') !== null,
                `${lang}: server voice channel rendered`,
            );
            assertNoDesktopOnlyControls(app.allElements, `${lang}/workspace`);

            // 3. Active voice view (join voice channel and assert real join + connected state + call-stage mount).
            app.document.querySelector('#channels button[data-id="11"]').click();
            await waitFor(
                () => app.mediaJoins.length === 1
                    && !app.document.getElementById("call").hidden
                    && app.document.getElementById("voice-status").classList.contains("connected")
                    && app.document.querySelector(".call-action-bar") !== null,
                `${lang}: voice join connected and call stage mounted`,
            );
            assert.equal(app.mediaJoins.length, 1);
            assert.ok(app.document.querySelector('.call-action-bar [data-control="mic"]'));
            assertNoDesktopOnlyControls(app.allElements, `${lang}/voice`);

            // 4. Settings views: open dialog, visit every settings tab, and prove each page activates & mounts its controls.
            app.document.getElementById("settings").click();
            const dialog = app.document.getElementById("preferences");
            await waitFor(() => dialog && dialog.open, `${lang}: settings dialog open`);

            const expectedPages = ["account", "profile", "general", "audio", "camera", "keys", "advanced", "spaces", "appearance"];
            const navButtons = [...dialog.querySelectorAll("nav button[data-page]")];
            assert.deepEqual(navButtons.map(b => b.dataset.page), expectedPages, `${lang}: expected 9 web settings tabs`);
            const allPanels = [...dialog.querySelectorAll("section[data-page]")];

            for (const navButton of navButtons) {
                const page = navButton.dataset.page;
                const panel = dialog.querySelector(`section[data-page="${page}"]`);
                assert.ok(panel, `${lang}: missing panel for ${page}`);
                navButton.click();
                const requiredSelectors = requiredControlsByPage[page];
                await waitFor(
                    () => navButton.getAttribute("aria-current") === "true"
                        && !panel.hidden
                        && requiredSelectors.every(selector => panel.querySelector(selector) !== null),
                    `${lang}: settings page "${page}" active with mounted controls`,
                );
                for (const other of allPanels) {
                    if (other !== panel) assert.equal(other.hidden, true, `${lang}: inactive panel ${other.dataset.page} must stay hidden`);
                }
                if (page === "general") checkVoiceOverlayStreams(app, lang);
                if (page === "advanced") {
                    const controls = panel.querySelectorAll(".diagnostic-controls");
                    assert.equal(controls.length, 2);
                    for (const [index, control] of [...controls].entries()) {
                        const info = control.querySelector("button");
                        const tip = control.querySelector('[role="tooltip"]');
                        const toggle = control.querySelector('[role="switch"]');
                        assertControlInteractive(info, "diagnostics information");
                        assert.equal(info.getAttribute("aria-describedby"), tip.id);
                        assert.match(tip.textContent, (lang === "en"
                            ? [/response code/, /packet loss/]
                            : [/код ответа/, /потери пакетов/])[index]);
                        assert.equal(toggle.checked, true);
                        const mouse = type => Object.assign(new Event(type, {cancelable: true}), {pointerType: "mouse"});
                        info.dispatchEvent(mouse("pointerenter"));
                        assert.equal(tip.matches(":popover-open"), true);
                        info.dispatchEvent(mouse("click"));
                        assert.equal(tip.matches(":popover-open"), true);
                        info.dispatchEvent(mouse("pointerleave"));
                        assert.equal(tip.matches(":popover-open"), false);
                        assert.equal(toggle.checked, true);
                    }
                }
                assertNoDesktopOnlyControls(app.allElements, `${lang}/settings/${page}`);
            }

            // Verify Camera/Video tab renders ONLY the 3 anchored browser codec options under user.video.acceleration.
            dialog.querySelector('nav button[data-page="camera"]').click();
            await waitFor(
                () => {
                    const row = dialog.querySelector('[data-setting="user.video.acceleration"]');
                    return row && row.querySelectorAll('[role="option"]').length === 3;
                },
                `${lang}: video codec preference options populated`,
            );
            const accelRow = dialog.querySelector('[data-setting="user.video.acceleration"]');
            const accelOptions = [...accelRow.querySelectorAll('[role="option"]')].map(opt => opt.textContent);
            assert.equal(accelOptions.length, 3);
            assert.match(accelOptions[0], lang === "en" ? /^Automatic \(H\.264, GPU\)$/ : /^Автоматически \(H\.264, GPU\)$/);
            assert.match(accelOptions[1], lang === "en" ? /^AV1 \(software, CPU\)$/ : /^AV1 \(программно, CPU\)$/);
            assert.match(accelOptions[2], lang === "en" ? /^H\.264 \(hardware, GPU\)$/ : /^H\.264 \(аппаратно, GPU\)$/);

            // Verify Keybinds tab explicitly states browser-tab focus scope (no global OS hotkey grabber).
            dialog.querySelector('nav button[data-page="keys"]').click();
            await waitFor(
                () => !dialog.querySelector('section[data-page="keys"]').hidden,
                `${lang}: keybinds panel active`,
            );
            const keybindsHelp = dialog.querySelector(".keybinds-help")?.textContent ?? "";
            assert.match(keybindsHelp, lang === "en" ? /focused in this browser tab/i : /в фокусе этой вкладки/i);

            // Verify Advanced tab contains client logs only and zero native update controls.
            dialog.querySelector('nav button[data-page="advanced"]').click();
            await waitFor(
                () => !dialog.querySelector('section[data-page="advanced"]').hidden,
                `${lang}: advanced panel active`,
            );
            const advancedPanel = dialog.querySelector('section[data-page="advanced"]');
            const advancedKeys = [...advancedPanel.querySelectorAll("[data-setting]")].map(el => el.dataset.setting);
            assert.deepEqual(advancedKeys, ["user.advanced.client-logs"]);

            // Verify live Settings Search excludes desktop-only controls by BOTH key and rendered text across shared & unlisted keys.
            const searchInput = dialog.querySelector('.settings-search input[type="search"]');
            const searchResults = dialog.querySelector(".settings-results");
            assert.ok(searchInput && searchResults);
            searchInput.value = lang === "en" ? "microphone" : "микрофон";
            searchInput.dispatchEvent(new Event("input"));
            const positiveKeys = [...searchResults.querySelectorAll("button[data-search-key]")].map(b => b.dataset.searchKey);
            assert.ok(positiveKeys.includes("user.audio.input-device"), `${lang}: positive settings search control must match`);

            for (const query of [
                "update", "обновления", "window capture", "WGC", "GDI",
                "activity video", "tray", "трей", "keep device awake", "connection server", "CEF",
                "GPU", "acceleration", "ускорение", "global", "overlay", "оверлей", "keybinds", "клавиши",
            ]) {
                searchInput.value = query;
                searchInput.dispatchEvent(new Event("input"));
                assertNoDesktopOnlyControls(
                    () => [searchResults, ...searchResults.querySelectorAll("*")],
                    `${lang}/settings-search/${query}`,
                );
            }
        });
    }
});
