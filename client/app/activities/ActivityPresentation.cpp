#include "activities/ActivityPresentation.h"

#include "api/activities/protocol.hpp"
#include "config.hpp"

#include <QJsonArray>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
    namespace activity = driscord::activities;

    QJsonObject hostMessage(const QString& type) {
        return {{QStringLiteral("source"), QStringLiteral("driscord-activity-host")}, {QStringLiteral("type"), type}};
    }
} // namespace

ActivityPresentation::ActivityPresentation(std::function<bool(AudioCommand)> sendAudio)
    : m_localVolume(std::move(sendAudio)) {}

QVariantMap ActivityPresentation::presentation() const { return m_presentation; }
QString ActivityPresentation::presentationLayout() const { return m_presentationLayout; }
QVariantMap ActivityPresentation::localAudio() const { return m_localAudio; }

QVariantMap ActivityPresentation::localVideo() const {
    if (!m_localVideo.isEmpty())
        return m_localVideo;
    if (m_presentation.isEmpty())
        return {};
    auto legacy = m_presentation;
    legacy.insert(QStringLiteral("sourceId"), legacy.value(QStringLiteral("visualId")));
    legacy.insert(QStringLiteral("kind"), legacy.value(QStringLiteral("visualKind")));
    return legacy;
}

QStringList ActivityPresentation::videoSourceIdentity() const {
    if (m_localVideo.isEmpty())
        return {m_presentation.value(QStringLiteral("token")).toString(),
                m_presentation.value(QStringLiteral("mediaId")).toString(),
                m_presentation.value(QStringLiteral("visualId")).toString(),
                QStringLiteral("legacy")};
    return {m_localVideo.value(QStringLiteral("token")).toString(),
            {},
            m_localVideo.value(QStringLiteral("sourceId")).toString(),
            m_localVideo.value(QStringLiteral("ready")).toBool() ? QStringLiteral("ready") : QStringLiteral("unready")};
}

double ActivityPresentation::presentationPosition() const {
    const auto timeline = m_presentation.value(QStringLiteral("timeline")).toMap();
    const double position = timeline.value(QStringLiteral("position")).toDouble();
    const double elapsed = m_presentationClock.isValid() ? m_presentationClock.elapsed() / 1000.0 : 0;
    return std::clamp(position + elapsed * timeline.value(QStringLiteral("rate")).toDouble(),
                      0.0,
                      timeline.value(QStringLiteral("duration")).toDouble());
}

ActivityPresentation::AudioSource ActivityPresentation::audioSource() const {
    AudioSource source;
    source.registered = !m_localAudio.isEmpty();
    const auto& state = source.registered ? m_localAudio : m_presentation;
    source.token = state.value(QStringLiteral("token")).toString();
    source.acknowledgement = source.registered || state.value(QStringLiteral("volumeCommandAck")).toBool();
    if (source.registered) {
        if (state.value(QStringLiteral("ready")).toBool())
            source.volume = AudioSource::Volume{state.value(QStringLiteral("volume")).toDouble(),
                                                state.value(QStringLiteral("maximum")).toDouble(),
                                                state.value(QStringLiteral("muted")).toBool()};
    } else {
        source.media = state.value(QStringLiteral("mediaId")).toString();
        const auto volume = state.value(QStringLiteral("volume")).toMap();
        if (!volume.isEmpty())
            source.volume = AudioSource::Volume{volume.value(QStringLiteral("value")).toDouble(),
                                                volume.value(QStringLiteral("maximum")).toDouble(),
                                                volume.value(QStringLiteral("muted")).toBool()};
    }
    return source;
}

ActivityPresentation::AudioControl ActivityPresentation::audioControl() const { return m_localVolume.control(); }
bool ActivityPresentation::hasLocalAudio() const { return !m_localAudio.isEmpty(); }
bool ActivityPresentation::localAudioReady() const { return m_localAudio.value(QStringLiteral("ready")).toBool(); }

bool ActivityPresentation::audioMuted(bool savedMuted) const {
    return m_localAudio.contains(QStringLiteral("volume"))
               ? m_localAudio.value(QStringLiteral("volume")).toDouble() == 0
               : savedMuted;
}

void ActivityPresentation::setPresentationWindow(QWindow* window) { m_presentationWindow = window; }
void ActivityPresentation::clearPresentationWindow() { m_presentationWindow.clear(); }

