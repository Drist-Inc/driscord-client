import assert from "node:assert/strict";
import {fileURLToPath} from "node:url";
import {test} from "node:test";
import {loadEsbuild} from "../web-preview/bundle-media.mjs";
import {translateMarkup, translations} from "./english.js";
import {resolveOrnament, selectVariant} from "../qml/ui/ornaments.mjs";

test("the release staging script can import English labels before the WASM build", () => {
    assert.equal(typeof translateMarkup, "function");
    assert.equal(translations["Настройки"], "Settings");
});

async function importTypeScript(path) {
    const {outputFiles} = await loadEsbuild().build({
        entryPoints: [fileURLToPath(new URL(path,import.meta.url))], bundle:true, write:false, format:"esm",
        alias: {"driscord-ornaments":fileURLToPath(new URL("../qml/ui/ornaments.mjs",import.meta.url))}
    });
    return import("data:text/javascript;base64," + Buffer.from(outputFiles[0].contents).toString("base64"));
}

const {audioProcessingPreferences, mediaFields, mediaSearchPreferences} = await importTypeScript("./settings/media-fields.ts");
const {rankSettings} = await importTypeScript("./settings/matcher.ts");
const {ChannelPermissions, targetKey} = await importTypeScript("./settings/channel-permissions.ts");
const {ChannelDraft, voiceRegionReason} = await importTypeScript("./settings/channel-draft.ts");

test("channel save separates region, media and name changes", () => {
    const channel = {id:"1",name:"general",voice:true,region:"cz"};
    const state = {regions:["cz","ru"],regionsLoading:false,regionsAvailable:true};
    const draft = new ChannelDraft(channel);
    assert.equal(draft.changes(channel,state,true),undefined);
    draft.region = "ru";
    assert.equal(draft.changes(channel,{...state,regionsLoading:true},true),undefined);
    assert.equal(draft.changes(channel,{...state,regionsAvailable:false},true),undefined);
    assert.equal(draft.changes(channel,{...state,regions:["cz"]},true),undefined);
    assert.deepEqual(draft.changes(channel,state,true),{rename:undefined,media:null,region:"ru"});
    draft.region = "";
    assert.equal(draft.changes(channel,state,true).region,"");
    draft.media.stream_max_fps = "60";
    draft.name = " voice ";
    assert.deepEqual(draft.changes(channel,{...state,regionsLoading:true},false),{
        rename:undefined,media:{voice_bitrate:64,stream_audio_bitrate:128,stream_max_fps:60},region:undefined
    });
    assert.equal(draft.changes(channel,state,true).rename,"voice");
    assert.ok(voiceRegionReason({...state,regions:[]},""));
    assert.equal(voiceRegionReason({...state,regions:[]},"cz"),"");
});

test("channel refresh keeps edited fields and adopts untouched settings", () => {
    const channel = {id:"1",name:"general",voice:true,region:"",accent:"#5533ff"};
    const draft = new ChannelDraft(channel);
    draft.accent="#11AB99";
    draft.media.voice_bitrate="96";
    draft.refresh(channel,{...channel,name:"work",region:"cz",accent:"#6633ff",media:{voice_bitrate:128,stream_audio_bitrate:224}});
    assert.equal(draft.name,"work");
    assert.equal(draft.accent,"#11AB99");
    assert.equal(draft.region,"cz");
    assert.equal(draft.media.voice_bitrate,"96");
    assert.equal(draft.media.stream_audio_bitrate,"224");
    draft.refresh(channel,{...channel,accent:"#11ab99"});
    assert.equal(draft.accent,"#11ab99");
});
const {appearanceCells,appearanceGrid} = await importTypeScript("./account/appearance-grid.ts");
const {AvatarCrop} = await importTypeScript("./account/avatar-crop.ts");
const {settingsSlide,settingsBackTarget} = await importTypeScript("./settings/mobile-home.ts");
const {effectAtlas, validFrameSlice, syncAnimation} = await importTypeScript("./ui/profile-ornament.ts");

