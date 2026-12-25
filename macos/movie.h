// Playback of one open file. Decoding runs on a background queue, one frame
// ahead of the display. All methods are for the main thread.
#import <QuartzCore/QuartzCore.h>

@interface Movie : NSObject
@property(readonly) uint32_t width, height;
@property(nonatomic) BOOL hidden, paused;
// Makes `onFinished` fire for still images, 5 s after showing them.
@property(nonatomic) BOOL slideshow;
// Called at the end of every pass over the file, once it has played for at
// least 5 s. Calling `stop` from it is allowed.
@property(copy) void (^onFinished)(void);

// Starts decoding the first frame immediately.
- (instancetype)initWithPath:(NSString *)path;
// Blocks until the first frame is ready. Returns an error message or nil.
- (NSString *)waitForFirstFrame;
// Shows the first frame, even if paused, and starts playing.
- (void)startInLayer:(CALayer *)layer;
- (void)stop;
@end
