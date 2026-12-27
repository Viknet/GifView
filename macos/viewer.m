#import "viewer.h"
#import "folder.h"
#include "trace.h"

static NSString *const kOrderKey = @"Order";
// Leaves room for all toolbar items.
static const CGFloat kMinWidth = 400, kMinHeight = 160;

static NSToolbarItemIdentifier const kPrevious = @"previous", kNext = @"next", kPause = @"pause",
                                     kSlideshow = @"slideshow", kOrder = @"order",
                                     kFullScreen = @"fullscreen";

@interface Viewer () <NSWindowDelegate, NSToolbarDelegate>
- (BOOL)handleKey:(NSEvent *)event;
@end

@interface MovieView : NSView
@property(weak) Viewer *viewer;
@end

@implementation MovieView
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (void)keyDown:(NSEvent *)event {
    if (![self.viewer handleKey:event]) [super keyDown:event];
}
@end

@implementation Viewer {
    NSWindow *_window;
    CALayer *_layer;
    Movie *_movie;
    NSURL *_url;
    Folder *_folder;
    BOOL _paused, _slideshow, _hidden;
    BOOL _complete;  // The parts that would delay the first frame were added.
}

- (instancetype)initWithMovie:(Movie *)movie url:(NSURL *)url {
    self = [super init];
    _folder = [[Folder alloc] initWithDirectory:url.URLByDeletingLastPathComponent];
    NSInteger order = [NSUserDefaults.standardUserDefaults integerForKey:kOrderKey];
    _folder.order = MIN(MAX(order, FolderOrderName), FolderOrderSize);
    [self makeWindowForMovie:movie];
    [self play:movie url:url];
    [NSApp activate];
    [_window makeKeyAndOrderFront:nil];
    trace("window ordered front");
    // Creating the toolbar items takes longer than everything else here, so
    // put the first frame on screen before completing the window.
    [CATransaction flush];
    traceFirstFrame();
    dispatch_async(dispatch_get_main_queue(), ^{ [self completeWindow]; });
    return self;
}

- (void)makeWindowForMovie:(Movie *)movie {
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, kMinWidth, kMinHeight)
                                          styleMask:style
                                            backing:NSBackingStoreBuffered
                                              defer:YES];
    _window.releasedWhenClosed = NO;
    _window.restorable = NO;
    _window.animationBehavior = NSWindowAnimationBehaviorNone;
    _window.tabbingMode = NSWindowTabbingModeDisallowed;
    _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    _window.contentMinSize = NSMakeSize(kMinWidth, kMinHeight);
    _window.delegate = self;

    // Empty for now, but it already takes up its space. The identifier must be
    // unique: AppKit copies items between toolbars that share one, and adding
    // an item twice throws.
    NSToolbar *toolbar = [[NSToolbar alloc] initWithIdentifier:NSUUID.UUID.UUIDString];
    toolbar.delegate = self;
    toolbar.displayMode = NSToolbarDisplayModeIconOnly;
    toolbar.allowsUserCustomization = NO;
    _window.toolbar = toolbar;
    // Other styles reserve so much room for the title that buttons disappear
    // in windows narrower than about 640 points.
    _window.toolbarStyle = NSWindowToolbarStyleExpanded;

    MovieView *view = [MovieView new];
    view.viewer = self;
    _layer = [CALayer layer];
    _layer.contentsGravity = kCAGravityResizeAspect;
    _layer.actions = @{@"contents" : NSNull.null, @"backgroundColor" : NSNull.null};
    view.layer = _layer;
    view.wantsLayer = YES;
    _window.contentView = view;
    [_window makeFirstResponder:view];

    // One image pixel per point, enlarged to the minimum width or shrunk to
    // fit the screen.
    NSSize room = [_window contentRectForFrameRect:NSScreen.mainScreen.visibleFrame].size;
    double scale = MAX(1, kMinWidth / movie.width);
    scale = MIN(scale, MIN(room.width / movie.width, room.height / movie.height));
    [_window setContentSize:NSMakeSize(MAX(kMinWidth, round(movie.width * scale)),
                                       MAX(kMinHeight, round(movie.height * scale)))];
    [_window center];
}