test("ornaments prefer a theme override, then the family, then the default", () => {
    const variants = {default:()=>0, pixel:()=>1, themes:{"classic-98-graphite":()=>2}};
    assert.equal(selectVariant(variants,"classic-98-graphite").paint,variants.themes["classic-98-graphite"]);
    assert.equal(selectVariant(variants,"classic-98").paint,variants.pixel);
    for (const id of ["classic-hl1","custom","constructor","pixel","hud",undefined])
        assert.equal(selectVariant(variants,id).paint,variants.default);
    for (const [kind,style] of [["avatar",""],["frame","tech"],["effect","stars"]]) {
        const download = {id:"new",style,asset:{url:"image.png"}};
        assert.deepEqual(resolveOrnament("classic-98",kind,download),resolveOrnament("dark",kind,download));
    }
});

test("themed overlays preserve the animated artwork and its playback rate", () => {
    const asset = Object.freeze({url:"animation.png", frames:24, fps:12});
    for (const id of ["kintsugi","bathyscaphe","risograph","film-reel","mars-post","stained-glass"]) {
        const effect = Object.freeze({id,asset});
        for (const theme of ["dark","classic-98","classic-98-graphite","classic-hl1"]) {
            const artwork = resolveOrnament(theme,"effect",effect);
            assert.equal(artwork.asset,asset);
            assert.equal(effectAtlas(artwork.asset).fps,12);
            assert.equal(typeof artwork.overlay==="function",theme!=="dark");
        }
    }
});

test("avatar, card and effect painters follow the viewer's theme without changing the selection", () => {
    for (const [kind,item] of [["avatar",{id:"rose-cat",shape:"cat-ears"}],
                               ["frame",{id:"risograph",style:"gradient"}],
                               ["effect",{id:"risograph",style:"confetti"}]]) {
        Object.freeze(item);
        const paint = theme=>resolveOrnament(theme,kind,item).paint;
        const original = paint("dark"), pixel = paint("classic-98"), hud = paint("classic-hl1");
        assert.equal(typeof original,"function");
        assert.equal(typeof pixel,"function");
        assert.equal(typeof hud,"function");
        assert.equal(paint("classic-98-graphite"),pixel);
        assert.notEqual(pixel,hud);
        assert.notEqual(pixel,original);
        assert.notEqual(hud,original);
        assert.equal(paint("light"),original);
    }
});

test("avatar crop fits a 320 preview around the 256 aperture and reports source pixels", () => {
    const landscape = new AvatarCrop(640, 320);
    assert.equal(landscape.zoom, 1);
    assert.deepEqual(landscape.rect, {x:-96,y:32,width:512,height:256});
    assert.deepEqual(landscape.source, {x:160,y:0,size:320});

    const portrait = new AvatarCrop(320, 640);
    assert.deepEqual(portrait.rect, {x:32,y:-96,width:256,height:512});
    assert.deepEqual(portrait.source, {x:0,y:160,size:320});
});

test("avatar crop pans in QML preview pixels and clamps the aperture to the image", () => {
    const crop = new AvatarCrop(640, 320);
    crop.pan(1000, -1000);
    assert.deepEqual(crop.rect, {x:32,y:32,width:512,height:256});
    assert.deepEqual(crop.source, {x:0,y:0,size:320});
});

test("avatar crop zooms around the pointer, clamps zoom and resets", () => {
    const crop = new AvatarCrop(640, 480);
    const sourceAt = (x, y) => {
        const rect = crop.rect;
        return {x:(x - rect.x) * crop.width / rect.width, y:(y - rect.y) * crop.height / rect.height};
    };
    const before = sourceAt(80, 160);
    crop.zoomAt(80, 160, 2);
    const after = sourceAt(80, 160);
    assert.ok(Math.abs(before.x - after.x) < 1e-10);
    assert.ok(Math.abs(before.y - after.y) < 1e-10);
    crop.setZoom(8);
    assert.equal(crop.zoom, 3);
    crop.reset();
    assert.equal(crop.zoom, 1);
    assert.deepEqual(crop.source, {x:80,y:0,size:480});
});

