#include "app/AppearanceSettings.h"
#include "api/ApiClient.h"
#include "api/gen/operations.hpp"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStyleHints>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace {

    const auto kSettings = u"interface/appearance"_s;
    const auto kMode = u"mode"_s;
    const auto kAccent = u"accent"_s;
    const auto kWallpaper = u"wallpaper"_s;
    const auto kWallpaperScope = u"wallpaperScope"_s;
    const auto kWallpaperTint = u"wallpaperTint"_s;
    const auto kBrightness = u"brightness"_s;
    const auto kBlur = u"blur"_s;
    const auto kScheduled = u"scheduled"_s;
    const auto kLightAt = u"lightAt"_s;
    const auto kDarkAt = u"darkAt"_s;
    const auto kChatTextScale = u"chatTextScale"_s;
    const auto kCompactLayout = u"compactLayout"_s;
    const auto kReducedMotion = u"reducedMotion"_s;
    const auto kSimpleAppearance = u"simpleAppearance"_s;
    constexpr qint64 kMaxPresetBytes = 4096;
    constexpr double kDefaultWallpaperTint = 0.88;
    constexpr double kMinWallpaperTint = 0.78;

    QVariantMap defaultValues() {
        return {
            {kMode, u"dark"_s},
            {kAccent, QString{}},
            {kWallpaper, QString{}},
            {kWallpaperScope, u"chat"_s},
            {kWallpaperTint, kDefaultWallpaperTint},
            {kBrightness, 1.0},
            {kBlur, 0.0},
            {kScheduled, false},
            {kLightAt, 7 * 60},
            {kDarkAt, 19 * 60},
            {kChatTextScale, 1.0},
            {kCompactLayout, false},
            {kReducedMotion, false},
            {kSimpleAppearance, false},
        };
    }

    bool validThemeId(const QString& theme) {
        static const QRegularExpression id(uR"(\A[a-z][a-z0-9-]{0,31}\z)"_s);
        return id.match(theme).hasMatch();
    }

    bool validAccent(const QString& accent) {
        static const QRegularExpression hex(uR"(\A#[0-9a-fA-F]{6}\z)"_s);
        return accent.isEmpty() || hex.match(accent).hasMatch();
    }

    double number(const QVariantMap& values, const QString& key, double fallback, double min, double max) {
        bool ok = false;
        const double value = values.value(key).toDouble(&ok);
        return ok && std::isfinite(value) && value >= min && value <= max ? value : fallback;
    }

    QVariantMap normalized(const QVariantMap& values) {
        auto result = defaultValues();
        const auto mode = values.value(kMode).toString();
        if (validThemeId(mode))
            result[kMode] = mode;
        const auto accent = values.value(kAccent).toString();
        if (validAccent(accent))
            result[kAccent] = accent.toLower();
        const QUrl wallpaper(values.value(kWallpaper).toString());
        if (wallpaper.isLocalFile())
            result[kWallpaper] = wallpaper.toString();
        if (values.value(kWallpaperScope).toString() == u"client")
            result[kWallpaperScope] = u"client"_s;
        result[kWallpaperTint] = number(values, kWallpaperTint, kDefaultWallpaperTint, kMinWallpaperTint, 1.0);
        result[kBrightness] = number(values, kBrightness, 1.0, 0.3, 1.0);
        result[kBlur] = number(values, kBlur, 0, 0, 1.0);
        result[kLightAt] = static_cast<int>(number(values, kLightAt, 7 * 60, 0, 1439));
        result[kDarkAt] = static_cast<int>(number(values, kDarkAt, 19 * 60, 0, 1439));
        result[kChatTextScale] = number(values, kChatTextScale, 1.0, 0.8, 1.5);
        for (const auto& key : {kScheduled, kCompactLayout, kReducedMotion, kSimpleAppearance})
            result[key] = values.value(key).toBool();
        if (result.value(kLightAt) == result.value(kDarkAt))
            result[kScheduled] = false;
        return result;
    }

    bool inLightInterval(int minute, int start, int end) {
        return start < end ? minute >= start && minute < end : minute >= start || minute < end;
    }

    QVariantMap projectVisualOption(const auto& option) {
        return {
            {u"id"_s, QString::fromStdString(option.id)},
            {u"name"_s, QString::fromStdString(option.name)},
            {u"nameRu"_s, QString::fromStdString(option.name_ru)},
            {u"style"_s, QString::fromStdString(option.style)},
            {u"color"_s, QString::fromStdString(option.color)},
            {u"accent"_s, QString::fromStdString(option.accent)},
        };
    }

    void projectArtwork(QVariantMap& option,
                        const std::optional<handlers::CustomizationArtwork>& asset,
                        const QString& baseUrl) {
        if (!asset)
            return;

        static const QRegularExpression revisionPattern(uR"(\A[0-9a-f]{64}\z)"_s);
        const auto revision = QString::fromStdString(asset->revision);
        if (!revisionPattern.match(revision).hasMatch())
            return;

        const auto request = handlers::encode(handlers::UsersCustomizationAssetGet{.asset_revision = asset->revision});
        QVariantMap artwork{{u"url"_s, baseUrl + QString::fromStdString(request.path)}};
        if (asset->slice)
            artwork.insert(u"slice"_s, static_cast<qlonglong>(*asset->slice));
        if (asset->frames)
            artwork.insert(u"frames"_s, static_cast<qlonglong>(*asset->frames));
        if (asset->fps)
            artwork.insert(u"fps"_s, static_cast<qlonglong>(*asset->fps));
        option.insert(u"asset"_s, std::move(artwork));
    }

    QVariantList projectProfileDecorations(const std::vector<handlers::CustomizationProfileDecoration>& options,
                                           const QString& baseUrl) {
        QVariantList result;
        for (const auto& option : options) {
            auto decoration = projectVisualOption(option);
            projectArtwork(decoration, option.asset, baseUrl);
            result.append(std::move(decoration));
        }
        return result;
    }

    QVariantMap projectCatalog(const handlers::CustomizationCatalog& catalog, const QString& baseUrl) {
        QVariantList themes;
        QVariantList avatarFrames;
        for (const auto& theme : catalog.themes) {
            QVariantMap colors;
            for (const auto& color : theme.colors)
                colors.insert(QString::fromStdString(color.token), QString::fromStdString(color.value));
            themes.append(QVariantMap{
                {u"id"_s, QString::fromStdString(theme.id)},
                {u"name"_s, QString::fromStdString(theme.name)},
                {u"nameRu"_s, QString::fromStdString(theme.name_ru)},
                {u"base"_s, QString::fromStdString(theme.base)},
                {u"colors"_s, std::move(colors)},
            });
        }
        for (const auto& frame : catalog.avatar_frames) {
            QVariantMap decoration{
                {u"id"_s, QString::fromStdString(frame.id)},
                {u"name"_s, QString::fromStdString(frame.name)},
                {u"nameRu"_s, QString::fromStdString(frame.name_ru)},
                {u"color"_s, QString::fromStdString(frame.color)},
                {u"rings"_s, static_cast<int>(frame.rings)},
                {u"marker"_s, frame.marker},
                {u"shape"_s, frame.shape ? QString::fromStdString(*frame.shape) : QString{}},
            };
            projectArtwork(decoration, frame.asset, baseUrl);
            avatarFrames.append(std::move(decoration));
        }
        QVariantMap result{{u"themes"_s, std::move(themes)}, {u"avatarFrames"_s, std::move(avatarFrames)}};
        if (catalog.profile_effects)
            result.insert(u"profileEffects"_s, projectProfileDecorations(*catalog.profile_effects, baseUrl));
        if (catalog.profile_frames)
            result.insert(u"profileFrames"_s, projectProfileDecorations(*catalog.profile_frames, baseUrl));
        if (catalog.display_name_styles) {
            QVariantList styles;
            for (const auto& option : *catalog.display_name_styles) {
                auto style = projectVisualOption(option);
                style.insert(u"font"_s, QString::fromStdString(option.font));
                styles.append(std::move(style));
            }
            result.insert(u"displayNameStyles"_s, std::move(styles));
        }
        return result;
    }

} // namespace

