#pragma once

#include "api/spaces/editor/rebase.hpp"
#include "spaces/SpaceCanvas.h"
#include <QObject>
#include <QtQml/qqmlregistration.h>

class SpaceAvatars;

class SpaceEditSession : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SpaceEditSession)
    QML_UNCREATABLE("Owned by SpaceScene")
    Q_PROPERTY(QString activeSpace READ activeSpace NOTIFY changed)
    Q_PROPERTY(QString activeName READ activeName NOTIFY textChanged)
    Q_PROPERTY(int groundMaterial READ groundMaterial WRITE setGroundMaterial NOTIFY changed)
    Q_PROPERTY(int brushSize READ brushSize WRITE setBrushSize NOTIFY changed)
    Q_PROPERTY(int groundLevel READ groundLevel WRITE setGroundLevel NOTIFY changed)
    Q_PROPERTY(bool canEditStyles READ canEditStyles NOTIFY resourcesChanged)
    Q_PROPERTY(QString brushStyle READ brushStyle WRITE setBrushStyle NOTIFY changed)
    Q_PROPERTY(bool styleFloor READ styleFloor WRITE setStyleFloor NOTIFY changed)
    Q_PROPERTY(bool styleWalls READ styleWalls WRITE setStyleWalls NOTIFY changed)
    Q_PROPERTY(bool styleObjects READ styleObjects WRITE setStyleObjects NOTIFY changed)
    Q_PROPERTY(bool brushTouchesObjects READ brushTouchesObjects WRITE setBrushTouchesObjects NOTIFY changed)
    Q_PROPERTY(bool brushTool READ brushTool NOTIFY changed)
    Q_PROPERTY(bool wallTool READ wallTool NOTIFY changed)
    Q_PROPERTY(bool strokeTool READ strokeTool NOTIFY changed)
    Q_PROPERTY(bool roomEditing READ roomEditing NOTIFY changed)
    Q_PROPERTY(bool canManageRooms READ canManageRooms NOTIFY changed)
    Q_PROPERTY(QVariantList groundMaterials READ groundMaterials NOTIFY resourcesChanged)
    Q_PROPERTY(QVariantList objectCatalog READ objectCatalog NOTIFY resourcesChanged)
    Q_PROPERTY(bool fetchingResources READ fetchingResources NOTIFY resourcesChanged)
    Q_PROPERTY(bool resourceFailed READ resourceFailed NOTIFY resourcesChanged)
    Q_PROPERTY(QString resourceStatus READ resourceStatus NOTIFY resourcesChanged)
    Q_PROPERTY(bool fullPackDownloaded READ fullPackDownloaded NOTIFY resourcesChanged)
    Q_PROPERTY(QVariantList resourcePacks READ resourcePacks NOTIFY resourcesChanged)
    Q_PROPERTY(QString selectedPack READ selectedPack NOTIFY resourcesChanged)
    Q_PROPERTY(QString wallFinish READ wallFinish WRITE setWallFinish NOTIFY changed)
    Q_PROPERTY(bool paintBothWallSides READ paintBothWallSides WRITE setPaintBothWallSides NOTIFY changed)
    Q_PROPERTY(QVariantList wallFinishes READ wallFinishes NOTIFY resourcesChanged)
    Q_PROPERTY(QString style READ style WRITE setStyle NOTIFY changed)
    Q_PROPERTY(QStringList styles READ styles NOTIFY resourcesChanged)
    Q_PROPERTY(QStringList styleNames READ styleNames NOTIFY resourcesChanged)
    Q_PROPERTY(int placementAsset READ placementAsset NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY editorChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY editorChanged)
    Q_PROPERTY(bool editing READ editing WRITE setEditing NOTIFY changed)
    Q_PROPERTY(bool canEdit READ canEdit NOTIFY changed)
    Q_PROPERTY(bool unsavedChanges READ unsavedChanges NOTIFY editorChanged)
    Q_PROPERTY(int pendingRoomDeletions READ pendingRoomDeletions NOTIFY editorChanged)
    Q_PROPERTY(QVariantList monitors READ monitors NOTIFY textChanged)
    Q_PROPERTY(QVariantList roomVideoConnections READ roomVideoConnections NOTIFY changed)
    Q_PROPERTY(QVariantList monitorConnections READ monitorConnections NOTIFY changed)
    Q_PROPERTY(QVariantList placements READ placements NOTIFY textChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString selection READ selection NOTIFY textChanged)
    Q_PROPERTY(QVariantMap selectedObject READ selectedObject NOTIFY textChanged)
    Q_PROPERTY(Tool tool READ tool WRITE setTool NOTIFY changed)
    Q_PROPERTY(QVariantList rooms READ rooms NOTIFY changed)
    Q_PROPERTY(QVariantList roomDraft READ roomDraft NOTIFY changed)
    Q_PROPERTY(QVariantMap roomDraftGrid READ roomDraftGrid NOTIFY changed)
    Q_PROPERTY(int selectedRoom READ selectedRoom NOTIFY changed)
    Q_PROPERTY(bool selectedRoomGlobal READ selectedRoomGlobal NOTIFY changed)
    Q_PROPERTY(QString roomName READ roomName WRITE setRoomName NOTIFY changed)
    Q_PROPERTY(bool roomVoice READ roomVoice WRITE setRoomVoice NOTIFY changed)
    Q_PROPERTY(int roomSubrooms READ roomSubrooms WRITE setRoomSubrooms NOTIFY changed)
    Q_PROPERTY(QColor roomColor READ roomColor WRITE setRoomColor NOTIFY roomEditorChanged)
    Q_PROPERTY(int roomFillOpacity READ roomFillOpacity WRITE setRoomFillOpacity NOTIFY roomEditorChanged)
    Q_PROPERTY(QVariantList roomColors READ roomColors CONSTANT)
    Q_PROPERTY(int maxOrigin READ maxOrigin CONSTANT)
    Q_PROPERTY(int maxEdge READ maxEdge CONSTANT)
    Q_PROPERTY(int mapLeft READ mapLeft NOTIFY changed)
    Q_PROPERTY(int mapTop READ mapTop NOTIFY changed)
    Q_PROPERTY(int mapRight READ mapRight NOTIFY changed)
    Q_PROPERTY(int mapBottom READ mapBottom NOTIFY changed)
    Q_PROPERTY(bool boundsPending READ boundsPending NOTIFY changed)
    Q_PROPERTY(bool boundsValid READ boundsValid NOTIFY changed)
    Q_PROPERTY(bool fillNewGround READ fillNewGround WRITE setFillNewGround NOTIFY changed)
    Q_PROPERTY(QString boundsStatus READ boundsStatus NOTIFY textChanged)
    Q_PROPERTY(QVariantList boundsPreview READ boundsPreview NOTIFY changed)
    Q_PROPERTY(QVariantList boundsChanges READ boundsChanges NOTIFY changed)
    Q_PROPERTY(QString documentPath READ documentPath WRITE setDocumentPath NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(bool rotating READ rotating NOTIFY statusChanged)
    Q_PROPERTY(int mapWidth READ mapWidth NOTIFY changed)
    Q_PROPERTY(int mapHeight READ mapHeight NOTIFY changed)
public:
    QVariantList rooms() const;
    SpaceEditSession(SpaceCanvas& canvas, SpaceAvatars& avatars);

    driscord::spaces::Scene& scene();
    const driscord::spaces::Scene& scene() const;
    const driscord::spaces::Scene* liveLayout() const { return m_liveScene ? &*m_liveScene : nullptr; }
    const driscord::spaces::Scene* savedLayout() const { return m_authoritative ? &*m_authoritative : nullptr; }
    SpaceCanvas::Options canvasOptions() const;
    bool waiting() const { return m_busy; }
    bool statusUsesDefaultText() const { return m_status.isNull(); }
    void finishWallStroke() {
        if (m_editor.wall_stroke())
            endStroke();
    }
    void acceptAvatar(driscord::spaces::Cell cell);
    void reportMovementError(driscord::spaces::Error error);
    void notifyCameraChanged();

    enum class Tool
    {
        InvalidTool = -1,
        Teleport,
        SelectObject,
        PlaceDesk,
        PlaceChair,
        PlacePlanter,
        PaintGrass,
        PaintStone,
        PaintWood,
        MoveObject,
        DrawRoom,
        SelectRoom,
        AddGround,
        EraseGround,
        RaiseGround,
        LowerGround,
        SetSpawn,
        PaintNaturalStone,
        PaintNeonCyan,
        PaintNeonPink,
        LevelGround,
        PaintStyle,
        DeleteObject,
        PlaceMonitor,
        PlaceCatalogItem,
        PaintCatalogMaterial,
        DrawWalls,
        EraseWalls,
        PaintWalls,
        MountWallObject,
    };
    Q_ENUM(Tool)
    enum class DrawOrder
    {
        DrawBehind = -1,
        AutomaticDrawOrder = 0,
        DrawInFront = 1
    };
    Q_ENUM(DrawOrder)
    bool fetchingResources() const;
    bool resourceFailed() const;
    QString resourceStatus() const;
    void setResourceState(bool fetching, QString status, bool failed);
    bool fullPackDownloaded() const;
    QString style() const;
    QStringList styles() const;
    QStringList styleNames() const;
    void setStyle(const QString& style);
    bool canEditStyles() const;
    QString brushStyle() const;
    void setBrushStyle(const QString& style);
    bool styleFloor() const;
    bool styleWalls() const;
    bool styleObjects() const;
    void setStyleFloor(bool value);
    void setStyleWalls(bool value);
    void setStyleObjects(bool value);
    Q_INVOKABLE void setObjectStyle(int id, const QString& style);
    void setResourceCatalog(std::shared_ptr<const driscord::spaces::Catalog> catalog);
    int placementAsset() const;
    Q_INVOKABLE void chooseAsset(int asset);
    Q_INVOKABLE void downloadResourcePack();
    Q_INVOKABLE void retryResources();
    QVariantList placements() const;
    QVariantList objectCatalog() const;
    QVariantList groundMaterials() const;
    QVariantList monitors() const;
    QVariantList roomVideoConnections() const;
    QVariantList monitorConnections() const;
    Q_INVOKABLE void setMonitorProperties(int width, bool diagonal, int objectId = 0);
    Q_INVOKABLE void addVideoConnection(const QString& source, qint64 userId = 0);
    Q_INVOKABLE void removeVideoConnection(int connectionId);
    Q_INVOKABLE void setVideoConnectionMonitor(int connectionId, int objectId, bool assigned);
    QString selection() const;
    QVariantMap selectedObject() const;
    Q_INVOKABLE QVariantMap objectInfo(int id) const;
    Q_INVOKABLE void setObjectBlocking(bool blocks, int objectId = 0);
    Q_INVOKABLE void setObjectMirrored(bool mirrored, int objectId = 0);
    Q_INVOKABLE void setObjectDrawPriority(int id, DrawOrder order);
    Q_INVOKABLE void rotateSelection(int objectId = 0);
    void acceptRotation(quint64 request,
                        const driscord::spaces::SceneDocument& expected,
                        std::expected<driscord::spaces::SceneDocument, std::string> result);
    Q_INVOKABLE void removeSelection(int objectId = 0);
    Q_INVOKABLE void moveSelection();
    Q_INVOKABLE void selectObject(int id);
    Q_INVOKABLE void setDecoration(int slot, int asset);
    Q_INVOKABLE void addDecoration(int kind);
    QVariantMap roomDraftGrid() const;
    QVariantList roomDraft() const;
    int selectedRoom() const;
    bool selectedRoomGlobal() const;
    QString roomName() const;
    void setRoomName(const QString& name);
    bool roomVoice() const;
    void setRoomVoice(bool voice);
    int roomSubrooms() const;
    void setRoomSubrooms(int rule);
    Q_INVOKABLE void selectRoom(int id);
    Q_INVOKABLE void finishRoom(const QString& name);
    Q_INVOKABLE void beginRoom();
    Q_INVOKABLE void redrawRoom();
    Q_INVOKABLE void cancelRoom();
    Q_INVOKABLE bool updateRoom(const QString& name, bool voice, int subrooms);
    Q_INVOKABLE void removeRoom();
    int pendingRoomDeletions() const;
    Q_INVOKABLE void saveRoom();
    Q_INVOKABLE void saveRoomDeletions();
    driscord::spaces::DraftState reconcile(const driscord::spaces::SceneDocument& base,
                                           const driscord::spaces::SceneDocument& remote,
                                           int& savingRoom);
    QColor roomColor() const;
    int roomFillOpacity() const;
    Q_INVOKABLE void previewRoomAppearance(const QColor& color, int opacity);
    Q_INVOKABLE void clearRoomAppearancePreview();
    Q_INVOKABLE QVariantMap roomAppearance(int roomId) const;
    void setRoomFillOpacity(int opacity);
    QVariantList roomColors() const;
    void setRoomColor(const QColor& color);
    Q_INVOKABLE void setRoomAppearance(const QColor& color, int opacity);
    Q_INVOKABLE void undoRoomVertex();
    Q_INVOKABLE void resizeGround(int width, int height);
    int mapWidth() const;
    int mapHeight() const;
    int maxOrigin() const { return driscord::spaces::kMaxOrigin; }
    int maxEdge() const { return maxOrigin() + driscord::spaces::kMaxExtent; }
    int mapLeft() const;
    int mapTop() const;
    int mapRight() const;
    int mapBottom() const;
    bool boundsPending() const;
    bool boundsValid() const;
    bool fillNewGround() const;
    void setFillNewGround(bool value);
    QString boundsStatus() const;
    QVariantList boundsPreview() const;
    QVariantList boundsChanges() const;
    Q_INVOKABLE void previewBounds(int left, int top, int right, int bottom);
    Q_INVOKABLE void applyBounds();
    Q_INVOKABLE void cancelBounds();
    void setViewedFloor(int floor);
    Q_INVOKABLE void addFloor(int floor);
    Q_INVOKABLE void removeFloor();
    QString activeSpace() const;
    QString activeName() const;
    QString status() const;
    void setLiveStatus(const QString& status, bool busy, bool saving = false);
    bool saving() const;
    bool busy() const;
    bool rotating() const;
    Tool tool() const;
    void setTool(Tool tool);
    Q_INVOKABLE void click(QPointF point);
    Q_INVOKABLE void openSpace(const QString& id);
    QString documentPath() const;
    void setDocumentPath(const QString& path);
    Q_INVOKABLE void saveDocument();
    Q_INVOKABLE void loadDocument();
    bool editing() const;
    bool canEdit() const;
    bool unsavedChanges() const;
    bool roomEditing() const;
    bool canManageRooms() const;
    Q_INVOKABLE void startRoomEditing();
    void configureLive(const QString& name, bool canEdit, bool canManageRooms = false);
    void setLivePermissions(bool canEdit, bool canManageRooms = false);
    void setEditing(bool editing);
    Q_INVOKABLE void discardEdits();
    void setLiveLayout(const driscord::spaces::SceneDocument& document);
    void clearLive();
    driscord::spaces::SceneDocument document() const;
    bool live() const;
    int groundMaterial() const;
    void setGroundMaterial(int material);
    int brushSize() const;
    void setBrushSize(int size);
    int groundLevel() const;
    void setGroundLevel(int level);
    bool brushTouchesObjects() const;
    void setBrushTouchesObjects(bool touch);
    bool brushTool() const;
    bool wallTool() const;
    bool strokeTool() const;
    bool canUndo() const;
    bool canRedo() const;
    Q_INVOKABLE void undoEdit();
    Q_INVOKABLE void redoEdit();
    Q_INVOKABLE void beginStroke(QPointF point);
    Q_INVOKABLE void continueStroke(QPointF point);
    Q_INVOKABLE void endStroke();
    Q_INVOKABLE QVariantList floorExtension() const;
    Q_INVOKABLE QVariantList brushPreview(QPointF point) const;
    QVariantList resourcePacks() const;
    QString selectedPack() const;
    Q_INVOKABLE void selectResourcePack(const QString& pack);
    QString wallFinish() const;
    void setWallFinish(const QString& finish);
    bool paintBothWallSides() const;
    void setPaintBothWallSides(bool both);
    QVariantList wallFinishes() const;
    Q_INVOKABLE void setDoorOpen(int objectId, bool open);
    Q_INVOKABLE void setWallObjectHeight(int objectId, int height);

signals:
    void changed();
    void textChanged();
    void geometryChanged();
    void layoutChanged(bool presence, bool resources);
    void roomOverlaysChanged();
    void boundsPreviewChanged();
    void floorViewChanged();
    void monitorBindingsChanged(bool presence = false);
    void canvasFloorsChanged();
    void stateChanged();
    void roomEditorChanged();
    void editorChanged();
    void roomAppearanceChanged(int roomId);
    void resourcesChanged();
    void statusChanged();
    void strokeFinished();
    void saveRequested();
    void roomSaveRequested(int roomId);
    void reloadRequested();
    void rotationRequested(int objectId, quint64 request);
    void downloadPackRequested(const QString& pack);
    void retryResourcesRequested();
    void stopMovementRequested();
    void clearMovementRequested();
    void routeInvalidated();
    void travelRequested(driscord::spaces::Cell cell);

private:
    void notifyChanged() { emit geometryChanged(); }
    void notifyLayout(bool presence, bool resources = false) { emit layoutChanged(presence, resources); }
    void notifyStateChanged() { emit changed(); }
    void notifyEditorState();
    void notifyRoomFormState();
    void notifyStatusOnly() { emit statusChanged(); }
    QString assetLabel(driscord::spaces::Asset asset) const;
    QString assetPreview(driscord::spaces::Asset asset, std::string_view style = {}) const;
    void resetRoomEditor();
    std::optional<driscord::spaces::FloorBounds> proposedBounds() const;
    std::optional<driscord::spaces::Scene> resizedScene();
    void finish(std::expected<void, driscord::spaces::Error> result, const QString& success);
    bool writable() const;
    bool roomsWritable() const;
    bool editorWritable() const;
    bool wallStrokeTool() const;
    driscord::spaces::Brush brush() const;
    void restoredEdit();
    void drawWallAt(QPointF point);
    void mountWallObjectAt(int id, int side, QPointF point);
    void editWallAt(QPointF point);
    void refreshUnsavedChanges();

    SpaceCanvas& m_canvas;
    SpaceAvatars& m_avatars;
    int m_placementAsset = 0;
    bool m_fetchingResources = false, m_resourceFailed = false;
    QString m_resourceStatus;
    QString m_selectedPack, m_requestedPack;
    std::set<QString> m_validatedPacks;
    int m_selectedWall = 0;
    QString m_wallFinish = QStringLiteral("wall-plaster");
    bool m_paintBothWallSides = true;
    driscord::spaces::Editor m_editor;
    int m_brushSize = 1, m_groundLevel = 0, m_brushTerrain = 0;
    int m_strokeChanges = 0;
    driscord::spaces::StyleBrush m_styleBrush;
    bool m_brushTouchesObjects = false;
    bool m_editing = false;
    bool m_canEdit = false;
    bool m_canManageRooms = false;
    bool m_roomEditing = false;
    struct RoomAppearancePreview {
        int room;
        Tool tool;
        QColor color;
        int opacity;
    };
    std::optional<RoomAppearancePreview> m_roomAppearancePreview;
    QString m_liveName;
    std::optional<driscord::spaces::Scene> m_liveScene;
    std::optional<driscord::spaces::Scene> m_authoritative;
    std::array<driscord::spaces::Scene, 3> m_scenes;
    int m_active = 0;
    int m_selected = 0;
    Tool m_tool = Tool::Teleport;
    QString m_status;
    int m_selectedRoom = 0;
    int m_draftRoom = 0;
    std::vector<driscord::spaces::Cell> m_roomDraft;
    QString m_roomName;
    QColor m_roomColor;
    int m_roomFillOpacity = 20;
    bool m_roomVoice = false;
    int m_roomSubrooms = 0;
    std::optional<std::array<int, 4>> m_resize;
    QString m_resizeError;
    bool m_fillNewGround = true;
    QString m_documentPath;
    bool m_busy = false;
    bool m_saving = false;
    bool roomFormChanged() const;
    bool m_rotating = false;
    quint64 m_rotationRequest = 0;
    bool m_live = false;
    bool m_unsavedDocumentChanges = false;
};