test("a stalled voice import times out without blocking a later attempt", async t => {
    const {loadVoice} = await importTypeScript("./settings/voice-loader.ts");
    let expire;
    t.mock.method(globalThis, "setTimeout", (fn, delay) => {
        assert.equal(delay, 15000);
        expire = fn;
        return 42;
    });
    const clear = t.mock.method(globalThis, "clearTimeout", () => {});
    const stalled = loadVoice(() => new Promise(() => {}));
    expire();
    await assert.rejects(stalled, /timed out/);
    const voice = {};
    assert.equal(await loadVoice(async () => voice), voice);
    assert.equal(clear.mock.callCount(), 2);
});

test("diagnostics default on per account and respect saved choices and storage failures", async t => {
    const {preferences, telemetryChoice, setTelemetryChoice} = await importTypeScript("./settings/preferences.ts");
    const original = ["location", "localStorage", "sessionStorage"].map(key =>
        [key, Object.getOwnPropertyDescriptor(globalThis, key)]);
    t.after(() => {
        for (const [key, desc] of original) {
            if (desc) Object.defineProperty(globalThis, key, desc);
            else delete globalThis[key];
        }
    });
    const records = new Map();
    const tab = new Map();
    const denied = () => { throw new DOMException("blocked", "SecurityError"); };
    const full = () => { throw new DOMException("full", "QuotaExceededError"); };
    const storage = {
        getItem: key => records.get(key) ?? null,
        setItem: (key, value) => records.set(key, value),
        removeItem: key => records.delete(key),
    };
    Object.defineProperties(globalThis, {
        location: {configurable:true, value:{protocol:"https:"}},
        localStorage: {configurable:true, value:storage},
        sessionStorage: {configurable:true, value:{
            getItem:key=>tab.get(key) ?? null, setItem:(key,value)=>tab.set(key,value), removeItem:key=>tab.delete(key),
        }},
    });
    assert.equal(telemetryChoice(), undefined);
    assert.equal(telemetryChoice("7"), true);
    assert.equal(telemetryChoice("7", true), true);
    assert.equal(setTelemetryChoice("7", false), false);
    assert.equal(records.get("driscord-telemetry:7"), "false");
    assert.equal(telemetryChoice("7", true), true);
    assert.equal(setTelemetryChoice("7", false, true), false);
    assert.equal(records.get("driscord-media-telemetry:7"), "false");
    tab.clear();
    assert.equal(telemetryChoice("7"), false);
    assert.equal(telemetryChoice("8"), true);
    assert.equal(telemetryChoice("8", true), true);
    tab.set("driscord-media-telemetry:8", "false");
    assert.equal(telemetryChoice("8", true), false);
    assert.equal(setTelemetryChoice("7", true), true);
    assert.equal(telemetryChoice("7", true), false);
    assert.equal(telemetryChoice("7"), true);
    assert.equal(records.get("driscord-telemetry:7"), "true");
    storage.setItem = full;
    assert.equal(setTelemetryChoice("8", true), undefined);
    assert.equal(telemetryChoice("8"), false);
    assert.equal(setTelemetryChoice("7", false), undefined);
    assert.equal(telemetryChoice("7"), false);
    assert.equal(tab.get("driscord-telemetry:7"), "false");
    storage.setItem = (key, value) => records.set(key, value);
    assert.equal(setTelemetryChoice("7", true), true);
    assert.equal(tab.has("driscord-telemetry:7"), false);
    Object.defineProperty(globalThis, "localStorage", {configurable:true, get:denied});
    assert.equal(preferences.getItem("layout"), null);
    preferences.setItem("layout", "compact");
    assert.equal(preferences.getItem("layout"), "compact");
    preferences.removeItem("layout");
    assert.equal(preferences.getItem("layout"), null);
    assert.equal(telemetryChoice("9"), undefined);
    assert.equal(setTelemetryChoice("9", true), undefined);
});

