pragma Singleton
import QtQuick

QtObject {
    id: root

    // Qt already accounts for screen DPI; this preference changes logical UI sizes.
    property real uiScale: 1
    property var appearance: ({})
    property var catalog: ({})
    property string catalogLanguage: ""
    property string paletteMode: "dark"
    property string paletteId: root.paletteMode
    property bool softwareRendering: false
    property bool themeTransitioning: false
    property int paletteRevision: 0
    property bool _batching: false
    property string _resolvedAccent: ""
    property bool _resolvedSimpleAppearance: false
    property var _resolvedTheme: null
    property var _resolved: root._computePaletteFor("dark", "dark", null, "", false)
    readonly property var themeDefinitions: Array.from(root.catalog.themes ?? [])
    readonly property var themesById: {
        const map = {};
        for (const theme of root.themeDefinitions) {
            if (theme && theme.id && map[theme.id] === undefined)
                map[theme.id] = theme;
        }
        return map;
    }
    readonly property var avatarFrameDefinitions: Array.from(root.catalog.avatarFrames ?? [])
    readonly property var profileEffectDefinitions: Array.from(root.catalog.profileEffects ?? [])
    readonly property var profileFrameDefinitions: Array.from(root.catalog.profileFrames ?? [])
    readonly property var displayNameStyleDefinitions: Array.from(root.catalog.displayNameStyles ?? [])
    readonly property var displayNameFontIds: [""].concat(Array.from(new Set(root.displayNameStyleDefinitions.map(style => style.font))))
    readonly property bool avatarFrameCatalogAvailable: root.catalog.avatarFrames !== undefined
    readonly property var currentTheme: root.themeById(root.paletteId)
    readonly property bool catalogRussian: root.catalogLanguage !== "" ? root.catalogLanguage === "ru" : Qt.locale().name.startsWith("ru")
    readonly property var fallbackColors: ({
        bgPrimary: ["#1a1a1e", "#f5f6fb", "#0b0b0d", "#000000"],
        bgSecondary: ["#121214", "#ebeef6", "#000000", "#000000"],
        bgTertiary: ["#121214", "#e7eaf4", "#000000", "#000000"],
        bgFloating: ["#202024", "#ffffff", "#101014", "#151515"],
        bgCard: ["#202024", "#ffffff", "#121215", "#111111"],
        bgDeepest: ["#0b0b0d", "#d6dbea", "#000000", "#000000"],
        bgHover: ["#242428", "#e2e6f3", "#18181d", "#262626"],
        bgSelected: ["#2c2c30", "#d9def0", "#212128", "#333333"],
        railIcon: ["#303033", "#d9dfee", "#242429", "#303030"],
        divider: ["#29292d", "#cbd0df", "#24242a", "#777777"],
        chartGrid: ["#232327", "#d1d6e6", "#24242a", "#888888"],
        textOnAccent: ["#ffffff"],
        textStrong: ["#fbfbfb", "#141525", "#fbfbfb", "#ffffff"],
        textNormal: ["#dbdcde", "#25283a", "#dbdcde", "#ffffff"],
        textMuted: ["#a2a3a9", "#4d5267", "#a2a3a9", "#ededed"],
        textFaint: ["#81828a", "#62697e", "#81828a", "#cfcfcf"],
        textDim: ["#6d6e76", "#697088", "#81828a", "#bfbfbf"],
        linkHover: ["#a8c0ff", "#263493", "#a8c0ff", "#e1eaff"],
        focusRing: ["#00a8fc", "#1638c9", "#00a8fc", "#ffe478"],
        neutral: ["#35353a", "#dfe3f0", "#27272e", "#292929"],
        neutralHover: ["#424248", "#d0d6e8", "#323238", "#414141"],
        danger: ["#da373c", "#b21b24", "#da373c", "#b92932"],
        dangerHover: ["#c03537", "#a51a22", "#c03537", "#a51a22"],
        dangerActive: ["#a1282c", "#87151d", "#a1282c", "#87151d"],
        red: ["#ed4245", "#a52230", "#ed4245", "#ff7378"],
        green: ["#23a559", "#187044", "#23a559", "#4deeab"],
        yellow: ["#faa61a", "#7a4a05", "#faa61a", "#ffd969"],
        fuchsia: ["#eb459e"],
        dangerSoft: ["#33ed4245"],
        dangerSoftHover: ["#4ded4245"],
        dangerText: ["#ff8e91", "#a52230", "#ff6b6e", "#ff9196"],
        scrim: ["#aa000000"],
        modalScrim: ["#99000000"],
        overlayPanel: ["#b3000000"],
        overlayBorder: ["#22ffffff"],
        overlayGrid: ["#18ffffff"],
        chartBackground: ["#b3000000"],
        cropShade: ["#a6000000"],
        popup: ["#242429", "#ffffff", "#121217", "#141414"],
        popupBorder: ["#2f2f34", "#cbd0df", "#333339", "#848484"],
        dropShadow: ["#000000"],
        callBackground: ["#000000"],
        monitorCasing: ["#14171e"],
        monitorBack: ["#050607"],
        monitorOutline: ["#444a59"],
        monitorStand: ["#666e7c"],
        monitorIndicator: ["#b9d9dc"],
        scrollThumb: ["#323237", "#9198b0", "#373740", "#959595"],
        scrollTrack: ["#141417", "#e1e4ef", "#07070a", "#000000"],
        mask: ["#ffffff"],
        replySpine: ["#4e5058", "#848da8", "#52535e", "#a8a8a8"],
        brand: ["#5865f2", "#434ec2", "#5865f2", "#5546d1"],
    })
    readonly property var classicFallbackColors: ({
        "classic-98": {
            bgPrimary: "#ffffff", bgSecondary: "#c0c0c0", bgTertiary: "#c0c0c0",
            bgFloating: "#c0c0c0", bgCard: "#d4d0c8", bgDeepest: "#808080",
            bgHover: "#d4d0c8", bgSelected: "#c8d4e8", railIcon: "#d4d0c8",
            divider: "#808080", chartGrid: "#98a0ac",
            textStrong: "#101010", textNormal: "#181818", textMuted: "#343742",
            textFaint: "#4d515e", textDim: "#555966", linkHover: "#000060",
            focusRing: "#000080", neutral: "#d4d0c8", neutralHover: "#dfdcd4",
            danger: "#a80008", dangerHover: "#8c0006", dangerActive: "#700004",
            red: "#a80008", green: "#006b28", yellow: "#7a4e00",
            dangerText: "#8e0006", popup: "#d4d0c8", popupBorder: "#404040",
            scrollThumb: "#c0c0c0", scrollTrack: "#dfdfdf", replySpine: "#606060",
            brand: "#000080"
        },
        "classic-98-graphite": {
            bgPrimary: "#191b1f", bgSecondary: "#383c42", bgTertiary: "#2e3238",
            bgFloating: "#34383e", bgCard: "#2b2f35", bgDeepest: "#111316",
            bgHover: "#42474f", bgSelected: "#3c4452", railIcon: "#3a3f47",
            divider: "#22252a", chartGrid: "#2d3239",
            textStrong: "#eef1f5", textNormal: "#dce0e7", textMuted: "#bec6d2",
            textFaint: "#9aa3b0", textDim: "#8b94a3", linkHover: "#9dc7ff",
            focusRing: "#4aa3ff", neutral: "#3d424a", neutralHover: "#464c55",
            danger: "#b8292e", dangerHover: "#9e2025", dangerActive: "#82181c",
            red: "#ff6b6e", green: "#38d872", yellow: "#f0b429",
            dangerText: "#ffb4b6", popup: "#34383e", popupBorder: "#5c626d",
            scrollThumb: "#4e545e", scrollTrack: "#1d2024", replySpine: "#68707d",
            brand: "#1f5b99"
        },
        "classic-hl1": {
            bgPrimary: "#3e4637", bgSecondary: "#4c5844", bgTertiary: "#46513e",
            bgFloating: "#4c5844", bgCard: "#46513e", bgDeepest: "#282e22",
            bgHover: "#55624c", bgSelected: "#5d6a52", railIcon: "#4c5844",
            divider: "#282e22", chartGrid: "#343c2e",
            textStrong: "#ffffff", textNormal: "#d8ded3", textMuted: "#b5bfb0",
            textFaint: "#a0aa95", textDim: "#8f9a85", linkHover: "#e8de94",
            focusRing: "#c4b550", neutral: "#4c5844", neutralHover: "#57654e",
            danger: "#8e352c", dangerHover: "#7a2c24", dangerActive: "#66231c",
            red: "#e06c64", green: "#84b86a", yellow: "#c4b550",
            dangerText: "#ffd4d0", popup: "#4c5844", popupBorder: "#889180",
            scrollThumb: "#4c5844", scrollTrack: "#5a6a50", replySpine: "#889180",
            brand: "#5a6a50"
        }
    })
    readonly property var classicChromeTokens: ({
        "classic-98": {
            bevelOuterLight: "#ffffff", bevelInnerLight: "#eeeeee",
            bevelInnerDark: "#808080", bevelOuterDark: "#404040",
            titleStart: "#000080", titleEnd: "#0670ad", titleText: "#ffffff",
            fieldBg: "#ffffff", linkColor: "#000080",
            crtBg: "#071209", crtPrimary: "#28ee5c", crtWarn: "#d6a21c",
            crtCrit: "#e40000", crtText: "#9ef6b4", crtGrid: "#17301c",
            crtScanline: "#26000000",
            ledOn: "#28ee5c", ledHi: "#c8ffd8", ledOff: "#2b4535",
            ledWarn: "#f0b429", ledErr: "#e40000", ledBezel: "#181818"
        },
        "classic-98-graphite": {
            bevelOuterLight: "#626975", bevelInnerLight: "#4b515b",
            bevelInnerDark: "#23262b", bevelOuterDark: "#111316",
            titleStart: "#0d2558", titleEnd: "#1f5b99", titleText: "#ffffff",
            fieldBg: "#191b1f", linkColor: "#7db8ff",
            crtBg: "#071209", crtPrimary: "#28ee5c", crtWarn: "#e6b022",
            crtCrit: "#f04444", crtText: "#9ef6b4", crtGrid: "#17301c",
            crtScanline: "#2e000000",
            ledOn: "#28ee5c", ledHi: "#c8ffd8", ledOff: "#25382c",
            ledWarn: "#f0b429", ledErr: "#f04444", ledBezel: "#0c0e11"
        },
        "classic-hl1": {
            bevelOuterLight: "#889180", bevelInnerLight: "#4c5844",
            bevelInnerDark: "#282e22", bevelOuterDark: "#282e22",
            titleStart: "#4c5844", titleEnd: "#4c5844", titleText: "#ffffff",
            fieldBg: "#3e4637", linkColor: "#d8cb74",
            crtBg: "#3e4637", crtPrimary: "#84b86a", crtWarn: "#c4b550",
            crtCrit: "#d9534f", crtText: "#d8ded3", crtGrid: "#282e22",
            crtScanline: "#18000000",
            ledOn: "#84b86a", ledHi: "#84b86a", ledOff: "#46513e",
            ledWarn: "#c4b550", ledErr: "#d9534f", ledBezel: "#282e22"
        }
    })
    readonly property bool classicChrome: root._resolved.classicChrome
    readonly property bool classicHalfLife: root._resolved.classicHalfLife
    readonly property color classicBevelOuterLight: root._resolved.classicBevelOuterLight
    readonly property color classicBevelInnerLight: root._resolved.classicBevelInnerLight
    readonly property color classicBevelInnerDark: root._resolved.classicBevelInnerDark
    readonly property color classicBevelOuterDark: root._resolved.classicBevelOuterDark
    readonly property color classicTitleStart: root._resolved.classicTitleStart
    readonly property color classicTitleEnd: root._resolved.classicTitleEnd
    readonly property color classicTitleText: root._resolved.classicTitleText
    readonly property color classicFieldBg: root._resolved.classicFieldBg
    readonly property color classicCrtBg: root._resolved.classicCrtBg
    readonly property color classicCrtPrimary: root._resolved.classicCrtPrimary
    readonly property color classicCrtWarn: root._resolved.classicCrtWarn
    readonly property color classicCrtCrit: root._resolved.classicCrtCrit
    readonly property color classicCrtText: root._resolved.classicCrtText
    readonly property color classicCrtGrid: root._resolved.classicCrtGrid
    readonly property color classicCrtScanline: root._resolved.classicCrtScanline
    readonly property color classicLedOn: root._resolved.classicLedOn
    readonly property color classicLedHi: root._resolved.classicLedHi
    readonly property color classicLedOff: root._resolved.classicLedOff
    readonly property color classicLedWarn: root._resolved.classicLedWarn
    readonly property color classicLedErr: root._resolved.classicLedErr
    readonly property color classicLedBezel: root._resolved.classicLedBezel

    function isClassicTheme(id: string): bool {
        return root.classicChromeTokens[id] !== undefined;
    }

    function classicToken(id: string, token: string): color {
        const set = root.classicChromeTokens[id] ?? root.classicChromeTokens["classic-98"];
        return set[token] ?? "transparent";
    }

    function cornerRadius(baseRadius: real): real {
        return root.classicChrome ? 0 : baseRadius;
    }
    readonly property real chatTextScale: root.appearance.chatTextScale ?? 1
    readonly property bool compactLayout: root.appearance.compactLayout ?? false
    readonly property bool reducedMotion: root.appearance.reducedMotion ?? false
    readonly property bool simpleAppearance: root.paletteMode === "contrast" || (root.appearance.simpleAppearance ?? false)
    readonly property url wallpaperSource: root.simpleAppearance ? "" : (root.appearance.wallpaper ?? "")
    readonly property real wallpaperBrightness: root.appearance.brightness ?? 1
    readonly property real wallpaperBlur: root.appearance.blur ?? 0
    readonly property color wallpaperShade: "black"
    readonly property real wallpaperTintOpacity: root.appearance.wallpaperTint ?? 0.88
    readonly property bool clientWallpaperEnabled: root.appearance.wallpaperScope === "client"

    function dp(value: real): int { return Math.round(value * root.uiScale); }
    function themeById(id: string): var {
        return root.themesById[id] ?? null;
    }

    function _shallowEqualMap(a: var, b: var): bool {
        if (a === b)
            return true;
        if (!a || !b)
            return false;
        const keysA = Object.keys(a);
        const keysB = Object.keys(b);
        if (keysA.length !== keysB.length)
            return false;
        for (let i = 0; i < keysA.length; ++i) {
            const key = keysA[i];
            if (a[key] !== b[key])
                return false;
        }
        return true;
    }

    function _beginThemeTransition(): void {
        if (!root.themeTransitioning)
            root.themeTransitioning = true;
        Qt.callLater(root._endThemeTransition);
    }

    function _endThemeTransition(): void {
        root.themeTransitioning = false;
    }

    function _computePaletteFor(id: string, mode: string, theme: var, accent: string, simple: bool): var {
        const idx = root.paletteIndex(mode);
        const themeColors = theme?.colors ?? null;
        const classicFb = root.classicFallbackColors[id] ?? null;
        const fb = root.fallbackColors;
        const out = {};
        const keys = Object.keys(fb);
        for (let i = 0; i < keys.length; ++i) {
            const token = keys[i];
            const customVal = themeColors ? themeColors[token] : undefined;
            if (customVal !== undefined && customVal !== null) {
                out[token] = customVal;
            } else if (classicFb && classicFb[token] !== undefined) {
                out[token] = classicFb[token];
            } else {
                const arr = fb[token];
                out[token] = arr[idx] ?? arr[0];
            }
        }
        const baseForId = theme?.base ?? id;
        const useCustomBrand = !simple && accent.length > 0 && baseForId !== "contrast";
        if (useCustomBrand)
            out.brand = root.withContrast(accent, out.textOnAccent);

        const isClassic = root.isClassicTheme(id);
        const classicSet = root.classicChromeTokens[id] ?? root.classicChromeTokens["classic-98"];
        const resolvedBrand = Qt.color(out.brand);
        const resolvedYellow = Qt.color(out.yellow);
        const derived = {
            brandHover: useCustomBrand ? Qt.darker(resolvedBrand, 1.22)
                : root.catalogToken(theme, "brandHover", isClassic
                    ? Qt.lighter(resolvedBrand, 1.15)
                    : mode === "light"
                    ? Qt.darker(root.fallbackColor("light", "brand"), 1.22) : "#4752c4"),
            brandActive: useCustomBrand ? Qt.darker(resolvedBrand, 1.45)
                : root.catalogToken(theme, "brandActive", isClassic
                    ? Qt.darker(resolvedBrand, 1.25)
                    : mode === "light"
                    ? Qt.darker(root.fallbackColor("light", "brand"), 1.45) : "#3c45a5"),
            brandSoft: useCustomBrand ? Qt.rgba(resolvedBrand.r, resolvedBrand.g, resolvedBrand.b, 64 / 255)
                : root.catalogToken(theme, "brandSoft", Qt.rgba(resolvedBrand.r, resolvedBrand.g, resolvedBrand.b, 64 / 255)),
            brandFaint: useCustomBrand ? Qt.rgba(resolvedBrand.r, resolvedBrand.g, resolvedBrand.b, 26 / 255)
                : root.catalogToken(theme, "brandFaint", Qt.rgba(resolvedBrand.r, resolvedBrand.g, resolvedBrand.b, 26 / 255)),
            link: useCustomBrand ? root.withContrast(resolvedBrand, Qt.color(out.bgPrimary))
                : root.catalogToken(theme, "link", isClassic
                    ? (classicSet.linkColor ?? "transparent")
                    : mode === "light"
                    ? root.withContrast(root.fallbackColor("light", "brand"), root.fallbackColor("light", "bgPrimary"))
                    : mode === "contrast" ? "#b6c7ff" : "#5865f2"),
            yellowSoft: root.catalogToken(theme, "yellowSoft", Qt.rgba(resolvedYellow.r, resolvedYellow.g, resolvedYellow.b, 0.08))
        };
        out.brandHover = derived.brandHover;
        out.brandActive = derived.brandActive;
        out.brandSoft = derived.brandSoft;
        out.brandFaint = derived.brandFaint;
        out.link = derived.link;
        out.linkText = useCustomBrand ? derived.link
            : root.catalogToken(theme, "linkText", isClassic || mode === "light" || mode === "contrast" ? derived.link : "#7c88ff");
        out.yellowSoft = derived.yellowSoft;

        out.classicChrome = isClassic;
        out.classicHalfLife = id === "classic-hl1";
        out.classicBevelOuterLight = classicSet.bevelOuterLight ?? "transparent";
        out.classicBevelInnerLight = classicSet.bevelInnerLight ?? "transparent";
        out.classicBevelInnerDark = classicSet.bevelInnerDark ?? "transparent";
        out.classicBevelOuterDark = classicSet.bevelOuterDark ?? "transparent";
        out.classicTitleStart = classicSet.titleStart ?? "transparent";
        out.classicTitleEnd = classicSet.titleEnd ?? "transparent";
        out.classicTitleText = classicSet.titleText ?? "transparent";
        out.classicFieldBg = classicSet.fieldBg ?? "transparent";
        out.classicCrtBg = classicSet.crtBg ?? "transparent";
        out.classicCrtPrimary = classicSet.crtPrimary ?? "transparent";
        out.classicCrtWarn = classicSet.crtWarn ?? "transparent";
        out.classicCrtCrit = classicSet.crtCrit ?? "transparent";
        out.classicCrtText = classicSet.crtText ?? "transparent";
        out.classicCrtGrid = classicSet.crtGrid ?? "transparent";
        out.classicCrtScanline = classicSet.crtScanline ?? "transparent";
        out.classicLedOn = classicSet.ledOn ?? "transparent";
        out.classicLedHi = classicSet.ledHi ?? "transparent";
        out.classicLedOff = classicSet.ledOff ?? "transparent";
        out.classicLedWarn = classicSet.ledWarn ?? "transparent";
        out.classicLedErr = classicSet.ledErr ?? "transparent";
        out.classicLedBezel = classicSet.ledBezel ?? "transparent";
        return out;
    }

    function _syncResolvedColors(withTransition: bool): void {
        const id = root.paletteId;
        const mode = root.paletteMode;
        const theme = root.themeById(id);
        const accent = root.appearance?.accent ?? "";
        const simple = mode === "contrast" || Boolean(root.appearance?.simpleAppearance);
        const next = root._computePaletteFor(id, mode, theme, accent, simple);

        const prev = root._resolved;
        let changed = !prev || root._resolvedTheme !== theme || root._resolvedAccent !== accent
            || root._resolvedSimpleAppearance !== simple;
        if (!changed) {
            const keys = Object.keys(next);
            for (let i = 0; i < keys.length; ++i) {
                const key = keys[i];
                const a = next[key];
                const b = prev[key];
                if (a !== b && (typeof a !== "object" || typeof b !== "object" || !Qt.colorEqual(a, b))) {
                    changed = true;
                    break;
                }
            }
        }

        root._resolvedTheme = theme;
        root._resolvedAccent = accent;
        root._resolvedSimpleAppearance = simple;

        if (!changed)
            return;

        if (withTransition)
            root._beginThemeTransition();
        root._resolved = next;
        root.paletteRevision += 1;
    }

    function applyAppearance(values: var, mode: string, id: string): void {
        const modeChanged = root.paletteMode !== mode;
        const idChanged = root.paletteId !== id;
        const valuesChanged = !root._shallowEqualMap(root.appearance, values);
        if (!modeChanged && !idChanged && !valuesChanged)
            return;

        const nextAccent = values?.accent ?? "";
        const nextSimple = mode === "contrast" || Boolean(values?.simpleAppearance);
        const colorsMayChange = modeChanged || idChanged
            || nextAccent !== root._resolvedAccent
            || nextSimple !== root._resolvedSimpleAppearance;

        root._batching = true;
        if (colorsMayChange)
            root._beginThemeTransition();
        if (modeChanged)
            root.paletteMode = mode;
        if (root.paletteId !== id)
            root.paletteId = id;
        if (valuesChanged)
            root.appearance = values;
        root._batching = false;

        if (colorsMayChange)
            root._syncResolvedColors(false);
    }

    function captureAppearanceState(): var {
        return {
            appearance: root.appearance,
            paletteMode: root.paletteMode,
            paletteId: root.paletteId,
            paletteIdMatchesMode: root.paletteId === root.paletteMode
        };
    }

    function restoreAppearanceState(state: var): void {
        if (!state)
            return;
        root.applyAppearance(state.appearance, state.paletteMode, state.paletteId);
        if (state.paletteIdMatchesMode)
            root.paletteId = Qt.binding(() => root.paletteMode);
    }

    onPaletteModeChanged: {
        if (!root._batching)
            root._syncResolvedColors(true);
    }
    onPaletteIdChanged: {
        if (!root._batching)
            root._syncResolvedColors(true);
    }
    onThemesByIdChanged: {
        if (!root._batching)
            root._syncResolvedColors(true);
    }
    onAppearanceChanged: {
        if (root._batching)
            return;
        const nextAccent = root.appearance?.accent ?? "";
        const nextSimple = root.paletteMode === "contrast" || Boolean(root.appearance?.simpleAppearance);
        if (nextAccent !== root._resolvedAccent || nextSimple !== root._resolvedSimpleAppearance)
            root._syncResolvedColors(true);
    }

    function avatarFrame(id: string): var {
        return root.decorationById(root.avatarFrameDefinitions, id);
    }

    function decorationById(definitions: var, id: string): var {
        return id ? definitions.find(option => option.id === id) ?? null : null;
    }

    function displayNameDecoration(id: string, font: string, color: string): var {
        const style = root.decorationById(root.displayNameStyleDefinitions, id);
        if (!style && !font && !color)
            return null;
        return {style: style?.style ?? "solid", font: font || style?.font || "default",
            color: color || style?.color || "", accent: style?.accent ?? ""};
    }

    function displayNameFontLabel(id: string): string {
        switch (id) {
        case "default": return qsTranslate("ProfileAppearanceDialog", "Interface font");
        case "monospace": return qsTranslate("ProfileAppearanceDialog", "Monospace");
        case "serif": return qsTranslate("ProfileAppearanceDialog", "Serif");
        case "rounded": return qsTranslate("ProfileAppearanceDialog", "Rounded");
        default: return id;
        }
    }

    function displayNameFontFamily(id: string): string {
        switch (id) {
        case "monospace":
            switch (Qt.platform.os) {
            case "windows": return "Consolas";
            case "osx": return "Menlo";
            default: return "monospace";
            }
        case "serif":
            return Qt.platform.os === "windows" || Qt.platform.os === "osx" ? "Georgia" : "serif";
        case "rounded":
            switch (Qt.platform.os) {
            case "windows": return "Trebuchet MS";
            case "osx": return "Arial Rounded MT Bold";
            default: return "DejaVu Sans";
            }
        default:
            return "";
        }
    }

    function displayNameFontLetterSpacing(id: string): real {
        return id === "rounded" ? 0.55 : 0;
    }

    function displayNameFontPreview(id: string): var {
        return id ? {text: root.catalogRussian ? "Аа Бб 123" : "Aa Bb 123",
            family: root.displayNameFontFamily(id), letterSpacing: root.displayNameFontLetterSpacing(id)} : null;
    }

    function catalogName(item: var): string {
        return (root.catalogRussian && item.nameRu) || item.name || item.nameRu || item.id;
    }

    function paletteBaseFor(id: string): string {
        const theme = root.themeById(id);
        if (theme?.base)
            return theme.base;
        if (id === "classic-98")
            return "light";
        if (root.isClassicTheme(id))
            return "dark";
        return id;
    }

    function popupOutlineWidthFor(base: string): int {
        return base === "amoled" || base === "contrast" ? 0 : 1;
    }

    function paletteIndex(mode: string): int {
        switch (mode) {
        case "light": return 1;
        case "amoled": return 2;
        case "contrast": return 3;
        default: return 0;
        }
    }

    function catalogToken(theme: var, token: string, fallback: color): color {
        return theme?.colors?.[token] ?? fallback;
    }

    function fallbackColor(base: string, token: string): color {
        const colors = root.fallbackColors[token];
        return colors ? (colors[root.paletteIndex(base)] ?? colors[0]) : "transparent";
    }

    function paletteColor(id: string, token: string): color {
        const theme = root.themeById(id);
        const base = id === root.paletteId ? root.paletteMode : root.paletteBaseFor(id);
        const classicFb = root.classicFallbackColors[id];
        const fallback = classicFb && classicFb[token] !== undefined
            ? classicFb[token] : root.fallbackColor(base, token);
        return root.catalogToken(theme, token, fallback);
    }

    function greenForPalette(id: string): color {
        return root.paletteColor(id, "green");
    }

    function brightnessComponent(value: real): real {
        return value <= 0.04045 ? value / 12.92 : Math.pow((value + 0.055) / 1.055, 2.4);
    }

    function luminance(value: color): real {
        return 0.2126 * root.brightnessComponent(value.r) + 0.7152 * root.brightnessComponent(value.g)
             + 0.0722 * root.brightnessComponent(value.b);
    }

    function wallpaperContrast(textLightness: real, darkLightness: real, brightLightness: real): real {
        if (textLightness <= darkLightness)
            return (darkLightness + 0.05) / (textLightness + 0.05);
        if (textLightness >= brightLightness)
            return (textLightness + 0.05) / (brightLightness + 0.05);
        return 1;
    }

    function wallpaperTint(surface: color, opacity: real, brightness: real, foreground: color, muted: color): color {
        // Protect the text against every pixel in the image, including the brightest allowed by its brightness.
        const foregroundLight = root.luminance(foreground);
        const mutedLight = root.luminance(muted);
        for (let alpha = opacity; alpha < 1; alpha += 0.02) {
            const red = surface.r * alpha;
            const green = surface.g * alpha;
            const blue = surface.b * alpha;
            const imageLight = brightness * (1 - alpha);
            const dark = root.luminance(Qt.rgba(red, green, blue, 1));
            const bright = root.luminance(Qt.rgba(red + imageLight, green + imageLight, blue + imageLight, 1));
            if (root.wallpaperContrast(foregroundLight, dark, bright) >= 4.5
                    && root.wallpaperContrast(mutedLight, dark, bright) >= 4.5)
                return Qt.rgba(surface.r, surface.g, surface.b, alpha);
        }
        return surface;
    }

    function clientWallpaperSurface(surface: color): color {
        return root.wallpaperTint(surface, root.wallpaperTintOpacity, root.wallpaperBrightness, root.textNormal, root.textMuted);
    }

    function withContrast(value: color, background: color): color {
        const backgroundLight = root.luminance(background);
        const valueLight = root.luminance(value);
        if ((Math.max(backgroundLight, valueLight) + 0.05) / (Math.min(backgroundLight, valueLight) + 0.05) >= 4.5)
            return value;
        const limit = backgroundLight > 0.179 ? 0 : 1;
        for (let step = 1; step <= 10; ++step) {
            const part = step / 10;
            const adjusted = Qt.rgba(value.r * (1 - part) + limit * part, value.g * (1 - part) + limit * part, value.b * (1 - part) + limit * part, 1);
            const adjustedLight = root.luminance(adjusted);
            if ((Math.max(backgroundLight, adjustedLight) + 0.05) / (Math.min(backgroundLight, adjustedLight) + 0.05) >= 4.5)
                return adjusted;
        }
        return Qt.rgba(limit, limit, limit, 1);
    }

    function accentFor(id: string, custom: string): color {
        if (root.paletteBaseFor(id) !== "contrast" && custom.length > 0)
            return root.withContrast(custom, root.paletteColor(id, "textOnAccent"));
        return root.paletteColor(id, "brand");
    }
    readonly property int touchTarget: Math.max(48, root.dp(48))
    readonly property int mobileAvatarSize: root.dp(52)
    readonly property int mobileRowHeight: root.dp(80)

    // Discord's 2025 dark theme: the window, server rail and channel list
    // share one near-black, the content sits a step lighter.
    readonly property color bgPrimary: root._resolved.bgPrimary
    readonly property color bgSecondary: root._resolved.bgSecondary
    readonly property color bgTertiary: root._resolved.bgTertiary
    readonly property color bgFloating: root._resolved.bgFloating
    readonly property color bgCard: root._resolved.bgCard
    readonly property color bgDeepest: root._resolved.bgDeepest
    readonly property color bgHover: root._resolved.bgHover
    readonly property color bgSelected: root._resolved.bgSelected
    readonly property color railIcon: root._resolved.railIcon
    readonly property color divider: root._resolved.divider
    readonly property color chartGrid: root._resolved.chartGrid

    readonly property color textOnAccent: root._resolved.textOnAccent
    readonly property color textStrong: root._resolved.textStrong
    readonly property color textNormal: root._resolved.textNormal
    readonly property color textMuted: root._resolved.textMuted
    readonly property color textFaint: root._resolved.textFaint
    readonly property color textDim: root._resolved.textDim

    readonly property color brand: root._resolved.brand
    readonly property bool customBrand: !root.simpleAppearance && !!root.appearance.accent
    readonly property color brandHover: root._resolved.brandHover
    readonly property color brandActive: root._resolved.brandActive
    readonly property color brandSoft: root._resolved.brandSoft
    readonly property color brandFaint: root._resolved.brandFaint
    readonly property color link: root._resolved.link
    readonly property color linkHover: root._resolved.linkHover
    readonly property color linkText: root._resolved.linkText !== undefined ? root._resolved.linkText
        : (root.classicChrome || root.paletteMode === "light" || root.paletteMode === "contrast" ? root.link : "#7c88ff")
    readonly property color focusRing: root._resolved.focusRing
    readonly property color neutral: root._resolved.neutral
    readonly property color neutralHover: root._resolved.neutralHover
    readonly property color danger: root._resolved.danger
    readonly property color dangerHover: root._resolved.dangerHover
    readonly property color dangerActive: root._resolved.dangerActive
    readonly property color red: root._resolved.red
    readonly property color green: root._resolved.green
    readonly property color yellow: root._resolved.yellow
    readonly property color yellowSoft: root._resolved.yellowSoft
    readonly property color fuchsia: root._resolved.fuchsia
    readonly property color dangerSoft: root._resolved.dangerSoft
    readonly property color dangerSoftHover: root._resolved.dangerSoftHover
    readonly property color dangerText: root._resolved.dangerText

    readonly property color scrim: root._resolved.scrim
    readonly property color modalScrim: root._resolved.modalScrim
    readonly property color overlayPanel: root._resolved.overlayPanel
    readonly property color overlayBorder: root._resolved.overlayBorder
    readonly property color overlayGrid: root._resolved.overlayGrid
    readonly property color chartBackground: root._resolved.chartBackground
    readonly property color cropShade: root._resolved.cropShade

    readonly property color popup: root._resolved.popup
    readonly property color popupBorder: root._resolved.popupBorder
    readonly property int popupOutlineWidth: root.popupOutlineWidthFor(root.paletteMode)
    readonly property color dropShadow: root._resolved.dropShadow
    readonly property color callBackground: root._resolved.callBackground
    readonly property color monitorCasing: root._resolved.monitorCasing
    readonly property color monitorBack: root._resolved.monitorBack
    readonly property color monitorOutline: root._resolved.monitorOutline
    readonly property color monitorStand: root._resolved.monitorStand
    readonly property color monitorIndicator: root._resolved.monitorIndicator

    readonly property color scrollThumb: root._resolved.scrollThumb
    readonly property color scrollTrack: root._resolved.scrollTrack

    readonly property color mask: root._resolved.mask

    readonly property color replySpine: root._resolved.replySpine

    // Geometry follows a 4 px grid, with 2 px gaps for compact text groups.
    // Controls and rows share one radius; cards, popups and server icons
    // share the larger surface radius. Small badges use radiusSmall;
    // avatars, slider handles and tracks stay circular.
    readonly property int space2: root.dp(2)
    readonly property int space4: root.dp(4)
    readonly property int space8: root.dp(8)
    readonly property int space12: root.dp(12)
    readonly property int space16: root.dp(16)
    readonly property int space24: root.dp(24)
    readonly property int space32: root.dp(32)
    readonly property int radiusSmall: root.dp(4)
    readonly property int radiusControl: root.dp(8)
    readonly property int radiusSurface: root.dp(12)
    readonly property int radiusComposer: root.dp(22)
    readonly property int controlHeight: root.dp(40)
    readonly property int controlHeightCompact: root.dp(32)
    readonly property int channelHeight: root.dp(32)
    readonly property int memberHeight: root.dp(32)
    readonly property int headerHeight: root.dp(48)
    readonly property int navigationHeaderHeight: root.dp(56)
    readonly property int railWidth: root.dp(72)
    readonly property int serverIconSize: root.dp(40)
    readonly property int membersPanelWidth: root.dp(240)

    readonly property int animFast: root.reducedMotion ? 0 : 60
    readonly property int animNormal: root.reducedMotion ? 0 : 100
    readonly property int animSlow: root.reducedMotion ? 0 : 160
    readonly property int scrollDuration: 200
    readonly property int animAttentionHold: 900
    readonly property int animAttentionFade: 600
    readonly property int animSceneFloor: 450
    readonly property int animAmbient: 8000
    readonly property int animAmbientSlow: 11000
    readonly property int easeStandard: Easing.OutCubic
    readonly property int easeExit: Easing.InCubic
    readonly property int easeScene: Easing.InOutCubic
    readonly property int easeAmbient: Easing.InOutSine
    readonly property real surfaceStartScale: root.reducedMotion ? 1 : 0.95

    readonly property int fontXxs: root.dp(9)
    readonly property int fontXs: root.dp(10)
    readonly property int fontSm: root.dp(11)
    readonly property int fontCaption: root.dp(12)
    readonly property int fontBody: root.dp(13)
    readonly property int fontMd: root.dp(14)
    readonly property int fontLg: root.dp(15)
    readonly property int fontXl: root.dp(16)
    readonly property int fontTitle: root.dp(18)
    readonly property int fontH1: root.dp(22)
    readonly property int fontDisplay: root.dp(28)
    readonly property int fontLogo: root.dp(48)

    function serverRegionLabel(region: string, countryName: string, index: int): string {
        let name = countryName || region.toUpperCase();
        switch (region.toLowerCase()) {
        case "ru": name = qsTranslate("VoiceStatsPopup", "Russia"); break;
        case "cz": name = qsTranslate("VoiceStatsPopup", "Czechia"); break;
        }
        return name && index > 0 ? name + " (" + index + ")" : name;
    }

    readonly property var avatarPalette: ["#5865f2", "#3ba55c", "#faa61a", "#ed4245", "#eb459e", "#9b59b6"]
    readonly property var serverTagPacks: [
        { id: "basic", label: qsTr("Basic"), icons: ["star", "heart", "bolt", "shield", "crown", "gem"] },
        { id: "judaica", label: qsTr("Judaica"), icons: ["star-six", "menorah", "scroll", "shofar", "pomegranate", "olive-branch"] },
        { id: "fantasy", label: qsTr("Fantasy"), icons: ["sword", "dragon", "potion", "staff", "castle", "rune"] },
        { id: "nature", label: qsTr("Nature"), icons: ["leaf", "tree", "mountain", "wave", "snowflake", "flame"] },
        { id: "space", label: qsTr("Space"), icons: ["planet", "comet", "rocket", "satellite", "moon", "constellation"] },
        { id: "tech", label: qsTr("Tech"), icons: ["chip", "terminal", "gear", "robot", "circuit", "antenna"] },
        { id: "food", label: qsTr("Food"), icons: ["pizza", "burger", "sushi", "donut", "ice-cream", "coffee"] }
    ]
    readonly property var serverTagIcons: {
        let icons = []
        for (const pack of serverTagPacks)
            icons = icons.concat(pack.icons)
        return icons
    }
    readonly property var serverTagColors: ["#5865f2", "#3ba55c", "#faa61a", "#ed4245", "#eb459e", "#00a8fc", "#9b59b6", "#f0b232"]
    readonly property color serverTagDefaultColor: serverTagColors[0]

    function hsvColor(hue: real, saturation: real, value: real): color {
        return Qt.hsva(hue, saturation, value, 1)
    }

    function rgbaColor(red: real, green: real, blue: real, alpha: real): color {
        return Qt.rgba(red, green, blue, alpha)
    }

    function serverTagBackground(tagColor: color): color {
        return Qt.rgba(tagColor.r * 0.16 + bgSecondary.r * 0.84,
                       tagColor.g * 0.16 + bgSecondary.g * 0.84,
                       tagColor.b * 0.16 + bgSecondary.b * 0.84,
                       1)
    }

    function serverTagBorder(tagColor: color): color {
        return Qt.rgba(tagColor.r * 0.55 + bgSecondary.r * 0.45,
                       tagColor.g * 0.55 + bgSecondary.g * 0.45,
                       tagColor.b * 0.55 + bgSecondary.b * 0.45,
                       1)
    }

    function cssColor(c) {
        return "rgba(%1, %2, %3, %4)".arg(Math.round(c.r * 255)).arg(Math.round(c.g * 255))
            .arg(Math.round(c.b * 255)).arg(c.a)
    }

    function hashColor(name, fallback, avatarTint) {
        const index = avatarTint.colorIndex(name, avatarPalette.length)
        return index < 0 ? fallback : avatarPalette[index]
    }
}