- (void)play:(Movie *)movie url:(NSURL *)url {
    [_movie stop];
    _movie = movie;
    _url = url;
    _window.title = url.lastPathComponent;
    if (_complete) _window.representedURL = url;
    __weak Viewer *weakSelf = self;
    movie.onFinished = ^{ [weakSelf movieFinished]; };
    movie.paused = _paused;
    movie.hidden = _hidden;
    movie.slideshow = _slideshow;
    [movie startInLayer:_layer];
}

- (void)movieFinished {
    if (_slideshow) [self moveForward:YES];
}

// Skips unreadable files. Returns NO if there is nothing else to show.
- (BOOL)moveForward:(BOOL)forward {
    NSURL *url = _url;
    NSUInteger tried = 0;
    do {
        url = [_folder neighborOf:url forward:forward];
        if (!url || [url.lastPathComponent isEqualToString:_url.lastPathComponent]) return NO;
        Movie *movie = [[Movie alloc] initWithPath:url.path];
        if (![movie waitForFirstFrame]) {
            [self play:movie url:url];
            return YES;
        }
    } while (++tried < _folder.count);
    return NO;
}

#pragma mark Actions

- (BOOL)handleKey:(NSEvent *)event {
    NSString *characters = event.charactersIgnoringModifiers;
    if (!characters.length) return NO;
    if (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                               NSEventModifierFlagOption))
        return NO;
    switch ([characters characterAtIndex:0]) {
        case NSLeftArrowFunctionKey: [self showPrevious:nil]; return YES;
        case NSRightArrowFunctionKey: [self showNext:nil]; return YES;
        case ' ':
            if (!event.isARepeat) [self togglePause:nil];
            return YES;
        case 0x1b:  // Escape
            if (!(_window.styleMask & NSWindowStyleMaskFullScreen)) return NO;
            [_window toggleFullScreen:nil];
            return YES;
    }
    return NO;
}

- (void)showPrevious:(id)sender {
    (void)sender;
    if (![self moveForward:NO]) NSBeep();
}

- (void)showNext:(id)sender {
    (void)sender;
    if (![self moveForward:YES]) NSBeep();
}

- (void)togglePause:(id)sender {
    (void)sender;
    _paused = !_paused;
    _movie.paused = _paused;
    [self updateItems];
}

- (void)toggleSlideshow:(id)sender {
    (void)sender;
    _slideshow = !_slideshow;
    _movie.slideshow = _slideshow;
    [self updateItems];
}

- (void)changeOrder:(NSMenuItem *)sender {
    _folder.order = sender.tag;
    for (NSMenuItem *choice in sender.menu.itemArray) choice.state = choice == sender;
    [NSUserDefaults.standardUserDefaults setInteger:sender.tag forKey:kOrderKey];
}

#pragma mark Toolbar

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)toolbar {
    (void)toolbar;
    return @[];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)toolbar {
    (void)toolbar;
    return @[ kPrevious, kNext, kPause, kSlideshow, kOrder, kFullScreen ];
}

- (void)completeWindow {
    _complete = YES;
    // Gives the title bar an icon that can be dragged as the file.
    _window.representedURL = _url;
    NSToolbar *toolbar = _window.toolbar;
    for (NSToolbarItemIdentifier item in [self toolbarAllowedItemIdentifiers:toolbar])
        [toolbar insertItemWithItemIdentifier:item atIndex:toolbar.items.count];
    trace("toolbar ready");
}

