pragma ComponentBehavior: Bound
import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "UiResponsiveness"

    readonly property QtObject messages: session.messages

    function buildMockMessages(count: int): var {
        const rows = [];
        for (let i = 0; i < count; ++i) {
            const id = count - i;
            rows.push({
                id: id,
                authorId: (i % 6) + 1,
                displayName: "User " + ((i % 6) + 1),
                html: "Message line " + id + " with plain text payload",
                text: "Message line " + id + " with plain text payload",
                time: "12:00",
                clockTime: "12:00",
                day: i === count - 1 ? "Today" : "",
                grouped: (i % 3) !== 0,
                mine: (i % 6) === 0,
                canEdit: (i % 6) === 0,
                canDelete: (i % 6) === 0
            });
        }
        return rows;
    }

    function buildMockMembers(count: int, onlineTick: int): var {
        const rows = [];
        for (let i = 0; i < count; ++i) {
            const online = ((i + onlineTick) % 2) === 0;
            rows.push({
                id: i + 1,
                displayName: "Member " + (i + 1),
                username: "member" + (i + 1),
                avatarUrl: "",
                isYou: false,
                status: online ? "online" : "offline",
                section: online ? "Online" : "Offline",
                inVoice: false,
                channelId: -1,
                channelName: "",
                serverTag: "",
                serverTagIcon: "",
                serverTagColor: "",
                serverTagServerName: ""
            });
        }
        return rows;
    }

    Component {
        id: selectableLabelFixture

        SelectableLabel {
            width: 140
            height: 24
            text: "Alice"
            textFormat: Text.PlainText
            activateImmediately: true
        }
    }

    Component {
        id: buttonFixture

        DiscordButton {
            width: 120
            height: 36
            text: "Send"
        }
    }

    SignalSpy {
        id: participantsResetSpy
    }

    SignalSpy {
        id: membersResetSpy
    }

    function test_chat_scene_graph_budget() {
        messages.place = App.Messages.Place.Channel;
        messages.channelId = 10;
        messages.title = "general";
        messages.fillMessages(buildMockMessages(150));

        const view = load("ChatView", {
            width: 900,
            height: 640,
            windowActive: true
        }, testCase.Window.contentItem);
        try {
            const list = child(view, "messageList");
            tryVerify(() => list.count === 150);
            tryVerify(() => list.itemAtIndex(0) !== null);
            verify(waitForRendering(view));

            const initialAudit = uiTestHarness.auditSceneGraph(view);
            verify(initialAudit.totalItems > 0, "expected rendered ChatView items");
            verify(initialAudit.totalItems < 2500,
                "ChatView with 150 messages should virtualize delegates, got totalItems=" + initialAudit.totalItems);
            verify(initialAudit.activeLayerFbos <= 60,
                "activeLayerFbos must remain bounded (O(visible), not O(150)), got " + initialAudit.activeLayerFbos);
            verify(initialAudit.activeClipItems <= 140,
                "activeClipItems must remain bounded, got " + initialAudit.activeClipItems);

            uiTestHarness.startEventCpuWatch();
            for (let idx = 20; idx <= 120; idx += 25) {
                list.positionViewAtIndex(idx, ListView.Center);
                verify(waitForRendering(view));
            }
            const cpuStats = uiTestHarness.stopEventCpuWatch();
            verify(cpuStats.eventCount > 0, "expected GUI events during scroll");
            verify(cpuStats.maxEventCpuMs < 250,
                "single UI event CPU spike exceeded budget: " + cpuStats.maxEventCpuMs.toFixed(2)
                + "ms on " + cpuStats.worstObjectName + " (" + cpuStats.worstEventType + ")");

            // Mid-list holds viewport + 2x cacheBuffer + reuse pool (vs 1x cacheBuffer at index 0),
            // which must stay well below an unvirtualized 150-row tree (~9000 items).
            const afterScrollAudit = uiTestHarness.auditSceneGraph(view);
            verify(afterScrollAudit.totalItems < 4500,
                "ChatView item count exceeded virtualized mid-list budget: totalItems=" + afterScrollAudit.totalItems);

            // A second scroll pass across the same interior range must recycle delegates without leaking.
            const secondPassIndices = [95, 70, 45, 70, 95, 120];
            for (let i = 0; i < secondPassIndices.length; ++i) {
                list.positionViewAtIndex(secondPassIndices[i], ListView.Center);
                verify(waitForRendering(view));
            }
            const secondScrollAudit = uiTestHarness.auditSceneGraph(view);
            verify(secondScrollAudit.totalItems < 4500,
                "ChatView item count exceeded virtualized budget on second scroll pass: totalItems="
                + secondScrollAudit.totalItems);
            verify(secondScrollAudit.totalItems <= afterScrollAudit.totalItems + 200,
                "ChatView leaked delegates across repeated scrolling (firstPass=" + afterScrollAudit.totalItems
                + ", secondPass=" + secondScrollAudit.totalItems + ")");
        } finally {
            view.destroy();
        }
    }

    function test_idle_quiescence() {
        const previousAppearance = Theme.appearance;
        Theme.appearance = Object.assign({}, previousAppearance, { reducedMotion: true });
        messages.place = App.Messages.Place.Channel;
        messages.channelId = 11;
        messages.title = "announcements";
        messages.composer = App.Messages.Composer.ReadOnly;
        messages.fillMessages(buildMockMessages(8));

        const view = load("ChatView", {
            width: 800,
            height: 540,
            windowActive: true
        }, testCase.Window.contentItem);
        try {
            const list = child(view, "messageList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            verify(waitForRendering(view));
            // Allow one-shot settle/focus callbacks to drain before checking idle swaps.
            wait(50);

            uiTestHarness.startFrameCounter(testCase.Window.window);
            wait(120);
            compare(uiTestHarness.frameSwapCount(), 0,
                "idle settled view with reducedMotion must produce 0 frame swaps");
        } finally {
            view.destroy();
            Theme.appearance = previousAppearance;
        }
    }

    function test_click_immediate_feedback() {
        const label = createTemporaryObject(selectableLabelFixture, testCase.Window.contentItem);
        verify(label !== null);
        let activations = 0;
        label.activated.connect(() => { activations += 1; });

        const button = createTemporaryObject(buttonFixture, testCase.Window.contentItem, { y: 48 });
        verify(button !== null);
        let clicks = 0;
        button.clicked.connect(() => { clicks += 1; });

        verify(waitForRendering(label));

        // SelectableLabel with activateImmediately must fire synchronously on tap without waiting 300ms.
        mouseClick(label, label.width / 2, label.height / 2);
        compare(activations, 1, "SelectableLabel must activate immediately without double-click delay");

        // DiscordButton must reflect pressed state immediately on mousePress and click on mouseRelease.
        mousePress(button, button.width / 2, button.height / 2);
        compare(button.down, true, "DiscordButton must enter down state immediately on press");
        mouseRelease(button, button.width / 2, button.height / 2);
        compare(button.down, false);
        compare(clicks, 1);
    }

    function test_speaking_and_directory_burst_no_reset() {
        const peers = [];
        for (let i = 1; i <= 12; ++i)
            peers.push({ key: "peer-" + i, label: "Peer " + i });
        const activeCall = connectedCall(peers, []);
        directory.members = buildMockMembers(24, 0);

        participantsResetSpy.target = activeCall.participants;
        participantsResetSpy.signalName = "modelReset";
        participantsResetSpy.clear();

        membersResetSpy.target = directory.memberModel;
        membersResetSpy.signalName = "modelReset";
        membersResetSpy.clear();

        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 260,
            height: 480
        }, testCase.Window.contentItem);
        try {
            verify(waitForRendering(panel));
            const beforeAudit = uiTestHarness.auditSceneGraph(panel);

            for (let step = 0; step < 20; ++step) {
                const speaker = "peer-" + ((step % 12) + 1);
                activeCall.setSpeaking([speaker]);
                activeCall.setSpeaking([]);
            }

            for (let step = 1; step <= 10; ++step)
                directory.members = buildMockMembers(24, step);

            verify(waitForRendering(panel));
            compare(participantsResetSpy.count, 0,
                "speaking burst must update roles incrementally without modelReset");
            compare(membersResetSpy.count, 0,
                "directory member updates must diff incrementally without modelReset");

            const afterAudit = uiTestHarness.auditSceneGraph(panel);
            verify(afterAudit.totalItems < 600,
                "directory burst must keep ServerMembersPanel virtualized (before=" + beforeAudit.totalItems
                + ", after=" + afterAudit.totalItems + ")");

            // A second identical burst must stay flat (steady-state pool, zero delegate leak).
            for (let step = 11; step <= 20; ++step)
                directory.members = buildMockMembers(24, step);
            verify(waitForRendering(panel));
            compare(membersResetSpy.count, 0,
                "repeated directory updates must diff incrementally without modelReset");
            const secondAudit = uiTestHarness.auditSceneGraph(panel);
            verify(secondAudit.totalItems <= afterAudit.totalItems + 20,
                "repeated burst updates must not leak QQuickItems (after=" + afterAudit.totalItems
                + ", second=" + secondAudit.totalItems + ")");
        } finally {
            participantsResetSpy.target = null;
            membersResetSpy.target = null;
            panel.destroy();
        }
    }
}
