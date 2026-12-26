#pragma once

#include "mocks/MockSession.h"

#include <QHash>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

class MockAppearanceSettings final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged)
    Q_PROPERTY(QString palette READ palette NOTIFY paletteChanged)
    Q_PROPERTY(QString paletteBase READ paletteBase NOTIFY paletteChanged)
    Q_PROPERTY(QVariantMap catalog READ catalog WRITE setCatalog NOTIFY catalogChanged)
    Q_PROPERTY(bool catalogLoading READ catalogLoading WRITE setCatalogLoading NOTIFY catalogLoadingChanged)

public:
    QVariantMap values() const { return values_; }
    QString palette() const { return previewPalette(values_); }
    QString paletteBase() const {
        const auto id = palette();
        for (const auto& item : catalog_.value("themes").toList()) {
            const auto theme = item.toMap();
            if (theme.value("id").toString() == id)
                return theme.value("base", id).toString();
        }
        return id;
    }
    QVariantMap catalog() const { return catalog_; }
    bool catalogLoading() const { return catalogLoading_; }
    void setCatalog(const QVariantMap& catalog) {
        if (catalog == catalog_)
            return;
        catalog_ = catalog;
        emit catalogChanged();
        emit paletteChanged();
    }
    void setCatalogLoading(bool loading) {
        if (loading == catalogLoading_)
            return;
        catalogLoading_ = loading;
        emit catalogLoadingChanged();
    }
    Q_INVOKABLE void refreshCatalog() {}
    Q_INVOKABLE QVariantMap defaults() const {
        return {{"mode", QStringLiteral("dark")},
                {"accent", QString{}},
                {"wallpaper", QString{}},
                {"wallpaperScope", QStringLiteral("chat")},
                {"wallpaperTint", 0.88},
                {"brightness", 1.0},
                {"blur", 0.0},
                {"scheduled", false},
                {"lightAt", 7 * 60},
                {"darkAt", 19 * 60},
                {"chatTextScale", 1.0},
                {"compactLayout", false},
                {"reducedMotion", false},
                {"simpleAppearance", false}};
    }
    Q_INVOKABLE QString previewPalette(const QVariantMap& values) const {
        return values.value("mode", QStringLiteral("dark")).toString();
    }
    Q_INVOKABLE void apply(const QVariantMap& values) {
        if (values == values_)
            return;
        values_ = values;
        emit valuesChanged();
        emit paletteChanged();
    }
    Q_INVOKABLE QString wallpaperFile(const QUrl&) const { return {}; }
    Q_INVOKABLE QVariantMap importPreset(const QUrl&) const { return {}; }
    Q_INVOKABLE bool exportPreset(const QUrl&, const QVariantMap&) const { return false; }

    void reset() {
        apply(defaults());
        setCatalog(defaultCatalog());
        setCatalogLoading(false);
    }

signals:
    void valuesChanged();
    void paletteChanged();
    void catalogChanged();
    void catalogLoadingChanged();

private:
    static QVariantMap defaultCatalog() {
        return {
            {"themes",
             QVariantList{QVariantMap{
                 {"id", QStringLiteral("dark")},
                 {"name", QStringLiteral("Dark")},
                 {"nameRu", QStringLiteral("Тёмная")},
                 {"base", QStringLiteral("dark")},
                 {"colors", QVariantMap{}},
             }}},
            {"avatarFrames",
             QVariantList{QVariantMap{
                 {"id", QStringLiteral("gold")},
                 {"name", QStringLiteral("Gold orbit")},
                 {"nameRu", QStringLiteral("Золотая орбита")},
                 {"color", QStringLiteral("#e9b74b")},
                 {"rings", 1},
                 {"marker", true},
             }}},
            {"profileEffects",
             QVariantList{QVariantMap{
                 {"id", QStringLiteral("polar-aurora")},
                 {"name", QStringLiteral("Polar aurora")},
                 {"nameRu", QStringLiteral("Полярное сияние")},
                 {"style", QStringLiteral("aurora")},
                 {"color", QStringLiteral("#7958ed")},
                 {"accent", QStringLiteral("#48dec9")},
             }}},
            {"profileFrames",
             QVariantList{QVariantMap{
                 {"id", QStringLiteral("prism-edge")},
                 {"name", QStringLiteral("Prism edge")},
                 {"nameRu", QStringLiteral("Грани призмы")},
                 {"style", QStringLiteral("gradient")},
                 {"color", QStringLiteral("#9a78ff")},
                 {"accent", QStringLiteral("#63e1d2")},
             }}},
            {"displayNameStyles",
             QVariantList{QVariantMap{
                 {"id", QStringLiteral("blueprint")},
                 {"name", QStringLiteral("Blueprint")},
                 {"nameRu", QStringLiteral("Чертёж")},
                 {"style", QStringLiteral("solid")},
                 {"font", QStringLiteral("monospace")},
                 {"color", QStringLiteral("#61cbfb")},
                 {"accent", QStringLiteral("#61cbfb")},
             }}},
        };
    }
    QVariantMap values_ = defaults();
    QVariantMap catalog_ = defaultCatalog();
    bool catalogLoading_ = false;
};

