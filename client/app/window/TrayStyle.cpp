#include "window/TrayStyle.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

using namespace Qt::StringLiterals;

namespace driscord::tray {

    namespace {

        bool isValidHexColor(const QString& value) {
            static const QRegularExpression pattern(uR"(\A#[0-9a-fA-F]{6}\z)"_s);
            return pattern.match(value).hasMatch();
        }

        QColor colorFromMap(const QVariantMap& map, const QString& key, const QColor& fallback) {
            const auto raw = map.value(key).toString();
            if (!isValidHexColor(raw))
                return fallback;
            const QColor parsed(raw);
            return parsed.isValid() ? parsed : fallback;
        }

        double relativeLuminance(const QColor& color) {
            const auto channel = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) + 0.0722 * channel(color.blueF());
        }

        double contrastRatio(const QColor& a, const QColor& b) {
            const double la = relativeLuminance(a);
            const double lb = relativeLuminance(b);
            const double lighter = std::max(la, lb);
            const double darker = std::min(la, lb);
            return (lighter + 0.05) / (darker + 0.05);
        }

        QColor bestForeground(const QColor& background) {
            const QColor light(QStringLiteral("#ffffff"));
            const QColor dark(QStringLiteral("#141525"));
            return contrastRatio(light, background) >= contrastRatio(dark, background) ? light : dark;
        }

