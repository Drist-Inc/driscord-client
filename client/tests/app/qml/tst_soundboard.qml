import QtQuick
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "Soundboard"

    function prepare() {
        const board = session.soundboard;
        board.sounds = [
            { id: 7, name: "Airhorn", duration: 1.2 },
            { id: 8, name: "<b>Long user-controlled sound name</b>", duration: 4.9 },
            { id: 9, name: "Applause", duration: 3.2 }
        ];
        board.canPlay = true;
        board.canManage = true;
        board.busy = false;
        board.error = "";
        board.volume = 1;
        board.played = 0;
        board.previewed = 0;
        board.removed = 0;
        const popup = load("SoundboardPopup", { soundboard: board });
        popup.open();
        tryCompare(popup, "opened", true);
        return popup;
    }

    function test_previewAndChannelPlaybackAreSeparate() {
        const popup = prepare();
        mouseClick(child(popup, "soundboardPreview_7"));
        compare(session.soundboard.previewed, 7);
        compare(session.soundboard.played, 0);
        mouseClick(child(popup, "soundboardPlay_7"));
        compare(session.soundboard.played, 7);
        session.soundboard.canPlay = false;
        tryCompare(child(popup, "soundboardPlay_7"), "enabled", false);
        compare(child(popup, "soundboardPreview_7").enabled, true);
    }

    function test_searchAndManagement() {
        const popup = prepare();
        const search = child(popup, "soundboardSearch");
        search.text = "appl";
        tryVerify(() => visualChild(popup, "soundboardPlay_9") !== null);
        tryVerify(() => visualChild(popup, "soundboardPlay_7") === null);
        search.clear();
        tryVerify(() => visualChild(popup, "soundboardDelete_7") !== null);
        waitForRendering(popup.contentItem);
        mouseClick(child(popup, "soundboardDelete_7"));
        const dialog = child(popup, "soundboardDeleteDialog");
        tryCompare(dialog, "opened", true);
        compare(session.soundboard.removed, 0);
        dialog.accept();
        compare(session.soundboard.removed, 7);
        session.soundboard.canManage = false;
        tryCompare(child(popup, "soundboardAddButton"), "visible", false);
        tryCompare(child(popup, "soundboardDelete_7"), "visible", false);
    }

    function test_layout_data() {
        return [
            { tag: "desktop", width: 1100, height: 700 },
            { tag: "compact", width: 360, height: 540 }
        ];
    }
    function test_layout(data) {
        testCase.Window.window.width = data.width;
        testCase.Window.window.height = data.height;
        testCase.width = data.width;
        testCase.height = data.height;
        const popup = prepare();
        verify(popup.width <= data.width);
        verify(popup.height <= data.height);
        verify(child(popup, "soundboardVolume").width > 60);
        const button = child(popup, "soundboardPlay_8");
        verify(button.width > 60);
        const labels = button.contentItem.children;
        let plain = false;
        for (const label of labels)
            if (label.text === "<b>Long user-controlled sound name</b>") {
                compare(label.textFormat, Text.PlainText);
                plain = true;
            }
        verify(plain);
        const captures = uiTestHarness.captureDirectory();
        if (captures) {
            waitForRendering(popup.contentItem);
            grabImage(testCase.Window.contentItem).save(captures + "/driscord-soundboard-" + data.tag + ".png");
        }
        testCase.width = 1100;
        testCase.height = 700;
        testCase.Window.window.width = 1100;
        testCase.Window.window.height = 700;
    }

    function test_gallery() {
        testCase.Window.window.width = 1280;
        testCase.Window.window.height = 800;
        testCase.width = 1280;
        testCase.height = 800;
        languageSettings.language = "ru";
        directory.servers = [{ id: 1, name: "Driscord" }];
        directory.selectedServerId = 1;
        directory.selectedServerName = "Driscord";
        directory.voiceChannels = [{ id: 10, name: "Общение" }];
        directory.selectedChannelId = 10;
        connectedCall([{ key: "u:7", label: "Борис" }, { key: "u:8", label: "Катя" }]);
        const board = session.soundboard;
        board.sounds = [
            { id: 7, name: "Аплодисменты", duration: 2 },
            { id: 8, name: "Барабанная дробь", duration: 3 },
            { id: 9, name: "Воздушный горн", duration: 1 },
            { id: 10, name: "Победа", duration: 2 },
            { id: 11, name: "Сверчки", duration: 4 },
            { id: 12, name: "Вот это поворот", duration: 2 }
        ];
        board.canPlay = true;
        board.canManage = true;
        board.busy = false;
        board.error = "";
        board.volume = 0.65;
        const screen = load("MainScreen", { session: session, width: 1280, height: 800, mobile: false, membersOpen: false }, testCase.Window.contentItem);
        const captures = uiTestHarness.captureDirectory();
        const capture = name => {
            waitForRendering(testCase.Window.contentItem);
            if (!captures)
                return;
            wait(250);
            waitForRendering(testCase.Window.contentItem);
            grabImage(testCase.Window.contentItem).save(captures + "/driscord-soundboard-" + name + ".png");
        };
        const entry = child(screen, "soundboardButton");
        tryCompare(entry, "visible", true);
        entry.forceActiveFocus(Qt.TabFocusReason);
        mouseMove(entry, entry.width / 2, entry.height / 2);
        capture("01-entry-desktop");
        mouseClick(entry);
        const popup = child(screen, "soundboardPopup");
        tryCompare(popup, "opened", true);
        mouseMove(testCase.Window.contentItem, 1200, 40);
        capture("02-library");
        const preview = child(popup, "soundboardPreview_7");
        preview.forceActiveFocus(Qt.TabFocusReason);
        mouseMove(preview, preview.width / 2, preview.height / 2);
        capture("03-preview");
        mouseMove(testCase.Window.contentItem, 1200, 40);
        mouseClick(child(popup, "soundboardAddButton"));
        const upload = child(popup, "soundboardUploadDialog");
        tryCompare(upload, "opened", true);
        child(upload, "soundboardUploadName").text = "Барабанная дробь";
        upload.file = "file:///tmp/drum-roll.wav";
        capture("04-upload");
        upload.close();
        tryCompare(upload, "visible", false);
        mouseClick(child(popup, "soundboardDelete_7"));
        const deletion = child(popup, "soundboardDeleteDialog");
        tryCompare(deletion, "opened", true);
        capture("05-delete");
        deletion.close();
        tryCompare(deletion, "visible", false);
        const search = child(popup, "soundboardSearch");
        search.text = "горн";
        capture("06-search");
        search.text = "несуществующий звук";
        capture("07-no-results");
        search.clear();
        board.canManage = false;
        capture("08-member");
        board.canPlay = false;
        capture("09-cannot-speak");
        board.canPlay = true;
        board.canManage = true;
        board.sounds = [];
        capture("10-empty");
        board.busy = true;
        capture("11-loading");
        board.busy = false;
        board.error = "Не удалось обновить саундпад. Попробуйте ещё раз.";
        capture("12-error");
        popup.close();
        tryCompare(popup, "visible", false);
        screen.mobile = true;
        screen.width = 390;
        screen.height = 844;
        testCase.width = 390;
        testCase.height = 844;
        testCase.Window.window.width = 390;
        testCase.Window.window.height = 844;
        const compactEntry = child(screen, "callSoundboardButton");
        tryCompare(compactEntry, "visible", true);
        compactEntry.forceActiveFocus(Qt.TabFocusReason);
        capture("13-entry-compact");
        waitForRendering(testCase.Window.contentItem);
        mouseClick(compactEntry);
        const compactPopup = child(compactEntry.parent.parent, "callSoundboardPopup");
        tryCompare(compactPopup, "opened", true);
        board.error = "";
        board.canManage = false;
        board.sounds = [{ id: 7, name: "Аплодисменты", duration: 2 }, { id: 8, name: "Барабанная дробь", duration: 3 }];
        capture("14-library-compact");
        languageSettings.language = "en";
        testCase.Window.window.width = 1100;
        testCase.Window.window.height = 700;
        testCase.width = 1100;
        testCase.height = 700;
    }
}
