import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "SpaceRoomActions"
    property var panel: null
    function cleanup() { if (panel) panel.destroy(); panel = null; }
    function matching(object, name) {
        let found = object.objectName === name ? [object] : [];
        for (const item of object.children ?? []) found = found.concat(matching(item, name));
        return found;
    }
    function fixture() {
        directory.selectServer(1);
        session.configureSpace(true);
        session.spaceSidebarFixture();
        const room = session.spaceScene.voiceRooms.find(item => item.global);
        const started = session.startCall(1, room.voiceChannelId);
        started.spaceChannelId = 12;
        started.spaceRoomId = room.id;
        started.state = App.Call.Connected;
        started.setRow({key: "u:42", label: "You", isYou: true});
        started.setRow({key: "u:7", label: "Bob", streaming: true});
        session.content = App.Session.Content.SpaceChannel;
        directory.memberProfiles = {"7": {id: 7, displayName: "Bob", username: "bob",
            inVoice: true, isYou: false, channelId: -1}};
        panel = load("ContentPanel", {session: session, call: started, width: 1100, height: 700}, Window.contentItem);
        child(panel, "spaceToggleRooms").clicked();
        return started;
    }
    function member() {
        return matching(panel, "spaceRoomMember").find(item => item.key === "u:7");
    }
    function test_speakingKeepsRoomAvatarsAndActivityPreviewAlive() {
        fixture();
        const scene = session.spaceScene;
        const members = scene.members.map(peer => Object.assign({}, peer,
            peer.userId === 7 ? {voice: App.VoiceMode.Active, floor: 0, speaking: false} : {}));
        const occupant = {userId: 7, name: "Bob", avatarUrl: "", voice: App.VoiceMode.Active,
            streaming: true, cellX: 1, cellY: 0, floor: 0};
        session.spaceMembers(members);
        session.spacePresence([occupant], 0, 0);
        const room = scene.voiceRooms.find(item => item.global);
        const editor = child(panel, "serverSpaceLoader").item;
        editor.activitiesAvailable = true;
        editor.channelActivities = {[scene.serverId + ":" + room.voiceChannelId]: [
            {activityId: "room-activity", appId: "sample-app", appName: "Shared activity", participantCount: 2,
                previewVideo: true}
        ]};
        waitForRendering(panel);
        const card = matching(panel, "spaceVoiceRoom").find(item => item.modelData.id === room.id);
        const bob = member();
        const avatar = matching(panel, "spaceMemberAvatar").find(item => item.userId === 7);
        const activity = child(card, "spaceRoomActivity");
        verify(bob && avatar && activity.enabled);
        verify(activity instanceof ActivityChip);
        mouseMove(activity, activity.width / 2, activity.height / 2);
        const preview = child(activity, "channelActivityPreview");
        tryCompare(preview, "visible", true);
        const loader = child(activity, "activityPreviewLoader");
        tryCompare(loader, "active", true);
        tryVerify(() => loader.item !== null);
        const videoPreview = loader.item;
        for (const talking of [true, false, true, false]) {
            session.spaceMembers(members.map(peer => Object.assign({}, peer,
                peer.userId === 7 ? {speaking: talking} : {})));
            session.spacePresence([Object.assign({}, occupant, {speaking: talking})], 0, 0);
            waitForRendering(panel);
            compare(matching(panel, "spaceVoiceRoom").find(item => item.modelData.id === room.id), card);
            compare(member(), bob);
            compare(matching(panel, "spaceMemberAvatar").find(item => item.userId === 7), avatar);
            compare(child(card, "spaceRoomActivity"), activity);
            compare(loader.item, videoPreview);
            compare(bob.speaking, talking);
            compare(avatar.speaking, talking);
            verify(preview.visible, "Voice detection must not close the activity preview");
            verify(loader.active);
        }
    }
    function test_roomCardPreviewOpensTheSharedSpaceViewerAndReleasesPreview() {
        const started = fixture();
        const bob = member();
        verify(bob && bob.streaming && bob.streamPreviewEnabled);
        waitForRendering(panel);
        mouseMove(bob, bob.width / 2, bob.height / 2);
        const loader = child(panel, "spaceRoomStreamPreviewLoader");
        tryCompare(loader, "active", true);
        tryCompare(loader.item, "opened", true);
        compare(loader.item.key, "u:7");
        tryVerify(() => started.streamPreviewCount() > 0);
        mouseClick(child(loader.item, "previewWatchButton"));
        tryCompare(panel, "spaceBroadcastOpen", true);
        compare(started.focusKey, "u:7");
        tryCompare(loader, "active", false);
        tryVerify(() => started.streamPreviewCount() === 0);
        compare(session.content, App.Session.Content.SpaceChannel);
    }
    function test_roomCardPokeUsesTheSharedDialogWithoutAnOrdinaryChannelJoin() {
        fixture();
        const bob = member();
        waitForRendering(panel);
        mouseClick(bob, bob.width / 2, bob.height / 2, Qt.RightButton);
        const menu = child(panel, "participantMenu");
        tryCompare(menu, "opened", true);
        const poke = child(menu, "menuPokeUser");
        verify(poke.visible);
        mouseClick(poke);
        const dialog = child(menu, "pokeDialog");
        tryCompare(dialog, "opened", true);
        child(dialog, "pokeMessage").text = "Hello from the Space";
        mouseClick(child(dialog, "pokeSendButton"));
        compare(session.lastPokedServerId, 1);
        compare(session.lastPokedUserId, 7);
        compare(session.lastPokeMessage, "Hello from the Space");
        session.finishPoke(true);
        tryCompare(dialog, "opened", false);
    }
}
