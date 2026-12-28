#include "folder.h"
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <wchar.h>
#include <wctype.h>
#include "shell.h"

typedef struct {
    char *name;
    wchar_t *key;  // Lower case, for comparing names.
    int64_t modified, created;
    uint64_t size;
} entry;

static char *directory;
static folder_order current_order;
static entry *entries;  // Sorted.
static int count, capacity;
static bool scanned;
static struct timespec changed;  // Of the directory.
static entry last;               // Returned last; it may be gone by now.

// --- Entries ---

// Bytes that are not valid text get values that no character has.
static wchar_t *name_key(const char *name) {
    size_t left = strnlen(name, NAME_MAX);
    wchar_t *key = checked_alloc((left + 1) * sizeof *key), *out = key;
    mbstate_t state = {0};
    while (left) {
        wchar_t c;
        size_t n = mbrtowc(&c, name, left, &state);
        if (n == 0 || n > left) {
            c = 0xdc00 + (unsigned char)*name;
            n = 1;
            state = (mbstate_t){0};
        }
        *out++ = towlower(c);
        name += n;
        left -= n;
    }
    return key;
}

static entry make_entry(const char *name) {
    entry e = {.name = checked_copy(name), .key = name_key(name)};
    char *path;
    if (asprintf(&path, "%s/%s", directory, name) < 0) abort();
    struct statx info;
    if (!statx(AT_FDCWD, path, 0, STATX_MTIME | STATX_BTIME | STATX_SIZE, &info)) {
        e.modified = info.stx_mtime.tv_sec * 1000000000 + info.stx_mtime.tv_nsec;
        // Not all file systems record it.
        e.created = info.stx_mask & STATX_BTIME ? info.stx_btime.tv_sec * 1000000000 + info.stx_btime.tv_nsec : e.modified;
        e.size = info.stx_size;
    }
    free(path);
    return e;
}

static void free_entry(entry *e) {
    free(e->name);
    free(e->key);
}

// --- Order ---

static bool is_digit(wchar_t c) { return c >= '0' && c <= '9'; }

// Compares runs of digits by value and the text between them by locale.
static int compare_keys(const wchar_t *a, const wchar_t *b) {
    while (*a && *b) {
        if (is_digit(*a) != is_digit(*b)) return is_digit(*a) ? -1 : 1;
        const wchar_t *a_end = a, *b_end = b;
        int result;
        if (is_digit(*a)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            for (a_end = a; is_digit(*a_end);) a_end++;
            for (b_end = b; is_digit(*b_end);) b_end++;
            if (a_end - a != b_end - b) return a_end - a < b_end - b ? -1 : 1;
            result = wmemcmp(a, b, a_end - a);
        } else {
            while (*a_end && !is_digit(*a_end)) a_end++;
            while (*b_end && !is_digit(*b_end)) b_end++;
            wchar_t text[2][NAME_MAX + 1];
            wmemcpy(text[0], a, a_end - a)[a_end - a] = 0;
            wmemcpy(text[1], b, b_end - b)[b_end - b] = 0;
            result = wcscoll(text[0], text[1]);
        }
        if (result) return result;
        a = a_end;
        b = b_end;
    }
    return !*b - !*a;
}

// A total order: ties are broken by name, and names are unique.
static int compare(const void *first, const void *second) {
    const entry *a = first, *b = second;
    int result = 0;
    switch (current_order) {
        case ORDER_MODIFIED: result = (b->modified > a->modified) - (b->modified < a->modified); break;
        case ORDER_CREATED: result = (b->created > a->created) - (b->created < a->created); break;
        case ORDER_SIZE: result = (b->size > a->size) - (b->size < a->size); break;
        default: break;
    }
    if (!result) result = compare_keys(a->key, b->key);
    return result ? result : strcmp(a->name, b->name);
}

static void sort(void) {
    if (count) qsort(entries, count, sizeof *entries, compare);
}

// --- Folder ---

void folder_open(const char *path) {
    const char *slash = strrchr(path, '/');
    directory = slash ? strndup(path, slash - path + 1) : checked_copy(".");
    if (!directory) abort();
}

void folder_set_order(folder_order order) {
    current_order = order;
    sort();
}

int folder_count(void) { return count; }

// Reads the directory if it changed since the last time.
static void refresh(void) {
    struct stat info;
    bool readable = !stat(directory, &info);
    if (readable && scanned && !memcmp(&info.st_mtim, &changed, sizeof changed)) return;
    // For comparing names. Loading it takes time, so not at launch.
    if (!scanned) setlocale(LC_ALL, "");
    while (count) free_entry(&entries[--count]);
    scanned = false;
    DIR *dir = readable ? opendir(directory) : NULL;
    if (!dir) return;
    changed = info.st_mtim;
    scanned = true;
    for (struct dirent *d; (d = readdir(dir));) {
        const char *dot = strrchr(d->d_name, '.');
        if (d->d_name[0] == '.' || !dot || strcasecmp(dot, ".gif")) continue;
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 64;
            entries = realloc(entries, capacity * sizeof *entries);
            if (!entries) abort();
        }
        entries[count++] = make_entry(d->d_name);
    }
    closedir(dir);
    sort();
}

char *folder_neighbor(const char *name, bool forward) {
    refresh();
    if (!count) return NULL;
    entry current = {0};
    for (int i = 0; i < count && !current.name; i++)
        if (!strcmp(entries[i].name, name)) current = entries[i];
    bool made = false;
    if (!current.name && last.name && !strcmp(last.name, name)) current = last;
    if (!current.name) {
        current = make_entry(name);
        made = true;
    }

    // Comparing instead of using an index also works if the file is gone.
    entry *found = NULL;
    if (forward) {
        for (int i = 0; i < count && !found; i++)
            if (compare(&entries[i], &current) > 0) found = &entries[i];
        if (!found) found = &entries[0];
    } else {
        for (int i = count - 1; i >= 0 && !found; i--)
            if (compare(&entries[i], &current) < 0) found = &entries[i];
        if (!found) found = &entries[count - 1];
    }
    if (made) free_entry(&current);

    entry copy = *found;
    copy.name = checked_copy(found->name);
    copy.key = wcsdup(found->key);
    if (!copy.key) abort();
    free_entry(&last);
    last = copy;
    char *path;
    if (asprintf(&path, "%s%s%s", directory, directory[strlen(directory) - 1] == '/' ? "" : "/", copy.name) < 0) abort();
    return path;
}