bool ActivityPresentation::hasVisiblePresentationWindow() const {
    return m_presentationWindow && m_presentationWindow->isVisible() &&
           m_presentationWindow->visibility() != QWindow::Minimized;
}

void ActivityPresentation::attachMatchingSurface(const QJsonObject& source, QVariantMap& target) const {
    const auto surfaceId = source.value(QStringLiteral("surfaceId")).toString();
    const auto surfaceMode = source.value(QStringLiteral("surfaceMode")).toString();
    if (surfaceId == m_videoPresentation.value(QStringLiteral("presentationId")).toString() &&
        surfaceMode == m_videoPresentation.value(QStringLiteral("presentation")).toString()) {
        target.insert(QStringLiteral("surfaceId"), surfaceId);
        target.insert(QStringLiteral("surfaceMode"), surfaceMode);
    }
}

QString ActivityPresentation::setVideoPresentation(const QString& mode, int width, int height, int fps) {
    if (mode != QLatin1StringView("inline") && mode != QLatin1StringView("picture-in-picture") &&
        mode != QLatin1StringView("background"))
        return {};
    auto id = m_videoPresentation.value(QStringLiteral("presentationId")).toString();
    const auto layout = m_presentationLayout;
    if (id.isEmpty() || m_videoPresentation.value(QStringLiteral("presentation")).toString() != mode ||
        m_videoPresentation.value(QStringLiteral("layout")).toString() != layout)
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_videoPresentation = QJsonObject{{QStringLiteral("presentation"), mode},
                                      {QStringLiteral("layout"), layout},
                                      {QStringLiteral("presentationId"), id},
                                      {QStringLiteral("width"), std::clamp(width, 0, 7680)},
                                      {QStringLiteral("height"), std::clamp(height, 0, 7680)},
                                      {QStringLiteral("fps"), std::clamp(fps, 0, 60)}};
    return id;
}

void ActivityPresentation::clearMediaDemand() {
    m_sentVideoDemand = {};
    m_videoPresentation = {};
}

bool ActivityPresentation::videoDemand(bool interactiveView, bool videoSurfaceRequested, bool previewRequested) const {
    return (interactiveView &&
            m_videoPresentation.value(QStringLiteral("presentation")).toString() != QLatin1StringView("background")) ||
           videoSurfaceRequested || previewRequested;
}

QJsonObject ActivityPresentation::mediaDemandPayload(bool interactiveView,
                                                     bool videoSurfaceRequested,
                                                     bool previewRequested) const {
    auto demand = m_videoPresentation;
    demand.insert(QStringLiteral("video"), videoDemand(interactiveView, videoSurfaceRequested, previewRequested));
    return demand;
}

std::optional<QJsonObject>
ActivityPresentation::takeMediaDemandMessage(bool interactiveView, bool videoSurfaceRequested, bool previewRequested) {
    auto demand = mediaDemandPayload(interactiveView, videoSurfaceRequested, previewRequested);
    if (m_sentVideoDemand == demand)
        return std::nullopt;
    m_sentVideoDemand = demand;
    auto message = hostMessage(QStringLiteral("media-demand"));
    for (auto it = demand.begin(); it != demand.end(); ++it) message.insert(it.key(), it.value());
    return message;
}

