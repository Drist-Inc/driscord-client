type ShareOption = { id: string; name: string; disabled: boolean };
type ShareScreen = { width: number; height: number; isExtended?: boolean };

const resolutions = [
    { name: "4K", width: 3840, height: 2160, maxFps: 120 },
    { name: "2K", width: 2560, height: 1440, maxFps: 160 },
    { name: "1080p", width: 1920, height: 1080, maxFps: 240 },
    { name: "720p", width: 1280, height: 720, maxFps: 240 },
    { name: "480p", width: 854, height: 480, maxFps: 60 },
    { name: "360p", width: 640, height: 360, maxFps: 30 },
] as const;

const frameRates = [240, 160, 144, 120, 60, 30, 15] as const;
const browserFrameRateLimit = 60;
const idFor = (width: number, height: number) => `${width}x${height}`;

export function shareQualities(screen: ShareScreen, scale: number, maxHeight: number): ShareOption[] {
    const knownGeometry = Number.isFinite(screen.width) && screen.width > 0 &&
        Number.isFinite(screen.height) && screen.height > 0 && Number.isFinite(scale) && scale > 0;
    const physicalWidth = knownGeometry ? Math.round(screen.width * scale) : 0;
    const physicalHeight = knownGeometry ? Math.round(screen.height * scale) : 0;
    // The browser may offer a different display in the picker. Its physical
    // dimensions are private until the user actually chooses the source.
    const fitting = resolutions.filter(preset => screen.isExtended === true ||
        (knownGeometry && preset.width <= physicalWidth && preset.height <= physicalHeight));
    const available = fitting.length ? fitting : [resolutions[resolutions.length - 1]];
    return available.map(preset => ({
        id: idFor(preset.width, preset.height),
        name: preset.name,
        disabled: maxHeight > 0 && preset.height > maxHeight,
    }));
}

export function shareFrameRates(id: string, maxFps: number): ShareOption[] {
    const preset = resolutions.find(item => id === idFor(item.width, item.height));
    const presetLimit = Math.min(preset?.maxFps ?? browserFrameRateLimit, browserFrameRateLimit);
    return frameRates.filter(fps => fps <= presetLimit).map(fps => ({
        id: String(fps),
        name: String(fps),
        disabled: maxFps > 0 && fps > maxFps,
    }));
}

export function defaultShareQuality(options: readonly ShareOption[], storedId: string): string {
    if (options.some(option => option.id === storedId && !option.disabled)) return storedId;
    return options.find(option => !option.disabled)?.id ?? options[0].id;
}

// ShareDialog.restoreFrameRateSelection keeps the user's requested rate when
// switching back from a lower preset, and never rounds up through a limit.
export function shareRate(rates: readonly ShareOption[], requested: number): string {
    return rates.find(option => !option.disabled && Number(option.id) <= requested)?.id ??
        rates.find(option => !option.disabled)?.id ?? rates[0].id;
}