class MockApplication final : public QObject {
    Q_OBJECT
    Q_PROPERTY(MockSession* session READ session NOTIFY sessionChanged)
    Q_PROPERTY(Screen screen READ screen NOTIFY screenChanged)
    Q_PROPERTY(QString pendingInvite READ pendingInvite NOTIFY pendingInviteChanged)
    Q_PROPERTY(double membersWidth READ membersWidth WRITE setMembersWidth NOTIFY membersWidthChanged)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(MockAppearanceSettings* appearance READ appearance CONSTANT)
    Q_PROPERTY(bool softwareRendering READ softwareRendering WRITE setSoftwareRendering NOTIFY softwareRenderingChanged)

public:
    enum class Screen
    {
        Restoring,
        Login,
        Main,
    };
    Q_ENUM(Screen)

    explicit MockApplication(MockSession* session)
        : session_(session) {}

    MockSession* session() const { return active_ ? session_ : nullptr; }
    Screen screen() const { return screen_; }
    QString pendingInvite() const { return pendingInvite_; }
    double membersWidth() const { return membersWidth_; }
    double uiScale() const { return uiScale_; }
    MockAppearanceSettings* appearance() { return &appearance_; }
    bool softwareRendering() const { return softwareRendering_; }
    void setSoftwareRendering(bool value) {
        if (value == softwareRendering_)
            return;
        softwareRendering_ = value;
        emit softwareRenderingChanged();
    }
    void setUiScale(double scale) {
        if (scale == uiScale_)
            return;
        uiScale_ = scale;
        emit uiScaleChanged();
    }
    void setMembersWidth(double width) {
        if (width == membersWidth_)
            return;
        membersWidth_ = width;
        emit membersWidthChanged();
    }

    Q_INVOKABLE void receiveInvite(const QString& code) {
        pendingInvite_ = code;
        emit pendingInviteChanged();
        emit showRequested();
    }
    Q_INVOKABLE void clearPendingInvite() {
        if (pendingInvite_.isEmpty())
            return;
        pendingInvite_.clear();
        emit pendingInviteChanged();
    }
    Q_INVOKABLE bool backgroundCall() const { return false; }
    Q_INVOKABLE void signIn() {
        if (active_ && session_->restoring()) {
            session_->setRestoring(false);
            endSession();
            return;
        }
        setScreen(Screen::Login);
    }

    Q_INVOKABLE QVariantMap serverLayout(int serverId) const { return layouts_.value(serverId); }
    Q_INVOKABLE void saveServerLayout(int serverId, const QVariantMap& layout) { layouts_.insert(serverId, layout); }

    Q_INVOKABLE void startSession() {
        session_->setRestoring(false);
        setActive(true);
        setScreen(Screen::Main);
    }
    Q_INVOKABLE void endSession() {
        setActive(false);
        setScreen(Screen::Login);
    }
    Q_INVOKABLE void failRestore() {
        if (!active_)
            setScreen(Screen::Login);
    }

    void reset() {
        layouts_.clear();
        appearance_.reset();
        setMembersWidth(0);
        setUiScale(1);
        setSoftwareRendering(false);
        clearPendingInvite();
        setActive(false);
        setScreen(Screen::Restoring);
    }

signals:
    void sessionChanged();
    void screenChanged();
    void pendingInviteChanged();
    void membersWidthChanged();
    void uiScaleChanged();
    void softwareRenderingChanged();
    void showRequested();
    void callRequested();

private:
    void setActive(bool active) {
        if (active_ == active)
            return;
        active_ = active;
        emit sessionChanged();
    }
    void setScreen(Screen screen) {
        if (screen_ == screen)
            return;
        screen_ = screen;
        emit screenChanged();
    }

    MockSession* session_;
    MockAppearanceSettings appearance_;
    bool active_ = false;
    Screen screen_ = Screen::Restoring;
    QString pendingInvite_;
    double membersWidth_ = 0;
    double uiScale_ = 1;
    bool softwareRendering_ = false;
    QHash<int, QVariantMap> layouts_;
};
