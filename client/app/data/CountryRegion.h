#pragma once

#include <QFile>
#include <QLocale>
#include <QString>
#include <QStringView>

namespace country_region {
    inline QString name(QStringView code) {
        const auto territory = QLocale::codeToTerritory(code);
        return territory == QLocale::AnyTerritory ? QString{} : QLocale::territoryToString(territory);
    }

    inline QString flagSource(QStringView code) {
        if (code.size() != 2)
            return {};
        const auto first = code[0].toLower().unicode();
        const auto second = code[1].toLower().unicode();
        if (first < u'a' || first > u'z' || second < u'a' || second > u'z')
            return {};

        constexpr uint firstRegionalIndicator = 0x1f1e6;
        const auto path = QStringLiteral("/emoji/svg/%1-%2.svg")
                              .arg(firstRegionalIndicator + first - u'a', 0, 16)
                              .arg(firstRegionalIndicator + second - u'a', 0, 16);
        return QFile::exists(QLatin1Char(':') + path) ? QStringLiteral("qrc:") + path : QString{};
    }
} // namespace country_region