- (NSToolbarItem *)toolbar:(NSToolbar *)toolbar
        itemForItemIdentifier:(NSToolbarItemIdentifier)identifier
    willBeInsertedIntoToolbar:(BOOL)inserted {
    (void)toolbar, (void)inserted;
    if ([identifier isEqual:kOrder]) return [self orderItem];
    NSToolbarItem *item = [[NSToolbarItem alloc] initWithItemIdentifier:identifier];
    item.bordered = YES;
    item.target = self;
    if (identifier == kPrevious) {
        [self setItem:item symbol:@"chevron.left" label:@"Previous" tip:@"Previous GIF (←)"];
        item.action = @selector(showPrevious:);
    } else if (identifier == kNext) {
        [self setItem:item symbol:@"chevron.right" label:@"Next" tip:@"Next GIF (→)"];
        item.action = @selector(showNext:);
    } else if (identifier == kPause) {
        item.action = @selector(togglePause:);
        [self updateItem:item];
    } else if (identifier == kSlideshow) {
        item.action = @selector(toggleSlideshow:);
        [self updateItem:item];
    } else {
        [self setItem:item
               symbol:@"arrow.up.left.and.arrow.down.right"
                label:@"Full Screen"
                  tip:@"Full screen (⌃⌘F, Esc to leave)"];
        item.target = _window;
        item.action = @selector(toggleFullScreen:);
    }
    return item;
}

- (NSToolbarItem *)orderItem {
    NSMenuToolbarItem *item = [[NSMenuToolbarItem alloc] initWithItemIdentifier:kOrder];
    [self setItem:item symbol:@"arrow.up.arrow.down" label:@"Sort By" tip:@"Order of files"];
    // In the order of FolderOrder.
    NSArray *titles = @[ @"Name", @"Date Created", @"Date Added", @"Size" ];
    NSMenu *menu = [NSMenu new];
    for (NSUInteger i = 0; i < titles.count; i++) {
        NSMenuItem *choice = [menu addItemWithTitle:titles[i]
                                                  action:@selector(changeOrder:)
                                           keyEquivalent:@""];
        choice.target = self;
        choice.tag = i;
        choice.state = (FolderOrder)i == _folder.order;
    }
    // Adding to the menu that the item starts with hides the first choice.
    item.menu = menu;
    return item;
}

- (void)setItem:(NSToolbarItem *)item symbol:(NSString *)symbol label:(NSString *)label tip:(NSString *)tip {
    item.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:label];
    item.label = label;
    item.toolTip = tip;
}

- (void)updateItem:(NSToolbarItem *)item {
    if ([item.itemIdentifier isEqual:kPause])
        [self setItem:item
               symbol:_paused ? @"play.fill" : @"pause.fill"
                label:_paused ? @"Play" : @"Pause"
                  tip:_paused ? @"Play (Space)" : @"Pause (Space)"];
    if ([item.itemIdentifier isEqual:kSlideshow])
        [self setItem:item
               symbol:_slideshow ? @"stop.fill" : @"rectangle.stack.badge.play"
                label:@"Slideshow"
                  tip:_slideshow ? @"Stop slideshow" : @"Start slideshow"];
}

- (void)updateItems {
    for (NSToolbarItem *item in _window.toolbar.items) [self updateItem:item];
}

#pragma mark Window

- (void)windowDidChangeOcclusionState:(NSNotification *)note {
    (void)note;
    _hidden = !(_window.occlusionState & NSWindowOcclusionStateVisible);
    _movie.hidden = _hidden;
}

- (NSApplicationPresentationOptions)window:(NSWindow *)window
      willUseFullScreenPresentationOptions:(NSApplicationPresentationOptions)options {
    (void)window;
    return options | NSApplicationPresentationAutoHideToolbar;
}

- (void)windowWillEnterFullScreen:(NSNotification *)note {
    (void)note;
    _layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
}

- (void)windowWillExitFullScreen:(NSNotification *)note {
    (void)note;
    _layer.backgroundColor = NULL;
}

- (void)windowWillClose:(NSNotification *)note {
    (void)note;
    [_movie stop];
    _movie = nil;
    if (_onClose) _onClose();
}
@end