AppearanceSettings::AppearanceSettings(QObject* parent)
    : QObject(parent)
    , m_values(normalized(QSettings().value(kSettings).toMap())) {
    m_values[kWallpaper] = wallpaperFile(QUrl(m_values.value(kWallpaper).toString()));
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &AppearanceSettings::refreshPalette);
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        connect(QGuiApplication::styleHints(),
                &QStyleHints::colorSchemeChanged,
                this,
                &AppearanceSettings::refreshPalette);
        connect(app, &QGuiApplication::applicationStateChanged, this, &AppearanceSettings::refreshPalette);
    }
    refreshPalette();
}

QVariantMap AppearanceSettings::values() const { return m_values; }
QString AppearanceSettings::palette() const { return m_palette; }
QString AppearanceSettings::paletteBase() const { return m_paletteBase; }
QVariantMap AppearanceSettings::catalog() const { return m_catalog; }
bool AppearanceSettings::catalogLoading() const { return m_catalogLoading; }
QVariantMap AppearanceSettings::defaults() const { return defaultValues(); }

void AppearanceSettings::attachCatalog(ApiClient& api, const QString& settingsKey) {
    m_api = &api;
    m_catalogSettingsKey = settingsKey;
    m_catalog = QSettings().value(m_catalogSettingsKey).toMap();
    rebuildThemeBases();
    refreshPalette();
    emit catalogChanged();
}

