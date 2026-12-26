export function createNotifications(session, audioIO) {
    const announcedRooms = new WeakSet();
    const screenStreamStates = new WeakMap();
    const screenStreamViewers = new WeakMap();
    let notificationAudio = null;
    let notificationVolume = 1;
    let notificationClipRequest = 0;
    const notificationFiles = {
        channelJoin: "/user_join.wav",
        channelLeave: "/user_leave.wav",
        streamJoin: "/stream_user_joined.wav",
        streamLeave: "/stream_user_left.wav",
        streamStart: "/stream_started.wav",
        streamEnd: "/stream_ended.wav",
        microphoneMute: "/mute.wav",
        microphoneUnmute: "/unmute.wav",
        deafen: "/deafen.wav",
        undeafen: "/undeafen.wav",
    };

    function openNotificationAudio() {
        if (notificationAudio) return notificationAudio;
        const Context = window.AudioContext || window.webkitAudioContext;
        if (!Context) return null;
        try {
            const context = new Context();
            const gain = context.createGain();
            gain.gain.value = notificationVolume;
            gain.connect(context.destination);
            notificationAudio = { context, gain, buffers: new Map(), clip: null };
            if (audioIO.audioOutputDevice !== "default") void audioIO.queueAudioOutput(notificationAudio);
            return notificationAudio;
        } catch {
            return null;
        }
    }

    async function notificationBuffer(audio, kind) {
        const path = notificationFiles[kind];
        if (!path) return null;
        let pending = audio.buffers.get(kind);
        if (!pending) {
            pending = (async () => {
                const response = await fetch(path);
                if (!response.ok) throw new Error(`Could not load notification sound ${path}`);
                const encoded = await response.arrayBuffer();
                return audio.context.decodeAudioData(encoded);
            })();
            audio.buffers.set(kind, pending);
            pending.catch(() => {
                if (audio.buffers.get(kind) === pending) audio.buffers.delete(kind);
            });
        }
        return pending;
    }

    function stopNotificationSource(source) {
        if (!source) return;
        source.onended = null;
        source.stop();
        source.disconnect();
    }

    function stopNotificationClip() {
        ++notificationClipRequest;
        if (!notificationAudio) return;
        stopNotificationSource(notificationAudio.clip);
        notificationAudio.clip = null;
    }

    function setNotificationVolume(volume) {
        notificationVolume = Number.isFinite(volume) ? Math.min(1, Math.max(0, volume)) : 0;
        if (notificationAudio) notificationAudio.gain.gain.value = notificationVolume;
        if (notificationVolume === 0) stopNotificationClip();
    }

    function closeNotificationAudio() {
        stopNotificationClip();
        const audio = notificationAudio;
        notificationAudio = null;
        if (!audio) return;
        audio.gain.disconnect();
        if (audio.context.state !== "closed") void audio.context.close().catch(() => {});
    }

    function notificationSource(audio, buffer) {
        const source = audio.context.createBufferSource();
        source.buffer = buffer;
        source.connect(audio.gain);
        return source;
    }

    function playChannelNotification(kind) {
        if (session.voiceMode !== "deafened") void playNotificationClip(kind);
    }

    function setScreenStreamState(selected, identity, active, announce = true) {
        let states = screenStreamStates.get(selected);
        if (!states) {
            states = new Map();
            screenStreamStates.set(selected, states);
        }
        const previous = states.get(identity);
        states.set(identity, active);
        if (announce && previous !== undefined && previous !== active)
            playChannelNotification(active ? "streamStart" : "streamEnd");
        else if (announce && previous === undefined && active)
            playChannelNotification("streamStart");
    }

    function screenSharePublished(participant) {
        return [...(participant?.trackPublications?.values?.() ?? [])]
            .some(publication => publication.source === "screen_share");
    }

    function participantWatches(participant, target) {
        try {
            const targets = JSON.parse(participant?.attributes?.watching || "[]");
            return Array.isArray(targets) && targets.includes(target);
        } catch {
            return false;
        }
    }

    function updateScreenViewer(selected, participant) {
        const owner = selected.localParticipant?.identity;
        const identity = participant?.identity;
        if (!owner || !identity || identity === owner) return;
        const viewers = screenStreamViewers.get(selected);
        if (!viewers) return;
        const wasWatching = viewers.has(identity);
        const isWatching = participantWatches(participant, owner);
        if (isWatching) viewers.add(identity);
        else viewers.delete(identity);
        if (wasWatching !== isWatching && screenStreamStates.get(selected)?.get(owner))
            playChannelNotification(isWatching ? "streamJoin" : "streamLeave");
    }

    async function playNotificationClip(kind) {
        if (notificationVolume <= 0) return;
        const audio = openNotificationAudio();
        if (!audio || audio.context.state !== "running") return;
        stopNotificationClip();
        const request = notificationClipRequest;
        const startedAt = performance.now();
        const current = () => request === notificationClipRequest && audio === notificationAudio &&
            audio.context.state === "running" && performance.now() - startedAt <= 500;
        await audioIO.waitForAudioOutput(audio, current);
        if (!current()) return;
        let buffer;
        try {
            buffer = await notificationBuffer(audio, kind);
        } catch {
            return;
        }
        if (!buffer || !current()) return;
        const source = notificationSource(audio, buffer);
        audio.clip = source;
        source.onended = () => {
            source.disconnect();
            if (audio.clip === source) audio.clip = null;
        };
        source.start();
    }

    function unlockNotificationAudio() {
        if (notificationVolume <= 0) return;
        const audio = openNotificationAudio();
        if (!audio) return;
        const activated = audio.context.state === "running" ? Promise.resolve() : audio.context.resume();
        void activated.catch(() => {});
    }

    return {
        closeNotificationAudio,
        get notificationAudio() { return notificationAudio; },
        unlockNotificationAudio, screenSharePublished, screenStreamStates, screenStreamViewers,
        participantWatches, announcedRooms, playChannelNotification, setScreenStreamState,
        updateScreenViewer, playNotificationClip, setNotificationVolume,
    };
}