test("DisplayNameText adjusts both name colours against the QML surface", async () => {
    const {withContrast} = await importTypeScript("./ui/color-selection.ts");
    assert.equal(withContrast("#DDDDDD", "#FFFFFF"), "#6F6F6F");
    assert.equal(withContrast("#DDDDDD", "#202024"), "#DDDDDD");
    assert.equal(withContrast("#E9F3F0", "#202024"), "#E9F3F0");
    assert.equal(withContrast("#58767C", "#202024"), "#799196");
    assert.equal(withContrast("#58767C", "#FFFFFF"), "#58767C");
    assert.equal(withContrast("#6E57C3", "#202024"), "#9A89D5");
    assert.equal(withContrast("#000000", "#000000"), "#808080");
    assert.equal(withContrast("invalid", "#202024"), "");
});

test("AvatarOrnament uses the Qt highlight and shade for all five vector shapes", async () => {
    const {ornamentColors} = await importTypeScript("./ui/color-selection.ts");
    for (const [tint, highlight, shade] of [
        ["#79BDF6","#F4FAFF","#335069"], ["#63DFCF","#C5FFF8","#2A5F58"],
        ["#EFA3BD","#FFFFFF","#664550"], ["#A5D68D","#F4FFEE","#465B3C"],
        ["#F2C16D","#FFF5E4","#67522E"],
    ]) assert.deepEqual(ornamentColors(tint, "#202024"), {highlight, shade});
    assert.equal(ornamentColors("#EFA3BD", "#FFFFFF").highlight, "#666666");
});

test("colour selection preserves exact RGB on entry and hue through grey and black", async () => {
    const {fromHex, toHex} = await importTypeScript("./ui/color-selection.ts");
    for (const color of ["#000000","#ffffff","#5865f2","#fa00aa","#4bd234","#014aee","#e30201","#dddddd"])
        assert.equal(toHex(fromHex(color)), color.toUpperCase());
    const hue = fromHex("#00FF80").hue;
    for (const neutral of ["#808080","#000000","#FFFFFF"]) {
        const hsv = fromHex(neutral, hue);
        assert.equal(hsv.hue, hue);
        assert.equal(hsv.saturation, 0);
        assert.equal(toHex({...hsv, saturation:1, value:1}), "#00FF80");
    }
    assert.equal(toHex({hue:1, saturation:1, value:1}), "#FF0000");
    assert.equal(toHex({hue:0, saturation:0, value:0.5}), "#808080");
});

test("Space colour triangle and marker are inverses and clamp drags beyond the edges", async () => {
    const {roomColorAt, roomColorMarker} = await importTypeScript("./space/room-color.ts");
    const {fromHex, toHex} = await importTypeScript("./ui/color-selection.ts");
    const at = (x, y) => toHex(roomColorAt(1 / 3, x, y, 258, 210));
    assert.equal(at(129, -5), "#00FF00");
    assert.equal(at(-10, 260), "#FFFFFF");
    assert.equal(at(270, 210), "#000000");
    assert.equal(at(0, 105), "#80FF80");
    assert.equal(at(258, 105), "#008000");
    for (const hex of ["#5865F2", "#23A559", "#CCCCCC", "#000000", "#FFFFFF"]) {
        const hsv = fromHex(hex);
        const {x, y} = roomColorMarker(hsv);
        assert.equal(toHex(roomColorAt(hsv.hue, x * 258, y * 210, 258, 210)), hex);
    }
});

test("Notices prioritise known local errors, server detail, HTTP status and fault in desktop order", async () => {
    const {failureText} = await importTypeScript("./ui/notices.ts");
    assert.equal(failureText("log_report_admin_missing","raw",403,"forbidden","sendReport"),
        "Не удалось отправить логи админу: Учётная запись админа не найдена. Экспортируйте логи и свяжитесь с поддержкой.");
    assert.equal(failureText("request_timeout","<detail> $&",429,"offline","send failed"),
        "Не удалось отправить сообщение: <detail> $&");
    assert.match(failureText("request_timeout","",429,"offline"),/^Время ожидания/);
    assert.match(failureText("","",413,"refused","sendReport"),/Файл превышает/);
    assert.match(failureText("","",415,"refused"),/^Этот тип файла/);
    assert.match(failureText("constructor","",429,"refused"),/^Слишком много запросов/);
    assert.equal(failureText("__proto__","",0,"offline"),"Не удалось связаться с сервером. Проверьте соединение и повторите попытку.");
    assert.equal(failureText("","",401,"unauthorized","login"),"Неверное имя пользователя или пароль.");
    assert.equal(failureText("","denied",401,"unauthorized","login"),"denied");
    assert.equal(failureText("","",0,"","upload too large",64),"Размер файлов не должен превышать 64 МБ");
    assert.equal(failureText("","",0,"","history failed"),"Не удалось загрузить сообщения");
    assert.equal(failureText("","retry",0,"","clear history failed"),"Не удалось очистить историю. Попробуйте ещё раз. retry");
});

