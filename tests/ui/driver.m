// UI checks, injected into the app by run.py. A background thread plays the
// user: it acts on the main thread and waits in between.
#import <AppKit/AppKit.h>

static int gFailures;

static void check(BOOL ok, NSString *what) {
    fprintf(stderr, "%s %s\n", ok ? "ok  " : "FAIL", what.UTF8String);
    if (!ok) gFailures++;
}

static void checkEqual(id got, id expected, NSString *what) {
    BOOL ok = [got isEqual:expected];
    check(ok, ok ? what : [NSString stringWithFormat:@"%@: got %@, expected %@", what, got, expected]);
}

static void onMain(void (^block)(void)) { dispatch_sync(dispatch_get_main_queue(), block); }
static void pause_(double seconds) { [NSThread sleepForTimeInterval:seconds]; }

static BOOL waitFor(double seconds, BOOL (^condition)(void)) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    __block BOOL met = NO;
    do {
        onMain(^{ met = condition(); });
        if (met) return YES;
        pause_(0.02);
    } while (end.timeIntervalSinceNow > 0);
    return NO;
}

#pragma mark Main thread helpers

static NSArray<NSWindow *> *viewers(void) {
    NSMutableArray *found = [NSMutableArray new];
    for (NSWindow *window in NSApp.windows)
        if (window.toolbar && window.visible) [found addObject:window];
    return found;
}

static NSToolbarItem *item(NSWindow *window, NSString *identifier) {
    for (NSToolbarItem *item in window.toolbar.items)
        if ([item.itemIdentifier isEqual:identifier]) return item;
    return nil;
}

static void press(NSWindow *window, NSString *identifier) {
    NSToolbarItem *target = item(window, identifier);
    [NSApp sendAction:target.action to:target.target from:target];
}

static void key(NSWindow *window, unichar character) {
    NSString *text = [NSString stringWithCharacters:&character length:1];
    [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:window.windowNumber
                                        context:nil
                                     characters:text
                    charactersIgnoringModifiers:text
                                      isARepeat:NO
                                        keyCode:0]];
}

static NSPopUpButton *findPopUp(NSView *view) {
    if ([view isKindOfClass:NSPopUpButton.class]) return (NSPopUpButton *)view;
    for (NSView *child in view.subviews) {
        NSPopUpButton *found = findPopUp(child);
        if (found) return found;
    }
    return nil;
}

static NSPopUpButton *sortButton(NSWindow *window) {
    return findPopUp(window.contentView.superview);
}

static void openFiles(NSArray<NSString *> *names) {
    NSMutableArray *urls = [NSMutableArray new];
    for (NSString *name in names)
        [urls addObject:[NSURL fileURLWithPath:[@(getenv("UI_FILES")) stringByAppendingPathComponent:name]]];
    [NSApp.delegate application:NSApp openURLs:urls];
}

#pragma mark Checks

static void checkIcons(NSWindow *window, NSString *state) {
    onMain(^{
        NSMutableArray *missing = [NSMutableArray new];
        for (NSToolbarItem *item in window.toolbar.items)
            if (!item.image) [missing addObject:item.itemIdentifier];
        checkEqual(missing, @[], [@"no missing icons, " stringByAppendingString:state]);
    });
}

static void checkToolbar(NSWindow *window) {
    onMain(^{
        checkEqual(@(window.toolbar.items.count), @7, @"toolbar has all buttons");
        checkEqual(@(window.toolbar.visibleItems.count), @7, @"no button is in the overflow menu");
    });
    checkIcons(window, @"idle");
    onMain(^{
        press(window, @"slideshow");
        press(window, @"pause");
    });
    checkIcons(window, @"slideshow on and paused");
    onMain(^{
        press(window, @"slideshow");
        press(window, @"pause");
    });
}

// The icon in the title bar that can be dragged as the file.
static void checkFileIcon(NSWindow *window) {
    onMain(^{
        NSMutableArray *files = [NSMutableArray new], *titles = [NSMutableArray new];
        for (int i = 0; i < 3; i++) {
            [files addObject:window.representedURL.lastPathComponent ?: @"none"];
            [titles addObject:window.title];
            key(window, NSRightArrowFunctionKey);
        }
        checkEqual(files, titles, @"title bar icon follows the current file");
        check([window standardWindowButton:NSWindowDocumentIconButton].image != nil, @"title bar has a file icon");
        check([window.representedURL checkResourceIsReachableAndReturnError:NULL], @"title bar icon is an existing file");
    });
}

