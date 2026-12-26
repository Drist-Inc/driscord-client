import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ScrollView {
    id: root

    function entryTitle(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.titleSource);
    }
    function entryHint(entry: App.SettingsSearchEntry): string {
        // The argument has its own notifier; evaluate the lazy source before shared metadata.
        const argument = entry.hintArgument;
        const source = entry.hintSource;
        const translated = qsTranslate(entry.translationContext, source);
        return argument.length > 0 && translated.indexOf("%1") >= 0 ? translated.arg(argument) : translated;
    }

    property string title: ""
    property bool mobile: Platform.isMobile
    default property alias content: column.data

    spacing: Theme.space16
    clip: true
    contentWidth: availableWidth
    contentHeight: column.implicitHeight + column.spacing + Theme.space16
    rightPadding: settingsScrollBar.reservesSpace ? settingsScrollBar.width + Theme.space8 : 0
    background: Rectangle {
        color: Theme.bgPrimary
    }

    ScrollBar.vertical: DiscordScrollBar {
        id: settingsScrollBar
        objectName: "settingsScrollBar"
        mobile: root.mobile
        parent: root
        x: root.width - width
        y: root.topPadding
        height: root.availableHeight
    }
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

    ColumnLayout {
        id: column
        x: Theme.space16
        width: Math.max(0, root.availableWidth - 2 * Theme.space16)
        spacing: root.spacing

        Item {
            implicitHeight: 0
        }
        Text {
            textFormat: Text.PlainText
            visible: root.title !== ""
            text: root.title
            color: Theme.textStrong
            font {
                pixelSize: Theme.fontXl
                bold: true
            }
        }
    }
}