test("mobile settings Back visits search results, clears the query, returns home, then closes", () => {
    assert.equal(settingsBackTarget("громкость", false, true), "results");
    assert.equal(settingsBackTarget("громкость", true, true), "clear");
    assert.equal(settingsBackTarget("  ", false, true), "home");
    assert.equal(settingsBackTarget("", false, false), "close");
    assert.equal(settingsBackTarget("test", false, false), "results");
    assert.equal(settingsBackTarget("test", true, false), "clear");
});

test("mobile settings slide only between home and an open page", () => {
    assert.equal(settingsSlide(false, "camera", undefined), undefined);
    assert.equal(settingsSlide(false, undefined, "audio"), undefined);
    assert.equal(settingsSlide(true, undefined, "profile"), "forward");
    assert.equal(settingsSlide(true, "audio", undefined), "back");
    assert.equal(settingsSlide(true, "camera", "audio"), undefined);
    assert.equal(settingsSlide(true, undefined, undefined), undefined);
});

test("ProfileOrnament uses artwork only for a complete atlas or a frame with a stretchable center", () => {
    const art={url:"sample.png",frames:17,fps:12,slice:24};
    const image=(naturalWidth,naturalHeight)=>({naturalWidth,naturalHeight});
    assert.deepEqual(effectAtlas(art,image(400,300)),{url:art.url,frames:17,fps:12,columns:8,rows:3});
    assert.equal(effectAtlas({...art,frames:3},image(90,17)).columns,3);
    for(const size of [image(399,300),image(400,299),image(0,0)])
        assert.equal(effectAtlas(art,size),undefined);
    for(const invalid of [{frames:1},{frames:61},{fps:0},{fps:31},{fps:2.5},{url:""}])
        assert.equal(effectAtlas({...art,...invalid}),undefined);
    assert.equal(validFrameSlice(art,image(49,49)),24);
    for(const size of [image(48,100),image(100,48),image(0,0)])
        assert.equal(validFrameSlice(art,size),0);
    assert.equal(validFrameSlice({...art,slice:1.2}),0);
});

test("ornament pause preserves the atlas cell, resets reduced motion and restores static Canvas opacity", () => {
    const animation={playState:"running",currentTime:580,
        pause(){this.playState="paused";},play(){this.playState="running";}};
    syncAnimation(animation,true,false,false);
    assert.equal(animation.playState,"paused");
    assert.equal(animation.currentTime,580);
    syncAnimation(animation,true,true,false);
    assert.equal(animation.playState,"running");
    assert.equal(animation.currentTime,580);
    syncAnimation(animation,true,true,true);
    assert.equal(animation.playState,"paused");
    assert.equal(animation.currentTime,0);
    syncAnimation(animation,false,true,true);
    assert.equal(animation.currentTime,2600);
    syncAnimation(animation,false,true,false);
    assert.equal(animation.playState,"running");
    assert.equal(animation.currentTime,0);
});

test("theme catalog reserves the trailing scrollbar gap even after filtering to one card", () => {
    assert.deepEqual(appearanceCells(704,92), {columns:6, gap:18, tileWidth:99});
    assert.deepEqual(appearanceCells(342,92), {columns:3, gap:18, tileWidth:96});
    assert.equal(appearanceCells(329,92).columns, 2);
    assert.equal(appearanceCells(330,92).columns, 3);
});

