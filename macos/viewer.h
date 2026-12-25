// One window: shows a movie and moves through the files of its folder.
#import <AppKit/AppKit.h>
#import "movie.h"

@interface Viewer : NSObject
@property(copy) void (^onClose)(void);
// `movie` must have its first frame ready.
- (instancetype)initWithMovie:(Movie *)movie url:(NSURL *)url;
@end