// Height of the menu window that is on screen now, or 0.
static double openMenuHeight(void) {
    NSArray *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary *info in windows)
        if ([info[(id)kCGWindowOwnerPID] intValue] == getpid() &&
            [info[(id)kCGWindowLayer] intValue] == NSPopUpMenuWindowLevel)
            return [info[(id)kCGWindowBounds][@"Height"] doubleValue];
    return 0;
}

// Height of a menu that `open` shows, which must block until it is closed.
static double heightWhileOpen(NSMenu *menu, void (^open)(void)) {
    __block double height = 0;
    // A click or a focus change elsewhere can dismiss the menu; then there is
    // nothing to measure and it is opened again.
    for (int attempt = 0; attempt < 3 && height == 0; attempt++) {
        // Outside of the main queue, which would be stuck while it is open.
        CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopDefaultMode, open);
        CFRunLoopWakeUp(CFRunLoopGetMain());
        waitFor(3, ^BOOL { return openMenuHeight() > 0; });
        pause_(0.3);
        onMain(^{
            height = openMenuHeight();
            [menu cancelTracking];
        });
        waitFor(3, ^BOOL { return openMenuHeight() == 0; });
    }
    return height;
}

// AppKit can hide items that the menu object has, so this opens the menu and
// compares it with a plain menu of the same length.
static void checkSortMenu(NSWindow *window) {
    __block NSPopUpButton *button;
    __block NSMenu *plain;
    onMain(^{
        button = sortButton(window);
        plain = [NSMenu new];
        for (NSString *title in @[ @"Name", @"Date Created", @"Date Added", @"Size" ])
            [plain addItemWithTitle:title action:NULL keyEquivalent:@""];
    });
    double expected = heightWhileOpen(plain, ^{
        [plain popUpMenuPositioningItem:nil atLocation:NSZeroPoint inView:button];
    });
    double height = heightWhileOpen(button.menu, ^{ [button performClick:nil]; });
    check(height > 0 && fabs(height - expected) < 5,
          [NSString stringWithFormat:@"sort menu shows four orders (height %.0f, expected %.0f)", height, expected]);
}

static void checkOrder(NSWindow *window, NSInteger order, NSString *name, NSArray *expected) {
    onMain(^{
        NSMenu *menu = ((NSMenuToolbarItem *)item(window, @"order")).menu;
        [menu performActionForItemAtIndex:[menu indexOfItemWithTag:order]];
        NSMutableArray *checked = [NSMutableArray new];
        for (NSMenuItem *choice in menu.itemArray)
            if (choice.state) [checked addObject:@(choice.tag)];
        checkEqual(checked, @[ @(order) ], [name stringByAppendingString:@": one checkmark"]);

        for (int i = 0; i < 10 && ![window.title isEqual:expected[0]]; i++) key(window, NSRightArrowFunctionKey);
        NSMutableArray *right = [NSMutableArray arrayWithObject:window.title], *left = [NSMutableArray new];
        for (int i = 0; i < 4; i++) {
            key(window, NSRightArrowFunctionKey);
            [right addObject:window.title];
        }
        for (int i = 0; i < 4; i++) {
            key(window, NSLeftArrowFunctionKey);
            [left addObject:window.title];
        }
        checkEqual(right, [expected arrayByAddingObject:expected[0]], [name stringByAppendingString:@": right arrow"]);
        checkEqual(left, expected.reverseObjectEnumerator.allObjects, [name stringByAppendingString:@": left arrow"]);
    });
}

static int frameChanges(NSWindow *window, double seconds) {
    __block int changes = 0;
    __block id last;
    onMain(^{ last = window.contentView.layer.sublayers.firstObject.contents; });
    for (int i = 0; i < seconds * 50; i++) {
        pause_(0.02);
        onMain(^{
            id contents = window.contentView.layer.sublayers.firstObject.contents;
            changes += contents != last;
            last = contents;
        });
    }
    return changes;
}

// Playback stops in hidden windows, so stay above other apps in every Space.
static void keepVisible(NSWindow *window, BOOL keep) {
    onMain(^{
        window.level = keep ? NSStatusWindowLevel : NSNormalWindowLevel;
        window.collectionBehavior = keep ? NSWindowCollectionBehaviorCanJoinAllSpaces
                                         : NSWindowCollectionBehaviorFullScreenPrimary;
    });
    if (!keep) return;
    BOOL visible = waitFor(5, ^BOOL { return (window.occlusionState & NSWindowOcclusionStateVisible) != 0; });
    check(visible, @"window is visible (is the screen locked?)");
}

static void checkPause(NSWindow *window) {
    onMain(^{ while (![window.title isEqual:@"1.gif"]) key(window, NSRightArrowFunctionKey); });
    check(frameChanges(window, 0.5) > 3, @"animation plays");
    onMain(^{ key(window, ' '); });
    pause_(0.1);
    checkEqual(@(frameChanges(window, 0.5)), @0, @"space pauses");
    onMain(^{ key(window, ' '); });
    check(frameChanges(window, 0.5) > 3, @"space resumes");
}