test("profile options keep the QML card aspect and row height when the catalog scrolls", () => {
    const grid = appearanceGrid(416, true);
    assert.deepEqual(grid, {columns:2, gap:18, tileWidth:190, tileHeight:130});
    const rows = Math.ceil(10 / grid.columns);
    assert.equal(rows * (grid.tileHeight + 8), 690);
    assert.equal(appearanceGrid(323, true).columns, 1);
    assert.equal(appearanceGrid(324, true).columns, 2);
    assert.deepEqual(appearanceGrid(416, false), {columns:3, gap:18, tileWidth:120, tileHeight:102});
    assert.equal(appearanceGrid(90, true).tileHeight, 64);
});
const input = {key:"input",title:"Input device",hint:"Choose an audio input",aliases:["microphone mic микрофон input device устройство ввода"],path:"Audio"};
const volume = {key:"volume",title:"Громкость устройства",hint:"Adjust loudness",aliases:["microphone volume микрофон"],path:"Audio"};
const keys = (entries, query) => rankSettings(entries, query).map(entry => entry.key);

test("web voice defaults to RNNoise and keeps the saved microphone settings", () => {
    assert.deepEqual(audioProcessingPreferences(), {echo:true, gain:true, rnnoiseThreshold:80, noise:"rnnoise"});
    for (const noise of ["off", "webrtc", "rnnoise"]) {
        const saved = {noise, echo:false, gain:false, rnnoiseThreshold:42};
        assert.deepEqual(audioProcessingPreferences(saved), saved);
    }
});

test("media search follows the QML camera image and RNNoise inclusion rules before opening settings", () => {
    const saved = new Map();
    const index = () => mediaSearchPreferences(key => saved.get(key));
    assert.equal(mediaFields.background.key, "user.video.camera-background-mode");
    assert.equal(mediaFields.backgroundImage.key, "user.video.camera-background-image");
    for (const raw of [undefined, "{", "null", '{"background":"off"}', '{"background":"blur"}']) {
        saved.set("driscord.camera-settings", raw);
        assert.equal(index().included("background"), true);
        assert.equal(index().included("backgroundImage"), false);
    }
    saved.set("driscord.camera-settings", '{"background":"image"}');
    assert.equal(index().included("backgroundImage"), true);
    for (const raw of [undefined, "{", '{"gain":false}', '{"noise":null}', '{"noise":"rnnoise"}']) {
        saved.set("driscord.audio-processing", raw);
        assert.equal(index().included("threshold"), true);
    }
    for (const noise of ["webrtc", "off"]) {
        saved.set("driscord.audio-processing", JSON.stringify({noise}));
        assert.equal(index().included("threshold"), false);
    }
    assert.equal(mediaSearchPreferences(() => { throw Error("unavailable"); }).included("backgroundImage"), false);
});

test("settings matcher finds titles and synonyms in English and Russian", () => {
    const entries = [input, volume];
    assert.deepEqual(keys(entries, "input"), ["input"]);
    assert.deepEqual(keys(entries, "устройство"), ["input", "volume"]);
    assert.deepEqual(keys(entries, "microphone"), ["input", "volume"]);
    assert.deepEqual(keys(entries, "МИКРОФОН"), ["input", "volume"]);
});

test("settings matcher applies accent normalization and bounded fuzzy prefixes", () => {
    const entries = [{key:"tree",title:"ёлка",hint:"",aliases:[],path:""}];
    assert.deepEqual(keys(entries, "елка"), ["tree"]);
    assert.deepEqual(keys(entries, "е\u0308лка"), ["tree"]);
    assert.deepEqual(keys([input], "mic"), ["input"]);
    assert.deepEqual(keys([input], "microhpone"), ["input"]);
    assert.deepEqual(keys([{key:"long",title:"abcdefgh",hint:"",aliases:[],path:""}], "abx"), []);
    assert.deepEqual(keys([{key:"long",title:"abcdefgh",hint:"",aliases:[],path:""}], "abxd"), ["long"]);
});

