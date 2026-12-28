// The GIF files of one directory, in a chosen order.
#pragma once
#include <stdbool.h>

typedef enum {
    ORDER_NAME,      // A to Z
    ORDER_MODIFIED,  // Newest first
    ORDER_CREATED,   // Newest first
    ORDER_SIZE,      // Largest first
    ORDER_COUNT,
} folder_order;

// Remembers the directory of `path`; does not touch the disk.
void folder_open(const char *path);
void folder_set_order(folder_order order);
// The file after or before the one called `name`, wrapping around. Works for a
// file that has since been deleted. Returns a path to free, or NULL if there
// are no GIFs or no access.
char *folder_neighbor(const char *name, bool forward);
// Number of files at the last call to `folder_neighbor`.
int folder_count(void);
