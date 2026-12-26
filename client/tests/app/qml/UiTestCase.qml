import QtQuick
import QtTest
import driscord
import driscord as App

TestCase {
    id: base
    when: windowShown
    width: 1100
    height: 700
    property var loadedObjects: []

    readonly property QtObject authManager: uiTestHarness.auth
    readonly property QtObject audio: uiTestHarness.audio
    readonly property QtObject media: uiTestHarness.media
    readonly property QtObject videoSinks: uiTestHarness.videoSinks
    readonly property QtObject updateManager: uiTestHarness.updateManager
    readonly property QtObject logExporter: uiTestHarness.logExporter
    readonly property QtObject avatarTint: uiTestHarness.avatarTint
    readonly property QtObject keybinds: uiTestHarness.keybinds
    readonly property QtObject overlaySettings: uiTestHarness.overlaySettings
    readonly property QtObject languageSettings: uiTestHarness.languageSettings
    readonly property QtObject tray: uiTestHarness.tray
    readonly property QtObject sleepBlocker: uiTestHarness.sleepBlocker
    readonly property QtObject application: uiTestHarness.application
    readonly property QtObject notices: uiTestHarness.notices
    readonly property QtObject session: uiTestHarness.session
    readonly property QtObject profile: uiTestHarness.profile
    readonly property QtObject directory: uiTestHarness.directory
    readonly property QtObject call: session.call

    function load(typeName, properties, parentObject) {
        properties = properties ?? {};
        let searchContext = [];
        switch (typeName) {
        case "Main":
            properties = Object.assign(properties, {
                application: base.application,
                notices: base.notices,
                authManager: base.authManager,
                audio: base.audio,
                media: base.media,
                videoSinks: base.videoSinks,
                updateManager: base.updateManager,
                logExporter: base.logExporter,
                tray: base.tray,
                avatarTint: base.avatarTint,
                keybinds: base.keybinds,
                overlaySettings: base.overlaySettings,
                languageSettings: base.languageSettings,
                sleepBlocker: base.sleepBlocker
            });
            break;
        case "AvatarBox":
        case "SpaceEditor":
        case "SpaceView":
        case "InviteUsersDialog":
        case "JoinByInviteDialog":
        case "MemberRow":
        case "ServerMembersPanel":
        case "WelcomePage":
            properties = Object.assign(properties, {
                avatarTint: base.avatarTint
            });
            break;
        case "ServerPreview":
            properties = Object.assign(properties, {
                avatarTint: base.avatarTint,
                voiceChannels: base.session.voiceChannels
            });
            break;
        case "ChannelSettingsDialog":
            properties = Object.assign(properties, {languageSettings: base.languageSettings});
            break;
        case "ServerSettingsDialog":
            properties = Object.assign(properties, {
                languageSettings: base.languageSettings,
                avatarTint: base.avatarTint,
                messages: base.session.messages
            });
            break;
        case "ServerColumn":
            properties = Object.assign(properties, {
                avatarTint: base.avatarTint,
                messages: base.session.messages,
                voiceChannels: base.session.voiceChannels
            });
            break;
        case "AccountSettingsPage":
        case "ServerMemberDialog":
            properties = Object.assign(properties, {
                avatarTint: base.avatarTint,
                messages: base.session.messages,
                directory: base.directory
            });
            if (typeName === "AccountSettingsPage")
                properties.authManager = base.authManager;
            break;
        case "MobileHome":
        case "MobileServer":
        case "NewDirectDialog":
        case "GroupConversationDialog":
            properties = Object.assign(properties, {
                avatarTint: base.avatarTint,
                session: base.session
            });
            break;
        case "ChannelList":
        case "StreamPreview":
            properties = Object.assign(properties, {
                session: base.session,
                media: base.media,
                videoSinks: base.videoSinks,
                avatarTint: base.avatarTint
            });
            break;
        case "UpdateSettingsPage":
            properties = Object.assign(properties, {
                updateManager: base.updateManager,
                logExporter: base.logExporter
            });
            break;
        case "KeybindsSettingsPage":
            properties = Object.assign(properties, {
                keybinds: base.keybinds
            });
            break;
        case "BroadcastPictureInPicture":
            properties = Object.assign(properties, {
                videoSinks: base.videoSinks
            });
            break;
        case "VideoSettingsPage":
        case "ShareDialog":
            properties = Object.assign(properties, {
                media: base.media
            });
            break;
        case "VoiceStatusPanel":
            properties = Object.assign(properties, {
                media: base.media,
                activities: base.session.activities
            });
            break;
        case "ActivityPicker":
            properties = Object.assign(properties, {
                activities: base.session.activities
            });
            break;
        case "ActivityPanel":
            properties = Object.assign(properties, {
                activities: base.session.activities,
                clientSession: base.session,
                media: base.media,
                videoSinks: base.videoSinks
            });
            break;
        case "ActivityHost":
        case "CefActivityHost":
            properties = Object.assign(properties, {
                clientSession: base.session,
                media: base.media,
                videoSinks: base.videoSinks
            });
            break;
        case "GeneralSettingsPage":
            properties = Object.assign(properties, {
                application: base.application,
                messages: base.session.messages,
                sleepBlocker: base.sleepBlocker,
                tray: base.tray,
                overlaySettings: base.overlaySettings,
                languageSettings: base.languageSettings
            });
            break;
        case "MessageNotifications":
            properties = Object.assign(properties, {
                tray: base.tray,
                avatarTint: base.avatarTint
            });
            break;
        case "AudioSettingsPage":
            properties = Object.assign(properties, {
                audio: base.audio,
                activities: base.session.activities
            });
            break;
        case "SettingsDialog":
            properties = Object.assign(properties, {
                application: base.application,
                spaceScene: base.session.spaceScene,
                authManager: base.authManager,
                audio: base.audio,
                activities: base.session.activities,
                media: base.media,
                updateManager: base.updateManager,
                logExporter: base.logExporter,
                avatarTint: base.avatarTint,
                messages: base.session.messages,
                directory: base.directory,
                keybinds: base.keybinds,
                sleepBlocker: base.sleepBlocker,
                tray: base.tray,
                overlaySettings: base.overlaySettings,
                languageSettings: base.languageSettings
            });
            break;
        case "MediaTile":
            properties = Object.assign(properties, {
                media: base.media,
                videoSinks: base.videoSinks,
                avatarTint: base.avatarTint
            });
            break;
        case "ContentPanel":
            properties = Object.assign(properties, {
                audio: base.audio,
                media: base.media,
                videoSinks: base.videoSinks,
                avatarTint: base.avatarTint
            });
            break;
        case "VoiceOverlay":
            properties = Object.assign(properties, {
                settings: base.overlaySettings,
                avatarTint: base.avatarTint,
                ownerItem: base
            });
            break;
        case "ParticipantMenu":
            properties = Object.assign(properties, {
                audio: base.audio,
                media: base.media,
                directory: base.directory,
                session: base.session
            });
            break;
        case "CameraDialog":
            properties = Object.assign(properties, {
                media: base.media,
                videoSinks: base.videoSinks
            });
            break;
        case "Sidebar":
            properties = Object.assign(properties, {
                audio: base.audio,
                media: base.media,
                videoSinks: base.videoSinks,
                avatarTint: base.avatarTint
            });
            break;
        case "SelfPanel":
            properties = Object.assign(properties, {
                audio: base.audio,
                avatarTint: base.avatarTint
            });
            break;
        case "MainScreen":
            properties = Object.assign(properties, {
                authManager: base.authManager,
                audio: base.audio,
                media: base.media,
                videoSinks: base.videoSinks,
                updateManager: base.updateManager,
                logExporter: base.logExporter,
                tray: base.tray,
                avatarTint: base.avatarTint,
                keybinds: base.keybinds,
                sleepBlocker: base.sleepBlocker,
                overlaySettings: base.overlaySettings,
                languageSettings: base.languageSettings
            });
            break;
        case "LoginScreen":
            properties = Object.assign(properties, {
                authManager: base.authManager,
                application: base.application,
                updateManager: base.updateManager
            });
            break;
        case "ChatView":
        case "MessageMenu":
        case "MessageRow":
            properties = Object.assign(properties, {
                messages: base.session.messages,
                directory: base.directory,
                avatarTint: base.avatarTint
            });
            break;
        case "DirectList":
        case "DeleteMessageDialog":
            properties = Object.assign(properties, {
                messages: base.session.messages,
                avatarTint: base.avatarTint
            });
            break;
        case "ChannelCard":
            properties = Object.assign(properties, {
                directory: base.directory,
                avatarTint: base.avatarTint
            });
            break;
        case "InviteCard":
            properties = Object.assign(properties, {
                directory: base.directory
            });
            break;
        case "ChatInput":
        case "Composer":
        case "Lightbox":
            properties = Object.assign(properties, {
                messages: base.session.messages,
                avatarTint: base.avatarTint
            });
            break;
        case "ImageAttachment":
        case "LinkedGif":
        case "AnimationAttachment":
        case "GifPicker":
        case "VideoAttachment":
        case "AudioAttachment":
        case "FileAttachment":
        case "LinkConfirmDialog":
        case "SaveAsDialog":
            properties = Object.assign(properties, {
                messages: base.session.messages
            });
            break;
        }
        if (["AccountSettingsPage", "GeneralSettingsPage", "AudioSettingsPage", "VideoSettingsPage",
                "KeybindsSettingsPage", "UpdateSettingsPage"].indexOf(typeName) >= 0) {
            const definitionComponent = Qt.createComponent("driscord",
                typeName.replace("SettingsPage", "SettingsSearchDefinition"));
            compare(definitionComponent.status, Component.Ready, definitionComponent.errorString());
            const dependencies = {
                AccountSettingsPage: { avatarTint: base.avatarTint, profile: properties.profile ?? base.profile,
                    messages: base.session.messages, directory: base.directory },
                GeneralSettingsPage: { application: base.application, messages: base.session.messages,
                    sleepBlocker: base.sleepBlocker, tray: base.tray, overlaySettings: base.overlaySettings,
                    languageSettings: base.languageSettings },
                AudioSettingsPage: { audio: base.audio, activities: base.session.activities },
                VideoSettingsPage: { media: base.media },
                KeybindsSettingsPage: { keybinds: base.keybinds },
                UpdateSettingsPage: { updateManager: base.updateManager, logExporter: base.logExporter }
            };
            const definition = definitionComponent.createObject(base, dependencies[typeName]);
            verify(definition !== null, definitionComponent.errorString());
            const modelComponent = Qt.createComponent("driscord", "SettingsSearchModel");
            const model = modelComponent.createObject(base, { languageSettings: base.languageSettings,
                contextKey: "test-user/" + base.profile.id,
                sections: typeName === "VideoSettingsPage" ? [definition.cameraBackground, definition] : [definition] });
            verify(model !== null, modelComponent.errorString());
            const sessionComponent = Qt.createComponent("driscord", "SettingsSearchSession");
            const searchSession = sessionComponent.createObject(base, { model: model });
            verify(searchSession !== null, sessionComponent.errorString());
            searchContext = [searchSession, model, definition];
            properties.searchDefinition = definition;
            properties.searchSession = searchSession;
        }
        const component = Qt.createComponent("driscord", typeName);
        compare(component.status, Component.Ready, component.errorString());
        const object = component.createObject(parentObject ?? base, properties ?? {});
        verify(object !== null, component.errorString());
        if (typeName === "AudioSettingsPage")
            properties.searchDefinition.inCall = Qt.binding(() => object.inCall);
        loadedObjects.push(object, ...searchContext);
        return object;
    }

    function waitForRendering(item, timeout) {
        verify(item !== null && item !== undefined, "waitForRendering: item is null");
        return uiTestHarness.waitForRendering(item, timeout === undefined ? 5000 : timeout);
    }

    function visualChild(object, name) {
        if (!object)
            return null;
        if (object.objectName === name)
            return object;
        const children = object.children || [];
        for (const item of children) {
            const result = visualChild(item, name);
            if (result !== null)
                return result;
        }
        if (object.contentItem && children.indexOf(object.contentItem) === -1)
            return visualChild(object.contentItem, name);
        return null;
    }

    function child(object, name) {
        const result = findChild(object, name) || visualChild(object, name);
        verify(result !== null, "Missing UI test hook: " + name);
        return result;
    }

    function twoFrameAvatar(poster) {
        const strip = '<svg xmlns="http://www.w3.org/2000/svg" width="64" height="32">'
                    + '<rect width="32" height="32" fill="red"/><rect x="32" width="32" height="32" fill="blue"/></svg>';
        return poster + "#reel=2,4,data:image/svg+xml," + encodeURIComponent(strip);
    }

    function verifyAvatarFrames(avatar) {
        tryCompare(avatar, "showingReel", true);
        const windowContent = base.Window.contentItem;
        const point = avatar.mapToItem(windowContent, avatar.width / 2, avatar.height / 2);
        const center = () => grabImage(windowContent).pixel(Math.round(point.x), Math.round(point.y));
        // Qt's software renderer can round a fully saturated channel to 254.
        // Still require both frames with no other color or alpha changes.
        const matches = (pixel, full, rounded) => Qt.colorEqual(pixel, full) || Qt.colorEqual(pixel, rounded);
        tryVerify(() => matches(center(), "red", "#fe0000"));
        tryVerify(() => matches(center(), "blue", "#0000fe"));
    }

    function init() {
        uiTestHarness.reset();
        activate();
    }

    function cleanup() {
        cleanupLoadedObjects();
        mouseMove(base.Window.contentItem, 0, 0);
        activate();
    }

    function cleanupLoadedObjects() {
        for (const object of loadedObjects)
            if (object && typeof object.destroy === "function")
                object.destroy();
        loadedObjects = [];
        uiTestHarness.flushDeferredDeletes();
    }

    function activate() {
        const window = base.Window.window;
        window.requestActivate();
        tryVerify(() => window.active);
    }

    function connectedCall(peers, streams) {
        profile.displayName = "Alice";
        const started = session.startCall(1, 10);
        started.state = App.Call.Connected;
        started.setRow({
            key: "me",
            label: "Alice",
            isYou: true
        });
        for (const peer of peers ?? [])
            started.setRow(peer);
        for (const key of streams ?? [])
            started.setRow({
                key: key,
                streaming: true
            });
        return started;
    }

    function avatar(color) {
        return uiTestHarness.makeImage(8, 8, color).toString();
    }

    function layoutVisualRoot(target) {
        if (!target)
            return null;
        if (uiTestHarness.inheritsType(target, "QQuickWindow"))
            return target.contentItem || null;
        if (uiTestHarness.inheritsType(target, "QQuickPopup")) {
            if (target.contentItem && target.contentItem.parent)
                return target.contentItem.parent;
            return target.contentItem || null;
        }
        return target;
    }

    function layoutItemRect(item, viewport) {
        if (!item || !viewport || typeof item.mapToItem !== "function")
            return null;
        const origin = item.mapToItem(viewport, 0, 0);
        return {
            x: origin.x,
            y: origin.y,
            width: item.width,
            height: item.height
        };
    }

    function layoutIntersectRects(a, b) {
        const left = Math.max(a.x, b.x);
        const top = Math.max(a.y, b.y);
        const right = Math.min(a.x + a.width, b.x + b.width);
        const bottom = Math.min(a.y + a.height, b.y + b.height);
        return {
            x: left,
            y: top,
            width: Math.max(0, right - left),
            height: Math.max(0, bottom - top)
        };
    }

    function layoutDescribeItem(item, rect) {
        const cls = uiTestHarness.itemClassName(item);
        const shortCls = cls.replace(/_QMLTYPE_\d+$/, "");
        const parts = [];
        if (item.objectName)
            parts.push('objectName="' + item.objectName + '"');
        if (typeof item.text === "string" && item.text.length > 0) {
            const sample = item.text.replace(/\s+/g, " ").trim().slice(0, 36);
            parts.push('text="' + sample + '"');
        }
        if (rect)
            parts.push("rect=[" + Math.round(rect.x) + "," + Math.round(rect.y) + ","
                + Math.round(rect.width) + "x" + Math.round(rect.height) + "]");
        return shortCls + "(" + parts.join(", ") + ")";
    }

    function layoutIsInteractiveControl(item) {
        if (!item || !item.enabled)
            return false;
        if (uiTestHarness.inheritsType(item, "QQuickAbstractButton")
                || uiTestHarness.inheritsType(item, "QQuickComboBox")
                || uiTestHarness.inheritsType(item, "QQuickSlider")
                || uiTestHarness.inheritsType(item, "QQuickSpinBox"))
            return true;
        if (uiTestHarness.inheritsType(item, "QQuickTextInput")
                || uiTestHarness.inheritsType(item, "QQuickTextEdit"))
            return item.readOnly !== true;
        return false;
    }

    function layoutCollectVisibleTree(target, viewport) {
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        if (!rootItem || !vp)
            return [];
        const nodes = [];
        const seen = [];
        const initialClip = { x: 0, y: 0, width: vp.width, height: vp.height };

        function visit(item, effectiveOpacity, insideScroll, scrollRect, scrollHorizontal,
                       insideClip, insideNonScrollClip, clipRect, insideScrollBar, insideCombo, insideInteractive) {
            if (!item || seen.indexOf(item) !== -1)
                return;
            seen.push(item);

            if (item.visible === false)
                return;
            const opacity = effectiveOpacity * (typeof item.opacity === "number" ? item.opacity : 1);
            if (opacity <= 0.01)
                return;

            const isScrollBar = insideScrollBar
                || uiTestHarness.inheritsType(item, "QQuickScrollBar")
                || uiTestHarness.inheritsType(item, "QQuickScrollIndicator");
            if (isScrollBar)
                return;

            const rect = layoutItemRect(item, vp);
            if (!rect)
                return;

            const clippedRect = layoutIntersectRects(rect, clipRect);
            const hasVisibleArea = clippedRect.width > 0.5 && clippedRect.height > 0.5;

            const isFlickable = uiTestHarness.inheritsType(item, "QQuickFlickable");
            const isScrollView = uiTestHarness.inheritsType(item, "QQuickScrollView");
            const isCombo = uiTestHarness.inheritsType(item, "QQuickComboBox");
            const isText = uiTestHarness.inheritsType(item, "QQuickText");
            const isImage = uiTestHarness.inheritsType(item, "QQuickImage");
            const interactive = !insideCombo && layoutIsInteractiveControl(item);

            // Prune clipped containers whose own visible intersection is empty.
            if ((item.clip === true || isFlickable) && !hasVisibleArea)
                return;

            const isCollapsedTextInClip = isText
                && typeof item.text === "string" && item.text.trim().length > 0
                && (rect.width < 1 || rect.height < 1)
                && rect.x >= clipRect.x - 2 && rect.x <= clipRect.x + clipRect.width + 2
                && rect.y >= clipRect.y - 2 && rect.y <= clipRect.y + clipRect.height + 2;

            if (hasVisibleArea || (!insideClip && !insideScroll) || isCollapsedTextInClip) {
                nodes.push({
                    item: item,
                    parent: item.parent,
                    className: uiTestHarness.itemClassName(item).replace(/_QMLTYPE_\d+$/, ""),
                    objectName: item.objectName || "",
                    rect: rect,
                    clippedRect: clippedRect,
                    insideScroll: insideScroll,
                    scrollRect: scrollRect,
                    scrollHorizontal: scrollHorizontal,
                    insideClip: insideClip,
                    insideNonScrollClip: insideNonScrollClip,
                    insideInteractive: insideInteractive,
                    interactive: interactive,
                    isText: isText,
                    isImage: isImage,
                    z: typeof item.z === "number" ? item.z : 0
                });
            }

            let nextScroll = insideScroll;
            let nextScrollRect = scrollRect;
            let nextScrollHorizontal = scrollHorizontal;
            if (isFlickable) {
                nextScroll = true;
                nextScrollRect = rect;
                nextScrollHorizontal = (typeof item.contentWidth === "number" && item.contentWidth > item.width + 2);
            } else if (isScrollView) {
                nextScroll = true;
                nextScrollRect = rect;
            }

            let nextClip = insideClip;
            let nextNonScrollClip = insideNonScrollClip;
            let nextClipRect = clipRect;
            if (item.clip === true || isFlickable) {
                nextClip = true;
                if (!isFlickable && !isScrollView)
                    nextNonScrollClip = true;
                nextClipRect = layoutIntersectRects(clipRect, rect);
            }

            const childList = [];
            if (item.children) {
                for (let i = 0; i < item.children.length; ++i)
                    childList.push(item.children[i]);
            }
            const extraSlots = [item.header, item.contentItem, item.footer];
            for (let i = 0; i < extraSlots.length; ++i) {
                const slot = extraSlots[i];
                if (slot && childList.indexOf(slot) === -1)
                    childList.push(slot);
            }

            for (let i = 0; i < childList.length; ++i) {
                visit(childList[i], opacity, nextScroll, nextScrollRect, nextScrollHorizontal,
                      nextClip, nextNonScrollClip, nextClipRect, isScrollBar, insideCombo || isCombo,
                      insideInteractive || interactive);
            }
        }

        visit(rootItem, 1, false, null, false, false, false, initialClip, false, false, false);
        return nodes;
    }

    function checkViewportBounds(target, viewport, options) {
        const opts = options ?? {};
        const tol = opts.tolerance ?? 2;
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        if (!rootItem || !vp)
            return violations;

        if (uiTestHarness.inheritsType(target, "QQuickPopup")) {
            const pRect = layoutItemRect(rootItem, vp);
            if (pRect && (pRect.x < -tol || pRect.y < -tol
                    || pRect.x + pRect.width > vp.width + tol
                    || pRect.y + pRect.height > vp.height + tol)) {
                violations.push({
                    kind: "viewport_overflow",
                    id: "popup:" + (target.objectName || rootItem.objectName || "dialog"),
                    item: rootItem,
                    rect: pRect,
                    message: "Popup overflows viewport " + Math.round(vp.width) + "x" + Math.round(vp.height)
                        + ": " + layoutDescribeItem(rootItem, pRect)
                });
            }
        }

        const nodes = layoutCollectVisibleTree(target, vp);
        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            if (!node.interactive && !node.isText && !node.isImage)
                continue;
            if (node.rect.width <= 0 || node.rect.height <= 0)
                continue;

            if (!node.insideClip && !node.insideScroll) {
                if (node.rect.x < -tol || node.rect.y < -tol
                        || node.rect.x + node.rect.width > vp.width + tol
                        || node.rect.y + node.rect.height > vp.height + tol) {
                    violations.push({
                        kind: "viewport_overflow",
                        id: "bounds:" + (node.objectName || node.className),
                        item: node.item,
                        rect: node.rect,
                        message: "Item overflows viewport " + Math.round(vp.width) + "x" + Math.round(vp.height)
                            + ": " + layoutDescribeItem(node.item, node.rect)
                    });
                }
            } else if (node.insideScroll && !node.scrollHorizontal && node.scrollRect && !node.insideNonScrollClip) {
                if (node.rect.x < node.scrollRect.x - tol
                        || node.rect.x + node.rect.width > node.scrollRect.x + node.scrollRect.width + tol) {
                    violations.push({
                        kind: "viewport_overflow",
                        id: "scroll_x:" + (node.objectName || node.className),
                        item: node.item,
                        rect: node.rect,
                        message: "Item overflows scroll container horizontally: "
                            + layoutDescribeItem(node.item, node.rect)
                    });
                }
            }
        }
        return violations;
    }

    function checkTextClipping(target, viewport, options) {
        const opts = options ?? {};
        const tol = opts.textTolerance ?? 2.5;
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        const nodes = layoutCollectVisibleTree(target, vp);

        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            if (!node.isText)
                continue;
            const item = node.item;
            if (!item.text || item.text.trim().length === 0)
                continue;
            const iw = typeof item.implicitWidth === "number" ? item.implicitWidth : 0;
            const ih = typeof item.implicitHeight === "number" ? item.implicitHeight : 0;
            if (item.width < 1 || item.height < 1) {
                violations.push({
                    kind: "text_collapsed",
                    id: "text_collapsed:" + (node.objectName || item.text.trim().slice(0, 24)),
                    item: item,
                    rect: node.rect,
                    message: "Visible text collapsed to zero size (size=" + item.width.toFixed(1) + "x"
                        + item.height.toFixed(1) + ", implicit=" + iw.toFixed(1) + "x" + ih.toFixed(1)
                        + "): " + layoutDescribeItem(item, node.rect)
                });
                continue;
            }
            if (item.width <= 0 || item.height <= 0)
                continue;
            if (item.elide !== Text.ElideNone) {
                if (iw > 12 && item.width < 12) {
                    violations.push({
                        kind: "text_collapsed",
                        id: "text_collapsed:" + (node.objectName || item.text.trim().slice(0, 24)),
                        item: item,
                        rect: node.rect,
                        message: "Elided text collapsed below legible width (width=" + item.width.toFixed(1)
                            + ", implicitWidth=" + iw.toFixed(1) + "): "
                            + layoutDescribeItem(item, node.rect)
                    });
                }
                continue;
            }

            // Only check on-screen text (at least 60% inside its clip region).
            const area = node.rect.width * node.rect.height;
            const visibleArea = node.clippedRect.width * node.clippedRect.height;
            if (area > 0 && visibleArea / area < 0.6)
                continue;

            const cw = typeof item.contentWidth === "number" ? item.contentWidth : 0;
            const ch = typeof item.contentHeight === "number" ? item.contentHeight : 0;

            if (ch > item.height + tol) {
                violations.push({
                    kind: "text_clip",
                    id: "text_v:" + (node.objectName || item.text.trim().slice(0, 24)),
                    item: item,
                    rect: node.rect,
                    contentWidth: cw,
                    contentHeight: ch,
                    message: "Text clipped vertically (contentHeight=" + ch.toFixed(1)
                        + " > height=" + item.height.toFixed(1) + "): "
                        + layoutDescribeItem(item, node.rect)
                });
            } else if (item.wrapMode === Text.NoWrap && cw > item.width + tol) {
                violations.push({
                    kind: "text_clip",
                    id: "text_h:" + (node.objectName || item.text.trim().slice(0, 24)),
                    item: item,
                    rect: node.rect,
                    contentWidth: cw,
                    contentHeight: ch,
                    message: "Text overflows horizontally without elide/wrap (contentWidth=" + cw.toFixed(1)
                        + " > width=" + item.width.toFixed(1) + "): "
                        + layoutDescribeItem(item, node.rect)
                });
            }
        }
        return violations;
    }

    function layoutIsAncestor(ancestor, item) {
        let cur = item ? item.parent : null;
        while (cur) {
            if (cur === ancestor)
                return true;
            cur = cur.parent;
        }
        return false;
    }

    function layoutSameStackingPlane(a, b) {
        if (a.parent === b.parent)
            return Math.abs(a.z - b.z) <= 0.01;
        const pathA = [];
        for (let cur = a.item; cur; cur = cur.parent)
            pathA.push(cur);
        let curB = b.item;
        let prevB = null;
        while (curB) {
            const idxA = pathA.indexOf(curB);
            if (idxA > 0 && prevB !== null) {
                const branchA = pathA[idxA - 1];
                const branchB = prevB;
                const zA = typeof branchA.z === "number" ? branchA.z : 0;
                const zB = typeof branchB.z === "number" ? branchB.z : 0;
                return Math.abs(zA - zB) <= 0.01;
            }
            prevB = curB;
            curB = curB.parent;
        }
        return false;
    }

    function checkSiblingInteractiveOverlaps(target, viewport, options) {
        const opts = options ?? {};
        const tol = opts.overlapTolerance ?? 2;
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        const nodes = layoutCollectVisibleTree(target, vp);

        const interactiveNodes = [];
        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            if (!node.interactive || !node.parent)
                continue;
            if (node.clippedRect.width <= tol || node.clippedRect.height <= tol)
                continue;
            interactiveNodes.push(node);
        }

        for (let i = 0; i < interactiveNodes.length; ++i) {
            for (let j = i + 1; j < interactiveNodes.length; ++j) {
                const a = interactiveNodes[i];
                const b = interactiveNodes[j];
                if (layoutIsAncestor(a.item, b.item) || layoutIsAncestor(b.item, a.item))
                    continue;
                if (!layoutSameStackingPlane(a, b))
                    continue;
                const inter = layoutIntersectRects(a.clippedRect, b.clippedRect);
                if (inter.width > tol && inter.height > tol) {
                    violations.push({
                        kind: "sibling_overlap",
                        id: "overlap:" + (a.objectName || a.className) + "+" + (b.objectName || b.className),
                        item: a.item,
                        otherItem: b.item,
                        rect: inter,
                        message: "Interactive controls overlap by "
                            + Math.round(inter.width) + "x" + Math.round(inter.height) + "px: "
                            + layoutDescribeItem(a.item, a.rect) + " vs "
                            + layoutDescribeItem(b.item, b.rect)
                    });
                }
            }
        }
        return violations;
    }

    function checkCollapsedControls(target, viewport, options) {
        const opts = options ?? {};
        const minSize = opts.minControlSize ?? 12;
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        const nodes = layoutCollectVisibleTree(target, vp);

        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            if (!node.interactive)
                continue;
            // Skip controls partially scrolled out of a clipped viewport if their own size is valid.
            if (node.rect.width < minSize || node.rect.height < minSize) {
                violations.push({
                    kind: "collapsed_control",
                    id: "collapsed:" + (node.objectName || node.className),
                    item: node.item,
                    rect: node.rect,
                    message: "Interactive control collapsed below " + minSize + "px: "
                        + layoutDescribeItem(node.item, node.rect)
                });
            }
        }
        return violations;
    }

    function contrastLinearize(channel) {
        return channel <= 0.04045 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4);
    }

    function contrastLuminance(c) {
        return 0.2126 * contrastLinearize(c.r)
             + 0.7152 * contrastLinearize(c.g)
             + 0.0722 * contrastLinearize(c.b);
    }

    function contrastComposite(fg, bg) {
        const a = fg.a;
        return Qt.rgba(
            fg.r * a + bg.r * (1 - a),
            fg.g * a + bg.g * (1 - a),
            fg.b * a + bg.b * (1 - a),
            1
        );
    }

    function contrastRatio(fg, bg) {
        const l1 = contrastLuminance(fg);
        const l2 = contrastLuminance(bg);
        return (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
    }

    function contrastColorHex(c) {
        const toHex = v => Math.round(Math.max(0, Math.min(1, v)) * 255).toString(16).padStart(2, "0");
        return "#" + toHex(c.r) + toHex(c.g) + toHex(c.b);
    }

    function contrastEffectiveBackgroundInfo(item, viewport) {
        let cur = item;
        const layers = [];
        let overNonSolidMedia = false;
        const itemRect = viewport ? layoutItemRect(item, viewport) : null;
        const cx = itemRect ? itemRect.x + itemRect.width / 2 : 0;
        const cy = itemRect ? itemRect.y + itemRect.height / 2 : 0;

        while (cur) {
            let bgColor = null;
            let bgOpacity = 1;
            const curVisible = cur.visible !== false && (typeof cur.opacity !== "number" || cur.opacity > 0.01);
            if (curVisible) {
                if (cur.background && cur.background.visible !== false
                        && (typeof cur.background.opacity !== "number" || cur.background.opacity > 0.01)
                        && cur.background.color !== undefined) {
                    bgColor = cur.background.color;
                    bgOpacity = typeof cur.background.opacity === "number" ? cur.background.opacity : 1;
                } else if (uiTestHarness.inheritsType(cur, "QQuickRectangle") && cur.color !== undefined) {
                    bgColor = cur.color;
                }
            }
            if (bgColor && bgColor.a > 0.01) {
                const effAlpha = bgColor.a * bgOpacity * (typeof cur.opacity === "number" ? cur.opacity : 1);
                if (effAlpha > 0.01) {
                    layers.push(Qt.rgba(bgColor.r, bgColor.g, bgColor.b, effAlpha));
                    if (effAlpha >= 0.99)
                        break;
                }
            }

            // Inspect earlier or lower-z visual siblings covering the item's center
            // in exact descending paint order (highest z below cur first, then declaration order).
            if (itemRect && cur.parent && cur.parent.children) {
                const siblings = cur.parent.children;
                const myIdx = siblings.indexOf(cur);
                const myZ = typeof cur.z === "number" ? cur.z : 0;
                const covering = [];
                for (let s = 0; s < siblings.length; ++s) {
                    const sib = siblings[s];
                    if (!sib || sib === cur || sib.visible === false)
                        continue;
                    const sibOpacity = typeof sib.opacity === "number" ? sib.opacity : 1;
                    if (sibOpacity <= 0.01)
                        continue;
                    const sibZ = typeof sib.z === "number" ? sib.z : 0;
                    if (sibZ > myZ || (Math.abs(sibZ - myZ) <= 0.001 && s >= myIdx))
                        continue;
                    const sibRect = layoutItemRect(sib, viewport);
                    if (!sibRect || cx < sibRect.x || cx > sibRect.x + sibRect.width
                            || cy < sibRect.y || cy > sibRect.y + sibRect.height)
                        continue;
                    covering.push({ item: sib, z: sibZ, idx: s, opacity: sibOpacity });
                }
                covering.sort((a, b) => {
                    if (Math.abs(b.z - a.z) > 0.001)
                        return b.z - a.z;
                    return b.idx - a.idx;
                });
                let opaqueSiblingHit = false;
                for (let k = 0; k < covering.length; ++k) {
                    const sib = covering[k].item;
                    const sibOpacity = covering[k].opacity;
                    if (uiTestHarness.inheritsType(sib, "QQuickImage")
                            || uiTestHarness.inheritsType(sib, "QQuickCanvasItem")
                            || uiTestHarness.inheritsType(sib, "QQuickVideoOutput")
                            || uiTestHarness.inheritsType(sib, "FusedVideoOutput")) {
                        overNonSolidMedia = true;
                        break;
                    }
                    if (uiTestHarness.inheritsType(sib, "QQuickRectangle") && sib.color !== undefined && sib.color.a > 0.01) {
                        const sibAlpha = sib.color.a * sibOpacity;
                        if (sibAlpha > 0.01) {
                            layers.push(Qt.rgba(sib.color.r, sib.color.g, sib.color.b, sibAlpha));
                            if (sibAlpha >= 0.99) {
                                opaqueSiblingHit = true;
                                break;
                            }
                        }
                    }
                }
                if (overNonSolidMedia || opaqueSiblingHit)
                    break;
            }
            cur = cur.parent;
        }
        let result = Theme.bgPrimary;
        for (let i = layers.length - 1; i >= 0; --i)
            result = contrastComposite(layers[i], result);
        return { color: result, overNonSolidMedia: overNonSolidMedia };
    }

    function contrastEffectiveBackground(item) {
        return contrastEffectiveBackgroundInfo(item, null).color;
    }

    function layoutEffectivelyEnabled(item) {
        let cur = item;
        while (cur) {
            if (cur.enabled === false)
                return false;
            cur = cur.parent;
        }
        return true;
    }

    function layoutEffectiveOpacity(item) {
        let cur = item;
        let op = 1;
        while (cur) {
            if (typeof cur.opacity === "number")
                op *= cur.opacity;
            cur = cur.parent;
        }
        return op;
    }

    function layoutHasAncestorType(item, prefixList) {
        let cur = item ? item.parent : null;
        while (cur) {
            const cls = uiTestHarness.itemClassName(cur);
            for (let i = 0; i < prefixList.length; ++i) {
                if (cls.startsWith(prefixList[i]))
                    return true;
            }
            cur = cur.parent;
        }
        return false;
    }

    function checkTextContrast(target, viewport, options) {
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        const nodes = layoutCollectVisibleTree(target, vp);

        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            if (!node.isText)
                continue;
            const item = node.item;
            if (!item.text || item.text.trim().length === 0)
                continue;
            if (node.rect.width <= 0 || node.rect.height <= 0)
                continue;
            // Skip direct button text already checked by checkButtonContrast.
            if (item.parent && uiTestHarness.inheritsType(item.parent, "QQuickAbstractButton")
                    && item.parent.contentItem === item)
                continue;
            // Skip decorative single-character avatar monograms backed by Theme.avatarPalette.
            if (item.text.trim().length <= 1
                    && (layoutHasAncestorType(item, ["AvatarBox", "ServerIcon", "SpaceAvatar"])
                        || (item.parent && item.parent.objectName === "spaceAvatarFallback")))
                continue;

            const area = node.rect.width * node.rect.height;
            const visibleArea = node.clippedRect.width * node.clippedRect.height;
            if (area > 0 && visibleArea / area < 0.6)
                continue;

            const bgInfo = contrastEffectiveBackgroundInfo(item, vp);
            if (bgInfo.overNonSolidMedia)
                continue;
            const bgColor = bgInfo.color;
            const rawFg = item.color;
            const fgAlpha = rawFg.a * layoutEffectiveOpacity(item);
            const fgColor = contrastComposite(Qt.rgba(rawFg.r, rawFg.g, rawFg.b, fgAlpha), bgColor);
            const ratio = contrastRatio(fgColor, bgColor);

            const pxSize = item.font ? item.font.pixelSize : 14;
            const isBold = item.font && item.font.weight >= Font.Bold;
            const isLarge = pxSize >= 24 || (pxSize >= 19 && isBold);
            const enabled = layoutEffectivelyEnabled(item);
            const isPlaceholder = uiTestHarness.inheritsType(item, "QQuickPlaceholderText");
            const minRatio = (!enabled || isLarge || isPlaceholder) ? 3.0 : 4.5;

            if (ratio + 0.01 < minRatio) {
                violations.push({
                    kind: "text_contrast",
                    id: "text_contrast:" + (node.objectName || item.text.trim().slice(0, 24)),
                    item: item,
                    rect: node.rect,
                    message: "Text contrast " + ratio.toFixed(2) + ":1 < " + minRatio.toFixed(1) + ":1"
                        + " (fg=" + contrastColorHex(fgColor) + ", bg=" + contrastColorHex(bgColor)
                        + ", enabled=" + enabled + "): "
                        + layoutDescribeItem(item, node.rect)
                });
            }
        }
        return violations;
    }

    function checkButtonContrast(target, viewport, options) {
        const rootItem = layoutVisualRoot(target);
        const vp = viewport ?? rootItem;
        const violations = [];
        const nodes = layoutCollectVisibleTree(target, vp);

        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i];
            const btn = node.item;
            if (!uiTestHarness.inheritsType(btn, "QQuickAbstractButton"))
                continue;
            if (node.rect.width <= 0 || node.rect.height <= 0)
                continue;

            const bgItem = btn.background;
            const hasBgRect = bgItem && bgItem.visible !== false
                && (typeof bgItem.opacity !== "number" || bgItem.opacity > 0.01)
                && bgItem.color !== undefined;
            const bgAlpha = hasBgRect
                ? bgItem.color.a * (typeof bgItem.opacity === "number" ? bgItem.opacity : 1)
                : 0;

            if (Theme.paletteMode === "light" && btn.enabled
                    && typeof btn.variant === "string"
                    && (btn.variant === "neutral" || btn.variant === "danger")
                    && bgAlpha >= 0.95) {
                const bgLum = contrastLuminance(bgItem.color);
                if (bgLum + 1e-6 < 0.55) {
                    violations.push({
                        kind: "light_surface_luminance",
                        id: "light_bg:" + (node.objectName || btn.variant),
                        item: btn,
                        rect: node.rect,
                        message: "Light-theme " + btn.variant + " button has dark background "
                            + contrastColorHex(bgItem.color) + " (L=" + bgLum.toFixed(3) + " < 0.55): "
                            + layoutDescribeItem(btn, node.rect)
                    });
                }
            }

            const content = btn.contentItem;
            if (!content || content.visible === false)
                continue;
            if (!uiTestHarness.inheritsType(content, "QQuickText"))
                continue;
            if (!content.text || content.text.trim().length === 0)
                continue;
            if (!hasBgRect)
                continue;

            const bgColor = contrastEffectiveBackground(btn);
            const rawFg = content.color;
            const fgAlpha = rawFg.a * (typeof content.opacity === "number" ? content.opacity : 1)
                * (typeof btn.opacity === "number" ? btn.opacity : 1);
            const fgColor = contrastComposite(Qt.rgba(rawFg.r, rawFg.g, rawFg.b, fgAlpha), bgColor);
            const ratio = contrastRatio(fgColor, bgColor);

            const pxSize = content.font ? content.font.pixelSize : 14;
            const isBold = content.font && content.font.weight >= Font.Bold;
            const isLarge = pxSize >= 24 || (pxSize >= 19 && isBold);
            const minRatio = (!btn.enabled || isLarge) ? 3.0 : 4.5;

            if (ratio + 0.01 < minRatio) {
                violations.push({
                    kind: "button_contrast",
                    id: "contrast:" + (node.objectName || content.text.trim().slice(0, 24)),
                    item: btn,
                    rect: node.rect,
                    message: "Button text contrast " + ratio.toFixed(2) + ":1 < " + minRatio.toFixed(1) + ":1"
                        + " (fg=" + contrastColorHex(fgColor) + ", bg=" + contrastColorHex(bgColor)
                        + ", enabled=" + btn.enabled + "): "
                        + layoutDescribeItem(btn, node.rect)
                });
            }
        }
        return violations;
    }

    function auditLayoutContracts(target, viewport, options) {
        const opts = options ?? {};
        const allowlist = opts.allowlist ?? [];
        const all = [].concat(
            checkViewportBounds(target, viewport, opts),
            checkTextClipping(target, viewport, opts),
            checkSiblingInteractiveOverlaps(target, viewport, opts),
            checkCollapsedControls(target, viewport, opts),
            checkButtonContrast(target, viewport, opts),
            opts.skipTextContrast ? [] : checkTextContrast(target, viewport, opts)
        );
        const violations = [];
        const allowlisted = [];
        for (let i = 0; i < all.length; ++i) {
            const v = all[i];
            let matchedRule = null;
            for (let r = 0; r < allowlist.length; ++r) {
                const rule = allowlist[r];
                if (typeof rule.match === "function" && rule.match(v)) {
                    matchedRule = rule;
                    break;
                }
            }
            if (matchedRule)
                allowlisted.push(Object.assign({}, v, { ruleId: matchedRule.id, todo: matchedRule.todo }));
            else
                violations.push(v);
        }
        return {
            ok: violations.length === 0,
            violations: violations,
            allowlisted: allowlisted
        };
    }

    function captureUiScreenshot(item, screenName, viewportTag, themeTag, langTag, scaleValue) {
        const dir = uiTestHarness.uiCaptureDirectory();
        if (!dir || !item)
            return "";
        waitForRendering(item);
        const effectiveScale = (typeof scaleValue === "number" && scaleValue > 0) ? scaleValue : Theme.uiScale;
        const scaleTag = "scale" + Math.round(effectiveScale * 100);
        const fileName = screenName + "_" + viewportTag + "_" + themeTag + "_" + langTag + "_" + scaleTag + ".png";
        const fullPath = dir + "/" + fileName;
        // Standalone QQuickWindow contentItems (e.g. VoiceOverlay, BroadcastPictureInPicture)
        // are C++ QQuickRootItems without a QML engine, so item.grabToImage() cannot schedule
        // on them; use QtTest grabImage() (QQuickWindow::grabWindow) for standalone windows.
        const isStandaloneWindowRoot = item !== base.Window.contentItem
            && uiTestHarness.inheritsType(item, "QQuickRootItem");
        if (isStandaloneWindowRoot) {
            const img = grabImage(item);
            verify(img !== null && img.width > 0 && img.height > 0, "grabImage failed for " + fileName);
            img.save(fullPath);
            return fileName;
        }
        let done = false;
        let saved = false;
        const ok = item.grabToImage(result => {
            saved = result.saveToFile(fullPath);
            done = true;
        });
        verify(ok, "grabToImage failed to schedule for " + fileName);
        tryVerify(() => done, 5000, "grabToImage timed out for " + fileName);
        verify(saved, "Failed to save UI screenshot to " + fullPath);
        return fileName;
    }
}
