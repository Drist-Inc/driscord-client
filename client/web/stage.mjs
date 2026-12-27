import { copyFileSync, readFileSync, writeFileSync, existsSync, readdirSync, rmSync, statSync } from "node:fs";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { brotliCompressSync, brotliDecompressSync, gzipSync, gunzipSync } from "node:zlib";
import { createRequire } from "node:module";
import { translateMarkup, translations } from "./english.js";
import { bundleIife, loadEsbuild, minifyProjectScript } from "../web-preview/bundle-media.mjs";

const [, , core, runtime, configuredTsc, configuredEsbuild, modules] = process.argv;
const here = dirname(fileURLToPath(import.meta.url));
const sdk = resolve(here, "../../.cache/browser-livekit");
const read = path => readFileSync(join(here, path), "utf8");
const icons = "../resources/icons/";
const theme = read("../qml/Theme.qml");
const screen = read("../qml/session/MainScreen.qml");
const callPanel = read("../qml/calls/ContentPanel.qml");
const glowBlob = read("../qml/ui/GlowBlob.qml");

function extract(source, pattern) {
    const value = source.match(pattern)?.[1];
    if (!value) throw new Error("Missing desktop theme value " + pattern);
    return value;
}

function glowProperties(name, backdrop, units) {
    const properties = [];
    const defaultScale = extract(glowBlob, /\bscale:\s*([\d.]+)/);
    const blobs = [...backdrop.matchAll(/GlowBlob\s*\{([\s\S]*?)\}/g)];
    if (blobs.length !== 2) throw new Error("Expected two desktop glows for " + name);
    for (const [index, [, blob]] of blobs.entries()) {
        const prefix = "--" + name + "-glow-" + (index + 1);
        const color = extract(blob, /\btint:\s*Theme\.(\w+)/);
        const period = extract(blob, /\bperiod:\s*Theme\.(\w+)/);
        properties.push(prefix + "-color:var(--" + color + ")",
            prefix + "-opacity:" + extract(blob, /\bopacity:\s*([\d.]+)/),
            prefix + "-scale:" + (blob.match(/\bscale:\s*([\d.]+)/)?.[1] ?? defaultScale),
            prefix + "-period:" + extract(theme, new RegExp(String.raw`\b${period}:\s*(\d+)`)) + "ms");
        for (const point of ["from", "to"]) {
            const coordinates = extract(blob, new RegExp(String.raw`\b${point}:\s*Qt\.point\(([^)]+)\)`))
                .split(",").map(Number);
            properties.push(prefix + "-" + point + "-x:" + coordinates[0] * 100 + units[0],
                prefix + "-" + point + "-y:" + coordinates[1] * 100 + units[1]);
        }
    }
    return properties;
}

