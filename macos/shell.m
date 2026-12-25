// macOS application: launching, opening files and the menu.
#import <AppKit/AppKit.h>
#include <sys/sysctl.h>
#include <time.h>
#include "trace.h"
#import "viewer.h"

#pragma mark - Tracing

static BOOL gTrace;

// Prints milliseconds since the kernel created the process.
void trace(const char *event) {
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

void traceFirstFrame(void) {
    if (!gTrace) return;
    trace("first frame committed");
    if (getenv("GIFVIEW_EXIT")) _exit(0);
}

#pragma mark - Application

@interface App : NSObject <NSApplicationDelegate>
@end

@implementation App {
    Movie *_initial;  // From the command line, already decoding.
    NSURL *_initialURL;
    NSMutableSet<Viewer *> *_viewers;
}

- (instancetype)initWithPath:(const char *)path {
    self = [super init];
    _viewers = [NSMutableSet new];
    if (path) {
        _initialURL = [NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil];
        _initial = [[Movie alloc] initWithPath:_initialURL.path];
    }
    return self;
}

- (void)applicationWillFinishLaunching:(NSNotification *)note {
    (void)note;
    trace("will finish launching");
    if (_initial) [self showMovie:_initial url:_initialURL];
    _initial = nil;
    // Not needed for the first frame.
    dispatch_async(dispatch_get_main_queue(), ^{ [self buildMenu]; });
}

- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls {
    (void)app;
    trace("open request");
    // Start all decoders first, then build the windows.
    NSMutableArray<Movie *> *movies = [NSMutableArray new];
    for (NSURL *url in urls) [movies addObject:[[Movie alloc] initWithPath:url.path]];
    for (NSUInteger i = 0; i < urls.count; i++) [self showMovie:movies[i] url:urls[i]];
}

- (void)showMovie:(Movie *)movie url:(NSURL *)url {
    NSString *error = [movie waitForFirstFrame];
    if (error) {
        NSAlert *alert = [NSAlert new];
        alert.messageText = [NSString stringWithFormat:@"Cannot open “%@”", url.lastPathComponent];
        alert.informativeText = error;
        // Deferred so that it cannot hold up launching. Not dispatch_async: a
        // modal loop inside a main queue block would stall other movies.
        [self performSelector:@selector(showAlert:) withObject:alert afterDelay:0];
        return;
    }
    Viewer *viewer = [[Viewer alloc] initWithMovie:movie url:url];
    __weak App *weakSelf = self;
    __weak Viewer *weakViewer = viewer;
    viewer.onClose = ^{ [weakSelf viewerClosed:weakViewer]; };
    [_viewers addObject:viewer];
}

- (void)viewerClosed:(Viewer *)viewer {
    // The window is still in the middle of closing.
    dispatch_async(dispatch_get_main_queue(), ^{ [self->_viewers removeObject:viewer]; });
}

- (void)showAlert:(NSAlert *)alert {
    [NSApp activate];
    [alert runModal];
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
    NSMenu *app = [NSMenu new];
    [app addItemWithTitle:@"Quit GifView" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu *file = [[NSMenu alloc] initWithTitle:@"File"];
    [file addItemWithTitle:@"Open…" action:@selector(openDocument:) keyEquivalent:@"o"];
    [file addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    NSMenu *view = [[NSMenu alloc] initWithTitle:@"View"];
    [view addItemWithTitle:@"Enter Full Screen"
                    action:@selector(toggleFullScreen:)
             keyEquivalent:@"f"]
        .keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    NSMenu *bar = [NSMenu new];
    for (NSMenu *menu in @[ app, file, view ]) {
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
