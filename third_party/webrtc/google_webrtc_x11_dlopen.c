#include <X11/Xlib.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <string.h>

typedef XID Damage;
typedef XID XserverRegion;
typedef struct XFixesCursorImage XFixesCursorImage;

#define DRISCORD_X11_SHIM __attribute__((visibility("hidden")))

#define DRISCORD_LOAD_SYM(handle, sym_name, dst)                                                                       \
    do {                                                                                                               \
        void* driscord_sym_ = (handle) ? dlsym((handle), (sym_name)) : NULL;                                           \
        memcpy(&(dst), &driscord_sym_, sizeof(dst));                                                                   \
    } while (0)

/* ---- libXcomposite.so.1 ---- */

typedef struct {
    Bool (*query_extension)(Display*, int*, int*);
    Status (*query_version)(Display*, int*, int*);
    void (*redirect_window)(Display*, Window, int);
} DriscordXCompositeApi;

static DriscordXCompositeApi g_xcomposite;
static pthread_once_t g_xcomposite_once = PTHREAD_ONCE_INIT;

static void driscord_xcomposite_init(void) {
    void* handle = dlopen("libXcomposite.so.1", RTLD_LAZY | RTLD_LOCAL);
    DRISCORD_LOAD_SYM(handle, "XCompositeQueryExtension", g_xcomposite.query_extension);
    DRISCORD_LOAD_SYM(handle, "XCompositeQueryVersion", g_xcomposite.query_version);
    DRISCORD_LOAD_SYM(handle, "XCompositeRedirectWindow", g_xcomposite.redirect_window);
}

static const DriscordXCompositeApi* driscord_xcomposite(void) {
    pthread_once(&g_xcomposite_once, driscord_xcomposite_init);
    return &g_xcomposite;
}

DRISCORD_X11_SHIM Bool XCompositeQueryExtension(Display* dpy, int* event_base_return, int* error_base_return) {
    const DriscordXCompositeApi* api = driscord_xcomposite();
    return api->query_extension ? api->query_extension(dpy, event_base_return, error_base_return) : False;
}

DRISCORD_X11_SHIM Status XCompositeQueryVersion(Display* dpy, int* major_version_return, int* minor_version_return) {
    const DriscordXCompositeApi* api = driscord_xcomposite();
    return api->query_version ? api->query_version(dpy, major_version_return, minor_version_return) : 0;
}

DRISCORD_X11_SHIM void XCompositeRedirectWindow(Display* dpy, Window window, int update) {
    const DriscordXCompositeApi* api = driscord_xcomposite();
    if (api->redirect_window)
        api->redirect_window(dpy, window, update);
}

/* ---- libXdamage.so.1 ---- */

typedef struct {
    Bool (*query_extension)(Display*, int*, int*);
    Damage (*create)(Display*, Drawable, int);
    void (*destroy)(Display*, Damage);
    void (*subtract)(Display*, Damage, XserverRegion, XserverRegion);
} DriscordXDamageApi;

static DriscordXDamageApi g_xdamage;
static pthread_once_t g_xdamage_once = PTHREAD_ONCE_INIT;

static void driscord_xdamage_init(void) {
    void* handle = dlopen("libXdamage.so.1", RTLD_LAZY | RTLD_LOCAL);
    DRISCORD_LOAD_SYM(handle, "XDamageQueryExtension", g_xdamage.query_extension);
    DRISCORD_LOAD_SYM(handle, "XDamageCreate", g_xdamage.create);
    DRISCORD_LOAD_SYM(handle, "XDamageDestroy", g_xdamage.destroy);
    DRISCORD_LOAD_SYM(handle, "XDamageSubtract", g_xdamage.subtract);
}

static const DriscordXDamageApi* driscord_xdamage(void) {
    pthread_once(&g_xdamage_once, driscord_xdamage_init);
    return &g_xdamage;
}

DRISCORD_X11_SHIM Bool XDamageQueryExtension(Display* dpy, int* event_base_return, int* error_base_return) {
    const DriscordXDamageApi* api = driscord_xdamage();
    return api->query_extension ? api->query_extension(dpy, event_base_return, error_base_return) : False;
}

