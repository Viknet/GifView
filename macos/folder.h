// The GIF files of one directory, in a chosen order.
#import <Foundation/Foundation.h>

typedef NS_ENUM(NSInteger, FolderOrder) {
    FolderOrderName,     // A to Z
    FolderOrderCreated,  // Newest first
    FolderOrderAdded,    // Newest first
    FolderOrderSize,     // Largest first
};

@interface Folder : NSObject
@property(nonatomic) FolderOrder order;
// Number of files at the last call to `neighborOf:forward:`.
@property(readonly) NSUInteger count;
// Does not touch the disk.
- (instancetype)initWithDirectory:(NSURL *)directory;
// The file after or before `file`, wrapping around. Works for a file that has
// since been deleted. Returns nil if there are no GIFs or no access.
- (NSURL *)neighborOf:(NSURL *)file forward:(BOOL)forward;
@end
