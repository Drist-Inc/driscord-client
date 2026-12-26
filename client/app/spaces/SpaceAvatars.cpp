#include "spaces/SpaceAvatars.h"
#include "spaces/SpacesScene.h"
#include <algorithm>
#include <chrono>
#include <cmath>

using namespace driscord::spaces;
using namespace driscord::spaces::render;

namespace {
    std::optional<Cell> personCell(const QVariantMap& person) {
        if (!person.contains("cellX") || !person.contains("cellY"))
            return std::nullopt;
        return Cell{person.value("cellX").toInt(), person.value("cellY").toInt(), person.value("floor").toInt()};
    }

    double legacyFloorOffset(double floor, const SpaceProjection& view) {
        return view.floorOffset(view.viewedFloor()) - view.floorOffset(floor) +
               floor * kFloorHeight * kTileHeight / kSubcells;
    }
} // namespace

SpaceAvatars::SpaceAvatars(std::function<bool()> advancePreview, ProjectionSource view)
    : m_view(std::move(view)) {
    m_clock.setInterval(16);
    m_clock.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_clock, &QTimer::timeout, &m_clock, [this, advancePreview = std::move(advancePreview)] {
        const bool hadMotions = !m_motions.empty();
        const bool navigating = advancePreview();
        if (hadMotions || !m_motions.empty()) {
            m_frameTime = MovementClock::now();
            std::erase_if(m_motions, [this](const auto& item) { return item.second.finished(m_frameTime); });
        }
        if (m_motions.empty() && !navigating)
            m_clock.stop();
        if (hadMotions || !m_motions.empty() || navigating)
            emit changed();
    });
}

QSizeF SpaceAvatars::avatarSize() { return {kAvatarWidth, kAvatarHeight}; }
double SpaceAvatars::animationTime() const {
    return std::chrono::duration<double, std::milli>(m_frameTime.time_since_epoch()).count();
}

void SpaceAvatars::startClock() {
    if (!m_clock.isActive())
        m_clock.start();
}
void SpaceAvatars::stopClockIfIdle(bool navigating) {
    if (m_motions.empty() && !navigating && m_clock.isActive())
        m_clock.stop();
}
void SpaceAvatars::invalidateOccupantsCache() { m_occupantsDirty = true; }
void SpaceAvatars::clearMotion() {
    m_motions.clear();
    m_clock.stop();
}
void SpaceAvatars::clearOccupants() {
    m_occupants.clear();
    m_occupantsDirty = true;
    m_cachedOccupants.clear();
}
void SpaceAvatars::reset() {
    clearMotion();
    m_wallTarget.reset();
    m_people.clear();
    m_occupantsDirty = true;
    m_cachedOccupants.clear();
    m_clock.stop();
}

void SpaceAvatars::animateMovement(const Motion& motion) {
    const auto& scene = m_view().layout();
    if (!scene.has_floor(motion.from.floor) || !scene.has_floor(motion.to.floor))
        return;
    m_frameTime = MovementClock::now();
    if (motion.kind == MoveKind::Teleport) {
        m_motions.erase(motion.user_id);
        if (m_motions.empty())
            m_clock.stop();
    } else {
        m_motions.insert_or_assign(motion.user_id, MotionAnimation(motion, scene, m_frameTime));
        startClock();
        if (motion.user_id != 0 || !m_wallTarget)
            emit wallObserversChanged();
    }
    emit changed();
}

bool SpaceAvatars::avatarMoving() const { return motionDestination(0).has_value(); }

bool SpaceAvatars::updateOccupants(QVariantList values, Cell self, bool positionOrRoomChanged) {
    for (auto& value : values) {
        auto occupant = value.toMap();
        occupant.remove("speaking");
        value = std::move(occupant);
    }
    const bool listChanged = m_occupants != values;
    if (!listChanged && !positionOrRoomChanged)
        return false;

    if (listChanged) {
        m_occupants = std::move(values);
        m_occupantsDirty = true;
        m_people.clear();
        for (const auto& value : m_occupants) {
            const auto item = value.toMap();
            m_people.insert(item.value("userId").toInt(), item);
        }
    }
    std::erase_if(m_motions, [this, self](const auto& value) {
        if (value.first == 0)
            return value.second.destination() != self;
        const auto person = m_people.constFind(static_cast<int>(value.first));
        if (person == m_people.cend())
            return true;
        return person->contains("cellX") &&
               value.second.destination() !=
                   Cell{person->value("cellX").toInt(), person->value("cellY").toInt(), person->value("floor").toInt()};
    });
    if (m_motions.empty() && m_clock.isActive())
        m_clock.stop();
    return true;
}

