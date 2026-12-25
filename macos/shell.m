// macOS application: windows, file opening and frame timing.
#import <AppKit/AppKit.h>
#include <sys/sysctl.h>
#include <time.h>
#import "presenter.h"

#pragma mark - Tracing

static BOOL gTrace;

// GIFVIEW_TRACE=1 prints milliseconds since the kernel created the process.
static void trace(const char *event) {
    if (!gTrace) return;
    static double start;
    if (!start) {
        struct kinfo_proc info;
        size_t size = sizeof info;
        int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
        sysctl(mib, 4, &info, &size, NULL, 0);
        start = info.kp_proc.p_starttime.tv_sec * 1e3 + info.kp_proc.p_starttime.tv_usec / 1e3;
    }
    double now = clock_gettime_nsec_np(CLOCK_REALTIME) / 1e6;
    fprintf(stderr, "%8.2f %s\n", now - start, event);
}

#pragma mark - Movie

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

// One open file. Decoding runs on `_queue`, one frame ahead of the display.
@interface Movie : NSObject
@property(readonly) uint32_t width, height;
@property(readonly) CALayer *layer;
- (instancetype)initWithPath:(const char *)path;
// Blocks until the first frame is ready. Returns an error message or nil.
- (NSString *)waitForFirstFrame;
- (void)start;
- (void)setVisible:(BOOL)visible;
- (void)stop;
@end

@implementation Movie {
    dispatch_queue_t _queue;
    dispatch_semaphore_t _firstFrame;
    dispatch_source_t _timer;
    GVPresenter *_presenter;
    gv_gif *_gif;
    NSString *_error;
    uint32_t _delay;     // Of the prepared frame, in ms.
    uint64_t _due;       // When to show the prepared frame.
    uint64_t _lastShown;
    BOOL _hidden, _waiting, _stopped;
}

