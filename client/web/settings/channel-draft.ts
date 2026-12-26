// ChannelSettingsDialog.qml keeps the draft alive when switching pages.
// Region-only changes must not overwrite a concurrent edit to media limits.
export type ChannelMedia = {
    voice_bitrate: number;
    stream_audio_bitrate: number;
    stream_max_bitrate?: number;
    stream_max_height?: number;
    stream_max_fps?: number;
};

export type VoiceRegions = {
    regions: string[];
    regionsLoading: boolean;
    regionsAvailable: boolean;
};

type Channel = { id: string; name: string; voice: boolean; region: string; media?: ChannelMedia; accent?: string };

const defaults = {voice_bitrate:64, stream_audio_bitrate:128, stream_max_bitrate:0, stream_max_height:0, stream_max_fps:0};
const fields = Object.keys(defaults) as (keyof ChannelMedia)[];

export function mediaPayload(values: Record<string,string>) {
    return Object.fromEntries(fields
        .filter(key => !key.startsWith("stream_max_") || Number(values[key]) > 0)
        .map(key => [key, Number(values[key])]));
}

export function voiceRegionReason(state: VoiceRegions, saved: string) {
    if (state.regionsLoading) return "Загрузка списка регионов…";
    if (!state.regionsAvailable) return "Не удалось загрузить список регионов.";
    if (!state.regions.length && !saved) return "Нет регионов для ручного выбора.";
    return "";
}

export class ChannelDraft {
    readonly id: string;
    name: string;
    region: string;
    accent: string;
    readonly media: Record<string,string>;

    constructor(channel: Channel) {
        this.id = channel.id;
        this.name = channel.name;
        this.region = channel.region || "";
        this.accent = channel.accent || "";
        this.media = Object.fromEntries(fields.map(key => [key, String(channel.media?.[key] ?? defaults[key])]));
    }

    refresh(previous: Channel, next: Channel) {
        if (this.name === previous.name) this.name = next.name;
        if (this.region === (previous.region || "")) this.region = next.region || "";
        const accent = this.accent.trim().toUpperCase();
        if (accent === (previous.accent || "").toUpperCase() || accent === (next.accent || "").toUpperCase())
            this.accent = next.accent || "";
        for (const key of fields) {
            if (Number(this.media[key]) === (previous.media?.[key] ?? defaults[key]))
                this.media[key] = String(next.media?.[key] ?? defaults[key]);
        }
    }

    changes(channel: Channel, state: VoiceRegions, validName: boolean) {
        const name = this.name.trim();
        const rename = validName && name !== channel.name ? name : undefined;
        const dirty = channel.voice && fields.some(key => Number(this.media[key]) !== (channel.media?.[key] ?? defaults[key]));
        const saved = channel.region || "";
        const changeRegion = channel.voice && !voiceRegionReason(state, saved) && this.region !== saved
            && (!this.region || state.regions.includes(this.region));
        if (rename || dirty || changeRegion)
            return {rename, media:dirty ? mediaPayload(this.media) : null, region:changeRegion ? this.region : undefined};
    }
}