ActivityPresentation::VideoUpdate ActivityPresentation::updateLocalVideo(const QJsonObject& state) {
    const auto token = state.value(QStringLiteral("token")).toString();
    if (!activity::valid_request_id(token.toStdString()))
        return {};
    if (state.value(QStringLiteral("clear")).toBool()) {
        if (token == m_localVideo.value(QStringLiteral("token")).toString()) {
            m_localVideo = {{QStringLiteral("token"), token},
                            {QStringLiteral("sourceId"), QString{}},
                            {QStringLiteral("kind"), QStringLiteral("none")},
                            {QStringLiteral("ready"), false},
                            {QStringLiteral("width"), 0},
                            {QStringLiteral("height"), 0},
                            {QStringLiteral("cleared"), true}};
            return {.valid = true, .changed = true};
        }
        return {.valid = true, .changed = false};
    }

    const auto sourceId = state.value(QStringLiteral("sourceId")).toString();
    const auto kind = state.value(QStringLiteral("kind")).toString();
    const auto ready = state.value(QStringLiteral("ready"));
    const auto width = state.value(QStringLiteral("width"));
    const auto height = state.value(QStringLiteral("height"));
    const auto dimension = [](const QJsonValue& value) {
        return value.isDouble() && std::isfinite(value.toDouble()) && value.toDouble() >= 0 &&
               value.toDouble() <= 65536 && std::floor(value.toDouble()) == value.toDouble();
    };
    if ((kind != QLatin1StringView("none") && kind != QLatin1StringView("video") &&
         kind != QLatin1StringView("image") && kind != QLatin1StringView("canvas")) ||
        !ready.isBool() || !dimension(width) || !dimension(height) ||
        (kind == QLatin1StringView("none") && ready.toBool()) ||
        (!activity::valid_request_id(sourceId.toStdString()) &&
         !(sourceId.isEmpty() && kind == QLatin1StringView("none"))) ||
        (m_localVideo.value(QStringLiteral("cleared")).toBool() &&
         token == m_localVideo.value(QStringLiteral("token")).toString()))
        return {};

    QVariantMap next{{QStringLiteral("token"), token},
                     {QStringLiteral("sourceId"), sourceId},
                     {QStringLiteral("kind"), kind},
                     {QStringLiteral("ready"), ready.toBool()},
                     {QStringLiteral("width"), width.toInt()},
                     {QStringLiteral("height"), height.toInt()}};
    if (width.toDouble() > 0 && height.toDouble() > 0)
        next.insert(QStringLiteral("aspectRatio"), std::clamp(width.toDouble() / height.toDouble(), 0.01, 100.0));
    const auto locked = state.value(QStringLiteral("lockAspectRatio"));
    if (!locked.isUndefined()) {
        if (!locked.isBool())
            return {};
        next.insert(QStringLiteral("lockAspectRatio"), locked.toBool());
    }
    const auto surface = state.value(QStringLiteral("cefSurface"));
    if (!surface.isUndefined()) {
        if (!surface.isBool())
            return {};
        next.insert(QStringLiteral("cefSurface"), surface.toBool());
    }
    attachMatchingSurface(state, next);
    if (next != m_localVideo) {
        m_localVideo = std::move(next);
        return {.valid = true, .changed = true};
    }
    return {.valid = true, .changed = false};
}

ActivityPresentation::AudioUpdate ActivityPresentation::updateLocalAudio(const QJsonObject& state) {
    const auto token = state.value(QStringLiteral("token")).toString();
    if (!activity::valid_request_id(token.toStdString()))
        return {};
    if (state.value(QStringLiteral("clear")).toBool()) {
        if (token == m_localAudio.value(QStringLiteral("token")).toString()) {
            m_localAudio = {{QStringLiteral("token"), token},
                            {QStringLiteral("ready"), false},
                            {QStringLiteral("cleared"), true}};
            return {.valid = true, .changed = true, .requestId = {}};
        }
        return {.valid = true, .changed = false, .requestId = {}};
    }

    const auto volume = state.value(QStringLiteral("volume"));
    const auto maximum = state.value(QStringLiteral("maximum"));
    const auto ready = state.value(QStringLiteral("ready"));
    const auto muted = state.value(QStringLiteral("muted"));
    if (!volume.isDouble() || !std::isfinite(volume.toDouble()) || !maximum.isDouble() ||
        (maximum.toDouble() != 100 && maximum.toDouble() != 200) || volume.toDouble() < 0 ||
        volume.toDouble() > maximum.toDouble() || !ready.isBool() || !muted.isBool() ||
        muted.toBool() != (volume.toDouble() == 0) ||
        (m_localAudio.value(QStringLiteral("cleared")).toBool() && token == audioSource().token))
        return {};

    m_localAudio = {{QStringLiteral("token"), token},
                    {QStringLiteral("volume"), volume.toDouble()},
                    {QStringLiteral("maximum"), maximum.toDouble()},
                    {QStringLiteral("ready"), ready.toBool()},
                    {QStringLiteral("muted"), muted.toBool()}};
    return {.valid = true, .changed = true, .requestId = state.value(QStringLiteral("audioRequestId")).toString()};
}