        QColor blendColor(const QColor& a, const QColor& b, double t) {
            const double clamped = std::clamp(t, 0.0, 1.0);
            return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * clamped,
                                    a.greenF() + (b.greenF() - a.greenF()) * clamped,
                                    a.blueF() + (b.blueF() - a.blueF()) * clamped);
        }

        QColor deriveIconRim(const QColor& bg) {
            if (relativeLuminance(bg) > 0.35)
                return blendColor(bg, QColor(QStringLiteral("#000000")), 0.28);
            return blendColor(bg, QColor(QStringLiteral("#ffffff")), 0.28);
        }

        QVariantMap catalogColorsForTheme(const QVariantMap& catalog, const QString& themeId) {
            for (const auto& entry : catalog.value(u"themes"_s).toList()) {
                const auto map = entry.toMap();
                if (map.value(u"id"_s).toString() == themeId)
                    return map.value(u"colors"_s).toMap();
            }
            return {};
        }

        QPixmap paintTrayPixmap(const TrayPalette& palette, TrayBadge badge, int size) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);

            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing, true);
            const qreal scale = static_cast<qreal>(size) / 64.0;
            painter.scale(scale, scale);

            // 1. Circular tray avatar disc (always circular across all themes).
            const qreal rimWidth = palette.highContrast ? 3.0 : (palette.classic ? 2.4 : 1.8);
            const qreal inset = 1.5 + rimWidth * 0.5;
            const QRectF discRect(inset, inset, 64.0 - inset * 2.0, 64.0 - inset * 2.0);
            painter.setPen(QPen(palette.iconRim, rimWidth));
            painter.setBrush(palette.iconBg);
            painter.drawEllipse(discRect);

            // 2. Five-bar audio equalizer emblem centered inside the circular disc.
            constexpr std::array<qreal, 5> kBarHeights{13.0, 27.0, 37.0, 23.0, 15.0};
            constexpr std::array<qreal, 5> kBarCenters{14.25, 23.0, 32.0, 41.0, 49.75};
            constexpr qreal kBarWidth = 5.5;
            const qreal barRadius = palette.classic ? 0.8 : (kBarWidth * 0.5);

            painter.setPen(Qt::NoPen);
            for (std::size_t i = 0; i < kBarHeights.size(); ++i) {
                const bool centerPeak = i == 2 && badge != TrayBadge::Deafened;
                painter.setBrush(centerPeak ? palette.iconWave : palette.iconGlyph);
                const qreal height = kBarHeights[i];
                painter.drawRoundedRect(
                    QRectF(kBarCenters[i] - kBarWidth * 0.5, 32.0 - height * 0.5, kBarWidth, height),
                    barRadius,
                    barRadius);
            }

            // 3. Crisp diagonal slash across the equalizer when deafened.
            if (badge == TrayBadge::Deafened) {
                painter.setPen(QPen(palette.badgeRing, 7.6, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(15.0, 17.0), QPointF(47.0, 49.0));
                painter.setPen(QPen(palette.badgeAlert, 4.4, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(15.0, 17.0), QPointF(47.0, 49.0));
            }

            // 4. Circular bottom-right status badge.
            const bool alert = badge != TrayBadge::Online;
            const qreal radius = alert ? 9.8 : 7.6;
            const QPointF center(51.5, 51.5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(palette.badgeRing);
            painter.drawEllipse(center, radius + 2.4, radius + 2.4);

            painter.setBrush(alert ? palette.badgeAlert : palette.badgeOnline);
            painter.drawEllipse(center, radius, radius);

            const QColor markColor(QStringLiteral("#ffffff"));
            if (badge == TrayBadge::Muted) {
                painter.setPen(QPen(markColor, 2.8, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(center.x() - 4.2, center.y() - 4.2),
                                 QPointF(center.x() + 4.2, center.y() + 4.2));
                painter.drawLine(QPointF(center.x() + 4.2, center.y() - 4.2),
                                 QPointF(center.x() - 4.2, center.y() + 4.2));
            } else if (badge == TrayBadge::Deafened) {
                painter.setPen(QPen(markColor, 2.8, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(center.x() - 4.5, center.y() - 4.5),
                                 QPointF(center.x() + 4.5, center.y() + 4.5));
            } else if (badge == TrayBadge::DoNotDisturb) {
                painter.setPen(QPen(markColor, 3.0, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(center.x() - 4.8, center.y()), QPointF(center.x() + 4.8, center.y()));
            }

            return pixmap;
        }

        QPixmap paintActionPixmap(ActionGlyph glyph, const QColor& strokeColor, const QColor& alertColor, int size) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);

            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing, true);
            const qreal scale = static_cast<qreal>(size) / 24.0;
            painter.scale(scale, scale);

            const QPen pen(strokeColor, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);

            switch (glyph) {
                case ActionGlyph::Open: {
                    painter.drawRoundedRect(QRectF(3.5, 4.5, 17.0, 15.0), 2.5, 2.5);
                    painter.drawLine(QPointF(3.5, 9.0), QPointF(20.5, 9.0));
                    break;
                }
                case ActionGlyph::MicOn:
                case ActionGlyph::MicMuted: {
                    painter.drawRoundedRect(QRectF(9.0, 3.5, 6.0, 10.5), 3.0, 3.0);
                    QPainterPath arc;
                    arc.moveTo(6.0, 11.5);
                    arc.arcTo(QRectF(6.0, 5.5, 12.0, 12.0), 180.0, 180.0);
                    painter.drawPath(arc);
                    painter.drawLine(QPointF(12.0, 17.5), QPointF(12.0, 20.5));
                    painter.drawLine(QPointF(8.5, 20.5), QPointF(15.5, 20.5));
                    if (glyph == ActionGlyph::MicMuted) {
                        painter.setPen(QPen(alertColor, 2.2, Qt::SolidLine, Qt::RoundCap));
                        painter.drawLine(QPointF(4.0, 4.0), QPointF(20.0, 20.0));
                    }
                    break;
                }
                case ActionGlyph::SoundOn:
                case ActionGlyph::SoundDeafened: {
                    QPainterPath band;
                    band.moveTo(5.0, 14.0);
                    band.lineTo(5.0, 12.0);
                    band.arcTo(QRectF(5.0, 5.0, 14.0, 14.0), 180.0, -180.0);
                    band.lineTo(19.0, 14.0);
                    painter.drawPath(band);
                    painter.setBrush(strokeColor);
                    painter.setPen(Qt::NoPen);
                    painter.drawRoundedRect(QRectF(3.5, 12.5, 3.6, 6.5), 1.4, 1.4);
                    painter.drawRoundedRect(QRectF(16.9, 12.5, 3.6, 6.5), 1.4, 1.4);
                    if (glyph == ActionGlyph::SoundDeafened) {
                        painter.setPen(QPen(alertColor, 2.2, Qt::SolidLine, Qt::RoundCap));
                        painter.drawLine(QPointF(4.0, 4.0), QPointF(20.0, 20.0));
                    }
                    break;
                }
                case ActionGlyph::Updates: {
                    const QRectF bounds(4.5, 4.5, 15.0, 15.0);
                    constexpr double kStartDeg = 40.0;
                    constexpr double kStartRad = kStartDeg * std::numbers::pi / 180.0;
                    const QPointF tip(12.0 + 7.5 * std::cos(kStartRad), 12.0 - 7.5 * std::sin(kStartRad));

                    QPainterPath arc;
                    arc.arcMoveTo(bounds, kStartDeg);
                    arc.arcTo(bounds, kStartDeg, 290.0);
                    painter.drawPath(arc);

                    // Arrowhead anchored directly at the 40-degree clockwise tip.
                    painter.drawLine(tip, QPointF(tip.x() - 4.2, tip.y() - 0.6));
                    painter.drawLine(tip, QPointF(tip.x() + 0.6, tip.y() - 4.2));
                    break;
                }
                case ActionGlyph::Quit: {
                    painter.setPen(QPen(alertColor, 2.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.drawLine(QPointF(12.0, 3.5), QPointF(12.0, 11.5));
                    QPainterPath ring;
                    ring.arcMoveTo(QRectF(4.5, 5.5, 15.0, 15.0), 50.0);
                    ring.arcTo(QRectF(4.5, 5.5, 15.0, 15.0), 50.0, -280.0);
                    painter.drawPath(ring);
                    break;
                }
            }

            return pixmap;
        }

    } // namespace

    TrayPalette resolveTrayPalette(const QString& paletteId,
                                   const QString& paletteBase,
                                   const QVariantMap& appearanceValues,
                                   const QVariantMap& catalog) {
        TrayPalette result;
        result.themeId = paletteId.isEmpty() ? u"dark"_s : paletteId;
        const bool isClassic98 = result.themeId == u"classic-98";
        const bool isGraphite = result.themeId == u"classic-98-graphite";
        const bool isHl1 = result.themeId == u"classic-hl1";
        const bool isBuiltin = result.themeId == u"dark" || result.themeId == u"light" || result.themeId == u"amoled" ||
                               result.themeId == u"system";
        result.classic = isClassic98 || isGraphite || isHl1;
        result.halfLife = isHl1;
        result.highContrast = result.themeId == u"contrast" || paletteBase == u"contrast";

        if (isHl1) {
            result.iconBg = QColor(QStringLiteral("#4c5844"));
            result.iconRim = QColor(QStringLiteral("#889180"));
            result.iconGlyph = QColor(QStringLiteral("#d8ded3"));
            result.iconWave = QColor(QStringLiteral("#c4b550"));
            result.badgeOnline = QColor(QStringLiteral("#84b86a"));
            result.badgeAlert = QColor(QStringLiteral("#d9534f"));
            result.badgeRing = QColor(QStringLiteral("#282e22"));

            result.menuBg = QColor(QStringLiteral("#4c5844"));
            result.menuText = QColor(QStringLiteral("#d8ded3"));
            result.menuHeaderText = QColor(QStringLiteral("#ffffff"));
            result.menuHoverBg = QColor(QStringLiteral("#5a6a50"));
            result.menuHoverText = QColor(QStringLiteral("#ffffff"));
            result.menuBorderLight = QColor(QStringLiteral("#889180"));
            result.menuBorderDark = QColor(QStringLiteral("#282e22"));
            result.menuSeparator = QColor(QStringLiteral("#282e22"));
            result.menuDanger = QColor(QStringLiteral("#ffd4d0"));
            result.menuBorderWidth = 1;
        } else if (isClassic98) {
            result.iconBg = QColor(QStringLiteral("#000080"));
            result.iconRim = QColor(QStringLiteral("#eeeeee"));
            result.iconGlyph = QColor(QStringLiteral("#ffffff"));
            result.iconWave = QColor(QStringLiteral("#28ee5c"));
            result.badgeOnline = QColor(QStringLiteral("#28ee5c"));
            result.badgeAlert = QColor(QStringLiteral("#d82028"));
            result.badgeRing = QColor(QStringLiteral("#101010"));

            result.menuBg = QColor(QStringLiteral("#c0c0c0"));
            result.menuText = QColor(QStringLiteral("#101010"));
            result.menuHeaderText = QColor(QStringLiteral("#000080"));
            result.menuHoverBg = QColor(QStringLiteral("#000080"));
            result.menuHoverText = QColor(QStringLiteral("#ffffff"));
            result.menuBorderLight = QColor(QStringLiteral("#ffffff"));
            result.menuBorderDark = QColor(QStringLiteral("#404040"));
            result.menuSeparator = QColor(QStringLiteral("#808080"));
            result.menuDanger = QColor(QStringLiteral("#a80008"));
            result.menuBorderWidth = 2;
        } else if (isGraphite) {
            result.iconBg = QColor(QStringLiteral("#1f5b99"));
            result.iconRim = QColor(QStringLiteral("#626975"));
            result.iconGlyph = QColor(QStringLiteral("#eef1f5"));
            result.iconWave = QColor(QStringLiteral("#28ee5c"));
            result.badgeOnline = QColor(QStringLiteral("#28ee5c"));
            result.badgeAlert = QColor(QStringLiteral("#e44040"));
            result.badgeRing = QColor(QStringLiteral("#111316"));

            result.menuBg = QColor(QStringLiteral("#34383e"));
            result.menuText = QColor(QStringLiteral("#eef1f5"));
            result.menuHeaderText = QColor(QStringLiteral("#cfd6e0"));
            result.menuHoverBg = QColor(QStringLiteral("#1f5b99"));
            result.menuHoverText = QColor(QStringLiteral("#ffffff"));
            result.menuBorderLight = QColor(QStringLiteral("#626975"));
            result.menuBorderDark = QColor(QStringLiteral("#111316"));
            result.menuSeparator = QColor(QStringLiteral("#22252a"));
            result.menuDanger = QColor(QStringLiteral("#ff7a7d"));
            result.menuBorderWidth = 2;
        } else if (result.highContrast) {
            result.iconBg = QColor(QStringLiteral("#000000"));
            result.iconRim = QColor(QStringLiteral("#ffffff"));
            result.iconGlyph = QColor(QStringLiteral("#ffffff"));
            result.iconWave = QColor(QStringLiteral("#ffe600"));
            result.badgeOnline = QColor(QStringLiteral("#00ff88"));
            result.badgeAlert = QColor(QStringLiteral("#ff4455"));
            result.badgeRing = QColor(QStringLiteral("#000000"));

            result.menuBg = QColor(QStringLiteral("#000000"));
            result.menuText = QColor(QStringLiteral("#ffffff"));
            result.menuHeaderText = QColor(QStringLiteral("#ffe600"));
            result.menuHoverBg = QColor(QStringLiteral("#ffffff"));
            result.menuHoverText = QColor(QStringLiteral("#000000"));
            result.menuBorderLight = QColor(QStringLiteral("#ffffff"));
            result.menuBorderDark = QColor(QStringLiteral("#ffffff"));
            result.menuSeparator = QColor(QStringLiteral("#ffffff"));
            result.menuDanger = QColor(QStringLiteral("#ff6b72"));
            result.menuBorderWidth = 2;
        } else if (result.themeId == u"light" || paletteBase == u"light") {
            result.iconBg = QColor(QStringLiteral("#434ec2"));
            result.iconRim = QColor(QStringLiteral("#2e389e"));
            result.iconGlyph = QColor(QStringLiteral("#ffffff"));
            result.iconWave = QColor(QStringLiteral("#72f2a8"));
            result.badgeOnline = QColor(QStringLiteral("#187044"));
            result.badgeAlert = QColor(QStringLiteral("#d62834"));
            result.badgeRing = QColor(QStringLiteral("#ffffff"));

            result.menuBg = QColor(QStringLiteral("#ffffff"));
            result.menuText = QColor(QStringLiteral("#141525"));
            result.menuHeaderText = QColor(QStringLiteral("#4d5267"));
            result.menuHoverBg = QColor(QStringLiteral("#e2e6f3"));
            result.menuHoverText = QColor(QStringLiteral("#141525"));
            result.menuBorderLight = QColor(QStringLiteral("#cbd0df"));
            result.menuBorderDark = QColor(QStringLiteral("#cbd0df"));
            result.menuSeparator = QColor(QStringLiteral("#dce0ec"));
            result.menuDanger = QColor(QStringLiteral("#b21b24"));
            result.menuBorderWidth = 1;
        } else if (result.themeId == u"amoled" || paletteBase == u"amoled") {
            result.iconBg = QColor(QStringLiteral("#5865f2"));
            result.iconRim = QColor(QStringLiteral("#8590ff"));
            result.iconGlyph = QColor(QStringLiteral("#ffffff"));
            result.iconWave = QColor(QStringLiteral("#72f2a8"));
            result.badgeOnline = QColor(QStringLiteral("#23a559"));
            result.badgeAlert = QColor(QStringLiteral("#ed4245"));
            result.badgeRing = QColor(QStringLiteral("#0a0a0d"));

            result.menuBg = QColor(QStringLiteral("#0c0c10"));
            result.menuText = QColor(QStringLiteral("#f4f5f8"));
            result.menuHeaderText = QColor(QStringLiteral("#9b9ea8"));
            result.menuHoverBg = QColor(QStringLiteral("#1c1d26"));
            result.menuHoverText = QColor(QStringLiteral("#ffffff"));
            result.menuBorderLight = QColor(QStringLiteral("#262732"));
            result.menuBorderDark = QColor(QStringLiteral("#262732"));
            result.menuSeparator = QColor(QStringLiteral("#1f202a"));
            result.menuDanger = QColor(QStringLiteral("#ff8e91"));
            result.menuBorderWidth = 1;
        } else {
            result.iconBg = QColor(QStringLiteral("#5865f2"));
            result.iconRim = QColor(QStringLiteral("#8590ff"));
            result.iconGlyph = QColor(QStringLiteral("#ffffff"));
            result.iconWave = QColor(QStringLiteral("#72f2a8"));
            result.badgeOnline = QColor(QStringLiteral("#23a559"));
            result.badgeAlert = QColor(QStringLiteral("#ed4245"));
            result.badgeRing = QColor(QStringLiteral("#15161c"));

            result.menuBg = QColor(QStringLiteral("#242429"));
            result.menuText = QColor(QStringLiteral("#eef0f5"));
            result.menuHeaderText = QColor(QStringLiteral("#a2a3a9"));
            result.menuHoverBg = QColor(QStringLiteral("#31323b"));
            result.menuHoverText = QColor(QStringLiteral("#ffffff"));
            result.menuBorderLight = QColor(QStringLiteral("#35353d"));
            result.menuBorderDark = QColor(QStringLiteral("#35353d"));
            result.menuSeparator = QColor(QStringLiteral("#32323a"));
            result.menuDanger = QColor(QStringLiteral("#ff8e91"));
            result.menuBorderWidth = 1;
        }

        // Apply custom catalog palette overrides strictly for non-builtin, non-classic themes.
        if (!isBuiltin && !result.classic && !result.highContrast) {
            const auto colors = catalogColorsForTheme(catalog, result.themeId);
            if (!colors.isEmpty()) {
                result.iconBg = colorFromMap(colors, u"brand"_s, result.iconBg);
                result.iconRim = deriveIconRim(result.iconBg);
                result.iconGlyph = bestForeground(result.iconBg);
                result.badgeOnline = colorFromMap(colors, u"green"_s, result.badgeOnline);
                result.badgeAlert = colorFromMap(colors, u"red"_s, result.badgeAlert);
                if (contrastRatio(result.iconWave, result.iconBg) < 3.0)
                    result.iconWave = result.iconGlyph;

                const QColor fallbackBg = colorFromMap(colors, u"bgCard"_s, result.menuBg);
                result.menuBg = colorFromMap(colors, u"popup"_s, fallbackBg);
                const QColor fallbackText = colorFromMap(colors, u"textStrong"_s, bestForeground(result.menuBg));
                result.menuText = colorFromMap(colors, u"textNormal"_s, fallbackText);
                if (contrastRatio(result.menuText, result.menuBg) < 4.5)
                    result.menuText = bestForeground(result.menuBg);
                result.menuHeaderText = colorFromMap(colors, u"textMuted"_s, result.menuHeaderText);
                if (contrastRatio(result.menuHeaderText, result.menuBg) < 4.5)
                    result.menuHeaderText = result.menuText;
                const QColor fallbackHover = colorFromMap(colors, u"bgHover"_s, result.menuHoverBg);
                result.menuHoverBg = colorFromMap(colors, u"bgSelected"_s, fallbackHover);
                result.menuHoverText = bestForeground(result.menuHoverBg);
                const QColor border = colorFromMap(colors, u"popupBorder"_s, result.menuBorderLight);
                result.menuBorderLight = border;
                result.menuBorderDark = border;
                result.menuSeparator = colorFromMap(colors, u"divider"_s, border);
                const QColor fallbackDanger = colorFromMap(colors, u"red"_s, result.menuDanger);
                result.menuDanger = colorFromMap(colors, u"dangerText"_s, fallbackDanger);
            }
        }

        // Apply custom user accent color to the circular tray avatar disc.
        const bool simple = appearanceValues.value(u"simpleAppearance"_s).toBool();
        const auto accentRaw = appearanceValues.value(u"accent"_s).toString();
        if (!result.highContrast && !simple && isValidHexColor(accentRaw)) {
            const QColor accent(accentRaw);
            if (accent.isValid()) {
                result.iconBg = accent;
                result.iconRim = result.classic ? result.iconRim : deriveIconRim(accent);
                result.iconGlyph = bestForeground(accent);
                if (contrastRatio(result.iconWave, accent) < 3.0)
                    result.iconWave = result.iconGlyph;
            }
        }

        return result;
    }

    QIcon renderTrayIcon(const TrayPalette& palette, TrayBadge badge) {
        QIcon icon;
        constexpr std::array<int, 7> kSizes{16, 22, 24, 32, 48, 64, 128};
        for (const int size : kSizes) {
            const QPixmap pixmap = paintTrayPixmap(palette, badge, size);
            icon.addPixmap(pixmap, QIcon::Normal);
            icon.addPixmap(pixmap, QIcon::Disabled);
        }
        return icon;
    }

    QIcon renderActionIcon(ActionGlyph glyph,
                           const TrayPalette& palette,
                           MenuSurfaceMode surfaceMode,
                           const QColor& nativeForeground) {
        QIcon icon;
        constexpr std::array<int, 2> kSizes{16, 32};

        const bool monochrome = glyph == ActionGlyph::Open || glyph == ActionGlyph::MicOn ||
                                glyph == ActionGlyph::SoundOn || glyph == ActionGlyph::Updates;
        if (surfaceMode == MenuSurfaceMode::MacOsMenu && monochrome) {
            const QColor maskColor(QStringLiteral("#000000"));
            for (const int size : kSizes)
                icon.addPixmap(paintActionPixmap(glyph, maskColor, maskColor, size), QIcon::Normal);
            icon.setIsMask(true);
            return icon;
        }

        if (surfaceMode == MenuSurfaceMode::NativeMenu || surfaceMode == MenuSurfaceMode::MacOsMenu) {
            const QColor fg = nativeForeground.isValid() ? nativeForeground : palette.menuText;
            const bool lightNativeSurface = relativeLuminance(fg) < 0.35;
            const QColor alert =
                lightNativeSurface ? QColor(QStringLiteral("#c81e28")) : QColor(QStringLiteral("#ff6b6e"));
            for (const int size : kSizes) icon.addPixmap(paintActionPixmap(glyph, fg, alert, size), QIcon::Normal);
            return icon;
        }

        const QColor normalAlert =
            contrastRatio(palette.menuDanger, palette.menuBg) >= 3.0 ? palette.menuDanger : palette.menuText;
        const QColor activeAlert =
            contrastRatio(palette.menuDanger, palette.menuHoverBg) >= 3.5 ? palette.menuDanger : palette.menuHoverText;
        for (const int size : kSizes) {
            icon.addPixmap(paintActionPixmap(glyph, palette.menuText, normalAlert, size), QIcon::Normal);
            icon.addPixmap(paintActionPixmap(glyph, palette.menuHoverText, activeAlert, size), QIcon::Active);
            icon.addPixmap(paintActionPixmap(glyph, palette.menuHeaderText, normalAlert, size), QIcon::Disabled);
        }
        return icon;
    }

    QString buildMenuStyleSheet(const TrayPalette& palette) {
        const QString itemRadius = palette.classic || palette.highContrast ? u"0px"_s : u"5px"_s;
        const QString menuPadding = palette.classic ? u"3px"_s : u"5px"_s;
        const QString itemPadding = palette.classic ? u"5px 16px 5px 10px"_s : u"6px 16px 6px 10px"_s;
        const QString sepHeight = palette.classic ? u"2px"_s : u"1px"_s;
        const QString fontRule = palette.classic
                                     ? u"font-family: \"Tahoma\", \"DejaVu Sans\", sans-serif; font-size: 12px;"_s
                                     : u"font-size: 13px;"_s;

        // Outer QMenu stays square (0px) so non-translucent Windows/X11 menus never show corner artifacts.
        return QStringLiteral("QMenu {"
                              "  background-color: %1;"
                              "  color: %2;"
                              "  border-top: %3px solid %4;"
                              "  border-left: %3px solid %4;"
                              "  border-right: %3px solid %5;"
                              "  border-bottom: %3px solid %5;"
                              "  border-radius: 0px;"
                              "  padding: %6;"
                              "  %7"
                              "}"
                              "QMenu::item {"
                              "  background-color: transparent;"
                              "  color: %2;"
                              "  padding: %8;"
                              "  margin: 1px 0px;"
                              "  border-radius: %9;"
                              "}"
                              "QMenu::item:selected {"
                              "  background-color: %10;"
                              "  color: %11;"
                              "}"
                              "QMenu::item:disabled {"
                              "  color: %12;"
                              "  font-weight: 600;"
                              "  padding: 5px 14px 6px 10px;"
                              "}"
                              "QMenu::icon {"
                              "  padding-left: 6px;"
                              "  padding-right: 4px;"
                              "}"
                              "QMenu::separator {"
                              "  height: %13;"
                              "  background-color: %14;"
                              "  margin: 4px 4px;"
                              "}")
            .arg(palette.menuBg.name(),
                 palette.menuText.name(),
                 QString::number(palette.menuBorderWidth),
                 palette.menuBorderLight.name(),
                 palette.menuBorderDark.name(),
                 menuPadding,
                 fontRule,
                 itemPadding,
                 itemRadius,
                 palette.menuHoverBg.name(),
                 palette.menuHoverText.name(),
                 palette.menuHeaderText.name(),
                 sepHeight,
                 palette.menuSeparator.name());
    }

} // namespace driscord::tray