test("settings matcher corrects keyboard layout including punctuation keys", () => {
    const entries = [
        {key:"echo",title:"эхо",hint:"",aliases:[],path:""},
        {key:"ha",title:"ха",hint:"",aliases:[],path:""},
        input,
    ];
    assert.deepEqual(keys(entries, "'[j"), ["echo"]);
    assert.deepEqual(keys(entries, "[f"), ["ha"]);
    assert.deepEqual(keys([input], "vbrjh"), ["input"]);
    assert.deepEqual(keys(entries, "'[j [j"), []);
    assert.deepEqual(keys(entries, "[j '[j"), []);
});

test("settings matcher requires all query words and deduplicates repeated tokens", () => {
    const entries = [input, volume];
    assert.deepEqual(keys(entries, "volume microphone"), ["volume"]);
    assert.deepEqual(keys(entries, "microphone volume"), ["volume"]);
    assert.deepEqual(keys(entries, "microphone microphone"), ["input", "volume"]);
    assert.deepEqual(keys(entries, "microphone,volume"), ["volume"]);
    assert.deepEqual(keys([input], "microphone unknown"), []);
    assert.deepEqual(keys(entries, ""), []);
});

test("settings matcher ranks exact titles before aliases and fuzzy matches", () => {
    const entries = [
        {key:"fuzzy",title:"microhpone",hint:"",aliases:[],path:""},
        {key:"alias",title:"",hint:"",aliases:["microphone"],path:""},
        {key:"title-later",title:"microphone",hint:"",aliases:[],path:""},
        {key:"title-earlier",title:"microphone",hint:"",aliases:[],path:""},
    ];
    assert.deepEqual(keys(entries, "microphone"), ["title-later", "title-earlier", "alias", "fuzzy"]);
    const fields = [
        {key:"hint",title:"",hint:"voice",aliases:[],path:""},
        {key:"alias",title:"",hint:"",aliases:["voice"],path:""},
        {key:"title",title:"voice",hint:"",aliases:[],path:""},
    ];
    assert.deepEqual(keys(fields, "voice"), ["title", "alias", "hint"]);
    const transposed = [{key:"transposed",title:"microphone",hint:"",aliases:[],path:""}];
    assert.deepEqual(keys(transposed, "mcirophone"), ["transposed"]);
});

test("settings matcher preserves long exact, prefix, fuzzy, and all-word matches", () => {
    const stem = "a".repeat(32768);
    const entries = [{key:"long",title:stem + "xyz",hint:"",aliases:["microphone"],path:""}];
    assert.deepEqual(keys(entries, stem + "xyz"), ["long"]);
    assert.deepEqual(keys(entries, stem), ["long"]);
    assert.deepEqual(keys(entries, stem + "xyq"), ["long"]);
    assert.deepEqual(keys(entries, stem + "uvw"), []);
    assert.deepEqual(keys(entries, "microphone " + stem + "uvw"), []);
    assert.deepEqual(keys(entries, stem + "xyz microphone " + stem + "xyz"), ["long"]);
});

const roleTarget = (overrides = {}) => ({
    kind:"role", id:"7", name:"Editors", canEdit:true,
    allow:["view_channel"], deny:["speak"], ...overrides,
});
const userTarget = (overrides = {}) => ({
    kind:"user", id:"7", name:"Alice", canEdit:true,
    allow:["send_messages"], deny:["attach_files"], ...overrides,
});

test("channel permissions distinguish equal role and user IDs and preserve unknown entries", () => {
    const permissions = new ChannelPermissions();
    const role = roleTarget({allow:["view_channel","legacy_allow"],deny:["speak","legacy_deny"]});
    const user = userTarget({allow:["send_messages","legacy_user_allow"],deny:["attach_files","legacy_user_deny"]});
    assert.notEqual(targetKey(role),targetKey(user));

    permissions.update([role,user],false,false);
    assert.equal(permissions.active.kind,"role");
    permissions.set("view_channel","deny");
    assert.deepEqual(permissions.submit(false),{
        allow:["legacy_allow"],
        deny:["speak","legacy_deny","view_channel"],
    });

    assert.equal(permissions.choose(targetKey(user)),true);
    assert.equal(permissions.active.kind,"user");
    assert.equal(permissions.value("send_messages"),"allow");
    assert.deepEqual(permissions.submit(false),{
        allow:["send_messages","legacy_user_allow"],
        deny:["attach_files","legacy_user_deny"],
    });
});

