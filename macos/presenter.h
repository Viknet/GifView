// Puts composed frames on screen by handing IOSurfaces straight to the window
// server, which scales and composites them on the GPU.
//
// `prepare` runs on the movie's queue, everything else on the main thread;
// the two never overlap.
#import <QuartzCore/QuartzCore.h>
#include "gifview.h"

@interface GVPresenter : NSObject
// Where `show` puts frames.
@property CALayer *layer;
- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height;
// Consumes the ready frame of `gif`.
- (void)prepare:(gv_gif *)gif;
// Displays the frame prepared last.
- (void)show;
@end