void AppearanceSettings::refreshCatalog() {
    if (!m_api || m_catalogLoading)
        return;

    m_catalogLoading = true;
    emit catalogLoadingChanged();
    handlers::RestApi(*m_api).users_customization_catalog(
        handlers::UsersCustomizationCatalog{},
        [self = QPointer<AppearanceSettings>(this), baseUrl = m_api->baseUrl()](const auto& result) {
            if (!self)
                return;
            self->m_catalogLoading = false;
            if (result) {
                auto updated = projectCatalog(*result, baseUrl);
                if (updated != self->m_catalog) {
                    self->m_catalog = std::move(updated);
                    self->rebuildThemeBases();
                    QSettings().setValue(self->m_catalogSettingsKey, self->m_catalog);
                    self->refreshPalette();
                    emit self->catalogChanged();
                }
            }
            emit self->catalogLoadingChanged();
        });
}

void AppearanceSettings::rebuildThemeBases() {
    m_themeBases.clear();
    for (const auto& entry : m_catalog.value(u"themes"_s).toList()) {
        const auto definition = entry.toMap();
        const auto id = definition.value(u"id"_s).toString();
        if (!id.isEmpty() && !m_themeBases.contains(id))
            m_themeBases.insert(id, definition.value(u"base"_s).toString());
    }
}

QString AppearanceSettings::themeBase(const QString& theme) const {
    if (const auto it = m_themeBases.constFind(theme); it != m_themeBases.cend())
        return *it;

    // Native palettes keep System and the schedule usable without catalog entries.
    if (theme == u"system" || theme == u"light" || theme == u"amoled" || theme == u"contrast")
        return theme;
    if (theme == u"classic-98")
        return u"light"_s;
    return u"dark"_s;
}

QString AppearanceSettings::previewPalette(const QVariantMap& values) const {
    const auto mode = values.value(kMode).toString();
    const auto base = themeBase(mode);
    if (base == u"contrast")
        return mode;
    const int lightAt = values.value(kLightAt).toInt();
    const int darkAt = values.value(kDarkAt).toInt();
    if (values.value(kScheduled).toBool() && lightAt != darkAt) {
        const auto now = QTime::currentTime();
        return inLightInterval(now.hour() * 60 + now.minute(), lightAt, darkAt) ? u"light"_s : u"dark"_s;
    }
    if (base == u"system") {
        const auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
        return app && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light ? u"light"_s : u"dark"_s;
    }
    return validThemeId(mode) ? mode : u"dark"_s;
}

void AppearanceSettings::apply(const QVariantMap& values) {
    auto updated = normalized(values);
    updated[kWallpaper] = wallpaperFile(QUrl(updated.value(kWallpaper).toString()));
    if (updated == m_values)
        return;
    m_values = updated;
    QSettings().setValue(kSettings, m_values);
    refreshPalette();
    emit valuesChanged();
}

