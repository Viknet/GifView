#include "desktop.h"
#include <dbus/dbus.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "folder.h"
#include "library.h"
#include "shell.h"

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
#define REQUEST "org.freedesktop.portal.Request"

static const struct theme light = {0xebebed, 0x2e2e33, 0xffffff, 0x2e2e33, 0x3584e4};
static const struct theme dark = {0x2e2e32, 0xffffff, 0x36363a, 0xffffff, 0x3584e4};

struct theme theme = dark;
char theme_font[128] = "Sans 10";
char theme_buttons[128] = "appmenu:close";
struct choices choices;
void (*desktop_theme_changed)(void);

// --- Saved state ---

static char *state_path(const char *suffix) {
    const char *base = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char *path;
    int n = -1;
    if (base && *base == '/')
        n = asprintf(&path, "%s/gifview%s", base, suffix);
    else if (home)
        n = asprintf(&path, "%s/.local/state/gifview%s", home, suffix);
    return n < 0 ? NULL : path;
}

static bool read_state(struct choices *c, struct theme *colors) {
    char *path = state_path("");
    FILE *file = path ? fopen(path, "re") : NULL;
    free(path);
    if (!file) return false;
    struct choices read = {0};
    struct theme t;
    int n = fscanf(file, "order %d colors %x %x %x %x %x background %d", &read.order, &t.bar, &t.bar_text, &t.menu,
                   &t.menu_text, &t.accent, &read.background);
    fclose(file);
    // The background is missing in files of older versions.
    if (n < 6 || read.order < 0 || read.order >= ORDER_COUNT) return false;
    if (read.background < 0 || read.background >= BACKGROUND_COUNT) read.background = 0;
    *c = read;
    *colors = t;
    return true;
}

static void write_state(const struct choices *c) {
    char suffix[32];
    snprintf(suffix, sizeof suffix, ".%d", getpid());
    char *path = state_path(""), *temporary = state_path(suffix);
    if (path && temporary) {
        // Only the last two levels can be missing in practice.
        for (int level = 0; level < 2; level++) {
            char *folder = checked_copy(path);
            for (int i = 0; i < 2 - level; i++) *strrchr(folder, '/') = 0;
            if (*folder) mkdir(folder, 0700);
            free(folder);
        }
        FILE *file = fopen(temporary, "we");
        if (file) {
            fprintf(file, "order %d\ncolors %06x %06x %06x %06x %06x\nbackground %d\n", c->order, theme.bar,
                    theme.bar_text, theme.menu, theme.menu_text, theme.accent, c->background);
            if (fclose(file) || rename(temporary, path)) unlink(temporary);
        }
    }
    free(path);
    free(temporary);
}

void desktop_load_state(void) { read_state(&choices, &theme); }

// Another window may have saved other choices since. Returns those, and whether
// the saved colors are the current ones.
static struct choices latest_choices(bool *same_colors) {
    struct choices latest = choices;
    struct theme old;
    *same_colors = read_state(&latest, &old) && !memcmp(&old, &theme, sizeof old);
    return latest;
}

void desktop_save_order(int order) {
    bool same_colors;
    struct choices latest = latest_choices(&same_colors);
    latest.order = choices.order = order;
    write_state(&latest);
}

void desktop_save_background(int background) {
    bool same_colors;
    struct choices latest = latest_choices(&same_colors);
    latest.background = choices.background = background;
    write_state(&latest);
}

static void save_colors(void) {
    bool same_colors;
    struct choices latest = latest_choices(&same_colors);
    if (!same_colors) write_state(&latest);
}

// --- D-Bus ---

#define FUNCTIONS(F)                      \
    F(dbus_bus_add_match)                 \
    F(dbus_bus_get_private)               \
    F(dbus_bus_get_unique_name)           \
    F(dbus_connection_flush)              \
    F(dbus_connection_get_unix_fd)        \
    F(dbus_connection_pop_message)        \
    F(dbus_connection_read_write)         \
    F(dbus_connection_send)               \
    F(dbus_connection_set_exit_on_disconnect) \
    F(dbus_message_get_path)              \
    F(dbus_message_get_reply_serial)      \
    F(dbus_message_get_type)              \
    F(dbus_message_is_signal)             \
    F(dbus_message_iter_append_basic)     \
    F(dbus_message_iter_close_container)  \
    F(dbus_message_iter_get_arg_type)     \
    F(dbus_message_iter_get_basic)        \
    F(dbus_message_iter_init)             \
    F(dbus_message_iter_init_append)      \
    F(dbus_message_iter_next)             \
    F(dbus_message_iter_open_container)   \
    F(dbus_message_iter_recurse)          \
    F(dbus_message_new_method_call)       \
    F(dbus_message_unref)
