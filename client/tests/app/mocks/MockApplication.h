#pragma once

#include "mocks/MockSession.h"

#include <QHash>
#include <QObject>
#include <QStringList>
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

class MockCallProxyCheck final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(int elapsedMs READ elapsedMs NOTIFY changed)
    Q_PROPERTY(int totalMs READ totalMs NOTIFY changed)
    Q_PROPERTY(int timeoutSeconds READ timeoutSeconds WRITE setTimeoutSeconds NOTIFY timeoutSecondsChanged)

public:
    QString status() const { return status_; }
    int elapsedMs() const { return elapsedMs_; }
    int totalMs() const { return totalMs_; }
    int timeoutSeconds() const { return timeoutSeconds_; }
    void setTimeoutSeconds(int seconds) {
        timeoutSeconds_ = qBound(1, seconds, 60);
        emit timeoutSecondsChanged();
    }
    void check(bool viaLink) { finish("ok", 37, viaLink ? 146 : 37); }
    Q_INVOKABLE void reset() { finish("idle", -1); }
    Q_INVOKABLE void finish(const QString& status, int elapsed, int total = -1) {
        totalMs_ = qMax(elapsed, total);
        status_ = status;
        elapsedMs_ = elapsed;
        emit changed();
    }

signals:
    void changed();
    void timeoutSecondsChanged();

private:
    QString status_ = "idle";
    int elapsedMs_ = -1;
    int totalMs_ = -1;
    int timeoutSeconds_ = 8;
};

class MockProxyVersions final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList versions READ versions NOTIFY changed)
    Q_PROPERTY(QString current READ current NOTIFY changed)
    Q_PROPERTY(QString downloading READ downloading NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool repairNeeded READ repairNeeded NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)

public:
    QVariantList versions() const {
        QVariantList result;
        for (const auto& version : QStringList{bundled_, "1.14.10", "1.14.9"})
            result.append(QVariantMap{{"version", version},
                                      {"bundled", version == bundled_},
                                      {"unavailable", version == unavailable_},
                                      {"installed", installed_.contains(version)}});
        return result;
    }
    QString current() const { return current_; }
    bool repairNeeded() const { return current_ == unavailable_; }
    Q_INVOKABLE void refresh() { emit changed(); }
    Q_INVOKABLE void markUnavailable() {
        unavailable_ = current_;
        emit changed();
    }
    QString downloading() const { return downloading_; }
    int progress() const { return downloading_.isEmpty() ? -1 : progress_; }
    QString error() const { return error_; }
    Q_INVOKABLE void select(const QString& version) {
        if (installed_.contains(version) && version != unavailable_)
            current_ = version;
        emit changed();
    }
    Q_INVOKABLE void download(const QString& version) {
        if (version != current_ && version != bundled_)
            start(version);
    }
    Q_INVOKABLE void repair() {
        if (repairNeeded() && current_ != bundled_)
            start(current_);
    }
    Q_INVOKABLE void installing() {
        progress_ = 100;
        emit progressChanged();
    }
    Q_INVOKABLE void finish(bool success) {
        if (success) {
            if (!installed_.contains(downloading_))
                installed_.append(downloading_);
            if (downloading_ == unavailable_)
                unavailable_.clear();
        } else {
            error_ = "Download failed";
        }
        cancel();
    }
    Q_INVOKABLE void cancel() {
        downloading_.clear();
        emit progressChanged();
        emit changed();
    }
    Q_INVOKABLE void remove(const QString& version) {
        if (version != current_ && version != bundled_)
            installed_.removeAll(version);
        emit changed();
    }
    void reset() {
        installed_ = {bundled_};
        current_ = bundled_;
        unavailable_.clear();
        error_.clear();
        cancel();
    }

signals:
    void changed();
    void progressChanged();

private:
    void start(const QString& version) {
        error_.clear();
        downloading_ = version;
        progress_ = 42;
        emit progressChanged();
        emit changed();
    }
    QString unavailable_;
    const QString bundled_ = "1.14.11";
    QStringList installed_{bundled_};
    QString current_ = bundled_;
    QString downloading_;
    int progress_ = -1;
    QString error_;
};

