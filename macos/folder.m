#import "folder.h"
#include <sys/stat.h>

@interface FolderEntry : NSObject {
   @public
    NSURL *url;
    NSString *name;
    NSDate *created, *added;
    NSNumber *size;
}
@end

@implementation FolderEntry
+ (NSArray<NSURLResourceKey> *)keys {
    return @[ NSURLCreationDateKey, NSURLAddedToDirectoryDateKey, NSURLFileSizeKey ];
}

- (instancetype)initWithURL:(NSURL *)file {
    self = [super init];
    NSDictionary *values = [file resourceValuesForKeys:FolderEntry.keys error:NULL];
    url = file;
    name = file.lastPathComponent;
    created = values[NSURLCreationDateKey] ?: NSDate.distantPast;
    added = values[NSURLAddedToDirectoryDateKey] ?: NSDate.distantPast;
    size = values[NSURLFileSizeKey] ?: @0;
    return self;
}
@end

// A total order: ties are broken by name, and names are unique.
static NSComparisonResult compare(FolderEntry *a, FolderEntry *b, FolderOrder order) {
    NSComparisonResult result = NSOrderedSame;
    switch (order) {
        case FolderOrderName: break;
        case FolderOrderCreated: result = [b->created compare:a->created]; break;
        case FolderOrderAdded: result = [b->added compare:a->added]; break;
        case FolderOrderSize: result = [b->size compare:a->size]; break;
    }
    if (result == NSOrderedSame) result = [a->name localizedStandardCompare:b->name];
    if (result == NSOrderedSame) result = [a->name compare:b->name options:NSLiteralSearch];
    return result;
}

@implementation Folder {
    NSURL *_directory;
    NSArray<FolderEntry *> *_entries;  // Sorted; nil before the first scan.
    struct timespec _modified;
    FolderEntry *_last;                // Returned last; it may be gone by now.
}

- (instancetype)initWithDirectory:(NSURL *)directory {
    self = [super init];
    _directory = directory;
    return self;
}

- (NSUInteger)count {
    return _entries.count;
}

- (void)setOrder:(FolderOrder)order {
    _order = order;
    [self sort];
}

- (void)sort {
    FolderOrder order = _order;
    _entries = [_entries sortedArrayUsingComparator:^(FolderEntry *a, FolderEntry *b) {
        return compare(a, b, order);
    }];
}

// Reads the directory if it changed since the last time.
- (void)refresh {
    struct stat info;
    if (stat(_directory.fileSystemRepresentation, &info)) {
        _entries = nil;
        return;
    }
    if (_entries && !memcmp(&info.st_mtimespec, &_modified, sizeof _modified)) return;
    _modified = info.st_mtimespec;
    NSArray<NSURL *> *files = [NSFileManager.defaultManager
          contentsOfDirectoryAtURL:_directory
        includingPropertiesForKeys:FolderEntry.keys
                           options:NSDirectoryEnumerationSkipsHiddenFiles
                             error:NULL];
    NSMutableArray *entries = [NSMutableArray new];
    for (NSURL *file in files)
        if ([file.pathExtension caseInsensitiveCompare:@"gif"] == NSOrderedSame)
            [entries addObject:[[FolderEntry alloc] initWithURL:file]];
    _entries = files ? entries : nil;
    [self sort];
}

- (NSURL *)neighborOf:(NSURL *)file forward:(BOOL)forward {
    [self refresh];
    if (!_entries.count) return nil;
    NSString *name = file.lastPathComponent;
    FolderEntry *current = nil;
    for (FolderEntry *entry in _entries)
        if ([entry->name isEqualToString:name]) current = entry;
    if (!current && [_last->name isEqualToString:name]) current = _last;
    if (!current) current = [[FolderEntry alloc] initWithURL:file];

    // Comparing instead of using an index also works if the file is gone.
    FolderEntry *found = nil;
    if (forward) {
        for (FolderEntry *entry in _entries)
            if (compare(entry, current, _order) == NSOrderedDescending) {
                found = entry;
                break;
            }
        _last = found ?: _entries.firstObject;
    } else {
        for (FolderEntry *entry in _entries.reverseObjectEnumerator)
            if (compare(entry, current, _order) == NSOrderedAscending) {
                found = entry;
                break;
            }
        _last = found ?: _entries.lastObject;
    }
    return _last->url;
}
@end