QVariantList SpaceAvatars::occupants(const SpaceProjection& view) const {
    const auto camera = view.camera();
    const int viewedFloor = view.viewedFloor();
    const double viewedFloorOffset = view.floorOffset(viewedFloor);
    if (!m_occupantsDirty && m_cachedCamera == camera && m_cachedViewedFloor == viewedFloor &&
        m_cachedViewedFloorOffset == viewedFloorOffset)
        return m_cachedOccupants;

    QVariantList result;
    result.reserve(m_occupants.size());
    for (const auto& value : m_occupants) {
        auto item = value.toMap();
        if (const auto cell = personCell(item)) {
            const auto at = view.groundTop(*cell);
            item["x"] = at.x;
            item["y"] = at.y + kTileHeight / 2.0;
            item["depth"] = view.contentDepth(*cell);
        } else {
            const double floor = item.value("floor").toDouble();
            item["y"] = item.value("y").toDouble() + legacyFloorOffset(floor, view);
        }
        result.push_back(std::move(item));
    }
    m_cachedCamera = camera;
    m_cachedViewedFloor = viewedFloor;
    m_cachedViewedFloorOffset = viewedFloorOffset;
    m_cachedOccupants = result;
    m_occupantsDirty = false;
    return result;
}

AvatarFrame SpaceAvatars::frame(Cell cell, std::int64_t user, const SpaceProjection& view) const {
    if (const auto track = m_motions.find(user); track != m_motions.end()) {
        const auto& animation = track->second;
        const auto pose = animation.pose(m_frameTime);
        auto point = pose.point(view.camera());
        point.y += view.floorOffset(view.viewedFloor()) - view.floorOffset(pose.floor);
        const auto depth =
            pose.depth(view.contentDepth(animation.source()), view.contentDepth(animation.destination()));
        const AvatarFrame frame{point, depth, pose.floor};
        return frame;
    }
    const auto top = view.groundTop(cell);
    return {{top.x, top.y + kTileHeight / 2.0}, view.contentDepth(cell), static_cast<double>(cell.floor)};
}

QVariantMap SpaceAvatars::memberFrame(int userId, const SpaceProjection& view) const {
    const auto item = m_people.value(userId);
    AvatarFrame frame;
    if (const auto cell = personCell(item))
        frame = this->frame(*cell, userId, view);
    else {
        const double floor = item.value("floor").toDouble();
        frame = {{item.value("x").toDouble(), item.value("y").toDouble() + legacyFloorOffset(floor, view)},
                 item.value("depth").toDouble(),
                 floor};
    }
    return {{"userId", userId},
            {"x", frame.point.x},
            {"y", frame.point.y},
            {"depth", frame.depth},
            {"floor", frame.floor}};
}

std::optional<Cell> SpaceAvatars::motionDestination(std::int64_t user) const {
    const auto motion = m_motions.find(user);
    if (motion == m_motions.end() || motion->second.finished(m_frameTime))
        return std::nullopt;
    return motion->second.destination();
}

void SpaceAvatars::setWallTarget(std::optional<Cell> target) {
    if (target == m_wallTarget)
        return;
    m_wallTarget = target;
    emit wallObserversChanged();
}

std::vector<Cell> SpaceAvatars::wallObservers(const Scene& scene) const {
    // The local navigator knows the final goal. Remote motion only carries
    // the destination of the current step, ahead of the occupancy snapshot.
    std::vector<Cell> result{wallTarget(scene, m_wallTarget, motionDestination(0))};
    for (auto person = m_people.cbegin(); person != m_people.cend(); ++person)
        if (const auto cell = personCell(person.value()))
            result.push_back(motionDestination(person.key()).value_or(*cell));
    return result;
}

std::vector<Cell> SpaceAvatars::occupiedCells() const {
    std::vector<Cell> result;
    for (const auto& value : m_occupants)
        if (const auto cell = personCell(value.toMap()))
            result.push_back(*cell);
    return result;
}

QString SpaceAvatars::selfName() const { return m_selfName.isEmpty() ? SpacesScene::tr("You") : m_selfName; }

QUrl SpaceAvatars::selfAvatar() const { return m_selfAvatar; }

void SpaceAvatars::setLiveIdentity(const QString& name, const QUrl& avatar) {
    if (m_selfName == name && m_selfAvatar == avatar)
        return;
    m_selfName = name;
    m_selfAvatar = avatar;
    emit identityChanged();
}

AvatarFrame SpaceAvatars::selfFrame() const {
    const auto view = m_view();
    return frame(view.layout().avatar(), 0, view);
}
QPointF SpaceAvatars::avatarPosition() const {
    const auto frame = selfFrame();
    return {frame.point.x, frame.point.y};
}
double SpaceAvatars::avatarDepth() const { return selfFrame().depth; }
double SpaceAvatars::avatarVisualFloor() const { return selfFrame().floor; }
int SpaceAvatars::avatarFloor() const { return m_view().layout().avatar().floor; }
QVariantList SpaceAvatars::occupants() const { return occupants(m_view()); }
QVariantMap SpaceAvatars::memberFrame(int userId) const { return memberFrame(userId, m_view()); }