- (instancetype)initWithPath:(const char *)path {
    self = [super init];
    _queue = dispatch_queue_create_with_target(
        "decode", DISPATCH_QUEUE_SERIAL, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
    _firstFrame = dispatch_semaphore_create(0);
    NSString *copy = @(path);
    dispatch_async(_queue, ^{
        [self openPath:copy.fileSystemRepresentation];
        dispatch_semaphore_signal(self->_firstFrame);
    });
    return self;
}

- (void)openPath:(const char *)path {
    char error[256];
    _gif = gv_open(path, error, sizeof error);
    if (!_gif) {
        _error = @(error);
        return;
    }
    gv_size(_gif, &_width, &_height);
    if (gv_advance(_gif, &_delay) != GV_FRAME) {
        _error = @"The file has no readable images.";
        return;
    }
    _presenter = [[GVPresenter alloc] initWithWidth:_width height:_height];
    [_presenter prepare:_gif];
    trace("first frame decoded");
}

- (void)dealloc {
    gv_close(_gif);
}

- (CALayer *)layer {
    return _presenter.layer;
}

- (NSString *)waitForFirstFrame {
    dispatch_semaphore_wait(_firstFrame, DISPATCH_TIME_FOREVER);
    return _error;
}

- (void)start {
    _due = now_ns();
    _timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    __weak Movie *weakSelf = self;
    dispatch_source_set_event_handler(_timer, ^{ [weakSelf frameDue]; });
    dispatch_activate(_timer);
    [self frameDue];
}

// The prepared frame's time has come. Shows it and prepares the next one.
- (void)frameDue {
    if (_stopped) return;
    if (_hidden) {
        _waiting = YES;
        return;
    }
    uint64_t now = now_ns(), length = _delay * NSEC_PER_MSEC;
    if (now > _due + NSEC_PER_SEC) _due = now;  // Do not chase long stalls.
    // Skip a frame whose time has already passed, but keep some motion.
    if (now < _due + length || now > _lastShown + 100 * NSEC_PER_MSEC) {
        [_presenter show];
        _lastShown = now;
    }
    _due += length;
    dispatch_async(_queue, ^{
        int result = gv_advance(self->_gif, &self->_delay);
        if (result == GV_FRAME) {
            [self->_presenter prepare:self->_gif];
            dispatch_async(dispatch_get_main_queue(), ^{ [self framePrepared]; });
        } else {
            // Nothing more to decode; the presenter keeps the last frame.
            gv_close(self->_gif);
            self->_gif = NULL;
        }
    });
}

- (void)framePrepared {
    if (_stopped) return;
    uint64_t now = now_ns();
    if (now >= _due) return [self frameDue];
    dispatch_source_set_timer(_timer, dispatch_time(DISPATCH_TIME_NOW, _due - now),
                              DISPATCH_TIME_FOREVER, NSEC_PER_MSEC);
}

- (void)setVisible:(BOOL)visible {
    _hidden = !visible;
    if (visible && _waiting) {
        _waiting = NO;
        _due = now_ns();
        [self frameDue];
    }
}

- (void)stop {
    _stopped = YES;
    if (_timer) dispatch_source_cancel(_timer);
}
@end

#pragma mark - Application

@interface App : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end

@implementation App {
    Movie *_initial;  // From the command line, already decoding.
    NSString *_initialPath;
    NSMutableDictionary<NSValue *, NSWindow *> *_windows;
    NSMutableDictionary<NSValue *, Movie *> *_movies;
}

- (instancetype)initWithPath:(const char *)path {
    self = [super init];
    _windows = [NSMutableDictionary new];
    _movies = [NSMutableDictionary new];
    if (path) {
        _initialPath = @(path);
        _initial = [[Movie alloc] initWithPath:path];
    }
    return self;
}

- (void)applicationWillFinishLaunching:(NSNotification *)note {
    (void)note;
    trace("will finish launching");
    if (_initial) [self showMovie:_initial path:_initialPath];
    _initial = nil;
    // Not needed for the first frame.
    dispatch_async(dispatch_get_main_queue(), ^{ [self buildMenu]; });
}

- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls {
    (void)app;
    trace("open request");
    // Start all decoders first, then build the windows.
    NSMutableArray<Movie *> *movies = [NSMutableArray new];
    for (NSURL *url in urls)
        [movies addObject:[[Movie alloc] initWithPath:url.fileSystemRepresentation]];
    for (NSUInteger i = 0; i < urls.count; i++) [self showMovie:movies[i] path:urls[i].path];
}

- (void)showMovie:(Movie *)movie path:(NSString *)path {
    NSString *error = [movie waitForFirstFrame];
    if (error) {
        NSAlert *alert = [NSAlert new];
        alert.messageText =
            [NSString stringWithFormat:@"Cannot open “%@”", path.lastPathComponent];
        alert.informativeText = error;
        // Deferred so that it cannot hold up launching. Not dispatch_async: a
        // modal loop inside a main queue block would stall other movies.
        [self performSelector:@selector(showAlert:) withObject:alert afterDelay:0];
        return;
    }

    // One image pixel per point, shrunk to fit the screen.
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSRect screen = NSScreen.mainScreen.visibleFrame;
    NSSize room = [NSWindow contentRectForFrameRect:screen styleMask:style].size;
    double scale = MIN(1, MIN(room.width / movie.width, room.height / movie.height));
    NSSize size = NSMakeSize(MAX(1, round(movie.width * scale)), MAX(1, round(movie.height * scale)));

    NSWindow *window = [[NSWindow alloc] initWithContentRect:(NSRect){NSZeroPoint, size}
                                                   styleMask:style
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    window.releasedWhenClosed = NO;
    window.restorable = NO;
    window.animationBehavior = NSWindowAnimationBehaviorNone;
    window.tabbingMode = NSWindowTabbingModeDisallowed;
    window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    window.contentAspectRatio = size;
    window.title = path.lastPathComponent;
    window.delegate = self;
    NSView *view = window.contentView;
    view.layer = movie.layer;
    view.wantsLayer = YES;
    [window center];

    NSValue *key = [NSValue valueWithNonretainedObject:window];
    _windows[key] = window;
    _movies[key] = movie;
    [movie start];
    [NSApp activate];
    [window makeKeyAndOrderFront:nil];
    trace("window ordered front");
    if (gTrace) {
        [CATransaction flush];
        trace("first frame committed");
        if (getenv("GIFVIEW_EXIT")) _exit(0);
    }
}

- (void)showAlert:(NSAlert *)alert {
    [NSApp activate];
    [alert runModal];
}

- (void)windowDidChangeOcclusionState:(NSNotification *)note {
    NSWindow *window = note.object;
    [_movies[[NSValue valueWithNonretainedObject:window]]
        setVisible:(window.occlusionState & NSWindowOcclusionStateVisible) != 0];
}

- (void)windowWillClose:(NSNotification *)note {
    NSValue *key = [NSValue valueWithNonretainedObject:note.object];
    [_movies[key] stop];
    [_movies removeObjectForKey:key];
    [_windows removeObjectForKey:key];
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication *)app {
    (void)app;
    return YES;
}

- (void)openDocument:(id)sender {
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = YES;
    if ([panel runModal] == NSModalResponseOK) [self application:NSApp openURLs:panel.URLs];
}

- (void)buildMenu {
    NSMenu *bar = [NSMenu new];
    NSMenu *app = [NSMenu new];
    [app addItemWithTitle:@"Quit GifView" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu *file = [[NSMenu alloc] initWithTitle:@"File"];
    [file addItemWithTitle:@"Open…" action:@selector(openDocument:) keyEquivalent:@"o"];
    [file addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    for (NSMenu *menu in @[ app, file ]) {
        NSMenuItem *item = [NSMenuItem new];
        item.submenu = menu;
        [bar addItem:item];
    }
    NSApp.mainMenu = bar;
}
@end

int gv_shell_main(const char *path) {
    @autoreleasepool {
        gTrace = getenv("GIFVIEW_TRACE") != NULL;
        trace("main");
        App *app = [[App alloc] initWithPath:path];
        // The path was handled above; AppKit must not open it again.
        [NSUserDefaults.standardUserDefaults
            registerDefaults:@{@"NSTreatUnknownArgumentsAsOpen" : @"NO"}];
        [NSApplication sharedApplication];
        trace("NSApplication created");
        NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
        NSApp.delegate = app;
        [NSApp run];
    }
    return 0;
}
