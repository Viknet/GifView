#import "presenter.h"
#import <IOSurface/IOSurfaceObjC.h>

@implementation GVPresenter {
    uint32_t _width, _height;
    IOSurface *_pool[3];  // Created on demand: a still image needs only one.
    IOSurface *_shown, *_ready;
}

- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height {
    self = [super init];
    _width = width;
    _height = height;
    _layer = [CALayer layer];
    _layer.contentsGravity = kCAGravityResizeAspect;
    _layer.actions = @{@"contents" : NSNull.null};
    return self;
}

- (IOSurface *)freeSurface {
    IOSurface *fallback = nil;
    for (int i = 0; i < 3; i++) {
        if (!_pool[i]) {
            _pool[i] = [[IOSurface alloc] initWithProperties:@{
                IOSurfacePropertyKeyWidth : @(_width),
                IOSurfacePropertyKeyHeight : @(_height),
                IOSurfacePropertyKeyBytesPerElement : @4,
                IOSurfacePropertyKeyPixelFormat : @((uint32_t)'BGRA'),
            }];
            CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CFPropertyListRef space = CGColorSpaceCopyPropertyList(srgb);
            IOSurfaceSetValue((__bridge IOSurfaceRef)_pool[i], kIOSurfaceColorSpace, space);
            CFRelease(space);
            CGColorSpaceRelease(srgb);
            return _pool[i];
        }
        if (_pool[i] == _shown) continue;
        if (!_pool[i].inUse) return _pool[i];
        fallback = _pool[i];
    }
    return fallback;
}

- (void)prepare:(gv_gif *)gif {
    // A prepared frame that was never shown can be overwritten.
    if (!_ready) _ready = [self freeSurface];
    if (!_ready) return;
    [_ready lockWithOptions:0 seed:NULL];
    gv_compose(gif, _ready.baseAddress, _ready.bytesPerRow);
    [_ready unlockWithOptions:0 seed:NULL];
}

- (void)show {
    if (!_ready) return;
    _layer.contents = _ready;
    _shown = _ready;
    _ready = nil;
}
@end
