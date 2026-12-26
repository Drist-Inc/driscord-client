#pragma once

#include "api/spaces/scene/catalog.hpp"
#include "data/VoiceChannels.h"
#include "mocks/MockActivities.h"
#include "mocks/MockCall.h"
#include "mocks/MockDirectory.h"
#include "mocks/MockMessages.h"
#include "mocks/MockProfile.h"
#include "mocks/MockSoundboard.h"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpacesScene.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class MockSession final : public QObject {
    Q_OBJECT
    Q_PROPERTY(SpacesScene* spaceScene READ spaceScene CONSTANT)
    Q_PROPERTY(QVariantMap spaceRosters MEMBER spaceRosters_ NOTIFY spaceRostersChanged)
    Q_PROPERTY(QVariantMap monitorVideos MEMBER monitorVideos_ NOTIFY monitorVideosChanged)
    Q_PROPERTY(int monitorOpenCalls MEMBER monitorOpenCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int lastMonitorId MEMBER lastMonitorId_ NOTIFY callsChanged)
    Q_PROPERTY(MockProfile* profile READ profile CONSTANT)
    Q_PROPERTY(MockDirectory* directory READ directory CONSTANT)
    Q_PROPERTY(VoiceChannels* voiceChannels READ voiceChannels CONSTANT)
    Q_PROPERTY(MockActivities* activities READ activities CONSTANT)
    Q_PROPERTY(MockCall* call READ call NOTIFY callChanged)
    Q_PROPERTY(MockMessages* messages READ messages CONSTANT)
    Q_PROPERTY(MockSoundboard* soundboard READ soundboard CONSTANT)
    Q_PROPERTY(Content content READ content WRITE setContent NOTIFY contentChanged)
    Q_PROPERTY(bool voiceChannelChatOpen READ voiceChannelChatOpen NOTIFY voiceChannelChatOpenChanged)
    Q_PROPERTY(QVariantList privateCalls READ privateCalls WRITE setPrivateCalls NOTIFY privateCallsChanged)
    Q_PROPERTY(bool callPending READ callPending NOTIFY privateCallsChanged)
    Q_PROPERTY(bool conversationCalling READ conversationCalling NOTIFY privateCallsChanged)
    Q_PROPERTY(int openDirectCalls MEMBER openDirectCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int lastDirectUserId MEMBER lastDirectUserId_ NOTIFY callsChanged)
    Q_PROPERTY(int lastInvitedUserId MEMBER lastInvitedUserId_ NOTIFY callsChanged)
    Q_PROPERTY(int showCallChannelCalls MEMBER showCallChannelCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int joinVoiceChannelCalls MEMBER joinVoiceChannelCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int lastJoinedServerId MEMBER lastJoinedServerId_ NOTIFY callsChanged)
    Q_PROPERTY(int lastJoinedChannelId MEMBER lastJoinedChannelId_ NOTIFY callsChanged)
    Q_PROPERTY(int leaveCallCalls MEMBER leaveCallCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int joinSpaceVoiceCalls MEMBER joinSpaceVoiceCalls_ NOTIFY callsChanged)
    Q_PROPERTY(bool pokePending READ pokePending NOTIFY pokeChanged)
    Q_PROPERTY(bool restoring READ restoring WRITE setRestoring NOTIFY restoringChanged)
    Q_PROPERTY(int pokeCalls MEMBER pokeCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int lastPokedServerId MEMBER lastPokedServerId_ NOTIFY callsChanged)
    Q_PROPERTY(int lastPokedUserId MEMBER lastPokedUserId_ NOTIFY callsChanged)
    Q_PROPERTY(QString lastPokeMessage MEMBER lastPokeMessage_ NOTIFY callsChanged)