FUNCTIONS(LOAD_POINTER)

static DBusConnection *bus;
static atomic_bool connected;  // `bus` may be used by the main thread.
static dbus_uint32_t settings_call, dialog_call;
static bool settings_stale;
static char dialog_path[256];
static void (*dialog_done)(char **paths, int count);

static void append_string(DBusMessageIter *to, const char *text) {
    p_dbus_message_iter_append_basic(to, DBUS_TYPE_STRING, &text);
}

static dbus_uint32_t send_call(DBusMessage *message) {
    dbus_uint32_t serial = 0;
    p_dbus_connection_send(bus, message, &serial);
    p_dbus_connection_flush(bus);
    p_dbus_message_unref(message);
    return serial;
}

static void request_settings(void) {
    static const char *const groups[] = {"org.freedesktop.appearance", "org.kde.kdeglobals.Colors:Window",
                                         "org.kde.kdeglobals.Colors:Header", "org.gnome.desktop.interface",
                                         "org.gnome.desktop.wm.preferences"};
    DBusMessage *message = p_dbus_message_new_method_call(PORTAL, PORTAL_PATH, SETTINGS, "ReadAll");
    DBusMessageIter args, list;
    p_dbus_message_iter_init_append(message, &args);
    p_dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "s", &list);
    for (size_t i = 0; i < sizeof groups / sizeof *groups; i++) append_string(&list, groups[i]);
    p_dbus_message_iter_close_container(&args, &list);
    settings_call = send_call(message);
    settings_stale = false;
}

void desktop_connect(void) {
    void *library = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    bool ok = library != NULL;
    if (ok) FUNCTIONS(LOAD)
    if (!ok) {
        trace("no libdbus");
        return;
    }
    bus = p_dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    if (!bus) {
        trace("no session bus");
        return;
    }
    p_dbus_connection_set_exit_on_disconnect(bus, false);
    p_dbus_bus_add_match(bus, "type='signal',sender='" PORTAL "',interface='" SETTINGS "',member='SettingChanged'", NULL);
    p_dbus_bus_add_match(bus, "type='signal',sender='" PORTAL "',interface='" REQUEST "',member='Response'", NULL);
    request_settings();
    atomic_store(&connected, true);
}

int desktop_fd(void) {
    int fd;
    return atomic_load(&connected) && p_dbus_connection_get_unix_fd(bus, &fd) ? fd : -1;
}

// --- Theme ---

// Steps into nested variants. Returns the type of the value.
static int unwrap(DBusMessageIter *value) {
    while (p_dbus_message_iter_get_arg_type(value) == DBUS_TYPE_VARIANT) {
        DBusMessageIter inner;
        p_dbus_message_iter_recurse(value, &inner);
        *value = inner;
    }
    return p_dbus_message_iter_get_arg_type(value);
}

struct settings {
    uint32_t scheme;  // 1 is dark.
    long accent;      // Colors are -1 if missing.
    long window[3], header[2];  // Background, text, focus.
};

static void read_accent(DBusMessageIter *value, struct settings *found) {
    DBusMessageIter part;
    p_dbus_message_iter_recurse(value, &part);
    long color = 0;
    for (int i = 0; i < 3; i++) {
        double c = -1;
        if (p_dbus_message_iter_get_arg_type(&part) == DBUS_TYPE_DOUBLE) p_dbus_message_iter_get_basic(&part, &c);
        if (!(c >= 0 && c <= 1)) return;  // Out of range means unset.
        color = color << 8 | (long)(c * 255 + 0.5);
        p_dbus_message_iter_next(&part);
    }
    found->accent = color;
}

static void read_setting(const char *group, const char *key, DBusMessageIter *value, struct settings *found) {
    int type = unwrap(value);
    if (!strcmp(group, "org.freedesktop.appearance")) {
        if (!strcmp(key, "color-scheme") && type == DBUS_TYPE_UINT32) p_dbus_message_iter_get_basic(value, &found->scheme);
        if (!strcmp(key, "accent-color") && type == DBUS_TYPE_STRUCT) read_accent(value, found);
        return;
    }
    if (type != DBUS_TYPE_STRING) return;
    const char *text;
    p_dbus_message_iter_get_basic(value, &text);
    if (!strncmp(group, "org.gnome.", 10)) {
        if (!strcmp(key, "font-name")) snprintf(theme_font, sizeof theme_font, "%s", text);
        if (!strcmp(key, "button-layout")) snprintf(theme_buttons, sizeof theme_buttons, "%s", text);
        return;
    }
    unsigned r, g, b;
    if (sscanf(text, "%u,%u,%u", &r, &g, &b) != 3 || r > 255 || g > 255 || b > 255) return;
    static const char *const keys[] = {"BackgroundNormal", "ForegroundNormal", "DecorationFocus"};
    bool header = !strcmp(group, "org.kde.kdeglobals.Colors:Header");
    for (int i = 0; i < (header ? 2 : 3); i++)
        if (!strcmp(key, keys[i])) (header ? found->header : found->window)[i] = r << 16 | g << 8 | b;
}