ActivityPresentation::PresentationUpdate ActivityPresentation::updatePresentation(const QJsonObject& descriptor) {
    using namespace driscord::activity_config;
    const auto tokenValue = descriptor.value(QStringLiteral("token"));
    if (!tokenValue.isString() || !activity::valid_request_id(tokenValue.toString().toStdString()))
        return {};
    const auto token = tokenValue.toString();
    if (descriptor.value(QStringLiteral("clear")).toBool()) {
        if (token == m_presentation.value(QStringLiteral("token")).toString()) {
            const auto cleared = clearPresentation(false);
            return {.valid = true,
                    .presentationChanged = cleared.presentationChanged,
                    .videoChanged = cleared.videoChanged,
                    .audioChanged = cleared.audioChanged,
                    .volumeRequestId = {}};
        }
        return {.valid = true,
                .presentationChanged = false,
                .videoChanged = false,
                .audioChanged = false,
                .volumeRequestId = {}};
    }

    const auto boundedText = [](const QJsonValue& value, int limit, bool required) {
        return value.isString() && value.toString().size() <= limit && (!required || !value.toString().isEmpty()) &&
               std::ranges::none_of(value.toString(), [](QChar character) {
                   return character.isNull() || character.category() == QChar::Other_Control;
               });
    };
    if (!boundedText(descriptor.value(QStringLiteral("mediaId")), kPresentationIdentityCharacters, true) ||
        !boundedText(descriptor.value(QStringLiteral("title")), kPresentationTitleCharacters, false) ||
        !descriptor.value(QStringLiteral("actions")).isArray())
        return {};

    const auto entries = descriptor.value(QStringLiteral("actions")).toArray();
    if (entries.size() > kPresentationActions)
        return {};
    static const QSet<QString> icons{QStringLiteral("play"),
                                     QStringLiteral("pause"),
                                     QStringLiteral("skip-forward"),
                                     QStringLiteral("skip-back"),
                                     QStringLiteral("arrow-left"),
                                     QStringLiteral("rotate-left"),
                                     QStringLiteral("more-horizontal")};
    QSet<QString> identities;
    QVariantList actions;
    for (const auto& value : entries) {
        if (!value.isObject())
            return {};
        const auto entry = value.toObject();
        const auto id = entry.value(QStringLiteral("id")).toString();
        const auto icon = entry.value(QStringLiteral("icon")).toString();
        if (!activity::valid_request_id(id.toStdString()) || identities.contains(id) ||
            !boundedText(entry.value(QStringLiteral("label")), kPresentationLabelCharacters, true) ||
            !entry.value(QStringLiteral("enabled")).isBool() ||
            (!entry.value(QStringLiteral("icon")).isUndefined() && !entry.value(QStringLiteral("icon")).isString()) ||
            (!icon.isEmpty() && !icons.contains(icon)))
            return {};
        identities.insert(id);
        actions.append(QVariantMap{{QStringLiteral("id"), id},
                                   {QStringLiteral("label"), entry.value(QStringLiteral("label")).toString()},
                                   {QStringLiteral("icon"), icon},
                                   {QStringLiteral("enabled"), entry.value(QStringLiteral("enabled")).toBool()}});
    }

    QVariantMap next{{QStringLiteral("token"), token},
                     {QStringLiteral("mediaId"), descriptor.value(QStringLiteral("mediaId")).toString()},
                     {QStringLiteral("title"), descriptor.value(QStringLiteral("title")).toString()},
                     {QStringLiteral("actions"), actions}};
    const auto layout = descriptor.value(QStringLiteral("layout"));
    if (!layout.isUndefined() && (!layout.isString() || (layout.toString() != QLatin1StringView("video") &&
                                                         layout.toString() != QLatin1StringView("audio") &&
                                                         layout.toString() != QLatin1StringView("cef"))))
        return {};
    next.insert(QStringLiteral("layout"), layout.isUndefined() ? m_presentationLayout : layout.toString());

    const auto artist = descriptor.value(QStringLiteral("artist"));
    if (!artist.isUndefined()) {
        if (!boundedText(artist, kPresentationTitleCharacters, false))
            return {};
        next.insert(QStringLiteral("artist"), artist.toString());
    }
    const auto background = descriptor.value(QStringLiteral("backgroundColor"));
    if (!background.isUndefined()) {
        const auto color = background.toString();
        if (!background.isString() || color.size() != 7 || color.front() != QLatin1Char('#') ||
            !std::ranges::all_of(color.sliced(1), [](QChar ch) {
                return (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
                       (ch.toLower() >= QLatin1Char('a') && ch.toLower() <= QLatin1Char('f'));
            }))
            return {};
        next.insert(QStringLiteral("backgroundColor"), color);
    }
    if (descriptor.value(QStringLiteral("cefSurface")).isBool())
        next.insert(QStringLiteral("cefSurface"), descriptor.value(QStringLiteral("cefSurface")).toBool());
    attachMatchingSurface(descriptor, next);

    const double aspect = descriptor.value(QStringLiteral("aspectRatio")).toDouble();
    if (std::isfinite(aspect) && aspect >= 0.01 && aspect <= 100)
        next.insert(QStringLiteral("aspectRatio"), aspect);
    const auto lockAspect = descriptor.value(QStringLiteral("lockAspectRatio"));
    if (!lockAspect.isUndefined()) {
        if (!lockAspect.isBool())
            return {};
        next.insert(QStringLiteral("lockAspectRatio"), lockAspect.toBool());
    }
    const auto visualId = descriptor.value(QStringLiteral("visualId"));
    if (!visualId.isUndefined()) {
        if (!visualId.isString() || !activity::valid_request_id(visualId.toString().toStdString()))
            return {};
        next.insert(QStringLiteral("visualId"), visualId.toString());
        const auto kind = descriptor.value(QStringLiteral("visualKind")).toString();
        if (kind != QLatin1StringView("video") && kind != QLatin1StringView("image") &&
            kind != QLatin1StringView("canvas") && kind != QLatin1StringView("none"))
            return {};
        next.insert(QStringLiteral("visualKind"), kind);
    }

    const auto timelineValue = descriptor.value(QStringLiteral("timeline"));
    if (!timelineValue.isUndefined() && !timelineValue.isNull()) {
        if (!timelineValue.isObject())
            return {};
        const auto timeline = timelineValue.toObject();
        for (const auto& field : {QStringLiteral("position"), QStringLiteral("duration"), QStringLiteral("rate")}) {
            if (!timeline.value(field).isDouble() || !std::isfinite(timeline.value(field).toDouble()))
                return {};
        }
        const double duration = timeline.value(QStringLiteral("duration")).toDouble();
        const double rate = timeline.value(QStringLiteral("rate")).toDouble();
        if (duration < 0 || duration > kPresentationMaxDuration || rate < 0 || rate > kPresentationMaxRate ||
            !timeline.value(QStringLiteral("seekable")).isBool())
            return {};
        next.insert(QStringLiteral("timeline"),
                    QVariantMap{{QStringLiteral("position"),
                                 std::clamp(timeline.value(QStringLiteral("position")).toDouble(), 0.0, duration)},
                                {QStringLiteral("duration"), duration},
                                {QStringLiteral("rate"), rate},
                                {QStringLiteral("seekable"), timeline.value(QStringLiteral("seekable")).toBool()}});
    }

    const auto volumeValue = descriptor.value(QStringLiteral("volume"));
    if (!volumeValue.isUndefined() && !volumeValue.isNull()) {
        if (!volumeValue.isObject())
            return {};
        const auto volume = volumeValue.toObject();
        const auto value = volume.value(QStringLiteral("value"));
        const auto maximum = volume.value(QStringLiteral("maximum"));
        if (!value.isDouble() || !std::isfinite(value.toDouble()) || !maximum.isDouble() ||
            (maximum.toDouble() != 100 && maximum.toDouble() != 200) || !volume.value(QStringLiteral("muted")).isBool())
            return {};
        next.insert(QStringLiteral("volume"),
                    QVariantMap{{QStringLiteral("value"), std::clamp(value.toDouble(), 0.0, maximum.toDouble())},
                                {QStringLiteral("maximum"), maximum.toDouble()},
                                {QStringLiteral("muted"), volume.value(QStringLiteral("muted")).toBool()}});
        const auto acknowledgement = descriptor.value(QStringLiteral("volumeCommandAck"));
        if (!acknowledgement.isUndefined() && !acknowledgement.isBool())
            return {};
        next.insert(QStringLiteral("volumeCommandAck"), acknowledgement.toBool());
    }

    const bool hadVolume = !m_presentation.value(QStringLiteral("volume")).toMap().isEmpty();
    m_presentationClock.start();
    m_presentation = std::move(next);
    m_presentationLayout = m_presentation.value(QStringLiteral("layout")).toString();
    return {.valid = true,
            .presentationChanged = true,
            .videoChanged = m_localVideo.isEmpty(),
            .audioChanged = hadVolume != !m_presentation.value(QStringLiteral("volume")).toMap().isEmpty(),
            .volumeRequestId =
                m_localAudio.isEmpty() ? descriptor.value(QStringLiteral("volumeRequestId")).toString() : QString{}};
}

ActivityPresentation::ResetResult ActivityPresentation::clearPresentation(bool resetLayout) {
    m_presentationClock.invalidate();
    const bool layoutChanged = resetLayout && m_presentationLayout != QLatin1StringView("video");
    if (layoutChanged)
        m_presentationLayout = QStringLiteral("video");
    if (m_presentation.isEmpty() && !layoutChanged)
        return {};
    m_presentation.clear();
    return {.presentationChanged = true, .videoChanged = m_localVideo.isEmpty(), .audioChanged = true};
}

void ActivityPresentation::clearLocalVideo() { m_localVideo.clear(); }

void ActivityPresentation::resetLocalVolume() {
    m_localVolume.reset();
    m_localAudio.clear();
}

void ActivityPresentation::deferMute(bool muted, bool registered) { m_localVolume.deferMute(muted, registered); }

std::optional<QJsonObject> ActivityPresentation::prepareAudioCommand(AudioCommand command, bool& controlChanged) {
    const auto control = m_localVolume.control();
    auto message = m_localVolume.prepare(audioSource(), command);
    controlChanged = control != m_localVolume.control();
    return message;
}

ActivityPresentation::SyncVolumeResult
ActivityPresentation::synchronizeLocalVolume(const QString& requestId, bool& savedMuted, bool hasCall) {
    const auto source = audioSource();
    if (!source.volume)
        return {};
    const auto control = m_localVolume.control();
    const bool wasMuted = savedMuted;
    m_localVolume.synchronize(source, requestId, savedMuted);
    const bool muted = source.volume->muted || source.volume->value <= 0;
    bool persistMuted = false;
    bool persistedMuted = false;
    if (m_localVolume.control() == AudioControl::Activity && hasCall) {
        if (!source.registered) {
            if (std::exchange(savedMuted, muted) != muted) {
                persistMuted = true;
                persistedMuted = muted;
            }
        } else if (std::exchange(savedMuted, false)) {
            persistMuted = true;
            persistedMuted = false;
        }
    }
    return {.audioChanged = control != m_localVolume.control() || wasMuted != savedMuted,
            .persistMuted = persistMuted,
            .persistedMuted = persistedMuted};
}

bool ActivityPresentation::matchesPresentation(const QString& token, const QString& mediaId) const {
    return !token.isEmpty() && token == m_presentation.value(QStringLiteral("token")).toString() &&
           mediaId == m_presentation.value(QStringLiteral("mediaId")).toString();
}

std::optional<QJsonObject>
ActivityPresentation::buildActionCommand(const QString& token, const QString& mediaId, const QString& actionId) const {
    const auto actions = m_presentation.value(QStringLiteral("actions")).toList();
    const bool enabled = std::ranges::any_of(actions, [&](const QVariant& value) {
        const auto action = value.toMap();
        return action.value(QStringLiteral("id")).toString() == actionId &&
               action.value(QStringLiteral("enabled")).toBool();
    });
    if (!enabled)
        return std::nullopt;
    auto message = hostMessage(QStringLiteral("presentation-command"));
    message.insert(QStringLiteral("token"), token);
    message.insert(QStringLiteral("mediaId"), mediaId);
    message.insert(QStringLiteral("kind"), QStringLiteral("action"));
    message.insert(QStringLiteral("actionId"), actionId);
    return message;
}

std::optional<QJsonObject>
ActivityPresentation::buildSeekCommand(const QString& token, const QString& mediaId, double position) const {
    const auto timeline = m_presentation.value(QStringLiteral("timeline")).toMap();
    const double duration = timeline.value(QStringLiteral("duration")).toDouble();
    if (!timeline.value(QStringLiteral("seekable")).toBool() || !(duration > 0) || !std::isfinite(position))
        return std::nullopt;
    auto message = hostMessage(QStringLiteral("presentation-command"));
    message.insert(QStringLiteral("token"), token);
    message.insert(QStringLiteral("mediaId"), mediaId);
    message.insert(QStringLiteral("kind"), QStringLiteral("seek"));
    message.insert(QStringLiteral("position"), std::clamp(position, 0.0, duration));
    return message;
}

ActivityPresentation::LocalVolume::LocalVolume(std::function<bool(AudioCommand)> send)
    : m_send(std::move(send)) {}

ActivityPresentation::AudioControl ActivityPresentation::LocalVolume::control() const { return m_control; }

void ActivityPresentation::LocalVolume::reset() {
    m_control = AudioControl::Native;
    m_pending.reset();
    m_audible = 100;
}

void ActivityPresentation::LocalVolume::deferMute(bool muted, bool registered) {
    m_pending = Request{{},
                        {},
                        {},
                        {AudioAction::SetMuted,
                         registered || m_control == AudioControl::Native ? std::nullopt : std::optional(m_audible),
                         muted}};
    if (registered || m_control != AudioControl::Native)
        m_control = muted ? AudioControl::PendingMute : AudioControl::Activity;
}

std::optional<QJsonObject> ActivityPresentation::LocalVolume::prepare(const AudioSource& source, AudioCommand command) {
    if (!source.volume)
        return std::nullopt;
    const auto& volume = *source.volume;
    const double value = command.value.value_or(volume.value > 0 ? volume.value : m_audible);
    if (!std::isfinite(value))
        return std::nullopt;
    const double applied = std::clamp(value, 0.0, volume.maximum);
    auto message =
        hostMessage(source.registered ? QStringLiteral("audio-command") : QStringLiteral("presentation-command"));
    message.insert(QStringLiteral("token"), source.token);
    if (source.registered &&
        (command.action == AudioAction::SetMuted || (command.action == AudioAction::LegacyVolume && command.muted))) {
        message.insert(QStringLiteral("kind"), QStringLiteral("setMuted"));
        message.insert(QStringLiteral("muted"), command.muted);
    } else {
        message.insert(QStringLiteral("kind"),
                       source.registered ? QStringLiteral("setVolume") : QStringLiteral("volume"));
        message.insert(QStringLiteral("value"), applied);
        if (!source.registered) {
            message.insert(QStringLiteral("mediaId"), source.media);
            message.insert(QStringLiteral("muted"), command.action == AudioAction::SetVolume ? false : command.muted);
        }
    }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.insert(source.registered ? QStringLiteral("audioRequestId") : QStringLiteral("volumeRequestId"), id);
    if (command.action != AudioAction::SetMuted)
        command.value = applied;
    else
        command.value.reset();
    m_pending = Request{id, source.token, source.media, command};
    if (!command.muted && (command.action == AudioAction::SetMuted || value > 0) &&
        m_control == AudioControl::PendingMute)
        m_control = AudioControl::Activity;
    return message;
}

void ActivityPresentation::LocalVolume::synchronize(const AudioSource& source,
                                                    const QString& requestId,
                                                    bool savedMuted) {
    if (!source.volume)
        return;
    const double value = source.volume->value;
    if (value > 0)
        m_audible = value;
    const bool muted = source.volume->muted || value <= 0;
    if (m_pending) {
        const auto pending = *m_pending;
        const auto& command = pending.command;
        const bool sameSource = pending.token == source.token && pending.media == source.media;
        const double requested = command.value.value_or(value > 0 ? value : m_audible);
        const bool expectedMute =
            command.action == AudioAction::SetMuted ? command.muted : command.muted || requested <= 0;
        const bool reflected = muted == expectedMute &&
                               (command.action == AudioAction::SetMuted || muted || std::abs(value - requested) < 0.51);
        if (sameSource && (requestId == pending.id || (!source.acknowledgement && reflected))) {
            m_pending.reset();
            if (m_control == AudioControl::PendingMute)
                m_control = AudioControl::Activity;
        } else if (!sameSource) {
            m_send(command);
        }
    }
    if (m_control == AudioControl::Native) {
        m_control = savedMuted && !muted ? AudioControl::PendingMute : AudioControl::Activity;
    }
    if (m_control == AudioControl::PendingMute && !m_pending) {
        if (muted)
            m_control = AudioControl::Activity;
        else
            m_send({AudioAction::SetMuted, std::nullopt, true});
    }
}