public:
    enum class Content
    {
        Home,
        Direct,
        Group,
        PrivateCall,
        ServerHome,
        TextChannel,
        VoiceChannel,
        SpaceChannel,
        OpeningChannel,
        VoiceChannelPreview,
    };
    Q_ENUM(Content)

    MockSession()
        : voiceChannels_(nullptr, [] { return QDateTime::currentMSecsSinceEpoch(); }) {
        connect(&directory_, &MockDirectory::voiceChannelsChanged, this, [this] {
            voiceChannels_.setChannels(directory_.voiceChannelList());
        });
        connect(&directory_, &MockDirectory::selectionChanged, this, [this] {
            voiceChannels_.setSelection(directory_.selectedServerId(), directory_.selectedChannelId());
            if (voiceChannelChatOpen_ && (directory_.selectedServerId() != voiceChatServerId_ ||
                                          directory_.selectedChannelId() != voiceChatChannelId_)) {
                voiceChannelChatOpen_ = false;
                messages_.close();
                emit voiceChannelChatOpenChanged();
            }
            setContent(derivedContent());
        });
        connect(this, &MockSession::callChanged, this, &MockSession::showCall);
        connect(this, &MockSession::callChanged, this, &MockSession::privateCallsChanged);
        connect(&messages_, &MockMessages::placeChanged, this, &MockSession::privateCallsChanged);
    }

    QVariantMap spaceRosters_;
    QVariantMap monitorVideos_;
    Q_INVOKABLE QString setMonitorPreview(QObject* owner, int objectId, bool active, int = 0) {
        if (!owner)
            return {};
        if (!active) {
            monitorPreviews_.remove(owner);
            return {};
        }
        const auto source = monitorVideos_.value(QString::number(objectId)).toMap();
        const auto key =
            source.value(QStringLiteral("previewSinkId"), source.value(QStringLiteral("sinkId"))).toString();
        if (!key.isEmpty()) {
            if (!monitorPreviews_.contains(owner))
                connect(owner, &QObject::destroyed, this, [this, owner] { monitorPreviews_.remove(owner); });
            monitorPreviews_.insert(owner, key);
        }
        return key;
    }
    Q_INVOKABLE void setMonitorActivity(QObject* owner, int objectId, bool active) {
        if (!owner)
            return;
        if (active) {
            if (!monitorActivities_.contains(owner))
                connect(owner, &QObject::destroyed, this, [this, owner] { monitorActivities_.remove(owner); });
            monitorActivities_.insert(owner, objectId);
        } else
            monitorActivities_.remove(owner);
    }
    Q_INVOKABLE int monitorPreviewCount() const { return static_cast<int>(monitorPreviews_.size()); }
    Q_INVOKABLE int monitorActivityCount() const { return static_cast<int>(monitorActivities_.size()); }
    Q_INVOKABLE void openMonitor(int objectId) {
        const auto source = monitorVideos_.value(QString::number(objectId)).toMap();
        if (source.isEmpty())
            return;
        ++monitorOpenCalls_;
        lastMonitorId_ = objectId;
        emit callsChanged();
        emit monitorViewerRequested(source.value(QStringLiteral("userId")).toInt(),
                                    source.value(QStringLiteral("activityId")).toString(),
                                    source.value(QStringLiteral("appId")).toString());
    }
    Q_INVOKABLE void spaceMonitorFixture(bool projection = false) {
        using namespace driscord::spaces;
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto scene = Scene::from_document(document);
        if (!scene || (!projection && !scene->add_floor(1)))
            return;
        const auto first = scene->place(Asset::Monitor, {1, 1});
        const auto second = scene->place(Asset::Monitor, projection ? Cell{6, 3} : Cell{1, 1, 1});
        const auto roomId = scene->add_room("Monitor source", {{7, 0}, {12, 0}, {12, 5}, {7, 5}});
        if (!first || !second || !roomId)
            return;
        (void) scene->set_monitor_properties(*first, 4, false);
        if (projection)
            (void) scene->set_monitor_properties(*second, 4, true);
        auto room = *scene->room(*roomId);
        room.voice = true;
        room.voice_channel_id = 1201;
        (void) scene->update_room(room);
        const auto connection = scene->add_video_connection(*roomId, VideoConnectionSource::Any, 0);
        if (connection)
            (void) scene->set_video_connection_monitor(*roomId, *connection, *first, true);
        spaceScene_.editor()->setLiveLayout(scene->document());
        monitorVideos_ = {{QString::number(*first),
                           QVariantMap{{"roomId", *roomId},
                                       {"floor", 0},
                                       {"voiceChannelId", 1201},
                                       {"userId", 7},
                                       {"key", "PA_bob"},
                                       {"sinkId", "preview:PA_bob"},
                                       {"previewSinkId", "preview:PA_bob"},
                                       {"joined", false},
                                       {"activityId", ""},
                                       {"appId", ""}}}};
        emit monitorVideosChanged();
    }
    Q_INVOKABLE void spaceCatalogMonitorFixture() {
        using namespace driscord::spaces;
        spaceMonitorFixture();
        auto catalog = std::make_shared<Catalog>();
        catalog->scale = 1;
        catalog->packs = {{"preview-version", "Preview version", true}};
        for (int terrain = 0; terrain < 6; ++terrain) {
            CatalogGround ground{};
            ground.terrain = static_cast<Terrain>(terrain);
            ground.appearance = terrain_appearance(ground.terrain);
            catalog->ground.emplace(ground.terrain, std::move(ground));
        }
        for (int asset = 0; asset <= 16; ++asset) {
            CatalogItem item{};
            item.id = "fixture-" + std::to_string(asset);
            item.asset = static_cast<Asset>(asset);
            item.placement = "floor";
            item.monitor_width = 4;
            item.footprint = {{0, 0}};
            for (int facing = 0; facing < 4; ++facing) {
                CatalogView view{};
                view.variant = "default";
                view.facing = static_cast<Facing>(facing);
                view.image = {"", "qrc:/spaces/desk-0.png", 128, 112, 64, 96};
                const CatalogScreen screen{"main", {{{20, 20}, {100, 20}, {100, 65}, {20, 65}}}};
                if (facing < 2)
                    view.screens = {screen, {"secondary", screen.quad}};
                auto mirrored = view;
                mirrored.mirrored = true;
                item.views.push_back(std::move(mirrored));
                item.views.push_back(std::move(view));
            }
            catalog->items.emplace(item.asset, std::move(item));
        }
        spaceScene_.editor()->setResourceCatalog(std::move(catalog));
    }
    Q_INVOKABLE void spaceSidebarFixture() {
        using namespace driscord::spaces;
        auto source = Scene::demonstration();
        (void) source.add_floor(1);
        (void) source.add_floor(2);
        auto global = *source.default_room();
        global.voice_channel_id = 10;
        (void) source.update_room(global);
        const auto upper = source.add_room("Upstairs", {{0, 0}, {4, 0}, {4, 5}, {0, 5}}, 0x23a559, 1);
        const auto empty = source.add_room("Empty room", {{6, 0}, {10, 0}, {10, 5}, {6, 5}}, 0xfaa61a, 2);
        (void) source.add_room("Quiet room", {{7, 0}, {12, 0}, {12, 5}, {7, 5}});
        if (!upper || !empty)
            return;
        for (const auto& [id, channel] : {std::pair{*upper, 20}, std::pair{*empty, 30}}) {
            auto room = *source.room(id);
            room.voice = true;
            room.voice_channel_id = channel;
            (void) source.update_room(room);
        }
        spaceScene_.editor()->setLiveLayout(source.document());
        spaceScene_.setLiveMembers({QVariantMap{{"userId", 42},
                                                {"name", "Alice"},
                                                {"roomId", global.id},
                                                {"floor", 0},
                                                {"isYou", true},
                                                {"inVoice", true},
                                                {"voice", 1}},
                                    QVariantMap{{"userId", 7},
                                                {"name", "Bob"},
                                                {"roomId", global.id},
                                                {"floor", 2},
                                                {"inVoice", true},
                                                {"voice", 2},
                                                {"streaming", true},
                                                {"camera", true}},
                                    QVariantMap{{"userId", 8},
                                                {"name", "Carol"},
                                                {"roomId", *upper},
                                                {"floor", 1},
                                                {"inVoice", true},
                                                {"voice", 0},
                                                {"speaking", true}},
                                    QVariantMap{{"userId", 9},
                                                {"name", "Visitor"},
                                                {"roomId", *upper},
                                                {"floor", 1},
                                                {"inVoice", false},
                                                {"voice", 0}}},
                                   1);
        spaceScene_.editor()->setLiveStatus({}, false);
    }
    Q_INVOKABLE void spaceMultiRoomMonitorFixture() {
        using namespace driscord::spaces;
        auto document = Scene::demonstration().document();
        document.objects.clear();
        document.rooms.clear();
        document.floors.clear();
        auto scene = Scene::from_document(document);
        if (!scene || !scene->add_floor(1) || !scene->add_floor(2))
            return;
        std::array<int, 4> monitors{};
        std::array<int, 3> sourceRooms{};
        const std::array<Cell, 4> cells{{{1, 1, 0}, {1, 1, 1}, {6, 3, 1}, {1, 1, 2}}};
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto monitor = scene->place(Asset::Monitor, cells[i]);
            if (!monitor || !scene->set_monitor_properties(*monitor, 4, false))
                return;
            monitors[i] = *monitor;
        }
        for (int floor = 0; floor < 3; ++floor) {
            const auto roomId = scene->add_room(std::string("Room ") + char('A' + floor),
                                                {{7, 0}, {12, 0}, {12, 5}, {7, 5}},
                                                0x5865f2,
                                                floor);
            if (!roomId)
                return;
            sourceRooms[static_cast<std::size_t>(floor)] = *roomId;
            auto room = *scene->room(*roomId);
            room.voice = true;
            room.voice_channel_id = 1201 + floor;
            if (!scene->update_room(room))
                return;
            const auto source = floor == 0   ? VideoConnectionSource::Any
                                : floor == 1 ? VideoConnectionSource::UserBroadcast
                                             : VideoConnectionSource::Activity;
            const auto connection = scene->add_video_connection(*roomId, source, floor == 1 ? 8 : 0);
            if (!connection)
                return;
            const auto targets = floor == 0   ? std::vector<int>{monitors[1]}
                                 : floor == 1 ? std::vector<int>{monitors[0], monitors[2]}
                                              : std::vector<int>{monitors[3]};
            for (const int monitor : targets)
                if (!scene->set_video_connection_monitor(*roomId, *connection, monitor, true))
                    return;
        }
        spaceScene_.editor()->setLiveLayout(scene->document());
        monitorVideos_.clear();
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            const int room = i == 1 ? 1 : i == 3 ? 3 : 2;
            const QString peer = room == 1   ? QStringLiteral("PA_alpha")
                                 : room == 2 ? QStringLiteral("PA_beta")
                                             : QStringLiteral("PA_gamma");
            const QString activity = room == 3 ? QStringLiteral("activity-gamma") : QString{};
            const QString sink =
                activity.isEmpty() ? QStringLiteral("preview:") + peer : QStringLiteral("preview:activity:") + activity;
            monitorVideos_.insert(
                QString::number(monitors[i]),
                QVariantMap{{"roomId", sourceRooms[static_cast<std::size_t>(room - 1)]},
                            {"floor", room - 1},
                            {"voiceChannelId", 1200 + room},
                            {"userId",
                             room == 1   ? 7
                             : room == 2 ? 8
                                         : 9},
                            {"key", peer},
                            {"peerId", peer},
                            {"sinkId", sink},
                            {"previewSinkId", sink},
                            {"available", true},
                            {"joined", false},
                            {"activityId", activity},
                            {"appId", activity.isEmpty() ? QString{} : QStringLiteral("sample-app")}});
        }
        emit monitorVideosChanged();
    }
    Q_INVOKABLE void joinSpaceRoom(int server, int channel, int room, int floor) {
        spaceRosters_.insert("lastTarget", QVariantMap{{"roomId", room}, {"floor", floor}});
        joinSpace(server, channel);
        emit spaceRostersChanged();
    }
    SpacesScene* spaceScene() { return &spaceScene_; }
    Q_INVOKABLE void configureSpace(bool allowed) {
        spaceScene_.configureLive(QStringLiteral("Studio"), allowed, allowed);
        spaceScene_.setLivePlace(directory_.selectedServerId(), 12);
        spaceScene_.editor()->setLiveLayout(driscord::spaces::Scene::demonstration().document());
        spaceScene_.editor()->setLiveStatus({}, false);
    }
    Q_INVOKABLE void setSpacePermissions(bool canvas, bool rooms) {
        spaceScene_.editor()->setLivePermissions(canvas, rooms);
    }
    Q_INVOKABLE void spacePresence(const QVariantList& people, int x, int y) {
        spaceScene_.setLiveOccupants(people, {x, y});
    }
    Q_INVOKABLE void spaceMotion(const QVariantMap& value) {
        using namespace driscord::spaces;
        const auto from = value.value("from").toList(), to = value.value("to").toList();
        if (from.size() != 2 || to.size() != 2)
            return;
        const int user = value.value("userId").toInt();
        const Cell source{from[0].toInt(), from[1].toInt(), value.value("fromFloor").toInt()};
        const Cell target{to[0].toInt(), to[1].toInt(), value.value("toFloor").toInt()};
        auto values = spaceScene_.avatars()->occupants();
        auto self = spaceScene_.editor()->document().avatar;
        spaceScene_.avatars()->animateMovement(
            {user, source, target, static_cast<MoveKind>(value.value("kind").toInt())});
        if (user == 0)
            self = target;
        else
            for (auto& entry : values) {
                auto item = entry.toMap();
                if (item.value("userId").toInt() == user) {
                    item["cellX"] = target.x;
                    item["cellY"] = target.y;
                    item["floor"] = target.floor;
                    entry = item;
                }
            }
        spaceScene_.setLiveOccupants(values, self);
    }
    Q_INVOKABLE void setSpaceVoice(int voice) {
        auto members = spaceScene_.members();
        const auto speakers = spaceScene_.speakingUsers();
        for (auto& value : members) {
            auto member = value.toMap();
            member.insert("speaking", speakers.value(member.value("userId").toString()).toBool());
            value = std::move(member);
        }
        spaceScene_.setLiveMembers(std::move(members), voice);
    }
    Q_INVOKABLE void joinSpaceVoice() {
        ++joinSpaceVoiceCalls_;
        emit callsChanged();
    }
    Q_INVOKABLE void joinSpace(int, int channel) { directory_.selectChannel(channel); }
    Q_INVOKABLE void leaveSpace() { spaceScene_.clearLive(); }
    Q_INVOKABLE void spaceMembers(const QVariantList& members) {
        spaceScene_.setLivePlace(directory_.selectedServerId(), 12);
        spaceScene_.setLiveMembers(members, 0);
    }
    Q_INVOKABLE void spaceRoomFixture() {
        auto document = spaceScene_.editor()->document();
        document.rooms = {{1,
                           "Hall",
                           {{0, 0}, {4, 0}, {4, 5}, {0, 5}},
                           driscord::spaces::RuleValue::Inherit,
                           driscord::spaces::RuleValue::Inherit,
                           true},
                          {2, "Quiet child", {{1, 1}, {3, 1}, {3, 3}, {1, 3}}},
                          {3,
                           "Lounge",
                           {{7, 0}, {12, 0}, {12, 5}, {7, 5}},
                           driscord::spaces::RuleValue::Inherit,
                           driscord::spaces::RuleValue::Inherit,
                           true}};
        document.rooms[0].voice_channel_id = 1201;
        document.rooms[2].voice_channel_id = 1203;
        spaceScene_.editor()->setLiveLayout(document);
    }
    Q_INVOKABLE void spaceSharedBordersFixture() {
        auto source = driscord::spaces::Scene::demonstration();
        (void) source.add_room("Left", {{0, 0}, {4, 0}, {4, 4}, {0, 4}}, 0xff0000);
        (void) source.add_room("Right", {{4, 0}, {8, 0}, {8, 4}, {4, 4}}, 0x00ff00);
        (void) source.add_room("Child", {{0, 0}, {4, 0}, {4, 2}, {0, 2}}, 0x0000ff);
        spaceScene_.editor()->setLiveLayout(source.document());
    }
    Q_INVOKABLE void spaceHeights(int drop = 2, int terrain = 1) {
        auto document = spaceScene_.editor()->document();
        document.width = 2;
        document.height = 2;
        document.origin = {0, 0};
        document.avatar = document.spawn = {0, 0};
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(4, driscord::spaces::Tile{});
        const int top = drop > 4 ? 4 : drop;
        for (auto& tile : document.tiles) tile.elevation = top - drop;
        document.tiles[0].elevation = top;
        document.tiles[0].terrain = static_cast<driscord::spaces::Terrain>(terrain);
        document.tiles[3].active = false;
        spaceScene_.editor()->setLiveLayout(document);
    }
    Q_INVOKABLE void spaceFloorsFixture(bool independent = false) {
        using namespace driscord::spaces;
        auto document = spaceScene_.editor()->document();
        document.origin = document.spawn = document.avatar = {0, 0};
        document.width = document.height = 4;
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(16, Tile{});
        document.floors.clear();
        for (const int level : {-1, 1}) {
            FloorDocument floor{level, std::vector<Tile>(16, Tile{Terrain::Stone, false, 0})};
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 2; ++x)
                    floor.tiles[(y + (level < 0 ? 2 : 0)) * 4 + x + (level < 0 ? 2 : 0)] = {level > 0 ? Terrain::Wood
                                                                                                      : Terrain::Stone,
                                                                                            true,
                                                                                            0};
            document.floors.push_back(std::move(floor));
        }
        document.rooms.push_back({1, "Hall", {{0, 0}, {4, 0}, {4, 4}, {0, 4}}});
        if (independent) {
            auto scene = Scene::from_document(document).value();
            (void) scene.resize_floor_bounds(1, {{-1, 0}, 6, 3});
            (void) scene.resize_floor_bounds(-1, {{2, 2}, 3, 2});
            document = scene.document();
        }
        spaceScene_.editor()->setLiveLayout(document);
        spaceScene_.setLiveOccupants({QVariantMap{{"userId", 7},
                                                  {"name", "Upstairs"},
                                                  {"avatarUrl", ""},
                                                  {"floor", 1},
                                                  {"cellX", 0},
                                                  {"cellY", 0},
                                                  {"x", 0},
                                                  {"y", -112},
                                                  {"depth", 10002.9}}},
                                     {0, 0});
        spaceScene_.editor()->setLiveStatus({}, false);
    }
    Q_INVOKABLE void spaceGhostWallsFixture(int upper = 1) {
        spaceTerrainFixture();
        auto scene = driscord::spaces::Scene::from_document(spaceScene_.editor()->document()).value();
        (void) scene.add_floor(upper);
        (void) scene.resize_floor_bounds(upper, {{0, 0}, 1, 1});
        spaceScene_.editor()->setLiveLayout(scene.document());
        spaceScene_.canvas()->setViewedFloor(0);
    }
    Q_INVOKABLE void spaceMaterialMap(int terrain, int size = 4, int elevation = 0) {
        auto document = spaceScene_.editor()->document();
        document.width = document.height = size;
        document.origin = document.avatar = document.spawn = {0, 0};
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(size * size,
                              driscord::spaces::Tile{static_cast<driscord::spaces::Terrain>(terrain), true, elevation});
        spaceScene_.editor()->setLiveLayout(document);
    }
    Q_INVOKABLE void spaceTerrainFixture() {
        using namespace driscord::spaces;
        auto document = spaceScene_.editor()->document();
        document.width = 6;
        document.height = 5;
        document.origin = document.avatar = document.spawn = {0, 0};
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(30, Tile{});
        for (int y = 1; y < 5; ++y)
            for (int x = 2; x < 6; ++x) document.tiles[y * 6 + x] = {x < 4 ? Terrain::Wood : Terrain::Stone, true, 3};
        document.tiles[24].active = false;
        document.tiles[25] = {Terrain::Stone, true, -4};
        document.tiles[26] = {Terrain::NaturalStone, true, 4};
        document.tiles[27] = {Terrain::NaturalStone, true, 4};
        document.tiles[28] = {Terrain::NeonCyan, true, 4};
        document.tiles[29] = {Terrain::NeonPink, true, 4};
        spaceScene_.editor()->setLiveLayout(document);
    }
    Q_INVOKABLE void setSpacePermission(bool allowed) { spaceScene_.editor()->setLivePermissions(allowed); }
    MockProfile* profile() { return &profile_; }
    MockDirectory* directory() { return &directory_; }
    VoiceChannels* voiceChannels() { return &voiceChannels_; }
    MockActivities* activities() { return &activities_; }
    MockCall* call() const { return call_; }
    MockMessages* messages() { return &messages_; }
    MockSoundboard* soundboard() { return &soundboard_; }
    Content content() const { return content_; }
    bool restoring() const { return restoring_; }
    void setRestoring(bool restoring) {
        if (restoring_ == restoring)
            return;
        restoring_ = restoring;
        emit restoringChanged();
    }
    bool pokePending() const { return pokePending_; }
    QVariantList privateCalls() const { return privateCalls_; }
    void setPrivateCalls(const QVariantList& calls) {
        privateCalls_ = calls;
        callPending_ = std::any_of(privateCalls_.cbegin(), privateCalls_.cend(), [](const QVariant& call) {
            return call.toMap().value(QStringLiteral("incoming")).toBool();
        });
        emit privateCallsChanged();
    }
    bool callPending() const { return callPending_; }
    bool conversationCalling() const {
        return call_ && call_->privateCall() && messages_.place() == MockMessages::Place::Group &&
               messages_.groupId() == call_->conversationId();
    }
    void setContent(Content content) {
        if (std::exchange(content_, content) != content)
            emit contentChanged();
    }

    Q_INVOKABLE void showHome() {
        messages_.close();
        directory_.selectServer(-1);
        setContent(Content::Home);
    }
    Q_INVOKABLE void openServer(int serverId) {
        directory_.selectServer(serverId);
        directory_.selectChannel(-1);
        setContent(Content::ServerHome);
    }

    Q_INVOKABLE void openDirect(int userId) {
        ++openDirectCalls_;
        lastDirectUserId_ = userId;
        emit callsChanged();
        setContent(Content::Direct);
    }
    Q_INVOKABLE void openGroup(int conversationId) {
        messages_.openGroup(conversationId);
        setContent(Content::Group);
    }
    Q_INVOKABLE void callConversation() {
        callPending_ = true;
        emit privateCallsChanged();
    }
    Q_INVOKABLE void acceptCall(int callId) {
        removePrivateCall(callId);
        setContent(Content::PrivateCall);
    }
    Q_INVOKABLE void declineCall(int callId) { removePrivateCall(callId); }
    Q_INVOKABLE void showCallChat() {
        if (call_ && call_->privateCall())
            openGroup(call_->conversationId());
        else if (call_)
            setContent(Content::VoiceChannel);
    }
    Q_INVOKABLE void showCallChannel() {
        ++showCallChannelCalls_;
        emit callsChanged();
        if (call_)
            setContent(call_->property("spaceChannelId").toInt() > 0 ? Content::SpaceChannel : Content::VoiceChannel);
    }

    Q_INVOKABLE void inviteToCall(int userId) {
        lastInvitedUserId_ = userId;
        emit callsChanged();
    }
    Q_INVOKABLE void pokeUser(int serverId, int userId, const QString& message) {
        ++pokeCalls_;
        lastPokedServerId_ = serverId;
        lastPokedUserId_ = userId;
        lastPokeMessage_ = message;
        pokePending_ = true;
        emit callsChanged();
        emit pokeChanged();
    }
    Q_INVOKABLE void finishPoke(bool sent, const QString& reason = {}) {
        if (!pokePending_)
            return;
        pokePending_ = false;
        emit pokeChanged();
        if (sent)
            emit pokeSent(lastPokedServerId_, lastPokedUserId_);
        else
            emit pokeFailed(lastPokedServerId_, lastPokedUserId_, reason);
    }
    Q_INVOKABLE void joinVoiceChannel(int serverId, int channelId) {
        ++joinVoiceChannelCalls_;
        lastJoinedServerId_ = serverId;
        lastJoinedChannelId_ = channelId;
        emit callsChanged();
    }
    bool voiceChannelChatOpen() const { return voiceChannelChatOpen_; }
    Q_INVOKABLE void openVoiceChannelChat(int serverId, int channelId) {
        if (directory_.selectedServerId() != serverId ||
            std::ranges::none_of(directory_.voiceChannelList(),
                                 [channelId](const auto& channel) { return channel.id == channelId; }))
            return;
        const bool wasOpen = voiceChannelChatOpen_;
        voiceChannelChatOpen_ = true;
        voiceChatServerId_ = serverId;
        voiceChatChannelId_ = channelId;
        directory_.selectChannel(channelId);
        messages_.openChannel(serverId, channelId);
        if (!wasOpen)
            emit voiceChannelChatOpenChanged();
        setContent(derivedContent());
    }
    Q_INVOKABLE void closeVoiceChannelChat() {
        if (!voiceChannelChatOpen_)
            return;
        voiceChannelChatOpen_ = false;
        voiceChatServerId_ = voiceChatChannelId_ = -1;
        messages_.close();
        emit voiceChannelChatOpenChanged();
        setContent(derivedContent());
    }
    Q_INVOKABLE void leaveCall() {
        ++leaveCallCalls_;
        emit callsChanged();
        endCall();
    }

    Q_INVOKABLE void setRoomStreamPreview(QObject* owner, int channelId, const QString& key) {
        if (!owner)
            return;
        if (key.isEmpty()) {
            roomPreviews_.remove(owner);
        } else {
            if (!roomPreviews_.contains(owner))
                connect(owner, &QObject::destroyed, this, [this, owner] { roomPreviews_.remove(owner); });
            roomPreviews_.insert(owner, key);
            roomPreviewChannelId_ = channelId;
        }
    }
    Q_INVOKABLE QString roomStreamPreview(QObject* owner) const { return roomPreviews_.value(owner); }
    Q_INVOKABLE QString
    setRoomActivityPreview(QObject* owner, int serverId, int channelId, const QString& activity, int producer = 0) {
        if (producer != 0)
            return {};
        Q_UNUSED(serverId);
        setRoomStreamPreview(owner, channelId, activity.isEmpty() ? QString{} : QStringLiteral("activity:") + activity);
        return activity.isEmpty() ? QString{} : QStringLiteral("PA_activity");
    }
    Q_INVOKABLE int roomStreamPreviewCount() const { return static_cast<int>(roomPreviews_.size()); }
    Q_INVOKABLE int roomPreviewChannelId() const { return roomPreviewChannelId_; }

    Q_INVOKABLE void setRooms(const QVariantMap& rooms) {
        VoiceRooms::Snapshot listed;
        QVariantMap activity;
        for (auto it = rooms.cbegin(); it != rooms.cend(); ++it) {
            const auto room = it.value().toMap();
            auto& target = listed[it.key().toInt()];
            target.serverId = room.value("serverId").toInt();
            if (room.contains("startedAtMs"))
                target.startedAtMs = room.value("startedAtMs").toLongLong();
            for (const auto& value : room.value("members").toList()) {
                const auto row = value.toMap();
                target.members.push_back({
                    .id = row.value("id").toString(),
                    .userId = row.value("userId", -1).toInt(),
                    .username = row.value("username").toString(),
                    .label = row.value("label").toString(),
                    .avatarUrl = row.value("avatarUrl").toString(),
                    .displayNameStyle = row.value("displayNameStyle").toString(),
                    .displayNameFont = row.value("displayNameFont").toString(),
                    .displayNameColor = row.value("displayNameColor").toString(),
                    .voice = row.value("voice", int(VoiceMode::Active)).toInt(),
                    .streaming = row.value("streaming").toBool(),
                    .camera = row.value("camera").toBool(),
                });
                if (target.serverId > 0) {
                    const auto key = QString::number(target.serverId);
                    if (target.members.back().streaming)
                        activity.insert(key, QStringLiteral("stream"));
                    else if (!activity.contains(key))
                        activity.insert(key, QStringLiteral("voice"));
                }
            }
        }
        voiceChannels_.setRoomSnapshot(listed);
        voiceChannels_.setServerActivity(activity);
    }

    Q_INVOKABLE void setActivities(const QVariantMap& activities) { voiceChannels_.setActivities(activities); }

    Q_INVOKABLE MockCall* startCall(int serverId, int channelId) {
        endCall();
        auto* started = new MockCall(serverId, channelId, this);
        connect(started, &MockCall::stateChanged, this, [this, started] {
            if (started == call_)
                showCall();
        });
        call_ = started;
        emit callChanged();
        setContent(Content::VoiceChannel);
        return call_;
    }
    Q_INVOKABLE void endCall() {
        if (!call_)
            return;
        MockCall* old = std::exchange(call_, nullptr);
        emit callChanged();
        if (content_ == Content::VoiceChannel)
            setContent(Content::ServerHome);
        old->deleteLater();
    }

    void reset() {
        endCall();
        joinVoiceChannelCalls_ = 0;
        lastJoinedServerId_ = -1;
        lastJoinedChannelId_ = -1;
        leaveCallCalls_ = 0;
        joinSpaceVoiceCalls_ = 0;
        openDirectCalls_ = 0;
        lastDirectUserId_ = -1;
        lastInvitedUserId_ = -1;
        pokeCalls_ = 0;
        lastPokedServerId_ = -1;
        lastPokedUserId_ = -1;
        lastPokeMessage_.clear();
        pokePending_ = false;
        showCallChannelCalls_ = 0;
        privateCalls_.clear();
        callPending_ = false;
        content_ = Content::Home;
        roomPreviews_.clear();
        roomPreviewChannelId_ = -1;
        monitorVideos_.clear();
        monitorPreviews_.clear();
        monitorActivities_.clear();
        monitorOpenCalls_ = 0;
        lastMonitorId_ = 0;
        spaceScene_.setMonitorPlaybackEnabled(false);
        emit monitorVideosChanged();
        emit callsChanged();
        emit privateCallsChanged();
        profile_.reset();
        directory_.reset();
        voiceChannels_.setRoomSnapshot({});
        voiceChannels_.setServerActivity({});
        voiceChannels_.setActivities({});
        activities_.reset();
        messages_.reset();
        emit contentChanged();
    }