static void read_settings(DBusMessage *message) {
    struct settings found = {0, -1, {-1, -1, -1}, {-1, -1}};
    DBusMessageIter args, groups;
    if (!p_dbus_message_iter_init(message, &args) || p_dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse(&args, &groups);
    for (; p_dbus_message_iter_get_arg_type(&groups) == DBUS_TYPE_DICT_ENTRY; p_dbus_message_iter_next(&groups)) {
        DBusMessageIter group, settings;
        const char *group_name;
        p_dbus_message_iter_recurse(&groups, &group);
        p_dbus_message_iter_get_basic(&group, &group_name);
        p_dbus_message_iter_next(&group);
        p_dbus_message_iter_recurse(&group, &settings);
        for (; p_dbus_message_iter_get_arg_type(&settings) == DBUS_TYPE_DICT_ENTRY; p_dbus_message_iter_next(&settings)) {
            DBusMessageIter setting;
            const char *key;
            p_dbus_message_iter_recurse(&settings, &setting);
            p_dbus_message_iter_get_basic(&setting, &key);
            p_dbus_message_iter_next(&setting);
            read_setting(group_name, key, &setting, &found);
        }
    }

    theme = found.scheme == 1 ? dark : light;
    if (found.window[0] >= 0 && found.window[1] >= 0) {
        theme.bar = theme.menu = found.window[0];
        theme.bar_text = theme.menu_text = found.window[1];
    }
    if (found.header[0] >= 0 && found.header[1] >= 0) {
        theme.bar = found.header[0];
        theme.bar_text = found.header[1];
    }
    if (found.accent >= 0) theme.accent = found.accent;
    if (found.window[2] >= 0) theme.accent = found.window[2];
    trace("theme bar=%06x text=%06x accent=%06x font=%s", theme.bar, theme.bar_text, theme.accent, theme_font);
    save_colors();
    if (desktop_theme_changed) desktop_theme_changed();
}

// --- File dialog ---

static int hex(char c) {
    const char *digits = "0123456789abcdef", *at = c ? strchr(digits, c | 0x20) : NULL;
    return at ? at - digits : -1;
}

static char *uri_path(const char *uri) {
    if (strncmp(uri, "file://", 7)) return NULL;
    uri = strchr(uri + 7, '/');  // Skips the host name.
    if (!uri) return NULL;
    char *path = checked_alloc(strlen(uri) + 1), *out = path;
    while (*uri) {
        if (*uri == '%' && hex(uri[1]) >= 0 && hex(uri[2]) >= 0) {
            *out++ = hex(uri[1]) << 4 | hex(uri[2]);
            uri += 3;
        } else {
            *out++ = *uri++;
        }
    }
    return path;
}

static void finish_dialog(char **paths, int count) {
    void (*done)(char **, int) = dialog_done;
    dialog_done = NULL;
    dialog_call = 0;
    if (done) done(paths, count);
    for (int i = 0; i < count; i++) free(paths[i]);
}

// Appends the start of a dictionary entry, then its variant.
static void open_option(DBusMessageIter *options, const char *key, const char *type, DBusMessageIter *entry,
                        DBusMessageIter *value) {
    p_dbus_message_iter_open_container(options, DBUS_TYPE_DICT_ENTRY, NULL, entry);
    append_string(entry, key);
    p_dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, type, value);
}

static void close_option(DBusMessageIter *options, DBusMessageIter *entry, DBusMessageIter *value) {
    p_dbus_message_iter_close_container(entry, value);
    p_dbus_message_iter_close_container(options, entry);
}

