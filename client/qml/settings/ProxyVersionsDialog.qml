pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root
    required property App.ProxyVersions manager
    readonly property bool busy: !!manager?.downloading

    objectName: "proxyVersionsDialog"
    title: qsTr("sing-box versions")
    preferredWidth: Theme.dp(456)
    constrainHeightToOverlay: true
    acceptText: qsTr("Close")

    DiscordDialog {
        id: confirmDelete
        property string version: ""
        objectName: "removeProxyVersionDialog"
        preferredWidth: Theme.dp(392)
        title: qsTr("Delete sing-box %1?").arg(version)
        acceptText: qsTr("Delete")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptEnabled: !root.busy && root.manager?.current !== version
        contentItem: Text {
            textFormat: Text.PlainText
            font.pixelSize: Theme.fontBody
            color: Theme.textNormal
            wrapMode: Text.Wrap
            text: qsTr("You can download this version again later.")
        }
        onAccepted: root.manager.remove(version)
    }

    contentItem: ScrollView {
        id: scroll
        clip: true
        contentWidth: availableWidth
        contentHeight: form.implicitHeight
        implicitHeight: contentHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: form
            width: scroll.availableWidth
            spacing: Theme.space8
            Text {
                Layout.fillWidth: true
                Layout.bottomMargin: Theme.space4
                textFormat: Text.PlainText
                text: qsTr("Choose a version for new proxy connections. Switching versions keeps your previous downloads.")
                font.pixelSize: Theme.fontBody
                color: Theme.textNormal
                wrapMode: Text.Wrap
            }
            Repeater {
                model: root.manager?.versions ?? []
                delegate: Rectangle {
                    id: row
                    required property var modelData
                    readonly property string version: modelData.version
                    readonly property bool current: root.manager?.current === version
                    readonly property bool pending: root.manager?.downloading === version
                    readonly property int progress: root.manager?.progress ?? -1

                    Layout.fillWidth: true
                    implicitHeight: controls.implicitHeight + Theme.space16
                    color: current ? Theme.bgSelected : Theme.bgTertiary
                    radius: Theme.cornerRadius(Theme.radiusControl)
                    RowLayout {
                        id: controls
                        anchors {
                            fill: parent
                            margins: Theme.space8
                        }
                        spacing: Theme.space8

                        ProxyRadio {
                            objectName: "proxyVersionSelect-" + row.version
                            checked: row.current
                            enabled: row.modelData.installed && !root.busy
                            text: row.version
                            onClicked: root.manager.select(row.version)
                        }
                        Text {
                            objectName: "proxyVersionState-" + row.version
                            textFormat: Text.PlainText
                            text: {
                                if (row.pending && row.progress >= 100)
                                    return qsTr("Installing…");
                                if (row.pending)
                                    return row.progress < 0 ? qsTr("Downloading…") : qsTr("%1%").arg(row.progress);
                                if (row.modelData.bundled)
                                    return qsTr("Bundled");
                                if (row.current)
                                    return qsTr("Selected");
                                return row.modelData.installed ? qsTr("Installed") : qsTr("Not installed");
                            }
                            color: Theme.withContrast(row.current ? Theme.link : Theme.textMuted, row.color)
                            font.pixelSize: Theme.fontBody
                        }
                        IconButton {
                            id: actionButton
                            objectName: "proxyVersionAction-" + row.version
                            visible: !row.modelData.bundled && !row.current && !(row.pending && row.progress >= 100)
                            enabled: row.pending || !root.busy
                            icon.source: row.pending ? "qrc:/icons/x.svg"
                                : row.modelData.installed ? "qrc:/icons/trash.svg" : "qrc:/icons/download.svg"
                            iconColor: row.modelData.installed ? Theme.dangerText : Theme.textNormal
                            Accessible.name: row.pending ? qsTr("Cancel download")
                                : row.modelData.installed ? qsTr("Delete") : qsTr("Download")
                            Loader {
                                active: actionButton.hovered
                                sourceComponent: PlainToolTip {
                                    parent: actionButton
                                    visible: true
                                    text: actionButton.Accessible.name
                                }
                            }
                            onClicked: {
                                if (row.pending) {
                                    root.manager.cancel();
                                } else if (row.modelData.installed) {
                                    confirmDelete.version = row.version;
                                    confirmDelete.open();
                                } else {
                                    root.manager.download(row.version);
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: row.pending && row.progress > 0
                        anchors.bottom: parent.bottom
                        width: parent.width * Math.max(0, row.progress) / 100
                        height: Theme.space4
                        radius: height / 2
                        color: Theme.brand
                    }
                }
            }
            Text {
                objectName: "proxyVersionsError"
                Layout.fillWidth: true
                visible: text.length > 0
                textFormat: Text.PlainText
                text: root.manager?.error ?? ""
                color: Theme.dangerText
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
            }
        }
    }
}
