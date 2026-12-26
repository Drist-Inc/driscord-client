#include "spaces/SpacesScene.h"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpaceViewSupport.h"
#include <QFileInfo>
#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <cmath>

using namespace driscord::spaces;
using namespace space_view;

QString SpacesScene::translatedMessage(std::string_view message) {
    // The API and scene stay Qt-free. Only known system messages enter the
    // translation catalog; arbitrary server diagnostics retain their text.
    static constexpr auto sources = std::to_array<const char*>({
        QT_TRANSLATE_NOOP("SpacesScene", "That tile is blocked or occupied."),
        QT_TRANSLATE_NOOP("SpacesScene", "No route is available through the current walls and doors."),
        QT_TRANSLATE_NOOP("SpacesScene", "That destination is no longer available."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not load this Space."),
        QT_TRANSLATE_NOOP("SpacesScene", "The server returned a different or unavailable Space resource pack."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid catalog wall opening."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid catalog wall placement."),
        QT_TRANSLATE_NOOP("SpacesScene", "The server returned an invalid Space layout."),
        QT_TRANSLATE_NOOP("SpacesScene", "Your Space presence ended. Reopen this Space to enter again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not leave the previous Space. Try again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not enter this room. Your position is unchanged."),
        QT_TRANSLATE_NOOP("SpacesScene", "The Space did not confirm your presence. Reopen it to try again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Space presence expired. Reopen this Space to enter again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not resynchronize your Space presence. Reopen it to try again."),
        QT_TRANSLATE_NOOP("SpacesScene", "The edited Space is invalid; it was not saved."),
        QT_TRANSLATE_NOOP(
            "SpacesScene",
            "This Space changed while you edited it. Your draft is kept. Reload (discard edits) before saving again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not save this Space."),
        QT_TRANSLATE_NOOP("SpacesScene", "Wait for the Space resources before rotating."),
        QT_TRANSLATE_NOOP("SpacesScene", "The Space, catalog or occupied cells changed. Try rotating again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not rotate this object. The draft has been kept."),
        QT_TRANSLATE_NOOP("SpacesScene", "The Space resources changed. Try rotating again."),
        QT_TRANSLATE_NOOP("SpacesScene", "Choose a tile inside this Space."),
        QT_TRANSLATE_NOOP("SpacesScene", "That tile is occupied. Choose clear ground."),
        QT_TRANSLATE_NOOP("SpacesScene", "Select an object first."),
        QT_TRANSLATE_NOOP("SpacesScene", "That object has no compatible attachment slot."),
        QT_TRANSLATE_NOOP("SpacesScene", "That attachment slot is already occupied."),
        QT_TRANSLATE_NOOP("SpacesScene", "Place this object on a compatible support."),
        QT_TRANSLATE_NOOP("SpacesScene", "Move the parent to move its decorations."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid Space document or value."),
        QT_TRANSLATE_NOOP("SpacesScene", "Use a simple polygon with at least three vertices."),
        QT_TRANSLATE_NOOP("SpacesScene", "Rooms may touch or nest, but cannot cross or be identical."),
        QT_TRANSLATE_NOOP("SpacesScene", "Select a room first."),
        QT_TRANSLATE_NOOP("SpacesScene", "An enclosing room does not allow this change."),
        QT_TRANSLATE_NOOP("SpacesScene", "Keep ground beneath rooms, furniture, the avatar and spawn."),
        QT_TRANSLATE_NOOP("SpacesScene", "Furniture needs level ground across its footprint."),
        QT_TRANSLATE_NOOP("SpacesScene", "An object crosses a wall."),
        QT_TRANSLATE_NOOP("SpacesScene", "This Space has no free cell. Try again when someone leaves."),
        QT_TRANSLATE_NOOP("SpacesScene", "Unknown Space error."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid Space resource stream."),
        QT_TRANSLATE_NOOP("SpacesScene", "Incomplete Space resource stream."),
        QT_TRANSLATE_NOOP("SpacesScene", "The Space resource batch is incomplete."),
        QT_TRANSLATE_NOOP("SpacesScene", "Unsupported Space resource format."),
        QT_TRANSLATE_NOOP("SpacesScene", "Unsupported catalog placement."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid catalog footprint."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid catalog support."),
        QT_TRANSLATE_NOOP("SpacesScene", "Duplicate catalog view."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid catalog geometry coverage."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid screen surface."),
        QT_TRANSLATE_NOOP("SpacesScene", "Duplicate catalog item."),
        QT_TRANSLATE_NOOP("SpacesScene", "Unsupported ground pattern."),
        QT_TRANSLATE_NOOP("SpacesScene", "Invalid ground catalog."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not create the Space resource cache."),
        QT_TRANSLATE_NOOP("SpacesScene", "A downloaded Space image failed verification."),
        QT_TRANSLATE_NOOP("SpacesScene", "Could not save a Space resource. Check available disk space and retry."),
        QT_TRANSLATE_NOOP("SpacesScene", "Clay"),
        QT_TRANSLATE_NOOP("SpacesScene", "Paper"),
        QT_TRANSLATE_NOOP("SpacesScene", "Mosaic"),
        QT_TRANSLATE_NOOP("SpacesScene", "Voxel"),
        QT_TRANSLATE_NOOP("SpacesScene", "Neon"),
    });
    for (const auto* source : sources)
        if (message == source)
            return tr(source);
    return QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()));
}

SpacesScene::SpacesScene(QObject* parent, bool restore)
    : QObject(parent) {
    m_avatars = std::make_unique<SpaceAvatars>(
        [this] {
            if (!live())
                advanceLocalMovement();
            return m_navigator.moving();
        },
        [this] { return m_canvas->projection(); });
    m_canvas = std::make_unique<SpaceCanvas>([this]() -> const Scene& { return m_edits->scene(); },
                                             [this] { return m_edits->canvasOptions(); },
                                             *m_avatars);
    m_edits = std::make_unique<SpaceEditSession>(*m_canvas, *m_avatars);
    connect(m_edits.get(), &SpaceEditSession::geometryChanged, this, &SpacesScene::notifyGeometryChanged);
    connect(m_edits.get(), &SpaceEditSession::layoutChanged, this, &SpacesScene::notifyLayoutChanged);
    connect(m_edits.get(), &SpaceEditSession::roomOverlaysChanged, m_canvas.get(), &SpaceCanvas::refreshRoomOverlays);
    connect(m_edits.get(), &SpaceEditSession::boundsPreviewChanged, m_canvas.get(), &SpaceCanvas::notifyBoundsChanged);
    connect(m_edits.get(), &SpaceEditSession::floorViewChanged, this, [this] {
        m_canvas->refreshGeometry();
        emit m_canvas->changed();
        emit m_avatars->changed();
    });
    connect(m_edits.get(), &SpaceEditSession::canvasFloorsChanged, m_canvas.get(), &SpaceCanvas::changed);
    connect(m_edits.get(), &SpaceEditSession::monitorBindingsChanged, this, [this](bool presence) {
        emit changed();
        if (presence)
            emit presenceChanged();
    });
    connect(m_edits.get(), &SpaceEditSession::stateChanged, m_edits.get(), &SpaceEditSession::changed);
    connect(m_edits.get(), &SpaceEditSession::stopMovementRequested, this, &SpacesScene::stopMovement);
    connect(m_edits.get(), &SpaceEditSession::clearMovementRequested, this, &SpacesScene::clearMovement);
    connect(m_edits.get(), &SpaceEditSession::routeInvalidated, this, [this] { m_navigator.invalidate_route(); });
    connect(m_edits.get(), &SpaceEditSession::travelRequested, this, [this](Cell cell) {
        if (live()) {
            emit moveRequested(cell.x, cell.y, cell.floor, 0);
            return;
        }
        m_navigator.start(cell);
        emit movementChanged();
        advanceLocalMovement();
        if (m_navigator.moving())
            m_avatars->startClock();
    });
    connect(m_canvas.get(), &SpaceCanvas::viewChanged, this, &SpacesScene::notifyCanvasViewChanged);
    connect(m_canvas.get(), &SpaceCanvas::cameraChanging, m_edits.get(), &SpaceEditSession::finishWallStroke);
    connect(m_canvas.get(), &SpaceCanvas::floorRequested, m_edits.get(), &SpaceEditSession::setViewedFloor);
    connect(m_canvas.get(), &SpaceCanvas::renderChanged, m_avatars.get(), &SpaceAvatars::invalidateOccupantsCache);
    connect(this, &SpacesScene::presenceChanged, m_avatars.get(), &SpaceAvatars::presenceChanged);
    connect(this, &SpacesScene::presenceChanged, m_avatars.get(), &SpaceAvatars::textChanged);
    connect(m_avatars.get(), &SpaceAvatars::presenceChanged, m_avatars.get(), &SpaceAvatars::changed);
    connect(m_avatars.get(), &SpaceAvatars::presenceChanged, m_canvas.get(), &SpaceCanvas::refreshWallVisibility);
    connect(m_avatars.get(), &SpaceAvatars::wallObserversChanged, m_canvas.get(), &SpaceCanvas::refreshWallVisibility);
    connect(m_avatars.get(), &SpaceAvatars::identityChanged, this, &SpacesScene::presenceChanged);
    if (restore && QFileInfo::exists(m_edits->documentPath()))
        QTimer::singleShot(0, m_edits.get(), &SpaceEditSession::loadDocument);
}

SpacesScene::~SpacesScene() = default;

Scene& SpacesScene::scene() { return m_edits->scene(); }

const Scene& SpacesScene::scene() const { return m_edits->scene(); }

void SpacesScene::retranslate() {
    emit translationsChanged();
    emit m_edits->resourcesChanged();
    emit m_edits->textChanged();
    emit m_avatars->textChanged();
    if (m_edits->statusUsesDefaultText())
        emit m_edits->statusChanged();
}

void SpacesScene::notifyGeometryChanged() {
    m_canvas->refreshGeometry();
    emit m_avatars->changed();
}

void SpacesScene::notifyCanvasViewChanged() {
    m_canvas->refreshGeometry();
    emit m_canvas->changed();
    emit m_avatars->changed();
    m_edits->notifyCameraChanged();
}

void SpacesScene::notifyLayoutChanged(bool presence, bool resources) {
    m_canvas->refreshGeometry();
    emit m_canvas->changed();
    emit m_avatars->changed();
    emit m_edits->changed();
    emit m_edits->editorChanged();
    emit m_edits->roomEditorChanged();
    emit m_edits->statusChanged();
    emit m_edits->textChanged();
    if (resources)
        emit m_edits->resourcesChanged();
    emit changed();
    if (presence)
        emit presenceChanged();
}

void SpacesScene::returnToSpawn() {
    if (live()) {
        if (m_edits->liveLayout()) {
            const auto spawn = scene().document().spawn;
            emit moveRequested(spawn.x, spawn.y, spawn.floor, 0);
        }
        return;
    }
    m_navigator.start(scene().spawn());
    emit movementChanged();
    advanceLocalMovement();
    if (m_navigator.moving())
        m_avatars->startClock();
}

bool SpacesScene::live() const { return m_edits->live(); }
int SpacesScene::serverId() const { return m_serverId; }
int SpacesScene::channelId() const { return m_channelId; }
QVariantList SpacesScene::members() const { return m_members; }
QString SpacesScene::currentRoom() const {
    const auto& layout = live() && m_edits->savedLayout() ? *m_edits->savedLayout() : scene();
    const int id = live() && m_selfRoom ? *m_selfRoom : layout.room_at(layout.avatar());
    const auto* room = layout.room(id);
    return room ? text(room->name) : tr("Outside all rooms");
}
QString SpacesScene::voiceTarget() const {
    const auto& layout = live() && m_edits->savedLayout() ? *m_edits->savedLayout() : scene();
    const auto* room = layout.room(live() && m_selfRoom ? *m_selfRoom : layout.voice_room());
    if (room && !room->voice)
        room = nullptr;
    if (live() && room)
        return tr("%1 - room conversation").arg(text(room->name));
    return room ? tr("%1 - own voice room (not connected)").arg(text(room->name))
                : tr("None - parent voice is not inherited");
}
QVariantList SpacesScene::voiceRooms() const {
    QVariantList result;
    if (!live() || !m_edits->liveLayout())
        return result;
    const auto& layout = m_edits->savedLayout() ? *m_edits->savedLayout() : scene();
    for (const auto& room : layout.rooms()) {
        const bool current = (m_selfRoom ? *m_selfRoom : layout.room_at(layout.avatar())) == room.id;
        if (!room.voice && !current)
            continue;
        QVariantList members;
        for (const auto& value : m_members) {
            auto member = value.toMap();
            const int physical = member.value("roomId").toInt();
            const int voice = member.contains("voiceRoomId")     ? member.value("voiceRoomId").toInt()
                              : member.value("inVoice").toBool() ? physical
                                                                 : 0;
            if (physical == room.id || voice == room.id) {
                member["inVoice"] = voice == room.id;
                members.push_back(member);
            }
        }
        result.push_back(
            QVariantMap{{"id", room.id},
                        {"voiceChannelId", static_cast<int>(room.voice_channel_id)},
                        {"floor", room.global ? layout.avatar().floor : room.floor},
                        {"voice", room.voice},
                        {"global", room.global},
                        {"color", color(room.color)},
                        {"name",
                         room.global                  ? tr("%1 - all floors").arg(text(room.name))
                         : layout.floors().size() > 1 ? tr("%1 - floor %2").arg(text(room.name)).arg(room.floor)
                                                      : text(room.name)},
                        {"current", current},
                        {"members", members}});
    }
    std::ranges::stable_sort(result, [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("current").toBool() > b.toMap().value("current").toBool();
    });
    return result;
}
void SpacesScene::moveToRoom(int room, bool joinVoice) {
    if (!live() || !m_edits->savedLayout() || m_edits->editing() || m_edits->waiting())
        return;
    const auto* target = m_edits->savedLayout()->room(room);
    if (!target || !target->voice)
        return;
    std::vector<Cell> occupied;
    for (const auto& value : m_members) {
        const auto member = value.toMap();
        if (!member.value("isYou").toBool())
            occupied.push_back(
                {member.value("cellX").toInt(), member.value("cellY").toInt(), member.value("floor").toInt()});
    }
    const auto cell = m_edits->savedLayout()->nearest_room_cell(room, occupied);
    if (!cell) {
        m_edits->setLiveStatus(tr("No free ground is available in that room."), false);
        return;
    }
    emit moveRequested(cell->x, cell->y, cell->floor, joinVoice ? room : 0);
}
int SpacesScene::selfVoice() const { return m_selfVoice; }
bool SpacesScene::selfSpeaking() const { return m_speakingUsers.value(QString::number(selfUserId())).toBool(); }
QVariantMap SpacesScene::speakingUsers() const { return m_speakingUsers; }
bool SpacesScene::selfStreaming() const {
    for (const auto& value : m_members) {
        const auto member = value.toMap();
        if (member.value("isYou").toBool())
            return member.value("streaming").toBool();
    }
    return false;
}
int SpacesScene::selfUserId() const {
    for (const auto& value : m_members) {
        const auto member = value.toMap();
        if (member.value("isYou").toBool())
            return member.value("userId").toInt();
    }
    return 0;
}
void SpacesScene::setLivePlace(int server, int channel) {
    if (m_serverId == server && m_channelId == channel)
        return;
    m_serverId = server;
    m_channelId = channel;
    emit changed();
}
void SpacesScene::setLiveMembers(QVariantList members, int voice) {
    QVariantMap speakers;
    for (auto& value : members) {
        auto member = value.toMap();
        if (member.take("speaking").toBool())
            speakers.insert(QString::number(member.value("userId").toLongLong()), true);
        value = std::move(member);
    }
    const bool presence = m_members != members || m_selfVoice != voice;
    const bool speaking = m_speakingUsers != speakers;
    if (presence) {
        m_members = std::move(members);
        m_selfVoice = voice;
    }
    m_speakingUsers = std::move(speakers);
    if (presence)
        emit presenceChanged();
    if (speaking || presence)
        emit speakingChanged();
}

void SpacesScene::configureLive(const QString& name, bool allowed, bool roomsAllowed) {
    SpaceCanvas::UpdateScope batch(*m_canvas);
    m_speakingUsers.clear();
    m_selfRoom.reset();
    m_navigator.cancel();
    m_avatars->reset();
    m_liveMoving = false;
    m_avatars->clearOccupants();
    m_edits->configureLive(name, allowed, roomsAllowed);
    emit movementChanged();
    emit m_avatars->changed();
    emit speakingChanged();
}

void SpacesScene::setLiveOccupants(QVariantList values, driscord::spaces::Cell self, std::optional<int> room) {
    const bool moved = (m_edits->liveLayout() && m_edits->liveLayout()->avatar() != self) ||
                       (m_edits->savedLayout() && m_edits->savedLayout()->avatar() != self);
    if (!m_avatars->updateOccupants(std::move(values), self, moved || m_selfRoom != room))
        return;
    SpaceCanvas::UpdateScope batch(*m_canvas);
    m_selfRoom = room;
    const bool floorChanged = m_edits->liveLayout() && m_edits->liveLayout()->avatar().floor != self.floor;
    m_edits->acceptAvatar(self);
    if (floorChanged)
        m_canvas->setViewedFloor(self.floor);
    emit presenceChanged();
}

void SpacesScene::clearLive() {
    SpaceCanvas::UpdateScope batch(*m_canvas);
    m_selfRoom.reset();
    m_navigator.cancel();
    m_avatars->reset();
    m_liveMoving = false;
    m_serverId = m_channelId = 0;
    m_members.clear();
    m_speakingUsers.clear();
    m_avatars->clearOccupants();
    m_edits->clearLive();
    emit movementChanged();
    emit m_avatars->changed();
    emit speakingChanged();
}

void SpacesScene::restoreMovementPreference() {
    setMovementMode(QSettings().value("spaces/movementMode", static_cast<int>(MovementMode::Jump)).toInt());
    setAutoJoinVoice(QSettings().value("spaces/autoJoinVoice", true).toBool());
    setMonitorPlaybackEnabled(QSettings().value("spaces/monitorPlaybackEnabled", true).toBool());
    m_canvas->restoreWallPreference();
    m_persistMovement = true;
}
bool SpacesScene::autoJoinVoice() const { return m_autoJoinVoice; }
bool SpacesScene::monitorPlaybackEnabled() const { return m_monitorPlaybackEnabled; }
void SpacesScene::setMonitorPlaybackEnabled(bool enabled) {
    if (m_monitorPlaybackEnabled == enabled)
        return;
    m_monitorPlaybackEnabled = enabled;
    if (m_persistMovement)
        QSettings().setValue("spaces/monitorPlaybackEnabled", enabled);
    emit monitorPlaybackEnabledChanged();
}
void SpacesScene::setAutoJoinVoice(bool enabled) {
    if (m_autoJoinVoice == enabled)
        return;
    m_autoJoinVoice = enabled;
    if (m_persistMovement)
        QSettings().setValue("spaces/autoJoinVoice", enabled);
    emit autoJoinVoiceChanged();
}
int SpacesScene::movementMode() const { return static_cast<int>(m_navigator.mode()); }
void SpacesScene::setMovementMode(int mode) {
    if (mode < 0 || mode > 2 || mode == movementMode())
        return;
    m_navigator.set_mode(static_cast<MovementMode>(mode));
    if (!live())
        m_avatars->setWallTarget(std::nullopt);
    if (m_persistMovement)
        QSettings().setValue("spaces/movementMode", mode);
    emit movementModeChanged();
    emit movementChanged();
}
QStringList SpacesScene::movementModes() const { return {tr("Teleport"), tr("Jump"), tr("Pathfinding")}; }
bool SpacesScene::moving() const { return live() ? m_liveMoving : m_navigator.moving(); }
void SpacesScene::setLiveMovementTarget(std::optional<Cell> target) {
    m_avatars->setWallTarget(target);
    const bool value = target.has_value();
    if (m_liveMoving == value)
        return;
    m_liveMoving = value;
    emit movementChanged();
}
void SpacesScene::stopMovement() {
    m_navigator.cancel();
    m_avatars->setWallTarget(std::nullopt);
    m_avatars->stopClockIfIdle(false);
    emit movementStopped();
    emit movementChanged();
}
void SpacesScene::clearMovement() {
    m_navigator.cancel();
    m_avatars->reset();
    m_liveMoving = false;
    emit movementChanged();
    emit m_avatars->changed();
}

void SpacesScene::advanceLocalMovement() {
    SpaceCanvas::UpdateScope batch(*m_canvas);
    const bool was = m_navigator.moving();
    auto step = m_navigator.next(scene(), {});
    if (!step) {
        m_edits->reportMovementError(step.error());
    } else if (*step) {
        const auto from = scene().avatar();
        const auto target = (**step).cell;
        const auto moved = scene().teleport(target);
        if (!moved) {
            m_navigator.cancel();
            m_edits->reportMovementError(moved.error());
        } else {
            m_navigator.arrived((**step).kind);
            m_avatars->setWallTarget(m_navigator.target());
            m_avatars->animateMovement({0, from, target, (**step).kind});
            if (from.floor != target.floor)
                m_canvas->setViewedFloor(target.floor);
            emit presenceChanged();
        }
    }
    if (was != m_navigator.moving()) {
        m_avatars->setWallTarget(m_navigator.target());
        m_avatars->stopClockIfIdle(m_navigator.moving());
        emit movementChanged();
    }
}
