pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

DiscordComboBox {
    id: root

    required property App.Application application
    readonly property string automaticLabel: qsTr("Automatic")
    readonly property var servers: root.application?.serverOptions ?? []
    readonly property string automaticState: {
        if (root.servers.some(server => server.state === "available"))
            return "available";
        if (root.servers.some(server => server.state === "checking"))
            return "checking";
        return root.servers.length && root.servers.every(server => server.state === "unreachable") ? "unreachable" : "";
    }
    readonly property var localizedChoices: [{id: "auto", label: root.automaticLabel}].concat(
        root.servers.map(server => ({id: server.id,
            label: Theme.serverRegionLabel(server.region ?? "", server.regionName ?? "", server.regionIndex ?? 0) || server.label})))
    property var choices: []
    readonly property int selectionIndex: Math.max(0, root.choices.findIndex(option => option.id === (root.application?.serverSelection ?? "auto")))
    readonly property var selection: root.optionStatus(root.valueAt(root.currentIndex))
    readonly property string selectionStatus: root.statusDescription(root.selection.state ?? "", root.selection.latencyMs ?? -1)

    model: root.choices
    textRole: "label"
    valueRole: "id"
    currentIndex: root.selectionIndex
    Accessible.name: qsTranslate("GeneralSettingsPage", "Connection server")
    Accessible.description: root.selectionStatus

    Loader {
        active: root.hovered && !root.popup.visible && root.selectionStatus !== ""
        sourceComponent: PlainToolTip {
            parent: root
            delay: 600
            visible: true
            text: root.selectionStatus
        }
    }

    Component.onCompleted: root.updateChoices()
    onLocalizedChoicesChanged: root.updateChoices()
    onServersChanged: {
        if (root.servers.length < 2 && root.popup?.visible)
            root.popup.close();
    }
    onActivated: index => {
        root.application.serverSelection = root.valueAt(index);
        root.currentIndex = Qt.binding(() => root.selectionIndex);
    }

    Timer {
        interval: 30000
        repeat: true
        triggeredOnStart: true
        running: root.popup.visible
        onTriggered: root.application?.checkServerAvailability()
    }

    contentItem: OptionRow {
        title: root.displayText
        flagSource: root.selection.regionFlag ?? ""
        stateName: root.selection.state ?? ""
        latencyMs: root.selection.latencyMs ?? -1
        titleColor: Theme.textStrong
        titleFontSize: root.font.pixelSize
    }

    delegate: ItemDelegate {
        id: option

        required property var modelData
        required property int index
        readonly property var server: root.optionStatus(option.modelData.id)
        readonly property string statusText: root.statusDescription(option.server.state ?? "", option.server.latencyMs ?? -1)

        width: root.popup.availableWidth
        height: Theme.controlHeightCompact
        horizontalPadding: Theme.space12
        verticalPadding: 0
        highlighted: root.highlightedIndex === option.index
        hoverEnabled: true
        Accessible.name: option.modelData.label
        Accessible.description: option.statusText

        Loader {
            active: option.hovered && option.statusText !== ""
            sourceComponent: PlainToolTip {
                parent: option
                delay: 600
                visible: true
                text: option.statusText
            }
        }

        HoverHandler { cursorShape: Qt.PointingHandCursor }

        contentItem: OptionRow {
            title: option.modelData.label
            flagSource: option.server.regionFlag ?? ""
            stateName: option.server.state ?? ""
            latencyMs: option.server.latencyMs ?? -1
            titleColor: Theme.textNormal
            titleFontSize: Theme.fontBody
        }

        background: Rectangle {
            color: option.highlighted ? Theme.bgSelected : "transparent"
            radius: Theme.radiusControl
        }
    }

    function updateChoices() {
        // Status updates should preserve keyboard navigation and the open popup's scroll position.
        const next = root.localizedChoices;
        if (next.length !== root.choices.length
            || next.some((entry, index) => entry.id !== root.choices[index].id || entry.label !== root.choices[index].label))
            root.choices = next;
    }

    function optionStatus(id) {
        return id === "auto" ? {state: root.automaticState} : (root.servers.find(server => server.id === id) ?? {});
    }

    function formattedLatency(latencyMs: int): string {
        return qsTr("%1 ms").arg(latencyMs);
    }

    function statusDescription(stateName: string, latencyMs: int): string {
        switch (stateName) {
        case "checking":
            return qsTr("Checking…");
        case "available":
            return latencyMs >= 0 ? qsTr("Available. API responds in %1 on average.").arg(root.formattedLatency(latencyMs)) : qsTr("Available");
        case "unreachable":
            return qsTr("Unreachable");
        default:
            return "";
        }
    }

    TextMetrics {
        id: pingMetrics
        font.pixelSize: Theme.fontSm
        text: root.formattedLatency(8888)
    }

    component OptionRow: Item {
        id: row

        required property string title
        required property string flagSource
        required property string stateName
        required property int latencyMs
        required property color titleColor
        required property int titleFontSize

        implicitHeight: Math.max(label.implicitHeight, status.height)

        Text {
            id: label
            anchors {
                left: parent.left
                right: ping.visible ? ping.left : status.left
                rightMargin: Theme.space8 + (flag.visible ? flag.width + Theme.space4 : 0)
                verticalCenter: parent.verticalCenter
            }
            text: row.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: row.titleColor
            font.pixelSize: row.titleFontSize
        }

        Text {
            id: ping
            anchors {
                right: status.left
                rightMargin: Theme.space8
                baseline: label.baseline
            }
            width: Math.ceil(pingMetrics.advanceWidth)
            horizontalAlignment: Text.AlignRight
            visible: row.stateName === "available" && row.latencyMs >= 0
            text: visible ? root.formattedLatency(row.latencyMs) : ""
            textFormat: Text.PlainText
            elide: Text.ElideLeft
            color: Theme.textMuted
            font: pingMetrics.font
            Accessible.ignored: true
        }

        Item {
            id: status
            width: Theme.space16
            height: width
            anchors {
                right: parent.right
                verticalCenter: parent.verticalCenter
            }

            BusyIndicator {
                anchors.fill: parent
                visible: row.stateName === "checking"
                running: visible && (Window.window === null
                    || (Window.window.visible && Window.window.visibility !== Window.Minimized))
                padding: 0
                palette.dark: Theme.textMuted
                Accessible.ignored: true
            }

            IconBox {
                anchors.centerIn: parent
                visible: row.stateName === "available" || row.stateName === "unreachable"
                source: !visible ? "" : row.stateName === "available" ? "qrc:/icons/check.svg" : "qrc:/icons/x.svg"
                color: row.stateName === "available" ? Theme.green : Theme.dangerText
                size: Theme.space16
            }
        }

        Image {
            id: flag
            x: label.x + Math.min(label.contentWidth, label.width) + Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            width: Theme.space16
            height: width
            source: row.flagSource
            visible: row.flagSource !== ""
            fillMode: Image.PreserveAspectFit
            Accessible.ignored: true
        }
    }
}