static void checkSlideshow(NSWindow *window) {
    // 1.gif loops every 0.5 s and 2.gif is a still image.
    NSDate *start = [NSDate date];
    onMain(^{
        key(window, NSRightArrowFunctionKey);
        key(window, NSLeftArrowFunctionKey);
        press(window, @"slideshow");
    });
    BOOL moved = waitFor(8, ^{ return [window.title isEqual:@"2.gif"]; });
    double first = -start.timeIntervalSinceNow;
    check(moved && first > 4.8 && first < 6, [NSString stringWithFormat:@"slideshow leaves a short loop after 5 s (%.1f s)", first]);
    moved = waitFor(8, ^{ return [window.title isEqual:@"10.gif"]; });
    double second = -start.timeIntervalSinceNow - first;
    check(moved && second > 4.8 && second < 6, [NSString stringWithFormat:@"slideshow leaves a still image after 5 s (%.1f s)", second]);
    onMain(^{ press(window, @"slideshow"); });
}

static void checkFullScreen(NSWindow *window) {
    BOOL (^isFull)(void) = ^BOOL { return (window.styleMask & NSWindowStyleMaskFullScreen) != 0; };
    onMain(^{ press(window, @"fullscreen"); });
    check(waitFor(4, isFull), @"button enters full screen");
    pause_(1);
    onMain(^{ key(window, 0x1b); });
    check(waitFor(4, ^BOOL { return !isFull(); }), @"escape leaves full screen");
    pause_(1);
}

static void checkManyWindows(NSWindow *window) {
    onMain(^{ openFiles(@[ @"10.gif" ]); });
    pause_(0.4);
    onMain(^{ openFiles(@[ @"2.gif", @"B.GIF" ]); });
    pause_(0.4);
    onMain(^{
        checkEqual(@(viewers().count), @4, @"four windows open");
        for (NSWindow *each in viewers())
            checkEqual(@(each.toolbar.items.count), @7, [@"own toolbar: " stringByAppendingString:each.title]);
        press(window, @"pause");
        NSMutableArray *paused = [NSMutableArray new];
        for (NSWindow *each in viewers())
            if ([item(each, @"pause").label isEqual:@"Play"]) [paused addObject:each];
        checkEqual(paused, @[ window ], @"pausing affects one window");
        for (NSWindow *each in viewers()) [each performClose:nil];
    });
    pause_(0.4);
    onMain(^{
        checkEqual(@(viewers().count), @0, @"all windows close");
        openFiles(@[ @"1.gif" ]);
    });
    pause_(0.4);
    onMain(^{ checkEqual(@(viewers().count), @1, @"app keeps running and opens again"); });
}

static void checkUnreadable(void) {
    onMain(^{ openFiles(@[ @"3.gif" ]); });
    check(waitFor(3, ^BOOL { return NSApp.modalWindow != nil; }), @"unreadable file shows an alert");
    onMain(^{
        [NSApp stopModal];
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0]
                 atStart:YES];
    });
    check(waitFor(3, ^BOOL { return NSApp.modalWindow == nil; }), @"app continues after the alert");
}

static void run(void) {
    if (!waitFor(5, ^BOOL { return viewers().count == 1 && viewers()[0].toolbar.items.count; })) {
        check(NO, @"window with a toolbar opens");
        exit(1);
    }
    pause_(0.5);
    __block NSWindow *window;
    onMain(^{ window = viewers()[0]; });
    checkToolbar(window);
    checkFileIcon(window);
    checkSortMenu(window);
    // See run.py for the dates and sizes.
    checkOrder(window, 3, @"size", @[ @"1.gif", @"10.gif", @"B.GIF", @"2.gif" ]);
    checkOrder(window, 1, @"date created", @[ @"B.GIF", @"1.gif", @"2.gif", @"10.gif" ]);
    checkOrder(window, 2, @"date added", @[ @"1.gif", @"2.gif", @"B.GIF", @"10.gif" ]);
    checkOrder(window, 0, @"name", @[ @"1.gif", @"2.gif", @"10.gif", @"B.GIF" ]);
    keepVisible(window, YES);
    checkPause(window);
    checkSlideshow(window);
    keepVisible(window, NO);
    checkFullScreen(window);
    checkManyWindows(window);
    checkUnreadable();
    fprintf(stderr, "%d failed\n", gFailures);
    exit(gFailures != 0);
}

__attribute__((constructor)) static void start(void) {
    [NSThread detachNewThreadWithBlock:^{ run(); }];
}
