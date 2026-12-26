import { sdkVersion } from "./sdk.js";

export function roomSnapshot({ room, voiceMode, disconnectReason, disconnectCause, lastError,
    activeSpeakerIdentities, streams, audioIO, sharing, starting }) {
    const connection = starting && room?.state === "connected" ? "connecting" : room?.state || "disconnected";
    const participants = room ? [room.localParticipant, ...room.remoteParticipants.values()] : [];
    const joined = participants.map(participant => participant.joinedAt?.getTime()).filter(Number.isFinite);
    const sharedScreen = room?.localParticipant.getTrackPublication("screen_share")?.videoTrack?.mediaStreamTrack;
    return {
        sdkVersion,
        connection,
        connected: connection === "connected",
        room: room?.name || "",
        identity: room?.localParticipant.identity || "",
        roomStartedAtMs: joined.length ? Math.min(...joined) : null,
        disconnectReason,
        disconnectCause,
        voiceMode,
        microphone: room?.localParticipant.isMicrophoneEnabled || false,
        microphoneEnabled: room?.localParticipant.isMicrophoneEnabled || false,
        inputLevel: room?.localParticipant.audioLevel || 0,
        noiseSuppressionUnavailable: audioIO.noiseSuppressionUnavailable,
        screenSharing: room?.localParticipant.isScreenShareEnabled || false,
        sharingMaxFps: sharedScreen ? sharing.webScreenMaxFps : 0,
        sharingSurface: sharedScreen?.getSettings().displaySurface || "",
        sharingSource: sharedScreen?.label || "",
        sharingPaused: sharedScreen?.muted || false,
        screenAudio: room?.localParticipant.getTrackPublication("screen_share_audio")?.track != null,
        cameraEnabled: room?.localParticipant.isCameraEnabled || false,
        audioPlaybackAllowed: room?.canPlaybackAudio ?? true,
        audioPlaybackBlocked: room ? !room.canPlaybackAudio : false,
        videoCount: [...streams.tracks.values()].filter(entry => entry.track.kind === "video").length,
        error: lastError,
        participants: participants.map(participant => {
            const voice = participant === room.localParticipant ? voiceMode
                : participant.attributes.voice || (participant.isMicrophoneEnabled ? "active" : "muted");
            return {
                identity: participant.identity,
                sid: participant.sid,
                name: participant.name || participant.identity,
                speaking: voice === "active" && !!participant.isMicrophoneEnabled &&
                    (activeSpeakerIdentities.has(participant.identity) ||
                     (participant === room.localParticipant && audioIO.localSpeakingFromMeter)),
                microphone: participant.isMicrophoneEnabled,
                screenSharing: participant.isScreenShareEnabled,
                camera: participant.isCameraEnabled,
                voice,
                quality: ({ poor: 0, good: 1, excellent: 2, lost: 3 })[participant.connectionQuality] ?? -1,
                watching: participant.attributes.watching || "[]",
                screenPaused: participant.getTrackPublication("screen_share")?.track?.streamState === "paused" ||
                    Boolean(streams.isScreenVoiceProtected?.(participant.getTrackPublication("screen_share")?.trackSid)),
                cameraPaused: participant.getTrackPublication("camera")?.track?.streamState === "paused",
                local: participant === room.localParticipant,
            };
        }),
        tracks: [...streams.tracks.values()].map(({ track, publication, participant, element, local }) => ({
            sid: publication.trackSid,
            identity: participant.identity,
            kind: track.kind,
            source: publication.source,
            local,
            muted: publication.isMuted,
            readyState: element.readyState,
            width: element.videoWidth || 0,
            height: element.videoHeight || 0,
            frameRate: track.mediaStreamTrack.getSettings().frameRate || 0,
            frames: element.getVideoPlaybackQuality?.().totalVideoFrames || 0,
        })),
    };
}
