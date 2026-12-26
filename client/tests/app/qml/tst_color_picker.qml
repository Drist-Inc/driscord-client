import QtQuick
import QtQuick.Window
import QtQuick.Controls.Basic
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "ColorPicker"
    property var currentPicker: null

    Component {
        id: pickerComponent
        ColorPicker {
            x: 20
            y: 20
            width: 440
        }
    }

    Component {
        id: settingsComponent
        ServerSettingsDialog {}
    }

    Component {
        id: mobilePickerWindow
        Window {
            id: viewport
            visible: true
            color: Theme.bgPrimary
            property alias picker: picker
            ColorPicker {
                id: picker
                mobile: true
                x: Theme.space16
                y: Theme.space16
                width: viewport.width - Theme.space32
                color: "#456789"
            }
        }
    }

    SignalSpy {
        id: colorSpy
        signalName: "colorEdited"
    }

    function makePicker(properties) {
        failOnWarning(/ColorSelectionPanel\.qml/);
        testCase.Window.window.requestActivate();
        tryCompare(testCase.Window.window, "active", true);
        const picker = createTemporaryObject(pickerComponent, testCase.Window.contentItem, properties || {});
        verify(picker !== null);
        testCase.currentPicker = picker;
        colorSpy.target = picker;
        colorSpy.clear();
        return picker;
    }

    function openPalette(picker) {
        mouseClick(child(picker, "colorPickerSwatchButton"));
        const palette = child(picker, "colorPickerPalette");
        tryCompare(palette, "opened", true);
        return palette;
    }

    function openCustom(picker) {
        const palette = openPalette(picker);
        mouseClick(child(palette.contentItem, "colorPickerCustomButton"));
        const custom = child(palette.contentItem, "colorPickerCustomPanel");
        tryCompare(custom, "visible", true);
        tryVerify(() => custom.width > 0 && custom.height > 0);
        verify(waitForRendering(custom), "the custom panel renders before pointer interaction");
        return custom;
    }

    function enterCustomHex(custom, value) {
        const field = child(custom, "colorSelectionHexField");
        field.forceActiveFocus();
        keyClick(Qt.Key_A, Qt.ControlModifier);
        for (const character of value)
            keyClick(character);
        return field;
    }

    function cleanup() {
        colorSpy.target = null;
        if (testCase.currentPicker)
            testCase.currentPicker.closePickers();
        testCase.currentPicker = null;
    }

    function checkMobilePopupBounds(palette, viewport) {
        verify(palette.x >= Theme.space8 && palette.y >= Theme.space8);
        verify(palette.x + palette.width <= viewport.width - Theme.space8 + 1);
        verify(palette.y + palette.height <= viewport.height - Theme.space8 + 1);
    }

    function scrollPaletteToBottom(palette) {
        const scroll = palette.contentItem;
        if (scroll.contentHeight > scroll.height)
            scroll.contentY = scroll.contentHeight - scroll.height;
        waitForRendering(scroll);
    }

    function test_mobilePaletteAndCustomFitRealWindows_data() {
        return [{ tag: "320", viewportWidth: 320, viewportHeight: 480 },
                { tag: "360", viewportWidth: 360, viewportHeight: 480 },
                { tag: "landscape", viewportWidth: 640, viewportHeight: 240 },
                { tag: "short", viewportWidth: 320, viewportHeight: 200 }];
    }

    function test_mobilePaletteAndCustomFitRealWindows(data) {
        failOnWarning(/.*(Binding loop|Polish loop|TypeError|ReferenceError).*/);
        const viewport = createTemporaryObject(mobilePickerWindow, null, {
            width: data.viewportWidth, height: data.viewportHeight
        });
        verify(viewport !== null);
        try {
            viewport.requestActivate();
            tryCompare(viewport, "active", true);
            const picker = viewport.picker;
            testCase.currentPicker = picker;
            const palette = openPalette(picker);
            waitForRendering(palette.contentItem);
            checkMobilePopupBounds(palette, viewport);
            for (let index = 0; index < Theme.avatarPalette.length; ++index) {
                const swatch = child(palette.contentItem, "colorPickerPreset_" + index);
                verify(swatch.width >= Theme.controlHeight);
                const point = swatch.mapToItem(palette.contentItem, 0, 0);
                verify(point.x >= 0 && point.x + swatch.width <= palette.contentItem.width + 1);
            }
            scrollPaletteToBottom(palette);
            mouseClick(child(palette.contentItem, "colorPickerCustomButton"));
            const custom = child(palette.contentItem, "colorPickerCustomPanel");
            tryCompare(custom, "visible", true);
            waitForRendering(palette.contentItem);
            checkMobilePopupBounds(palette, viewport);
            verify(child(custom, "colorSelectionPlane").height >= Theme.controlHeight);
            child(custom, "colorSelectionHexField").text = "#12AB34";
            const scroll = palette.contentItem;
            if (scroll.contentHeight > scroll.height) {
                scroll.contentY = 0;
                mouseDrag(scroll, scroll.width - Theme.space4, scroll.height - Theme.space16, 0, -80);
                tryVerify(() => scroll.contentY > 0);
            }
            scrollPaletteToBottom(palette);
            const apply = child(custom, "colorSelectionApplyButton");
            const point = apply.mapToItem(scroll, 0, 0);
            verify(point.x >= 0 && point.x + apply.width <= scroll.width + 1);
            verify(point.y >= 0 && point.y + apply.height <= scroll.height + 1);
            mouseClick(apply);
            tryCompare(palette, "opened", false);
            compare(picker.color, "#12AB34");
        } finally {
            viewport.close();
            testCase.Window.window.requestActivate();
        }
    }

    function test_mobileCustomKeepsDraftAcrossViewportRotation() {
        const viewport = createTemporaryObject(mobilePickerWindow, null, { width: 360, height: 480 });
        verify(viewport !== null);
        try {
            viewport.requestActivate();
            tryCompare(viewport, "active", true);
            const picker = viewport.picker;
            testCase.currentPicker = picker;
            const palette = openPalette(picker);
            waitForRendering(palette.contentItem);
            mouseClick(child(palette.contentItem, "colorPickerCustomButton"));
            const custom = child(palette.contentItem, "colorPickerCustomPanel");
            tryCompare(custom, "visible", true);
            const hex = child(custom, "colorSelectionHexField");
            hex.text = "#12AB34";
            viewport.width = 640;
            viewport.height = 240;
            tryVerify(() => palette.width <= viewport.width - Theme.space16
                && palette.height <= viewport.height - Theme.space16);
            checkMobilePopupBounds(palette, viewport);
            waitForRendering(palette.contentItem);
            compare(palette.opened, true);
            compare(hex.text, "#12AB34");
            compare(picker.color, "#456789");
            scrollPaletteToBottom(palette);
            const apply = child(custom, "colorSelectionApplyButton");
            const point = apply.mapToItem(palette.contentItem, 0, 0);
            verify(point.y >= 0 && point.y + apply.height <= palette.contentItem.height + 1,
                "Apply remains inside the scroll viewport after rotation");
            verify(apply.enabled);
            mouseClick(apply);
            tryCompare(palette, "opened", false);
            compare(picker.color, "#12AB34");
        } finally {
            viewport.close();
            testCase.Window.window.requestActivate();
        }
    }

    function test_paletteSupportsKeyboardAndCommitsRgb() {
        const picker = makePicker();
        const palette = openPalette(picker);
        tryCompare(child(palette.contentItem, "colorPickerPreset_0"), "activeFocus", true);
        keyClick(Qt.Key_Right);
        tryCompare(child(palette.contentItem, "colorPickerPreset_1"), "activeFocus", true);
        keyClick(Qt.Key_Return);
        compare(picker.color, Theme.avatarPalette[1].toUpperCase());
        compare(picker.valid, true);
        tryCompare(palette, "opened", false);
        compare(colorSpy.count, 1);
        compare(colorSpy.signalArguments[0][0], picker.color);
    }

    function test_paletteStartsAtCurrentColorAndSeparatesSelectionFromFocus() {
        const picker = makePicker({color: Theme.avatarPalette[1].toUpperCase()});
        const palette = openPalette(picker);
        const current = child(palette.contentItem, "colorPickerPreset_1");
        const next = child(palette.contentItem, "colorPickerPreset_2");
        tryCompare(current, "activeFocus", true);
        verify(child(current, "colorPickerSelectionIndicator").visible);
        verify(!child(next, "colorPickerSelectionIndicator").visible);
        keyClick(Qt.Key_Right);
        tryCompare(next, "activeFocus", true);
        compare(current.background.border.width, 0);
        verify(child(current, "colorPickerSelectionIndicator").visible);
        verify(!child(next, "colorPickerSelectionIndicator").visible);
        keyClick(Qt.Key_Return);
        tryCompare(palette, "visible", false);
        compare(picker.color, Theme.avatarPalette[2].toUpperCase());
        openPalette(picker);
        tryCompare(next, "activeFocus", true);
        verify(child(next, "colorPickerSelectionIndicator").visible);
    }

    function test_hexTypingValidatesAndDefaultClears() {
        const picker = makePicker({
            fieldObjectName: "customHexField"
        });
        const hex = child(picker, "customHexField");
        compare(picker.valid, true);
        hex.forceActiveFocus();
        for (const character of "#a1B2c3")
            keyClick(character);
        compare(picker.color, "#a1B2c3");
        compare(picker.valid, true);
        verify(colorSpy.count > 0, "typing emits a user edit");
        hex.text = "#abc";
        compare(picker.valid, false);
        hex.text = "red";
        compare(picker.valid, false);
        hex.text = "#A1B2C3";
        compare(picker.valid, true);
        colorSpy.clear();
        mouseClick(child(picker, "colorPickerDefaultButton"));
        compare(picker.color, "");
        compare(picker.valid, true);
        compare(colorSpy.count, 1);
        compare(colorSpy.signalArguments[0][0], "");
        compare(child(picker, "colorPickerDefaultButton").enabled, false);
    }

    function test_disabledControlsAndPermissionRevocationKeepDraft() {
        const picker = makePicker({
            color: "#12AB34",
            editable: false
        });
        compare(child(picker, "colorPickerSwatchButton").enabled, false);
        compare(child(picker, "colorPickerHexField").enabled, false);
        compare(child(picker, "colorPickerDefaultButton").enabled, false);
        mouseClick(child(picker, "colorPickerSwatchButton"));
        compare(child(picker, "colorPickerPalette").visible, false);
        mouseClick(child(picker, "colorPickerDefaultButton"));
        compare(picker.color, "#12AB34");
        compare(colorSpy.count, 0);
        picker.editable = true;
        const palette = openPalette(picker);
        picker.editable = false;
        tryCompare(palette, "opened", false);
        compare(picker.color, "#12AB34");
        compare(colorSpy.count, 0);
    }

    function test_customCancelKeepsDraftAndAcceptCommitsFullRgb() {
        const picker = makePicker({
            color: "#456789"
        });
        let custom = openCustom(picker);
        const palette = child(picker, "colorPickerPalette");
        enterCustomHex(custom, "#12AB34");
        compare(custom.selectedHex, "#12AB34");
        verify(Qt.colorEqual(child(custom, "colorSelectionPreview").color, "#12AB34"));
        verify(Qt.colorEqual(child(custom, "colorSelectionInitialPreview").color, "#456789"));
        compare(picker.color, "#456789", "preview does not change the role draft");
        mouseClick(child(custom, "colorSelectionCancelButton"));
        tryCompare(palette, "opened", false);
        tryCompare(palette, "visible", false);
        compare(picker.color, "#456789");
        compare(colorSpy.count, 0);
        custom = openCustom(picker);
        compare(custom.selectedHex, "#456789", "reopening discards the canceled selection");
        enterCustomHex(custom, "#12AB34");
        mouseClick(child(custom, "colorSelectionApplyButton"));
        tryCompare(palette, "opened", false);
        compare(picker.color, "#12AB34");
        compare(colorSpy.count, 1);
        compare(colorSpy.signalArguments[0][0], "#12AB34");
    }

    function test_customResultCannotOverwriteChangedDraftOrRevokedRights() {
        const picker = makePicker({
            color: "#456789"
        });
        let custom = openCustom(picker);
        const palette = child(picker, "colorPickerPalette");
        enterCustomHex(custom, "#12AB34");
        picker.color = "#AB1234";
        mouseClick(child(custom, "colorSelectionApplyButton"));
        tryCompare(palette, "opened", false);
        compare(picker.color, "#AB1234");
        compare(colorSpy.count, 0);
        custom = openCustom(picker);
        enterCustomHex(custom, "#1234AB");
        picker.editable = false;
        tryCompare(palette, "opened", false);
        compare(picker.color, "#AB1234");
        compare(colorSpy.count, 0);
    }

    function test_customInvalidHexCannotApplyWithButtonOrEnter() {
        const picker = makePicker({
            color: "#456789"
        });
        const custom = openCustom(picker);
        const palette = child(picker, "colorPickerPalette");
        const field = enterCustomHex(custom, "#12AB");
        compare(custom.valid, false);
        compare(child(custom, "colorSelectionApplyButton").enabled, false);
        verify(Qt.colorEqual(custom.selectedColor, "#456789"), "invalid text keeps the last valid preview");
        const apply = child(custom, "colorSelectionApplyButton");
        const applyPoint = apply.mapToItem(palette.contentItem, apply.width / 2, apply.height / 2);
        verify(applyPoint.x >= 0 && applyPoint.x < palette.contentItem.width && applyPoint.y >= 0 && applyPoint.y < palette.contentItem.height, "disabled Apply is inside the open panel");
        mouseClick(apply);
        compare(palette.opened, true);
        field.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(palette.opened, true);
        compare(picker.color, "#456789");
        compare(colorSpy.count, 0);
        enterCustomHex(custom, "#abcdef");
        compare(field.text, "#ABCDEF");
        compare(custom.valid, true);
        verify(Qt.colorEqual(custom.selectedColor, "#ABCDEF"));
        enterCustomHex(custom, "#ABC");
        compare(custom.valid, false);
        verify(Qt.colorEqual(custom.selectedColor, "#ABCDEF"), "an incomplete edit preserves the updated preview");
        keyClick(Qt.Key_Return);
        compare(palette.opened, true);
        compare(picker.color, "#456789");
        compare(colorSpy.count, 0);
        enterCustomHex(custom, "#abcdef");
        keyClick(Qt.Key_Return);
        tryCompare(palette, "opened", false);
        compare(picker.color, "#ABCDEF");
        compare(colorSpy.count, 1);
    }

    function test_customHueAndSaturationBrightnessAreInteractive() {
        const picker = makePicker({
            color: "#FF0000"
        });
        const custom = openCustom(picker);
        const plane = child(custom, "colorSelectionPlane");
        const hue = child(custom, "colorSelectionHueSlider");
        hue.forceActiveFocus();
        keyClick(Qt.Key_Right);
        verify(custom.hue > 0, "the shared slider changes hue with the keyboard");
        verify(custom.selectedHex !== "#FF0000");
        compare(picker.color, "#FF0000");
        compare(colorSpy.count, 0);
        mouseClick(plane, 0, 0);
        compare(custom.selectedHex, "#FFFFFF", "the top-left corner removes saturation");
        mouseClick(plane, plane.width - 1, plane.height - 1);
        compare(custom.selectedHex, "#000000", "the bottom edge removes brightness");
        keyClick(Qt.Key_Up);
        verify(custom.brightness > 0, "the colour plane supports keyboard adjustment");
        verify(custom.selectedHex !== "#000000");
        compare(picker.color, "#FF0000");
        compare(colorSpy.count, 0);
    }

    function test_customUsesTheSameClampedPopoverAndOutsideOrEscapeCancel() {
        const picker = makePicker({
            color: "#456789",
            x: 640,
            y: 640
        });
        let custom = openCustom(picker);
        const palette = child(picker, "colorPickerPalette");
        compare(palette.popupType, Popup.Item);
        compare(palette.opened, true);
        verify(Qt.colorEqual(palette.background.color, Theme.popup));
        tryVerify(() => palette.x >= Theme.space8 && palette.y >= Theme.space8);
        verify(palette.x + palette.width <= palette.parent.width - Theme.space8);
        verify(palette.y + palette.height <= palette.parent.height - Theme.space8);
        enterCustomHex(custom, "#12AB34");
        keyClick(Qt.Key_Escape);
        tryCompare(palette, "opened", false);
        tryCompare(palette, "visible", false);
        compare(picker.color, "#456789");
        compare(colorSpy.count, 0);
        custom = openCustom(picker);
        enterCustomHex(custom, "#12AB34");
        mouseClick(testCase.Window.contentItem, 1, 1);
        tryCompare(palette, "opened", false);
        compare(picker.color, "#456789");
        compare(colorSpy.count, 0);
    }

    function test_customPaletteReclampsWhenItsContentSizeChanges() {
        const picker = makePicker({
            color: "#456789",
            width: 320,
            x: Math.max(Theme.space8, testCase.Window.contentItem.width - 320 - Theme.space16),
            y: Math.max(Theme.space8, testCase.Window.contentItem.height - Theme.controlHeight - Theme.space16)
        });
        const palette = openPalette(picker);
        waitForPolish(palette.contentItem);
        checkMobilePopupBounds(palette, palette.parent);
        const initialSize = Qt.size(palette.width, palette.height);

        mouseClick(child(palette.contentItem, "colorPickerCustomButton"));
        const custom = child(palette.contentItem, "colorPickerCustomPanel");
        tryCompare(custom, "visible", true);
        waitForPolish(palette.contentItem);
        tryVerify(() => palette.width !== initialSize.width || palette.height !== initialSize.height);
        checkMobilePopupBounds(palette, palette.parent);
        const origin = picker.mapToItem(palette.parent, 0, 0);
        const below = picker.mapToItem(palette.parent, 0, picker.height + Theme.space4);
        fuzzyCompare(palette.x, Math.max(Theme.space8,
            Math.min(origin.x, palette.parent.width - palette.width - Theme.space8)), 1);
        fuzzyCompare(palette.y, Math.max(Theme.space8,
            Math.min(below.y, palette.parent.height - palette.height - Theme.space8)), 1);
    }

    function test_roleEditorKeepsControlsOutsideScrollbarAndReleasesGutter() {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        // A single permission must fit even when platform fonts wrap the description.
        window.width = 1100;
        window.height = 800;
        try {
            verifyRoleEditorGutter();
        } finally {
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function verifyRoleEditorGutter() {
        directory.selectedServerId = 1;
        directory.selectedServerOwnerId = 1;
        directory.selectedServerRolesEnabled = true;
        directory.isSelectedServerOwner = true;
        directory.canManageSelectedRoles = true;
        directory.roles = [
            {
                id: 2,
                name: "Builders",
                color: "#12AB34",
                position: 1,
                hoist: false,
                isEveryone: false,
                permissions: [],
                canEdit: true,
                canDelete: true,
                canMoveUp: false,
                canMoveDown: false
            }
        ];
        const options = [];
        for (let index = 0; index < 16; ++index)
            options.push({
                id: "permission_" + index,
                label: "Permission " + index,
                description: "A longer permission explanation that wraps within the role editor.",
                sourceLabel: "Permission " + index,
                sourceDescription: "A longer permission explanation that wraps within the role editor.",
                translationContext: "Directory",
                channel: true,
                grantable: true
            });
        directory.permissionOptions = options;
        const dialog = createTemporaryObject(settingsComponent, testCase.Window.contentItem, {
            directory: directory,
            avatarTint: avatarTint,
            messages: session.messages,
            languageSettings: languageSettings
        });
        verify(dialog !== null);
        dialog.openRoles();
        tryCompare(dialog, "opened", true);
        const pane = child(dialog, "serverRoleEditorPane");
        const scrollbar = child(dialog, "serverRoleEditorScrollBar");
        const content = child(dialog, "serverRoleEditorContent");
        const picker = child(dialog, "serverRoleColorPicker");
        compare(picker.color, "#12AB34");
        compare(child(picker, "serverRoleColorField").text, "#12AB34");
        tryCompare(scrollbar, "overflowing", true);
        tryVerify(() => content.width > 0 && pane.rightPadding >= scrollbar.width + Theme.space8);
        const scrollbarLeft = scrollbar.mapToItem(pane, 0, 0).x;
        verify(content.mapToItem(pane, content.width, 0).x <= scrollbarLeft - Theme.space8 + 1, "editor content reserves the scrollbar and an 8 px gap");
        const lastSwitch = child(content, "rolePermission_permission_15");
        verify(lastSwitch.mapToItem(pane, lastSwitch.width, 0).x <= scrollbarLeft - Theme.space8 + 1, "permission switches do not sit under the scrollbar");
        directory.permissionOptions = options.slice(0, 1);
        tryCompare(scrollbar, "overflowing", false);
        tryCompare(pane, "rightPadding", 0);
        dialog.close();
        tryCompare(dialog, "opened", false);
    }

    function test_roleColorPaletteAnchorsAfterEditorScroll() {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        window.width = 1100;
        window.height = 700;
        directory.selectedServerId = 1;
        directory.selectedServerOwnerId = 1;
        directory.selectedServerRolesEnabled = true;
        directory.isSelectedServerOwner = true;
        directory.canManageSelectedRoles = true;
        directory.roles = [{
            id: 2,
            name: "Builders",
            color: "#12AB34",
            position: 1,
            hoist: false,
            isEveryone: false,
            permissions: [],
            canEdit: true,
            canDelete: true,
            canMoveUp: false,
            canMoveDown: false
        }];
        const options = [];
        for (let index = 0; index < 24; ++index)
            options.push({
                id: "permission_" + index,
                label: "Permission " + index,
                description: "A longer permission explanation that wraps within the role editor.",
                sourceLabel: "Permission " + index,
                sourceDescription: "A longer permission explanation that wraps within the role editor.",
                translationContext: "Directory",
                channel: true,
                grantable: true
            });
        directory.permissionOptions = options;

        const dialog = createTemporaryObject(settingsComponent, testCase.Window.contentItem, {
            directory: directory,
            avatarTint: avatarTint,
            messages: session.messages,
            languageSettings: languageSettings
        });
        try {
            verify(dialog !== null);
            dialog.openRoles();
            tryCompare(dialog, "opened", true);
            const pane = child(dialog, "serverRoleEditorPane");
            const flickable = pane.contentItem;
            const picker = child(dialog, "serverRoleColorPicker");
            const palette = child(picker, "colorPickerPalette");
            const swatch = child(picker, "colorPickerSwatchButton");
            waitForPolish(pane);
            verify(waitForRendering(pane));
            verify(flickable.contentHeight > flickable.height,
                   "the role editor has enough content to scroll");

            flickable.contentY = Math.min(flickable.originY + flickable.contentHeight - flickable.height,
                                          flickable.originY + Theme.space24 * 3);
            waitForPolish(pane);
            verify(waitForRendering(pane));
            window.height = 620;
            waitForPolish(pane);
            verify(waitForRendering(pane));
            verify(flickable.contentY > flickable.originY,
                   "the role editor has scrolled before the palette opens");
            const pickerY = picker.mapToItem(pane, 0, 0).y;
            verify(pickerY >= 0 && pickerY + picker.height <= pane.height,
                   "the color picker remains visible in the scrolled viewport");

            mouseClick(swatch, swatch.width / 2, swatch.height / 2);
            tryCompare(palette, "opened", true);
            for (const delay of [0, 20, 100]) {
                if (delay > 0)
                    wait(delay);
                const anchor = picker.mapToItem(palette.parent, 0, picker.height + Theme.space4);
                const expectedX = Math.max(Theme.space8,
                    Math.min(picker.mapToItem(palette.parent, 0, 0).x,
                             palette.parent.width - palette.width - Theme.space8));
                const expectedY = Math.max(Theme.space8,
                    Math.min(anchor.y, palette.parent.height - palette.height - Theme.space8));
                verify(Math.abs(palette.x - expectedX) <= 1,
                       "palette x follows the picker in the overlay at " + delay + " ms");
                verify(Math.abs(palette.y - expectedY) <= 1,
                       "palette y follows the picker in the overlay at " + delay + " ms");
            }
            flickable.contentY = Math.min(flickable.originY + flickable.contentHeight - flickable.height,
                                          flickable.contentY + Theme.space8 * 2);
            waitForPolish(pane);
            const movedAnchor = picker.mapToItem(palette.parent, 0, picker.height + Theme.space4);
            const movedExpectedY = Math.max(Theme.space8,
                Math.min(movedAnchor.y, palette.parent.height - palette.height - Theme.space8));
            verify(Math.abs(palette.y - movedExpectedY) <= 1,
                   "the open palette follows vertical scroll movement of its ancestor");
            palette.close();
            tryCompare(palette, "visible", false);
        } finally {
            if (dialog)
                dialog.destroy();
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }
}
