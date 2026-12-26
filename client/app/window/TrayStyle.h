#pragma once

#include <QColor>
#include <QIcon>
#include <QString>
#include <QVariantMap>

namespace driscord::tray {

    enum class TrayBadge
    {
        Online,
        Muted,
        Deafened,
        DoNotDisturb,
    };

    enum class ActionGlyph
    {
        Open,
        MicOn,
        MicMuted,
        SoundOn,
        SoundDeafened,
        Updates,
        Quit,
    };

    enum class MenuSurfaceMode
    {
        StyledQtMenu,
        NativeMenu,
        MacOsMenu,
    };

    struct TrayPalette {
        QString themeId;
        bool classic = false;
        bool halfLife = false;
        bool highContrast = false;

        QColor iconBg;
        QColor iconRim;
        QColor iconGlyph;
        QColor iconWave;
        QColor badgeOnline;
        QColor badgeAlert;
        QColor badgeRing;

        QColor menuBg;
        QColor menuText;
        QColor menuHeaderText;
        QColor menuHoverBg;
        QColor menuHoverText;
        QColor menuBorderLight;
        QColor menuBorderDark;
        QColor menuSeparator;
        QColor menuDanger;
        int menuBorderWidth = 1;

        bool operator==(const TrayPalette&) const = default;
    };

    TrayPalette resolveTrayPalette(const QString& paletteId,
                                   const QString& paletteBase,
                                   const QVariantMap& appearanceValues,
                                   const QVariantMap& catalog);

    QIcon renderTrayIcon(const TrayPalette& palette, TrayBadge badge);
    QIcon renderActionIcon(ActionGlyph glyph,
                           const TrayPalette& palette,
                           MenuSurfaceMode surfaceMode = MenuSurfaceMode::StyledQtMenu,
                           const QColor& nativeForeground = QColor());
    QString buildMenuStyleSheet(const TrayPalette& palette);

} // namespace driscord::tray
