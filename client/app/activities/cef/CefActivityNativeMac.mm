#include "activities/cef/CefActivityRuntime.h"
#include <QCoreApplication>

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "include/cef_application_mac.h"
#import <Cocoa/Cocoa.h>

@interface DriscordCefApplication : NSApplication <CefAppProtocol> {
    BOOL handlingSendEvent_;
}
@end
@implementation DriscordCefApplication
- (BOOL)isHandlingSendEvent {
    return handlingSendEvent_;
}
- (void)setHandlingSendEvent:(BOOL)value {
    handlingSendEvent_ = value;
}
- (void)sendEvent:(NSEvent*)event {
    CefScopedSendingEvent scope;
    [super sendEvent:event];
}
- (void)terminate:(id)sender {
    if (QCoreApplication::instance())
        // Qt's Cocoa quit path sends terminate: back to NSApp.
        QCoreApplication::exit(0);
    else
        [super terminate:sender];
}
@end

void terminateCefActivitiesMacApplication() { [NSApp terminate:nil]; }

void prepareCefActivitiesMacApplication() {
    // Cocoa needs this class before QApplication. Only the helper executes child processes.
    [DriscordCefApplication sharedApplication];
    if (![NSApp isKindOfClass:[DriscordCefApplication class]])
        qFatal("CEF application preparation must run before QApplication");
}
#else
void prepareCefActivitiesMacApplication() {}
#endif