function backdropTheme() {
    const call = extract(callPanel, /objectName:\s*"callBackdrop"([\s\S]*?)\n\s*CallStage\s*\{/);
    const login = extract(read("../qml/session/LoginScreen.qml"), /objectName:\s*"loginBackdrop"([\s\S]*?)\n\s*Flickable\s*\{/);
    const width = extract(glowBlob, /\bwidth:\s*(\d+)/);
    const height = extract(glowBlob, /\bheight:\s*(\d+)/);
    if (width !== height) throw new Error("Expected circular desktop GlowBlob geometry");
    const glowScale = extract(glowBlob, /\bwidth:\s*root\.width\s*\*\s*([\d.]+)/);
    const properties = ["--glow-size:" + Number(width) * Number(glowScale) + "px"];
    properties.push(...glowProperties("call", call, ["cqw", "cqh"]), ...glowProperties("auth", login, ["vw", "vh"]));
    const easing = extract(theme, /\beaseAmbient:\s*Easing\.(\w+)/);
    if (easing !== "InOutSine") throw new Error("Unsupported desktop ambient easing " + easing);
    // Sample Qt's sine curve closely enough to keep each leg within a fraction of a pixel.
    const sine = Array.from({ length: 101 }, (_, index) => ((1 - Math.cos(Math.PI * index / 100)) / 2).toFixed(6));
    properties.push("--ease-ambient:linear(" + sine.join(",") + ")");
    return properties;
}

function desktopTheme(index = 0, colorsOnly = false) {
    const properties = [];
    const colors = { base: "bgPrimary", panel: "bgSecondary", tertiary: "bgTertiary", card: "bgCard", line: "divider",
        muted: "textMuted", dim: "textDim", brand: "brand", green: "green", hover: "bgHover", selected: "bgSelected",
        "scroll-track": "scrollTrack", "scroll-thumb": "scrollThumb",
        neutral: "neutral", "neutral-hover": "neutralHover", "link-hover": "linkHover", danger: "danger",
        "danger-text": "dangerText", "text-on-accent": "textOnAccent",
        "danger-soft": "dangerSoft", "danger-soft-hover": "dangerSoftHover",
        scrim: "scrim", "modal-scrim": "modalScrim", "overlay-panel": "overlayPanel", "overlay-border": "overlayBorder", deepest: "bgDeepest",
        "call-background": "callBackground", "crop-shade": "cropShade", "chart-grid": "chartGrid", fuchsia: "fuchsia",
        "monitor-casing":"monitorCasing", "monitor-back":"monitorBack", "monitor-outline":"monitorOutline",
        "monitor-stand":"monitorStand", "monitor-indicator":"monitorIndicator",
        "focus-ring":"focusRing", "popup-border":"popupBorder", "reply-spine":"replySpine",
        strong: "textStrong", faint: "textFaint", normal: "textNormal", floating: "bgFloating", popup: "popup", red: "red", yellow: "yellow", rail: "railIcon" };
    for (const [property, name] of Object.entries(colors)) {
        const palette = JSON.parse(extract(theme, new RegExp(String.raw`\b${name}:\s*(\[[^\]]+\])`)));
        // Qt encodes alpha first in eight-digit colors. CSS puts it last.
        const color = (palette[index] ?? palette[0]).replace(/^#([a-f0-9]{2})([a-f0-9]{6})$/i, "#$2$1");
        properties.push("--" + property + ":" + color);
    }
    if(colorsOnly) return properties.join(";")+";";
    const sizes = { "rail-width": "railWidth", "icon-size": "serverIconSize", "members-width": "membersPanelWidth",
        "row-height": "channelHeight", "header-height": "navigationHeaderHeight", "composer-radius": "radiusComposer",
        "control-compact":"controlHeightCompact", "control-height": "controlHeight", "control-radius": "radiusControl", "surface-radius": "radiusSurface", "small-radius": "radiusSmall",
        "font-md": "fontMd", "font-body": "fontBody", "font-sm": "fontSm", "font-xl": "fontXl", "font-h1": "fontH1",
        "font-caption": "fontCaption", "font-xs": "fontXs", "font-title": "fontTitle", "font-lg": "fontLg", "space-24": "space24" };
    for (const [property, name] of Object.entries(sizes)) {
        const size = extract(theme, new RegExp(String.raw`\b${name}:\s*root\.dp\((\d+)\)`));
        properties.push("--" + property + ":" + size + "px");
    }
    for (const [property, name] of [["anim-fast","animFast"],["anim-normal","animNormal"],["anim-slow","animSlow"]]) {
        const duration = extract(theme, new RegExp(name + ":\\s*root\\.reducedMotion\\s*\\?\\s*0\\s*:\\s*(\\d+)"));
        properties.push("--" + property + ":" + duration + "ms");
    }
    properties.push("--anim-scene-floor:" + extract(theme, /animSceneFloor:\s*(\d+)/) + "ms");
    const hold = Number(extract(theme, /animAttentionHold:\s*(\d+)/));
    const fade = Number(extract(theme, /animAttentionFade:\s*(\d+)/));
    properties.push("--attention-time:" + (hold + fade) + "ms", "--attention-hold:" + hold + "ms", "--attention-fade:" + fade + "ms");
    properties.push("--surface-start:" + extract(theme, /surfaceStartScale:.*:\s*([\d.]+)/));
    for (const size of [2, 4, 8, 12, 16, 32]) {
        const value = extract(theme, new RegExp(String.raw`\bspace${size}:\s*root\.dp\((\d+)\)`));
        properties.push("--space-" + size + ":" + value + "px");
    }
    properties.push("--sidebar-width:" + extract(screen, /sidebarDefaultWidth:\s*(\d+)/) + "px");
    const minWidth = Number(extract(screen, /sidebarMinimumWidth:\s*(\d+)/));
    const maxWidth = Number(extract(screen, /sidebarDefaultWidth:\s*(\d+)/)) * 3 / 2;
    properties.push("--panel-min:" + minWidth + "px", "--panel-max:" + maxWidth + "px");
    const palette = JSON.parse(extract(theme, /avatarPalette:\s*(\[[^\]]+\])/));
    palette.forEach((color, i) => properties.push("--avatar-" + i + ":" + color));
    properties.push(...backdropTheme());
    return properties.join(";") + ";";
}


function desktopIcons() {
    const files = { voice: "volume", end: "phone-off", screen: "monitor", camera: "video",
        attach: "paperclip", emoji: "smile" };
    const names = ["voice", "hash", "mic", "send", "end", "screen", "camera", "chevron-down", "users",
        "arrow-left", "arrow-right", "check", "check-check", "search", "pin", "plus", "link", "settings",
        "bell", "headphones", "attach", "emoji", "pencil", "reply", "trash", "more-horizontal", "user-plus", "user-x", "phone", "chat",
        ...readdirSync(join(here, icons)).filter(name => /^server-tag-[a-z-]+\.svg$/.test(name)).map(name => name.slice(0,-4)),
        "signal", "monitor-off", "mic-off", "headphones-off", "video-off", "volume-x", "copy", "space",
        "rotate-left", "rotate-right", "eye", "picture-in-picture", "space-objects", "space-walls", "space-effects",
        "maximize", "select-object", "move-object", "mirror-object", "erase", "view-direction", "download", "star", "star-filled", "play", "file",
        "circle-check", "text-cursor", "pause", "minimize", "music", "user", "user-minus", "x", "skip-back", "skip-forward"];
    return names.map(name => {
        const svg = read(icons + (files[name] ?? name) + ".svg");
        // Keep the original viewBox and paint, including strokes on individual paths.
        // CSS sizes the <use> and Qt tints the whole monochrome icon with one color.
        const drawing = svg.replace(/\b(fill|stroke)="white"/g, '$1="currentColor"');
        const attrs = extract(drawing, /<svg(\s[^>]+)>/).replace(/\s+(?:xmlns|width|height)="[^"]*"/g, "").trim();
        const stroke = /\bstroke="/.test(attrs) ? "" : ' stroke="none"';
        return drawing.trim().replace(/<svg\s[^>]+>/, '<symbol id="i-' + name + '" ' + attrs + stroke + '>')
            .replace("</svg>", "</symbol>");
    }).join("\n");
}

// Use the compiler already installed for this build. A string may be a property
// name, an expression, or part of a template. Text substitution breaks object keys.
const tsc = configuredTsc ?? resolve(here, "../../.cache/web-typescript/node_modules/typescript/bin/tsc");
const ts = createRequire(import.meta.url)(resolve(dirname(tsc), "../lib/typescript.js"));
const esbuild = loadEsbuild(configuredEsbuild);
// The native picker omits skin tones, but received messages can include every
// sequence in emoji.tsv. Group the first visible cells and common reactions
// together so the browser only needs one sheet when opening the picker.
function pickerCatalog() {
    const rows = read("../resources/emoji/emoji.tsv").split(/\r?\n/)
        .filter(line => line && !line.startsWith("# ")).map(line => line.split("\t"));
    const visible = rows.filter(([, , status, , , name]) =>
        status === "fully-qualified" && name && !name.includes("skin tone"));
    const graphics = new Map(), groups = new Set();
    function symbol(graphic) {
        if (!graphics.has(graphic)) graphics.set(graphic, graphics.size);
        return graphics.get(graphic);
    }
    for (const [emoji, graphic, , group] of visible) {
        if (!groups.has(group) || ["❤️","👍","😂","🔥"].includes(emoji)) symbol(graphic);
        groups.add(group);
    }
    const choices = visible.map(([emoji, graphic, , group, , name]) => [emoji, name, group, symbol(graphic)]);
    const picked = new Set(choices.map(([emoji]) => emoji));
    const aliases = rows.filter(([emoji]) => !picked.has(emoji) && !["©","®","™"].includes(emoji))
        .map(([emoji, graphic]) => [emoji, symbol(graphic)]);
    const sheets = Array.from({length:32}, () => []);
    const sheetSize = Math.ceil(graphics.size / sheets.length);
    for (const [graphic,id] of graphics) {
        if (!/^[0-9a-f-]+$/.test(graphic)) throw new Error("Invalid emoji asset " + graphic);
        const source = read("../resources/emoji/svg/" + graphic + ".svg");
        const box = extract(source, /viewBox="([\d. ]+)"/);
        // Twemoji clip paths use file-local names. Prefix them in the shared sheet.
        const drawing = extract(source, /<svg\s[^>]+>([\s\S]+)<\/svg>/)
            .replaceAll(' id="', ' id="e' + id + '-').replaceAll("url(#", "url(#e" + id + "-");
        sheets[Math.floor(id / sheetSize)].push('<symbol id="e' + id + '" viewBox="' + box + '">' + drawing + '</symbol>');
    }
    const credit = '<!-- Twemoji graphics by Twitter, Inc and other contributors. CC BY 4.0. ' +
        'https://github.com/jdecked/twemoji - combined as symbols. See LICENSE-TWEMOJI-GRAPHICS.txt -->';
    sheets.forEach((symbols,index) => {
        if (!symbols.length) throw new Error("Incomplete desktop emoji catalog");
        writeFileSync(join(runtime, "emoji-" + index + ".svg"),
            '<svg xmlns="http://www.w3.org/2000/svg">' + credit + symbols.join("") + '</svg>');
    });
    const license = "LICENSE-TWEMOJI-GRAPHICS.txt";
    copyFileSync(join(here, "../resources/emoji", license), join(runtime, license));
    return "const emojiChoices = " + JSON.stringify(choices) + ";\nconst emojiAliases = " + JSON.stringify(aliases) + ";\n" +
        "const emojiSheetSize = " + sheetSize + ";\n";
}

function localizeJavaScript(source) {
    const file = ts.createSourceFile("client.js", source, ts.ScriptTarget.Latest, true);
    let offset = 0, result = "";
    function visit(node) {
        if (ts.isStringLiteral(node) && Object.hasOwn(translations, node.text)) {
            const expr = "window.driscordText(" + JSON.stringify(node.text) + ")";
            const key = ts.isPropertyAssignment(node.parent) && node.parent.name === node;
            result += source.slice(offset, node.getStart(file)) + (key ? "[" + expr + "]" : expr);
            offset = node.end;
        }
        ts.forEachChild(node, visit);
    }
    visit(file);
    return result + source.slice(offset);
}

const inputs = [
    join(core, "driscord_web.js"), join(core, "driscord_web.wasm"),
    join(here, "../packaging/appimage/driscord.svg"),
    join(here, "../web-preview/browser-session.js"),
    // Start from source on incremental builds too, never from a minified worklet.
    join(here, "../web-preview/rnnoise-worklet.js"),
    join(here, "../web-preview/media/audio-sensitivity-worklet.js"),
    join(here, icons, "LICENSE-LUCIDE.txt"),
    join(sdk, "livekit-client.umd.js"), join(sdk, "livekit-client.LICENSE"),
];

// Localize the sign-in card before the initial session check can reveal it.
const template = read("driscord_web.html");
const auth = template.slice(template.indexOf('<section id="auth"'), template.indexOf("<!-- auth-locale -->"));
const labels = Object.fromEntries(Object.entries(translations).filter(([key]) =>
    auth.includes(">" + key + "<") || auth.includes('="' + key + '"')));
const loginLocale = `<script>if(document.documentElement.lang==="en")(${translateMarkup})(document.getElementById("auth"),${JSON.stringify(labels).replaceAll("<", "\\u003c")});</script>`;
const html = template.replace("<!-- desktop-icons -->", desktopIcons())
    .replace("<!-- auth-locale -->", () => loginLocale)
    .replace("</head>", '<meta name="driscord-rnnoise" content="available"></head>');
const mediaEntry = resolve(here, "../web-preview/livekit-media.js");
const media = [
    minifyProjectScript(esbuild, read("../web-preview/camera-effects.js"), "camera-effects.js"),
    await bundleIife(esbuild, mediaEntry, { outfile:"livekit-media.js" }),
    minifyProjectScript(esbuild, read("../web-preview/activity-host.js"), "activity-host.js"),
].join("\n");
for (const input of inputs) copyFileSync(input, join(runtime, basename(input)));
// Only the public entry points belong in runtime. Nested modules are private
// build inputs to their parent bundle.
for (const name of readdirSync(modules)) {
    if (name.endsWith(".js")) copyFileSync(join(modules, name), join(runtime, name));
}
copyFileSync(join(here, "english.js"), join(runtime, "english.js"));
const notificationNames = extract(read("../../cmake/NotificationSounds.cmake"),
    /foreach\(name IN ITEMS([\s\S]*?)\)/).trim().split(/\s+/);
if (notificationNames.length !== 13 || !existsSync(join(runtime, "sounds.js")))
    throw new Error("Missing notification sound module or desktop sound manifest");
for (const name of notificationNames)
    copyFileSync(join(here, "../resources/sounds", name + ".wav"), join(runtime, name + ".wav"));
copyFileSync(join(here, "../resources/sounds/sources.json"), join(runtime, "sources.json"));
writeFileSync(join(runtime, "driscord_web.html"), html);
copyFileSync(join(here, "invite.html"), join(runtime, "invite.html"));
writeFileSync(join(runtime, "app.css"), read("app.css").replace("/* desktop-theme */", desktopTheme()) +
    "\n" + read("calls/voice-overlay.css") +
    ["dark","light","amoled","contrast"].map((name,i) => "\n[data-theme="+name+"] {"+desktopTheme(i,true)+"}").join(""));
writeFileSync(join(runtime, "livekit-media.js"), media);
for (const name of readdirSync(here)) {
    if (name === "space.css") writeFileSync(join(runtime, name), read(name) + "\n" + read("space/object-inspector.css"));
    else if (name === "conversation.css") writeFileSync(join(runtime, name), read(name) + "\n" + read("chat/message-menu.css"));
    else if (name === "media-settings.css") writeFileSync(join(runtime, name), read(name) + "\n" + read("ui/voice-stats.css"));
    else if (name.endsWith(".css") && name !== "app.css") copyFileSync(join(here, name), join(runtime, name));
}
for (const name of readdirSync(runtime)) {
    if (!name.endsWith(".js") || ["english.js", "driscord_web.js", "livekit-media.js",
        "livekit-client.umd.js", "camera-effects.js"].includes(name)) continue;
    const path = join(runtime, name);
    // Bundle each feature's private modules without duplicating shared settings and sounds.
    const input = ["mobile.js","voice.js","conversation.js","account.js","playback.js","space.js","settings.js","emoji.js"].includes(name) ? (await esbuild.build({
        absWorkingDir: resolve(modules), entryPoints: [name], bundle: true, write: false,
        alias: {"driscord-ornaments": resolve(here, "../qml/ui/ornaments.mjs")},
        format: "esm", target: "es2022", charset: "utf8", external: ["./settings.js", "./sounds.js", "./emoji.js", "./voice.js"],
    })).outputFiles[0].text : readFileSync(path, "utf8");
    const source = localizeJavaScript(input);
    const minified = minifyProjectScript(esbuild, source, name);
    writeFileSync(path, (name === "emoji.js" ? pickerCatalog() : "") + minified);
}
// Remove retired ONNX Runtime Web assets from incremental runtime directories.
for (const obsolete of [
    "selfie_segmentation_landscape.onnx", "ort.wasm.min.mjs",
    "ort-wasm-simd-threaded.mjs", "ort-wasm-simd-threaded.wasm",
    "onnxruntime-LICENSE.txt", "onnxruntime-ThirdPartyNotices.txt",
]) {
    for (const suffix of ["", ".br", ".gz"]) {
        rmSync(join(runtime, obsolete + suffix), { force: true });
    }
}
for (const name of readdirSync(runtime)) {
    if (!/\.(js|mjs|wasm|dseg|css|html)$/.test(name) && !/^emoji-\d+\.svg$/.test(name)) continue;
    const path = join(runtime, name);
    const bytes = readFileSync(path);
    for (const [suffix, unpack, compress] of [
        [".br", brotliDecompressSync, brotliCompressSync],
        [".gz", gunzipSync, b => gzipSync(b, { level: 9 })],
    ]) {
        if (existsSync(path + suffix)) {
            try {
                const encoded = readFileSync(path + suffix);
                if (unpack(encoded).equals(bytes)) {
                    // The proxy only serves encodings at least as new as their source.
                    if (statSync(path + suffix, { bigint: true }).mtimeNs < statSync(path, { bigint: true }).mtimeNs)
                        writeFileSync(path + suffix, encoded);
                    continue;
                }
            } catch { /* Regenerate an interrupted compression. */ }
        }
        writeFileSync(path + suffix, compress(bytes));
    }
}