class MockApplication final : public QObject {
    Q_OBJECT
    Q_PROPERTY(MockSession* session READ session NOTIFY sessionChanged)
    Q_PROPERTY(Screen screen READ screen NOTIFY screenChanged)
    Q_PROPERTY(QString pendingInvite READ pendingInvite NOTIFY pendingInviteChanged)
    Q_PROPERTY(double membersWidth READ membersWidth WRITE setMembersWidth NOTIFY membersWidthChanged)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(MockAppearanceSettings* appearance READ appearance CONSTANT)
    Q_PROPERTY(MockCallProxyCheck* callProxyCheck READ callProxyCheck CONSTANT)
    Q_PROPERTY(MockProxyVersions* proxyVersions READ proxyVersions CONSTANT)
    Q_PROPERTY(QVariantMap callProxySettings READ callProxySettings NOTIFY callProxyChanged)
    Q_PROPERTY(QVariantList savedProxies READ savedProxies NOTIFY callProxyChanged)
    Q_PROPERTY(QString proxyStorageError READ proxyStorageError CONSTANT)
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
    MockCallProxyCheck* callProxyCheck() { return &callProxyCheck_; }
    MockProxyVersions* proxyVersions() { return &proxyVersions_; }
    QVariantMap callProxySettings() const { return callProxySettings_; }
    QVariantList savedProxies() const { return proxies_; }
    QString proxyStorageError() const { return {}; }
    Q_INVOKABLE QString checkCallProxy(const QVariantMap& settings, const QString&, const QString&) {
        callProxyCheck_.check(settings.value("type") == "link");
        return {};
    }
    Q_INVOKABLE QString saveCallProxy(const QVariantMap& settings, const QString&, const QString&) {
        callProxySettings_ = settings;
        callProxySettings_.remove("link");
        const auto type = settings.value("type").toString();
        if (type == "link") {
            const auto link = settings.value("link").toString();
            if (!link.isEmpty())
                callProxySettings_["protocol"] = link.startsWith("vless://") ? "VLESS + REALITY" : "Hysteria 2";
        }
        if (type == "default") {
            callProxySettings_.clear();
        } else if (type != "system") {
            auto id = settings.value("id").toString();
            if (id.isEmpty()) {
                id = QString::number(++nextProxy_);
                callProxySettings_["id"] = id;
                proxies_.append(callProxySettings_);
            } else {
                for (auto& profile : proxies_) {
                    if (profile.toMap().value("id") == id) {
                        if (type == "link" && !callProxySettings_.contains("protocol"))
                            callProxySettings_["protocol"] = profile.toMap().value("protocol");
                        profile = callProxySettings_;
                    }
                }
            }
        }
        emit callProxyChanged();
        return {};
    }
    Q_INVOKABLE QString removeCallProxy(const QString& id) {
        proxies_.removeIf([&](const QVariant& profile) { return profile.toMap().value("id") == id; });
        if (callProxySettings_.value("id") == id)
            callProxySettings_.clear();
        emit callProxyChanged();
        return {};
    }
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
        callProxyCheck_.reset();
        callProxyCheck_.setTimeoutSeconds(8);
        proxyVersions_.reset();
        callProxySettings_.clear();
        proxies_.clear();
        nextProxy_ = 0;
        emit callProxyChanged();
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
    void callProxyChanged();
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
    MockCallProxyCheck callProxyCheck_;
    MockProxyVersions proxyVersions_;
    QVariantMap callProxySettings_;
    QVariantList proxies_;
    int nextProxy_ = 0;
    bool active_ = false;
    Screen screen_ = Screen::Restoring;
    QString pendingInvite_;
    double membersWidth_ = 0;
    double uiScale_ = 1;
    bool softwareRendering_ = false;
    QHash<int, QVariantMap> layouts_;
};
