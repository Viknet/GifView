#import "movie.h"
#include <time.h>
#import "presenter.h"
#include "trace.h"

// How long a slideshow stays on a file at least.
static const uint64_t kMinimumTime = 5 * NSEC_PER_SEC;

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

@implementation Movie {
    dispatch_queue_t _queue;
    dispatch_semaphore_t _firstFrame;
    dispatch_source_t _timer;
    GVPresenter *_presenter;
    gv_gif *_gif;
    NSString *_error;
    uint32_t _delay;  // Of the prepared frame, in ms.
    BOOL _looped;     // The prepared frame starts another pass.
    uint64_t _due;    // When to show the prepared frame.
    uint64_t _lastShown;
    uint64_t _played;  // Total length of the frames so far, without pauses.
    BOOL _waiting;    // A frame came due while hidden or paused.
    BOOL _still;      // Nothing more to decode.
    BOOL _stopped;
}

- (instancetype)initWithPath:(NSString *)path {
    self = [super init];
    _queue = dispatch_queue_create_with_target(
        "decode", DISPATCH_QUEUE_SERIAL, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
    _firstFrame = dispatch_semaphore_create(0);
    dispatch_async(_queue, ^{
        [self openPath:path.fileSystemRepresentation];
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

- (NSString *)waitForFirstFrame {
    dispatch_semaphore_wait(_firstFrame, DISPATCH_TIME_FOREVER);
    dispatch_semaphore_signal(_firstFrame);
    return _error;
}

- (void)startInLayer:(CALayer *)layer {
    _presenter.layer = layer;
    _timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    __weak Movie *weakSelf = self;
    dispatch_source_set_event_handler(_timer, ^{ [weakSelf timerFired]; });
    dispatch_activate(_timer);
    _due = now_ns();
    [self showFrame];
}

- (void)stop {
    _stopped = YES;
    if (_timer) dispatch_source_cancel(_timer);
}

- (void)setTimer:(uint64_t)delay {
    dispatch_source_set_timer(_timer, dispatch_time(DISPATCH_TIME_NOW, delay),
                              DISPATCH_TIME_FOREVER, NSEC_PER_MSEC);
}

- (void)timerFired {
    if (_stopped) return;
    if (!_still) return [self frameDue];
    if (_hidden || _paused || !_slideshow) return;
    if (_onFinished) _onFinished();
    [self scheduleStill];  // Still here: there was nothing to move on to.
}

#pragma mark Animation

// The prepared frame's time has come.
- (void)frameDue {
    if (_stopped) return;
    if (_hidden || _paused) {
        _waiting = YES;
        return;
    }
    if (_looped) {
        _looped = NO;
        if (_onFinished && _played >= kMinimumTime) _onFinished();
        if (_stopped) return;
    }
    [self showFrame];
}

// Shows the prepared frame and prepares the next one.
- (void)showFrame {
    uint64_t now = now_ns(), length = _delay * NSEC_PER_MSEC;
    if (now > _due + NSEC_PER_SEC) _due = now;  // Do not chase long stalls.
    // Skip a frame whose time has already passed, but keep some motion.
    if (now < _due + length || now > _lastShown + 100 * NSEC_PER_MSEC) {
        [_presenter show];
        _lastShown = now;
    }
    _due += length;
    _played += length;
    dispatch_async(_queue, ^{
        int result = gv_advance(self->_gif, &self->_delay);
        BOOL ready = result == GV_FRAME || result == GV_LOOPED;
        if (ready) {
            [self->_presenter prepare:self->_gif];
        } else {
            gv_close(self->_gif);
            self->_gif = NULL;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_looped = result == GV_LOOPED;
            if (ready) {
                [self framePrepared];
            } else {
                self->_still = YES;
                [self scheduleStill];
            }
        });
    });
}

- (void)framePrepared {
    if (_stopped) return;
    uint64_t now = now_ns();
    if (now >= _due) return [self frameDue];
    [self setTimer:_due - now];
}

#pragma mark State changes

- (void)scheduleStill {
    if (_still && _slideshow && !_hidden && !_paused && !_stopped) [self setTimer:kMinimumTime];
}

- (void)resume {
    [self scheduleStill];
    if (_waiting && !_hidden && !_paused) {
        _waiting = NO;
        _due = now_ns();
        [self frameDue];
    }
}

- (void)setHidden:(BOOL)hidden {
    if (_hidden == hidden) return;
    _hidden = hidden;
    [self resume];
}

- (void)setPaused:(BOOL)paused {
    if (_paused == paused) return;
    _paused = paused;
    [self resume];
}

- (void)setSlideshow:(BOOL)slideshow {
    if (_slideshow == slideshow) return;
    _slideshow = slideshow;
    [self scheduleStill];
}
@end