signals:
    void spaceRostersChanged();
    void monitorVideosChanged();
    void monitorViewerRequested(int userId, const QString& activityId, const QString& appId);
    void callChanged();
    void privateCallsChanged();
    void callsChanged();
    void contentChanged();
    void voiceChannelChatOpenChanged();
    void restoringChanged();
    void pokeChanged();
    void pokeSent(int serverId, int userId);
    void pokeFailed(int serverId, int userId, const QString& reason);
    void inviteVoiceUnavailable(QString message);

private:
    void removePrivateCall(int callId) {
        for (qsizetype i = 0; i < privateCalls_.size(); ++i) {
            if (privateCalls_[i].toMap().value(QStringLiteral("id")).toInt() != callId)
                continue;
            privateCalls_.removeAt(i);
            break;
        }
        callPending_ = false;
        emit privateCallsChanged();
    }

    Content derivedContent() const {
        const int server = directory_.selectedServerId();
        const int channel = directory_.selectedChannelId();
        if (server < 0)
            return messages_.place() == MockMessages::Place::Direct ? Content::Direct : Content::Home;
        if (channel < 0)
            return Content::ServerHome;
        if (messages_.textChannels()->indexOfId(channel) >= 0)
            return Content::TextChannel;
        if (call_ && call_->serverId() == server && call_->channelId() == channel)
            return Content::VoiceChannel;
        if (std::ranges::any_of(directory_.voiceChannelList(),
                                [channel](const auto& voice) { return voice.id == channel; }))
            return Content::VoiceChannelPreview;
        return Content::ServerHome;
    }

    void showCall() {
        if (!call_) {
            activities_.clearCall();
            voiceChannels_.setCall(std::nullopt);
            return;
        }
        activities_.setAvailable(call_->connected());
        voiceChannels_.setCall(VoiceChannels::CallPlace{
            .serverId = call_->serverId(),
            .channelId = call_->channelId(),
            .participants = call_->participants(),
        });
    }

    SpacesScene spaceScene_{nullptr, false};
    MockProfile profile_;
    MockDirectory directory_;
    VoiceChannels voiceChannels_;
    MockActivities activities_;
    MockMessages messages_;
    MockSoundboard soundboard_;
    Content content_ = Content::Home;
    bool voiceChannelChatOpen_ = false;
    int voiceChatServerId_ = -1;
    int voiceChatChannelId_ = -1;
    bool restoring_ = false;
    MockCall* call_ = nullptr;
    int joinVoiceChannelCalls_ = 0;
    int lastJoinedServerId_ = -1;
    int lastJoinedChannelId_ = -1;
    int leaveCallCalls_ = 0;
    int joinSpaceVoiceCalls_ = 0;
    int openDirectCalls_ = 0;
    int lastDirectUserId_ = -1;
    int lastInvitedUserId_ = -1;
    int showCallChannelCalls_ = 0;
    int pokeCalls_ = 0;
    int lastPokedServerId_ = -1;
    int lastPokedUserId_ = -1;
    QString lastPokeMessage_;
    bool pokePending_ = false;
    QVariantList privateCalls_;
    bool callPending_ = false;
    QHash<QObject*, QString> roomPreviews_;
    int roomPreviewChannelId_ = -1;
    QHash<QObject*, QString> monitorPreviews_;
    QHash<QObject*, int> monitorActivities_;
    int monitorOpenCalls_ = 0;
    int lastMonitorId_ = 0;
};
