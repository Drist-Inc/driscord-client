export function bindRoom(selected, sdk, token, options, { session, streams, sharing, notices, previews,
    activeSpeakerIdentities, onDisconnected, av1Fallback, voiceProtection, audioIO }) {
    const { screenPreviewLimits: previewLimits, localScreenPreviewLimits } = options;
    const { changed, failed, reconcileSubscriptions } = session;
    function reportTrack(event, publication, participant, direction = "in") {
        const source = publication?.source === "microphone" ? "voice"
            : publication?.source === "camera" ? "camera" : "screen";
        if (publication?.source === "screen_share_audio" && event !== "subscription_failed") return;
        if (source === "screen" && direction === "in" && !session.watching.has(participant?.identity) &&
            event !== "subscription_failed" && event !== "unsubscribed") return;
        session.diagnostics?.lifecycle(event, source, direction, participant?.identity, selected);
    }
    // The roster is available during ICE/DTLS. Request voice now so negotiation
    // and output selection overlap, but never play on an unselected device.
    selected.on(sdk.RoomEvent.SignalConnected, () => {
        if (selected === session.room) {
            av1Fallback?.bindEngine(selected);
            reconcileSubscriptions({ microphonesOnly: true });
        }
    });
    let pendingAudio = new Map();
    // The gateway renews this grant through LiveKit's signaling refresh.
    const previewToken = () => selected.engine?.token || token;
    previews.roomPreviewAccess.set(selected, { sdk, previewToken });
    const streamStates = new Map();
    for (const [identity, participant] of selected.remoteParticipants)
        streamStates.set(identity, notices.screenSharePublished(participant));
    notices.screenStreamStates.set(selected, streamStates);
    notices.screenStreamViewers.set(selected, new Set([...selected.remoteParticipants.values()]
        .filter(participant => notices.participantWatches(participant, selected.localParticipant?.identity))
        .map(participant => participant.identity)));
    if (previewLimits) previews.bindScreenPreviewPublisher(selected, sdk, previewToken, previewLimits);
    // LiveKit emits the final state before Disconnected(reason). An early
    // snapshot would start a new join before Qt sees the actual reason.
    let canPlaybackAudio;
    const onChange = () => { if (selected === session.room && selected.state !== "disconnected") changed(); };
    for (const event of [sdk.RoomEvent.ConnectionStateChanged, sdk.RoomEvent.ParticipantConnected,
        sdk.RoomEvent.ParticipantDisconnected, sdk.RoomEvent.ParticipantNameChanged,
        sdk.RoomEvent.TrackMuted, sdk.RoomEvent.TrackUnmuted,
        sdk.RoomEvent.TrackUnpublished,
        sdk.RoomEvent.TrackStreamStateChanged,
        sdk.RoomEvent.ConnectionQualityChanged, sdk.RoomEvent.ParticipantAttributesChanged]) {
        selected.on(event, onChange);
    }
    selected.on(sdk.RoomEvent.ActiveSpeakersChanged, speakers => {
        if (selected !== session.room || selected.state === "disconnected") return;
        activeSpeakerIdentities.clear();
        for (const speaker of speakers ?? []) activeSpeakerIdentities.add(speaker.identity);
        changed();
    });
    selected.on(sdk.RoomEvent.AudioPlaybackStatusChanged, () => {
        if (selected !== session.room || selected.state === "disconnected") return;
        const available = selected.canPlaybackAudio;
        if (typeof available === "boolean" && available !== canPlaybackAudio) {
            canPlaybackAudio = available;
            session.diagnostics?.lifecycle(available ? "playback_ok" : "playback_blocked", "voice", "in", undefined, selected);
        }
        changed();
    });
    selected.on(sdk.RoomEvent.ParticipantConnected, () => {
        if (selected === session.room && notices.announcedRooms.has(selected) && selected.state === "connected")
            notices.playChannelNotification("channelJoin");
    });
    selected.on(sdk.RoomEvent.ParticipantDisconnected, participant => {
        if (selected !== session.room) return;
        activeSpeakerIdentities.delete(participant.identity);
        streams.screenViewports.delete(participant.identity);
        streams.screenViewportHidden?.delete(participant.identity);
        voiceProtection?.onParticipantDisconnected(selected, participant.identity);
        notices.screenStreamStates.get(selected)?.delete(participant.identity);
        const viewers = notices.screenStreamViewers.get(selected);
        const wasWatching = viewers?.delete(participant.identity) ?? false;
        if (wasWatching && notices.screenStreamStates.get(selected)?.get(selected.localParticipant?.identity))
            notices.playChannelNotification("streamLeave");
        if (notices.announcedRooms.has(selected) && selected.state === "connected")
            notices.playChannelNotification("channelLeave");
    });
    for (const event of [sdk.RoomEvent.ConnectionStateChanged, sdk.RoomEvent.ParticipantConnected,
        sdk.RoomEvent.ParticipantDisconnected, sdk.RoomEvent.TrackPublished, sdk.RoomEvent.TrackUnpublished])
        selected.on(event, () => previews.reconcileJoinedScreenPreviews(selected));
    selected.on(sdk.RoomEvent.TrackPublished, (publication, participant) => {
        if (selected === session.room) {
            reportTrack("publish", publication, participant);
            if (publication.source === "screen_share" && participant?.identity)
                notices.setScreenStreamState(selected, participant.identity, true);
            reconcileSubscriptions();
            changed();
        }
    });
    selected.on(sdk.RoomEvent.TrackUnpublished, (publication, participant) => {
        if (selected === session.room)
            reportTrack("unpublish", publication, participant);
        if (selected === session.room && publication.source === "screen_share" && participant?.identity)
            notices.setScreenStreamState(selected, participant.identity, notices.screenSharePublished(participant));
    });
    selected.on(sdk.RoomEvent.ParticipantAttributesChanged, (_changed, participant) => {
        if (selected === session.room) notices.updateScreenViewer(selected, participant || _changed);
    });
    selected.on(sdk.RoomEvent.TrackMuted, publication => {
        if (selected === session.room) voiceProtection?.onTrackMuteChanged(selected, publication);
    });
    selected.on(sdk.RoomEvent.TrackUnmuted, publication => {
        if (selected === session.room) voiceProtection?.onTrackMuteChanged(selected, publication);
    });
    selected.on(sdk.RoomEvent.TrackSubscribed, (track, publication, participant) => {
        if (selected !== session.room) return;
        reportTrack("subscribed", publication, participant);
        if (pendingAudio && track.kind === "audio")
            pendingAudio.set(publication.trackSid, { track, publication, participant });
        else {
            streams.attachTrack(selected, track, publication, participant);
            if (track.kind === "video") {
                av1Fallback?.onVideoTrackSubscribed(selected);
                if (publication.source === "screen_share" && participant?.identity)
                    streams.updateScreenVideoEnabled?.(participant.identity);
            }
            voiceProtection?.onTrackSubscribed(selected, track, publication, participant);
        }
    });
    selected.on(sdk.RoomEvent.TrackStreamStateChanged, (publication, state, participant) => {
        if (state === "active" || state === "paused")
            reportTrack(state === "paused" ? "paused" : "resumed", publication, participant);
    });
    selected.on(sdk.RoomEvent.TrackUnsubscribed, (track, publication, participant) => {
        if (selected === session.room) {
            const current = pendingAudio?.get(publication.trackSid) ?? streams.tracks.get(publication.trackSid);
            if (current && current.track !== track) return;
            reportTrack("unsubscribed", publication, participant);
            pendingAudio?.delete(publication.trackSid);
            streams.removeTrack(publication.trackSid);
            av1Fallback?.onVideoTrackUnsubscribed(selected, publication.trackSid);
            voiceProtection?.onTrackUnsubscribed(selected, publication.trackSid);
            changed();
        }
    });
    selected.on(sdk.RoomEvent.LocalTrackPublished, (publication, participant) => {
        reportTrack("publish", publication, participant, "out");
        if (publication.track)
            streams.attachTrack(selected, publication.track, publication, participant, true, localScreenPreviewLimits);
        if (selected === session.room && publication.source === "screen_share_audio")
            sharing.applyScreenAudioBitrate(selected).catch(error => failed(error, selected));
        if (publication.source === sdk.Track.Source.Microphone || publication.source === sdk.Track.Source.Camera)
            sharing.updateScreenBitrateMode(selected);
        if (publication.source === sdk.Track.Source.ScreenShare && participant?.identity)
            notices.setScreenStreamState(selected, participant.identity, true);
        onChange();
    });
    selected.on(sdk.RoomEvent.Reconnected, () => {
        if (selected !== session.room) return;
        session.diagnostics?.lifecycle("reconnected", "room", "both", undefined, selected);
        av1Fallback?.onReconnected(selected);
        reconcileSubscriptions({ force: true });
        voiceProtection?.onReconnected(selected);
        for (const participant of selected.remoteParticipants.values()) {
            if (participant.getTrackPublication?.("screen_share"))
                streams.updateScreenVideoEnabled?.(participant.identity);
        }
        audioIO?.reconcileAudioOutput?.(selected, null, { force: true });
        sharing.updateScreenBitrateMode(selected);
    });
    selected.on(sdk.RoomEvent.LocalTrackUnpublished, publication => {
        if (selected === session.room) {
            reportTrack("unpublish", publication, selected.localParticipant, "out");
            if (publication.source === sdk.Track.Source.ScreenShare) {
                const identity = selected.localParticipant?.identity;
                if (identity)
                    notices.setScreenStreamState(selected, identity, notices.screenSharePublished(selected.localParticipant));
                if (sharing.screenBudgets.get(selected)?.track.readyState === "ended") sharing.screenBudgets.delete(selected);
                previews.stopScreenPreviewPublisher(selected);
            } else if (publication.source === sdk.Track.Source.Microphone || publication.source === sdk.Track.Source.Camera) {
                sharing.updateScreenBitrateMode(selected);
            }
            streams.removeTrack(publication.trackSid);
            changed();
        }
    });
    selected.on(sdk.RoomEvent.MediaDevicesError, error => {
        session.diagnostics?.lifecycle("capture_failed", "room", "both", undefined, selected);
        failed(error, selected);
    });
    selected.on(sdk.RoomEvent.TrackSubscriptionFailed, (sid, participant, reason) => {
        const publication = participant?.trackPublications?.get?.(sid);
        reportTrack("subscription_failed", publication, participant);
        failed(new Error(`Unable to subscribe to ${participant?.identity || sid}: ${reason || "media unavailable"}`), selected);
    });
    selected.on(sdk.RoomEvent.ConnectionStateChanged, state => {
        if (selected !== session.room) return;
        if (state === "reconnecting") session.diagnostics?.lifecycle("reconnecting", "room", "both", undefined, selected);
    });
    selected.on(sdk.RoomEvent.Disconnected, reason => {
        if (selected !== session.room) return;
        const cause = reason === sdk.DisconnectReason.DUPLICATE_IDENTITY ? "sessionReplaced"
            : reason === sdk.DisconnectReason.USER_UNAVAILABLE ? "afk"
            : reason === sdk.DisconnectReason.PARTICIPANT_REMOVED ? "removed"
            : reason === sdk.DisconnectReason.ROOM_DELETED ? "roomDeleted" : "";
        pendingAudio?.clear();
        onDisconnected(selected, reason, cause);
    });

    return function startPlayback() {
        const queued = pendingAudio;
        pendingAudio = null;
        for (const { track, publication, participant } of queued.values()) {
            if (selected.remoteParticipants.get(participant.identity) === participant && publication.track === track) {
                streams.attachTrack(selected, track, publication, participant);
                voiceProtection?.onTrackSubscribed(selected, track, publication, participant);
            }
        }
    };
}
