export function createStatistics(session, { maxSampleGapMs = 5000, maxParticipants, diagnostics = false } = {}) {
    let streamStatsSamples = new WeakMap();

    function counterDelta(current, previous, name) {
        if (!Number.isFinite(current?.[name]) || !Number.isFinite(previous?.[name])) return;
        const delta = current[name] - previous[name];
        if (delta >= 0) return delta;
    }

    function trackRtpStats(report, kind, outgoing) {
        if (!report) return;
        const type = outgoing ? "outbound-rtp" : "inbound-rtp";
        const candidates = [...report.values()].filter(item => item.type === type && (item.kind ?? item.mediaType) === kind);
        return candidates.find(item => item.active !== false) ?? candidates[0];
    }

    function streamStatsSample(track, sid, report, outgoing) {
        const rtp = trackRtpStats(report, track.kind, outgoing);
        if (!rtp) return;

        const last = streamStatsSamples.get(track);
        const elapsed = rtp.timestamp - last?.rtp.timestamp;
        const samePublication = last && last.generation === session.generation && last.sid === sid;
        const previous = samePublication && last.rtp.id === rtp.id && elapsed > 0 && elapsed <= maxSampleGapMs ? last : undefined;
        const source = outgoing ? report.get(rtp.mediaSourceId) : undefined;
        if (!samePublication || !Number.isFinite(elapsed) || elapsed > 0)
            streamStatsSamples.set(track, { generation: session.generation, sid, rtp, source });

        const rate = name => {
            const delta = counterDelta(rtp, previous?.rtp, name);
            if (delta !== undefined) return delta * 1000 / elapsed;
        };
        const meanMs = (sum, count) => {
            const numerator = counterDelta(rtp, previous?.rtp, sum);
            const denominator = counterDelta(rtp, previous?.rtp, count);
            if (numerator !== undefined && denominator > 0) return numerator * 1000 / denominator;
        };
        const bytesPerSecond = rate(outgoing ? "bytesSent" : "bytesReceived");
        const kbps = bytesPerSecond === undefined ? undefined : bytesPerSecond * 8 / 1000;
        const packetRate = rate(outgoing ? "packetsSent" : "packetsReceived");
        const inbound = outgoing ? {} : {
            packetsLostPerSecond: rate("packetsLost"),
            actualDelayMs: meanMs("jitterBufferDelay", "jitterBufferEmittedCount"),
            targetDelayMs: meanMs("jitterBufferTargetDelay", "jitterBufferEmittedCount"),
            jitterMs: Number.isFinite(rtp.jitter) ? rtp.jitter * 1000 : undefined,
        };
        if (track.kind === "audio") {
            return { kbps, fields: { ...inbound, packetsPerSecond: packetRate,
                concealedSamplesPerSecond: outgoing ? undefined : rate("concealedSamples") } };
        }

        const freezeSeconds = outgoing ? undefined : counterDelta(rtp, previous?.rtp, "totalFreezesDuration");
        const fields = { ...inbound, packetsPerSecond: packetRate, intervalMs: previous ? elapsed : undefined,
            codec: report.get(rtp.codecId)?.mimeType?.split("/")[1]?.toLowerCase(), width: rtp.frameWidth, height: rtp.frameHeight,
            fps: rtp.framesPerSecond ?? rate(outgoing ? "framesEncoded" : "framesDecoded"),
            keyFramesPerSecond: rate(outgoing ? "keyFramesEncoded" : "keyFramesDecoded"),
            keyframes: counterDelta(rtp, previous?.rtp, outgoing ? "keyFramesEncoded" : "keyFramesDecoded"),
            freezes: outgoing ? undefined : counterDelta(rtp, previous?.rtp, "freezeCount"),
            freezeMs: freezeSeconds === undefined ? undefined : freezeSeconds * 1000,
            nack: outgoing ? undefined : counterDelta(rtp, previous?.rtp, "nackCount"),
            pli: outgoing ? undefined : counterDelta(rtp, previous?.rtp, "pliCount"),
            acceleration: outgoing ? (rtp.powerEfficientEncoder === true ? "hardware" : rtp.powerEfficientEncoder === false ? "software" : "unknown")
                : (rtp.powerEfficientDecoder === true ? "hardware" : rtp.powerEfficientDecoder === false ? "software" : "unknown") };
        if (outgoing) {
            const sourceFrames = counterDelta(source, previous?.source?.id === source?.id ? previous?.source : undefined, "frames");
            const sourceElapsed = source?.timestamp - previous?.source?.timestamp;
            const sourceFps = sourceFrames !== undefined && sourceElapsed > 0 ? 1000 * sourceFrames / sourceElapsed : undefined;
            Object.assign(fields, {
                encoder: rtp.encoderImplementation, encoderHardware: rtp.powerEfficientEncoder,
                sourceWidth: source?.width, sourceHeight: source?.height,
                sourceFps: source?.framesPerSecond ?? sourceFps,
                framesEncodedPerSecond: rate("framesEncoded"), framesSentPerSecond: rate("framesSent"),
                encodeMs: meanMs("totalEncodeTime", "framesEncoded"),
                targetKbps: Number.isFinite(rtp.targetBitrate) ? rtp.targetBitrate / 1000 : undefined,
                transmitting: rtp.active === false ? false : bytesPerSecond === undefined ? undefined : bytesPerSecond > 0,
                limitation: rtp.qualityLimitationReason,
            });
        } else {
            Object.assign(fields, {
                decoder: rtp.decoderImplementation, decoderHardware: rtp.powerEfficientDecoder,
                framesReceivedPerSecond: rate("framesReceived"), framesDecodedPerSecond: rate("framesDecoded"),
                framesDroppedPerSecond: rate("framesDropped"), decodeMs: meanMs("totalDecodeTime", "framesDecoded"),
            });
        }
        return { kbps, fields };
    }

    async function screenStreamStats(key, identity, source = "screen") {
        const samples = streamStatsSamples;
        const unavailable = { key, valid: false };
        const selected = session.room;
        if (selected?.state !== "connected") return unavailable;
        const outgoing = selected.localParticipant.identity === identity;
        const participant = outgoing ? selected.localParticipant : selected.remoteParticipants.get(identity);
        const videoPublication = participant?.getTrackPublication(source === "camera" ? "camera" : "screen_share");
        const audioPublication = source === "camera" ? undefined : participant?.getTrackPublication("screen_share_audio");
        const videoTrack = videoPublication?.track;
        const audioTrack = audioPublication?.track;
        if (!videoTrack) return unavailable;

        const [videoReport, audioReport] = await Promise.all([
            videoTrack.getRTCStatsReport(), audioTrack?.getRTCStatsReport().catch(() => undefined),
        ]);
        if (samples !== streamStatsSamples || session.room !== selected || selected.state !== "connected" ||
            participant.getTrackPublication(source === "camera" ? "camera" : "screen_share") !== videoPublication || videoPublication.track !== videoTrack)
            return unavailable;

        const video = streamStatsSample(videoTrack, videoPublication.trackSid, videoReport, outgoing);
        if (!video) return unavailable;
        const audio = audioTrack && participant.getTrackPublication("screen_share_audio") === audioPublication &&
            audioPublication.track === audioTrack
            ? streamStatsSample(audioTrack, audioPublication.trackSid, audioReport, outgoing) : undefined;
        return { key, valid: true, sid: videoPublication.trackSid, outgoing,
            source: videoPublication.source === "camera" ? "camera" : "screen",
            state: videoPublication.isMuted ? "muted"
                : (videoTrack.streamState === "paused" || Boolean(session.isScreenVoiceProtected?.(videoPublication.trackSid)))
                    ? "paused" : "active",
            video: video.fields, audio: audio?.fields, audioPresent: !!audioTrack,
            videoKbps: video.kbps, audioKbps: audio?.kbps,
            measuredKbps: video.kbps === undefined ? undefined : video.kbps + (audio?.kbps ?? 0) };
    }

    function candidatePairRtt(report) {
        if (!report) return;
        const entries = [...report.values()];
        const transport = entries.find(item => item.type === "transport" && item.selectedCandidatePairId);
        const pair = transport ? report.get(transport.selectedCandidatePairId)
            : entries.find(item => item.type === "candidate-pair" && item.state === "succeeded" && item.nominated);
        const rtt = pair?.currentRoundTripTime;
        if (Number.isFinite(rtt) && rtt >= 0) return rtt * 1000;
    }

    async function voiceConnectionStats() {
        const samples = streamStatsSamples;
        const selected = session.room;
        if (selected?.state !== "connected") return { valid: false };
        // The pinned SDK uses these same peer transports for its room diagnostic stats.
        const manager = selected.engine?.pcManager;
        const publications = [];
        for (const participant of selected.remoteParticipants.values()) {
            const publication = participant.getTrackPublication("microphone");
            if (publication?.track && !publication.isMuted)
                publications.push({ participant, publication, track: publication.track });
            if (publications.length === maxParticipants) break;
        }
        const screen = selected.localParticipant.getTrackPublication("screen_share");
        const screenTrack = screen?.track;
        const localMicrophone = diagnostics ? selected.localParticipant.getTrackPublication("microphone") : undefined;
        const localTrack = localMicrophone?.track;
        const [subscriber, publisher, voiceReports, screenReport, localReport] = await Promise.all([
            manager?.subscriber?.getStats()?.catch(() => undefined),
            manager?.publisher?.getStats()?.catch(() => undefined),
            Promise.all(publications.map(({ track }) => track.getRTCStatsReport().catch(() => undefined))),
            diagnostics ? undefined : screenTrack?.getRTCStatsReport().catch(() => undefined),
            localTrack?.getRTCStatsReport().catch(() => undefined),
        ]);
        if (samples !== streamStatsSamples || session.room !== selected || selected.state !== "connected" ||
            selected.engine?.pcManager !== manager)
            return { valid: false };

        let packetsReceived;
        let packetsLost;
        let remoteVoiceTracks = 0;
        const voiceTracks = [];
        publications.forEach(({ participant, publication, track }, index) => {
            if (selected.remoteParticipants.get(participant.identity) !== participant ||
                participant.getTrackPublication("microphone") !== publication || publication.track !== track || publication.isMuted)
                return;
            remoteVoiceTracks++;
            const sample = diagnostics && streamStatsSample(track, publication.trackSid, voiceReports[index], false);
            const stats = trackRtpStats(voiceReports[index], "audio", false);
            if (Number.isFinite(stats?.packetsReceived)) packetsReceived = (packetsReceived ?? 0) + stats.packetsReceived;
            if (Number.isFinite(stats?.packetsLost)) packetsLost = (packetsLost ?? 0) + stats.packetsLost;
            if (sample) voiceTracks.push({ identity: participant.identity, kbps: sample.kbps, ...sample.fields });
        });
        const localSample = localTrack && selected.localParticipant.getTrackPublication("microphone") === localMicrophone &&
            localMicrophone.track === localTrack ? streamStatsSample(localTrack, localMicrophone.trackSid, localReport, true) : undefined;
        const screenStats = screenTrack && selected.localParticipant.getTrackPublication("screen_share") === screen &&
            screen.track === screenTrack ? trackRtpStats(screenReport, "video", true) : undefined;
        return { valid: true, rttMs: candidatePairRtt(subscriber) ?? candidatePairRtt(publisher), remoteVoiceTracks, voiceTracks,
            localVoiceTrack: localSample ? { ...localSample.fields, kbps: localSample.kbps } : undefined,
            packetsReceived, packetsLost, roomRegion: selected.serverInfo?.region || undefined,
            screenEncoder: screenStats?.encoderImplementation, screenEncoderHardware: screenStats?.powerEfficientEncoder };
    }

    return {
        screenStreamStats, voiceConnectionStats,
        reset() { streamStatsSamples = new WeakMap(); },
    };
}
