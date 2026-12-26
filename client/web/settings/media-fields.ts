// Both the lazy voice UI and the settings search use the QML entry keys.
// Searching must not load LiveKit or request access to a device.
export type MediaSetting = { key: string; title: string; aliases: string };

export const mediaFields = {
    input: {key:"user.audio.input-device", title:"Устройство ввода", aliases:"microphone mic input device микрофон устройство ввода"},
    output: {key:"user.audio.output-device", title:"Динамик", aliases:"speaker headphones output device динамики наушники устройство вывода"},
    inputVolume: {key:"user.audio.mic-volume", title:"Громкость микрофона", aliases:"microphone mic loudness volume gain микрофон громкость усиление"},
    volume: {key:"user.audio.master-volume", title:"Громкость динамика", aliases:"speaker master headphones volume loudness динамик наушники громкость"},
    alerts: {key:"user.audio.notification-volume", title:"Громкость уведомлений", aliases:"notification sound volume уведомления звук громкость"},
    test: {key:"user.audio.mic-test", title:"Проверка микрофона", aliases:"microphone test listen микрофон тест прослушать"},
    noise: {key:"user.audio.noise-suppression", title:"Шумоподавление", aliases:"noise suppression RNNoise background шум фон нейросеть"},
    threshold: {key:"user.audio.rnnoise-threshold", title:"Порог распознавания речи RNNoise", aliases:"RNNoise speech threshold sensitivity нейросеть порог речи чувствительность"},
    sensitivity: {key:"user.audio.input-sensitivity", title:"Чувствительность микрофона", aliases:"microphone input sensitivity threshold микрофон чувствительность порог ввода"},
    echo: {key:"user.audio.echo-cancellation", title:"Подавление эха", aliases:"echo cancellation speaker microphone эхо подавление динамик микрофон"},
    gain: {key:"user.audio.auto-gain-control", title:"Автоматическая регулировка усиления", aliases:"AGC automatic gain control loudness громкость автоусиление"},
    activity: {key:"user.audio.activity-auto-listen", title:"Автоматически включать звук активности", aliases:"activity audio auto listen активность активности звук аудио автоматически слушать"},
    background: {key:"user.video.camera-background-mode", title:"Фон камеры", aliases:"camera background blur effect камера фон размытие эффект"},
    backgroundImage: {key:"user.video.camera-background-image", title:"Выбрать изображение…", aliases:"camera background image picture камера фон изображение картинка"},
    bitrate: {key:"user.video.bitrate-mode", title:"Режим битрейта", aliases:"camera screen sharing adaptive static bitrate камера показ экрана трансляция адаптивный фиксированный битрейт"},
    acceleration: {key:"user.video.acceleration", title:"Ускорение видео", aliases:"video acceleration hardware GPU encoder decoder NVENC CPU AV1 H.264 кодек аппаратное ускорение видео кодировщик"},
    preview: {key:"user.video.dynamic-preview", title:"Выключить динамическое превью при наведении", aliases:"disable dynamic stream preview hover превью трансляции наведение"},
    previewFps: {key:"user.video.local-preview-fps", title:"Частота кадров своего предпросмотра", aliases:"local preview frame rate fps частота кадров трансляции предпросмотр"},
} satisfies Record<string, MediaSetting>;

export const mediaHints = {
    test: "Слушайте свой голос с небольшой задержкой. Во время проверки звук в голосовом чате отключён.",
    threshold: "Меньшие значения пропускают больше звуков, включая смех",
    sensitivity: "Проверьте микрофон или войдите в голосовой канал, чтобы увидеть уровень",
    echo: "Не даёт звуку из динамиков попадать в микрофон",
    gain: "Выравнивает громкость вашего голоса",
    activity: "Включать звук при входе в голосовой чат или комнату Пространства. Активность можно открыть или включить её звук вручную.",
    acceleration: "Для следующей трансляции экрана. Браузер оценивает доступность ускорения. Фактический кодировщик виден в статистике трансляции.",
    preview: "Показывать один кадр вместо обновляющегося видео.",
    previewFps: "Предпросмотр ограничен частотой кадров трансляции. Изменения вступают в силу сразу.",
    bitrate: "Использует фиксированный битрейт для каждого разрешения видео. Применяется сразу.",
    adaptive: "Настраивает битрейт видео в зависимости от доступной пропускной способности. Применяется сразу.",
    rnnoise: "Нейросеть убирает фоновый шум, в том числе звуки клавиатуры и вентиляторов",
    webrtc: "Убирает постоянный фоновый шум из вашего голоса",
    off: "Звук с микрофона передаётся без обработки",
};

export function audioProcessingPreferences(saved?: {echo?: boolean; gain?: boolean; noise?: string; rnnoiseThreshold?: number}) {
    const noise = saved?.noise === "off" || saved?.noise === "webrtc" ? saved.noise : "rnnoise";
    return {echo:true, gain:true, rnnoiseThreshold:80, ...saved, noise};
}

export function mediaSearchPreferences(getItem = (key: string) => localStorage.getItem(key)) {
    function read(key:string) {
        try { return JSON.parse(getItem("driscord."+key) || "{}"); }
        catch { return {}; }
    }
    const {noise} = audioProcessingPreferences(read("audio-processing"));
    const adaptive = read("screen-settings")?.staticBitrate === false;
    const imageBackground = read("camera-settings")?.background === "image";
    return {
        included(field:keyof typeof mediaFields) {
            if (field==="threshold") return noise==="rnnoise";
            if (field==="backgroundImage") return imageBackground;
            return true;
        },
        hint(field:keyof typeof mediaFields) {
            if (field==="noise") return noise==="rnnoise" ? mediaHints.rnnoise : noise==="webrtc" ? mediaHints.webrtc : mediaHints.off;
            if (field==="bitrate" && adaptive) return mediaHints.adaptive;
            return Object.hasOwn(mediaHints,field) ? mediaHints[field as keyof typeof mediaHints] : "";
        }
    };
}