test("channel permissions preserve explicit target and draft across refresh", () => {
    const permissions = new ChannelPermissions();
    permissions.update([roleTarget(),userTarget({allow:["send_messages","legacy_allow"],deny:["attach_files","legacy_deny"]})],false,false);
    assert.equal(permissions.explicit,false);
    assert.equal(permissions.choose("user:7"),true);
    assert.equal(permissions.explicit,true);
    permissions.set("send_messages","");
    permissions.set("manage_messages","allow");

    const refreshedUser = userTarget({name:"Alice renamed",allow:["send_messages","legacy_allow"],deny:["attach_files","legacy_deny"]});
    permissions.update([roleTarget(),refreshedUser],false,false);
    assert.equal(permissions.active,refreshedUser);
    assert.equal(permissions.explicit,true);
    assert.equal(permissions.value("send_messages"),"");
    assert.equal(permissions.value("manage_messages"),"allow");
    assert.deepEqual(permissions.submit(false),{
        allow:["legacy_allow","manage_messages"],
        deny:["attach_files","legacy_deny"],
    });

    permissions.update([roleTarget()],false,false);
    assert.equal(permissions.active.kind,"role");
    assert.equal(permissions.explicit,false);
    assert.equal(permissions.value("view_channel"),"allow");
});

test("channel permissions discard edits and block writes for read-only targets", () => {
    const permissions = new ChannelPermissions();
    permissions.update([roleTarget()],false,false);
    permissions.set("view_channel","deny");
    assert.equal(permissions.value("view_channel"),"deny");

    const readOnly = roleTarget({canEdit:false,allow:["view_channel"],deny:["speak"]});
    permissions.update([readOnly],false,false);
    assert.equal(permissions.active,readOnly);
    assert.equal(permissions.explicit,false);
    assert.equal(permissions.value("view_channel"),"allow");
    permissions.set("view_channel","deny");
    assert.equal(permissions.value("view_channel"),"allow");
    assert.equal(permissions.submit(false),undefined);
    assert.equal(permissions.submit(true),undefined);

    const writable = new ChannelPermissions();
    writable.update([roleTarget()],false,false);
    assert.deepEqual(writable.submit(true),{allow:[],deny:[]});
});

test("channel permission submissions stay locked while pending and retain drafts on failure", () => {
    const permissions = new ChannelPermissions();
    const role = roleTarget({allow:["view_channel","legacy_allow"],deny:["speak","legacy_deny"]});
    permissions.update([role],false,false);
    permissions.set("send_messages","allow");
    const submitted = {allow:["view_channel","legacy_allow","send_messages"],deny:["speak","legacy_deny"]};
    assert.deepEqual(permissions.submit(false),submitted);

    permissions.update([roleTarget({allow:["view_channel","legacy_allow"],deny:["speak","legacy_deny"]})],true,false);
    permissions.set("send_messages","");
    assert.equal(permissions.value("send_messages"),"allow");
    assert.equal(permissions.submit(false),undefined);

    const failedTarget = roleTarget({allow:["view_channel","legacy_allow"],deny:["speak","legacy_deny"]});
    permissions.update([failedTarget],false,true);
    assert.equal(permissions.value("send_messages"),"allow");
    assert.deepEqual(permissions.submit(false),submitted);

    const savedTarget = roleTarget({allow:submitted.allow,deny:submitted.deny});
    permissions.update([savedTarget],false,false);
    assert.equal(permissions.value("send_messages"),"allow");
    assert.equal(permissions.value("view_channel"),"allow");
    assert.equal(permissions.value("speak"),"deny");
    assert.deepEqual(permissions.submit(true),{allow:[],deny:[]});
});