DRISCORD_X11_SHIM Damage XDamageCreate(Display* dpy, Drawable drawable, int level) {
    const DriscordXDamageApi* api = driscord_xdamage();
    return api->create ? api->create(dpy, drawable, level) : None;
}

DRISCORD_X11_SHIM void XDamageDestroy(Display* dpy, Damage damage) {
    const DriscordXDamageApi* api = driscord_xdamage();
    if (api->destroy)
        api->destroy(dpy, damage);
}

DRISCORD_X11_SHIM void XDamageSubtract(Display* dpy, Damage damage, XserverRegion repair, XserverRegion parts) {
    const DriscordXDamageApi* api = driscord_xdamage();
    if (api->subtract)
        api->subtract(dpy, damage, repair, parts);
}

/* ---- libXfixes.so.3 ---- */

typedef struct {
    Bool (*query_extension)(Display*, int*, int*);
    void (*select_cursor_input)(Display*, Window, unsigned long);
    XFixesCursorImage* (*get_cursor_image)(Display*);
    XserverRegion (*create_region)(Display*, XRectangle*, int);
    void (*destroy_region)(Display*, XserverRegion);
    XRectangle* (*fetch_region_and_bounds)(Display*, XserverRegion, int*, XRectangle*);
} DriscordXFixesApi;

static DriscordXFixesApi g_xfixes;
static pthread_once_t g_xfixes_once = PTHREAD_ONCE_INIT;

static void driscord_xfixes_init(void) {
    void* handle = dlopen("libXfixes.so.3", RTLD_LAZY | RTLD_LOCAL);
    DRISCORD_LOAD_SYM(handle, "XFixesQueryExtension", g_xfixes.query_extension);
    DRISCORD_LOAD_SYM(handle, "XFixesSelectCursorInput", g_xfixes.select_cursor_input);
    DRISCORD_LOAD_SYM(handle, "XFixesGetCursorImage", g_xfixes.get_cursor_image);
    DRISCORD_LOAD_SYM(handle, "XFixesCreateRegion", g_xfixes.create_region);
    DRISCORD_LOAD_SYM(handle, "XFixesDestroyRegion", g_xfixes.destroy_region);
    DRISCORD_LOAD_SYM(handle, "XFixesFetchRegionAndBounds", g_xfixes.fetch_region_and_bounds);
}

static const DriscordXFixesApi* driscord_xfixes(void) {
    pthread_once(&g_xfixes_once, driscord_xfixes_init);
    return &g_xfixes;
}

DRISCORD_X11_SHIM Bool XFixesQueryExtension(Display* dpy, int* event_base_return, int* error_base_return) {
    const DriscordXFixesApi* api = driscord_xfixes();
    return api->query_extension ? api->query_extension(dpy, event_base_return, error_base_return) : False;
}

DRISCORD_X11_SHIM void XFixesSelectCursorInput(Display* dpy, Window win, unsigned long event_mask) {
    const DriscordXFixesApi* api = driscord_xfixes();
    if (api->select_cursor_input)
        api->select_cursor_input(dpy, win, event_mask);
}

DRISCORD_X11_SHIM XFixesCursorImage* XFixesGetCursorImage(Display* dpy) {
    const DriscordXFixesApi* api = driscord_xfixes();
    return api->get_cursor_image ? api->get_cursor_image(dpy) : NULL;
}

DRISCORD_X11_SHIM XserverRegion XFixesCreateRegion(Display* dpy, XRectangle* rectangles, int nrectangles) {
    const DriscordXFixesApi* api = driscord_xfixes();
    return api->create_region ? api->create_region(dpy, rectangles, nrectangles) : None;
}

DRISCORD_X11_SHIM void XFixesDestroyRegion(Display* dpy, XserverRegion region) {
    const DriscordXFixesApi* api = driscord_xfixes();
    if (api->destroy_region)
        api->destroy_region(dpy, region);
}