void desktop_choose_files(void (*done)(char **paths, int count)) {
    if (dialog_done) return;  // One is already open.
    dialog_done = done;
    if (!atomic_load(&connected)) {
        fprintf(stderr, "gifview: no file dialog without D-Bus; usage: gifview FILE\n");
        finish_dialog(NULL, -1);
        return;
    }
    static int number;
    char token[32], sender[128];
    snprintf(token, sizeof token, "gifview%d", ++number);
    snprintf(sender, sizeof sender, "%s", p_dbus_bus_get_unique_name(bus) + 1);
    for (char *c = sender; *c; c++)
        if (*c == '.') *c = '_';
    snprintf(dialog_path, sizeof dialog_path, PORTAL_PATH "/request/%s/%s", sender, token);

    DBusMessage *message =
        p_dbus_message_new_method_call(PORTAL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", "OpenFile");
    DBusMessageIter args, options, entry, value, filters, filter, patterns, pattern;
    p_dbus_message_iter_init_append(message, &args);
    append_string(&args, "");
    append_string(&args, "Open GIF");
    p_dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
    open_option(&options, "handle_token", "s", &entry, &value);
    append_string(&value, token);
    close_option(&options, &entry, &value);
    open_option(&options, "multiple", "b", &entry, &value);
    dbus_bool_t yes = true;
    p_dbus_message_iter_append_basic(&value, DBUS_TYPE_BOOLEAN, &yes);
    close_option(&options, &entry, &value);
    open_option(&options, "filters", "a(sa(us))", &entry, &value);
    p_dbus_message_iter_open_container(&value, DBUS_TYPE_ARRAY, "(sa(us))", &filters);
    p_dbus_message_iter_open_container(&filters, DBUS_TYPE_STRUCT, NULL, &filter);
    append_string(&filter, "GIF images");
    p_dbus_message_iter_open_container(&filter, DBUS_TYPE_ARRAY, "(us)", &patterns);
    p_dbus_message_iter_open_container(&patterns, DBUS_TYPE_STRUCT, NULL, &pattern);
    dbus_uint32_t mime = 1;
    p_dbus_message_iter_append_basic(&pattern, DBUS_TYPE_UINT32, &mime);
    append_string(&pattern, "image/gif");
    p_dbus_message_iter_close_container(&patterns, &pattern);
    p_dbus_message_iter_close_container(&filter, &patterns);
    p_dbus_message_iter_close_container(&filters, &filter);
    p_dbus_message_iter_close_container(&value, &filters);
    close_option(&options, &entry, &value);
    p_dbus_message_iter_close_container(&args, &options);
    dialog_call = send_call(message);
    trace("file dialog requested");
}

static void read_response(DBusMessage *message) {
    char *paths[64];
    int count = 0;
    DBusMessageIter args, results;
    if (!p_dbus_message_iter_init(message, &args)) return;
    p_dbus_message_iter_next(&args);  // The reason; a cancelled dialog has no files.
    if (p_dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse(&args, &results);
    for (; p_dbus_message_iter_get_arg_type(&results) == DBUS_TYPE_DICT_ENTRY; p_dbus_message_iter_next(&results)) {
        DBusMessageIter result, uris;
        const char *key;
        p_dbus_message_iter_recurse(&results, &result);
        p_dbus_message_iter_get_basic(&result, &key);
        p_dbus_message_iter_next(&result);
        if (strcmp(key, "uris") || unwrap(&result) != DBUS_TYPE_ARRAY) continue;
        p_dbus_message_iter_recurse(&result, &uris);
        for (; count < 64 && p_dbus_message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING; p_dbus_message_iter_next(&uris)) {
            const char *uri;
            p_dbus_message_iter_get_basic(&uris, &uri);
            char *path = uri_path(uri);
            if (path) paths[count++] = path;
        }
    }
    trace("file dialog returned %d files", count);
    finish_dialog(paths, count);
}

// --- Messages ---

static void handle(DBusMessage *message) {
    int type = p_dbus_message_get_type(message);
    dbus_uint32_t reply = p_dbus_message_get_reply_serial(message);
    if (type == DBUS_MESSAGE_TYPE_METHOD_RETURN && reply == settings_call) {
        settings_call = 0;
        read_settings(message);
        if (settings_stale) request_settings();
    } else if (type == DBUS_MESSAGE_TYPE_ERROR && reply == settings_call) {
        settings_call = 0;
        trace("portal has no settings");
    } else if (type == DBUS_MESSAGE_TYPE_ERROR && dialog_call && reply == dialog_call) {
        fprintf(stderr, "gifview: the desktop portal has no file dialog; usage: gifview FILE\n");
        finish_dialog(NULL, -1);
    } else if (p_dbus_message_is_signal(message, SETTINGS, "SettingChanged")) {
        // A theme change sends dozens of these.
        if (settings_call)
            settings_stale = true;
        else
            request_settings();
    } else if (p_dbus_message_is_signal(message, REQUEST, "Response") && dialog_done &&
               !strcmp(p_dbus_message_get_path(message), dialog_path)) {
        read_response(message);
    }
}

void desktop_dispatch(void) {
    if (!atomic_load(&connected)) return;
    bool open = p_dbus_connection_read_write(bus, 0);
    for (DBusMessage *message; (message = p_dbus_connection_pop_message(bus));) {
        handle(message);
        p_dbus_message_unref(message);
    }
    if (!open) {
        atomic_store(&connected, false);
        finish_dialog(NULL, -1);
    }
}
