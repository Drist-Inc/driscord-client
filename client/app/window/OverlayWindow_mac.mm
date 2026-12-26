#import <Cocoa/Cocoa.h>
#include <QWindow>

void applyMacOverlayProperties(QWindow* window, bool interactive) {
    auto* view = reinterpret_cast<NSView*>(window->winId());
    auto* native = view.window;
    if (!native)
        return;
    native.hasShadow = NO;
    native.opaque = NO;
    native.backgroundColor = NSColor.clearColor;
    native.ignoresMouseEvents = !interactive;
    native.level = NSFloatingWindowLevel;
    native.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if ([native isKindOfClass:NSPanel.class])
        static_cast<NSPanel*>(native).hidesOnDeactivate = NO;
}