void AppearanceSettings::refreshPalette() {
    const auto updated = previewPalette(m_values);
    const auto base = themeBase(updated);
    if (updated != m_palette || base != m_paletteBase) {
        m_palette = updated;
        m_paletteBase = base;
        emit paletteChanged();
    }
    if (m_values.value(kScheduled).toBool()) {
        const auto now = QTime::currentTime();
        m_timer.start(60050 - (now.second() * 1000 + now.msec()));
    } else {
        m_timer.stop();
    }
}

QString AppearanceSettings::wallpaperFile(const QUrl& url) const {
    if (!url.isLocalFile())
        return {};
    const QFileInfo file(url.toLocalFile());
    if (!file.isFile() || file.size() <= 0 || file.size() > 32 * 1024 * 1024)
        return {};
    QImageReader reader(file.absoluteFilePath());
    reader.setDecideFormatFromContent(true);
    const auto format = reader.format();
    if (format != "png" && format != "jpeg" && format != "webp")
        return {};
    const auto size = reader.size();
    if (!reader.canRead() || size.isEmpty() || size.width() > 8192 || size.height() > 8192 ||
        qint64(size.width()) * size.height() > 32 * 1024 * 1024)
        return {};
    return QUrl::fromLocalFile(file.absoluteFilePath()).toString();
}

QVariantMap AppearanceSettings::importPreset(const QUrl& url) const {
    if (!url.isLocalFile())
        return {};
    QFile file(url.toLocalFile());
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxPresetBytes)
        return {};
    const auto bytes = file.read(kMaxPresetBytes + 1);
    if (bytes.size() > kMaxPresetBytes)
        return {};
    const auto payload = QJsonDocument::fromJson(bytes).object();
    const auto mode = payload.value(kMode);
    const auto accent = payload.value(kAccent);
    const auto brightness = payload.value(kBrightness);
    const auto blur = payload.value(kBlur);
    const auto version = payload.value(u"version"_s).toDouble();
    if ((version != 1 && version != 2) || payload.size() != (version == 2 ? 7 : 5) || !mode.isString() ||
        !validThemeId(mode.toString()) || !accent.isString() || !validAccent(accent.toString()) ||
        !brightness.isDouble() || brightness.toDouble() < 0.3 || brightness.toDouble() > 1 || !blur.isDouble() ||
        blur.toDouble() < 0 || blur.toDouble() > 1)
        return {};
    QVariantMap preset{
        {kMode, mode.toString()},
        {kAccent, accent.toString().toLower()},
        {kBrightness, brightness.toDouble()},
        {kBlur, blur.toDouble()},
    };
    if (version == 2) {
        const auto scope = payload.value(kWallpaperScope).toString();
        const auto tint = payload.value(kWallpaperTint);
        if ((scope != u"chat" && scope != u"client") || !tint.isDouble() || tint.toDouble() < kMinWallpaperTint ||
            tint.toDouble() > 1.0)
            return {};
        preset.insert(kWallpaperScope, scope);
        preset.insert(kWallpaperTint, tint.toDouble());
    }
    return preset;
}

bool AppearanceSettings::exportPreset(const QUrl& url, const QVariantMap& values) const {
    if (!url.isLocalFile())
        return false;
    const auto settings = normalized(values);
    const auto scope = settings.value(kWallpaperScope).toString();
    const auto tint = settings.value(kWallpaperTint).toDouble();
    const bool extended = scope == u"client" || tint != kDefaultWallpaperTint;
    QJsonObject payload{
        {u"version"_s, extended ? 2 : 1},
        {kMode, settings.value(kMode).toString()},
        {kAccent, settings.value(kAccent).toString()},
        {kBrightness, settings.value(kBrightness).toDouble()},
        {kBlur, settings.value(kBlur).toDouble()},
    };
    if (extended) {
        payload.insert(kWallpaperScope, scope);
        payload.insert(kWallpaperTint, tint);
    }
    const auto bytes = QJsonDocument(payload).toJson();
    QSaveFile file(url.toLocalFile());
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