DRISCORD_X11_SHIM XRectangle*
XFixesFetchRegionAndBounds(Display* dpy, XserverRegion region, int* nrectangles_ret, XRectangle* bounds) {
    const DriscordXFixesApi* api = driscord_xfixes();
    if (api->fetch_region_and_bounds)
        return api->fetch_region_and_bounds(dpy, region, nrectangles_ret, bounds);
    if (nrectangles_ret)
        *nrectangles_ret = 0;
    return NULL;
}

/* ---- libXrandr.so.2 ---- */

typedef struct {
    Bool (*query_extension)(Display*, int*, int*);
    Status (*query_version)(Display*, int*, int*);
    void (*select_input)(Display*, Window, int);
    int (*update_configuration)(XEvent*);
} DriscordXRandrApi;

static DriscordXRandrApi g_xrandr;
static pthread_once_t g_xrandr_once = PTHREAD_ONCE_INIT;

static void driscord_xrandr_init(void) {
    void* handle = dlopen("libXrandr.so.2", RTLD_LAZY | RTLD_LOCAL);
    DRISCORD_LOAD_SYM(handle, "XRRQueryExtension", g_xrandr.query_extension);
    DRISCORD_LOAD_SYM(handle, "XRRQueryVersion", g_xrandr.query_version);
    DRISCORD_LOAD_SYM(handle, "XRRSelectInput", g_xrandr.select_input);
    DRISCORD_LOAD_SYM(handle, "XRRUpdateConfiguration", g_xrandr.update_configuration);
}

static const DriscordXRandrApi* driscord_xrandr(void) {
    pthread_once(&g_xrandr_once, driscord_xrandr_init);
    return &g_xrandr;
}

DRISCORD_X11_SHIM Bool XRRQueryExtension(Display* dpy, int* event_base_return, int* error_base_return) {
    const DriscordXRandrApi* api = driscord_xrandr();
    return api->query_extension ? api->query_extension(dpy, event_base_return, error_base_return) : False;
}

DRISCORD_X11_SHIM Status XRRQueryVersion(Display* dpy, int* major_version_return, int* minor_version_return) {
    const DriscordXRandrApi* api = driscord_xrandr();
    return api->query_version ? api->query_version(dpy, major_version_return, minor_version_return) : 0;
}

DRISCORD_X11_SHIM void XRRSelectInput(Display* dpy, Window window, int mask) {
    const DriscordXRandrApi* api = driscord_xrandr();
    if (api->select_input)
        api->select_input(dpy, window, mask);
}

DRISCORD_X11_SHIM int XRRUpdateConfiguration(XEvent* event) {
    const DriscordXRandrApi* api = driscord_xrandr();
    return api->update_configuration ? api->update_configuration(event) : 0;
}

/* ---- libXtst.so.6 ---- */

typedef struct {
    Bool (*query_extension)(Display*, int*, int*, int*, int*);
    int (*grab_control)(Display*, Bool);
} DriscordXTestApi;

static DriscordXTestApi g_xtest;
static pthread_once_t g_xtest_once = PTHREAD_ONCE_INIT;

static void driscord_xtest_init(void) {
    void* handle = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
    DRISCORD_LOAD_SYM(handle, "XTestQueryExtension", g_xtest.query_extension);
    DRISCORD_LOAD_SYM(handle, "XTestGrabControl", g_xtest.grab_control);
}

static const DriscordXTestApi* driscord_xtest(void) {
    pthread_once(&g_xtest_once, driscord_xtest_init);
    return &g_xtest;
}

DRISCORD_X11_SHIM Bool XTestQueryExtension(Display* dpy, int* event_basep, int* error_basep, int* majorp, int* minorp) {
    const DriscordXTestApi* api = driscord_xtest();
    return api->query_extension ? api->query_extension(dpy, event_basep, error_basep, majorp, minorp) : False;
}

DRISCORD_X11_SHIM int XTestGrabControl(Display* dpy, Bool impervious) {
    const DriscordXTestApi* api = driscord_xtest();
    return api->grab_control ? api->grab_control(dpy, impervious) : 0;
}
