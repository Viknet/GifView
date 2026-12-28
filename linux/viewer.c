#include "viewer.h"
#include <linux/input-event-codes.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include "desktop.h"
#include "folder.h"
#include "library.h"
#include "presenter.h"
#include "shell.h"
#include "toolbar.h"

enum {
    // Leaves room for all toolbar buttons and the open menu.
    MIN_WIDTH = 400,
    MIN_HEIGHT = 160,
    // Assumed size of a title bar drawn by the compositor.
    TITLE_BAR = 32,
    RESIZE_EDGE = 6,
};

// The window has a background of one pixel, enlarged by the compositor, with
// subsurfaces for the image and the toolbar.
static struct {
    struct wl_surface *surface;
    struct wp_viewport *viewport;
    struct xdg_surface *xdg;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *decoration;
    int width, height;          // 0 before the first configure event.
    int wanted_width, wanted_height;
    int normal_width, normal_height;  // When not maximized.
    int bounds_width, bounds_height;
    bool fullscreen, maximized, tiled, suspended, mapped;
    bool own_title;  // The compositor draws no title bar.
} window;

typedef struct {
    struct wl_surface *surface;
    struct wl_subsurface *sub;
    struct wp_viewport *viewport;
} layer;
// The backdrop shows through transparent parts of the image. It is only as
// large as the image, so other images look the same with any color.
static layer backdrop, image;

static movie *current;  // NULL if the file is unreadable.
static char *path;
static const char *name;  // In `path`.
static char *failure;     // Why the file is unreadable.
static bool paused, slideshow;

// Pango and D-Bus are loaded after the first frame.
static atomic_int loading;  // 0: not yet, 1: with toolbar, 2: without.
static enum { LOADING, READY, MISSING } drawing;

static struct {
    struct wl_pointer *pointer;
    struct wp_cursor_shape_device_v1 *shapes;
    struct wl_keyboard *keyboard;
    uint32_t serial, enter_serial;
    int x, y;  // -1 while the pointer is elsewhere.
    button hovered, pressed;
    int cursor;  // Current shape; 0: hidden, -1: unknown.
    uint32_t last_click;
    int menu_row;
    button menu;  // Whose menu is open.
    bool bar_shown;  // In full screen.
    struct xkb_context *xkb;
    struct xkb_keymap *keymap;
    struct xkb_state *state;
    int repeat_rate, repeat_delay;
    uint32_t repeat_key;
} input = {.x = -1, .y = -1, .hovered = BUTTON_NONE, .pressed = BUTTON_NONE, .cursor = -1, .menu_row = -1, .menu = BUTTON_NONE};

static void draw_toolbar(void);
static bool move(bool forward);

// --- Layout ---

static bool menu_open(void) { return input.menu != BUTTON_NONE; }

static bool bar_visible(void) { return drawing != MISSING && (!window.fullscreen || input.bar_shown || menu_open()); }

static void commit(void) { wl_surface_commit(window.surface); }

// Fills a surface with one pixel, to be enlarged. `shown` is the last color.
static void fill(struct wl_surface *surface, uint32_t color, uint32_t *shown) {
    color |= 0xff000000;
    if (color == *shown) return;
    buffer *b = buffer_new(1, 1);
    if (!b) return;
    *shown = color;
    *(uint32_t *)b->data = color;
    buffer_attach(b, surface);
    buffer_drop(b);
}

static void draw_backdrop(void) {
    static uint32_t shown;
    if (!current) {
        wl_surface_attach(backdrop.surface, NULL, 0, 0);
        shown = 0;
    } else {
        // The system color is the same in full screen, unlike the bars there.
        const uint32_t colors[] = {[BACKGROUND_WHITE] = 0xffffff, [BACKGROUND_BLACK] = 0, [BACKGROUND_SYSTEM] = theme.bar};
        fill(backdrop.surface, colors[choices.background], &shown);
    }
    wl_surface_commit(backdrop.surface);
}

// Updates everything after a change of size, state or file.
static void layout(void) {
    if (!window.width) return;
    int top = window.fullscreen || drawing == MISSING ? 0 : TOOLBAR_HEIGHT;
    int room_width = window.width, room_height = window.height - top;
    static uint32_t shown;
    fill(window.surface, window.fullscreen ? 0 : theme.bar, &shown);
    wp_viewport_set_destination(window.viewport, window.width, window.height);
    xdg_surface_set_window_geometry(window.xdg, 0, 0, window.width, window.height);
    struct wl_region *all = wl_compositor_create_region(way.compositor);
    wl_region_add(all, 0, 0, window.width, window.height);
    wl_surface_set_opaque_region(window.surface, all);
    wl_region_destroy(all);

    // Apply the image's new size together with the window's.
    wl_subsurface_set_sync(image.sub);
    if (current) {
        int width, height;
        movie_size(current, &width, &height);
        double scale = fmin((double)room_width / width, (double)room_height / height);
        width = fmax(1, round(width * scale));
        height = fmax(1, round(height * scale));
        layer *both[] = {&backdrop, &image};
        for (int i = 0; i < 2; i++) {
            wp_viewport_set_destination(both[i]->viewport, width, height);
            wl_subsurface_set_position(both[i]->sub, (room_width - width) / 2, top + (room_height - height) / 2);
        }
    }
    draw_backdrop();
    wl_surface_commit(image.surface);
    if (drawing == READY) {
        if (failure) {
            char *text;
            if (asprintf(&text, "Cannot open “%s”\n%s", name, failure) < 0) abort();
            message_draw(text, 0, top, room_width, room_height);
            free(text);
        } else {
            message_hide();
        }
        draw_toolbar();
    }
    commit();
    wl_subsurface_set_desync(image.sub);
}

static struct toolbar toolbar_state(void) {
    return (struct toolbar){
        .width = window.width,
        .paused = paused,
        .slideshow = slideshow,
        .fullscreen = window.fullscreen,
        .title = window.own_title ? name : NULL,
        .hovered = menu_open() ? input.menu : input.hovered,
        .pressed = input.pressed,
    };
}

// Takes effect with the next commit.
static void draw_toolbar(void) {
    if (drawing != READY || !window.width) return;
    struct toolbar state = toolbar_state();
    if (bar_visible())
        toolbar_draw(&state);
    else
        toolbar_hide();
}

static void redraw_toolbar(void) {
    draw_toolbar();
    commit();
}

// One image pixel per logical pixel, enlarged to the minimum width or shrunk
// to fit the screen.
static void choose_size(void) {
    int width = MIN_WIDTH, height = MIN_HEIGHT;
    if (current) movie_size(current, &width, &height);
    double room_width = window.bounds_width ? window.bounds_width : 1600;
    double room_height = (window.bounds_height ? window.bounds_height : 900) - TOOLBAR_HEIGHT - TITLE_BAR;
    double scale = fmax(1, (double)MIN_WIDTH / width);
    scale = fmin(scale, fmin(room_width / width, room_height / height));
    window.normal_width = fmax(MIN_WIDTH, round(width * scale));
    window.normal_height = fmax(MIN_HEIGHT, round(height * scale)) + TOOLBAR_HEIGHT;
}

// --- Files ---

static bool movie_finished(void) { return slideshow && move(true); }

static void set_path(char *new_path) {
    free(path);
    path = new_path;
    const char *slash = strrchr(path, '/');
    name = slash ? slash + 1 : path;
    xdg_toplevel_set_title(window.toplevel, name);
    trace("file %s", name);
}

static void update_hidden(void) {
    if (current) movie_set_hidden(current, window.suspended);
}

// Takes over `m`, whose first frame is ready, and `new_path`.
static void play(movie *m, char *new_path) {
    if (current) movie_free(current);
    current = m;
    free(failure);
    failure = NULL;
    set_path(new_path);
    movie_set_paused(m, paused);
    movie_set_slideshow(m, slideshow);
    update_hidden();
    // The first frame must appear together with its new position.
    wl_subsurface_set_sync(image.sub);
    movie_start(m, image.surface, movie_finished);
    layout();
}

// Skips unreadable files. Returns false if there is nothing else to show.
static bool move(bool forward) {
    char *next = checked_copy(name);
    int tried = 0;
    do {
        const char *slash = strrchr(next, '/');
        char *found = folder_neighbor(slash ? slash + 1 : next, forward);
        free(next);
        next = found;
        if (!next || !strcmp(strrchr(next, '/') + 1, name)) break;
        movie *m = movie_new(next);
        if (!movie_wait(m)) {
            play(m, next);
            return true;
        }
        movie_free(m);
    } while (++tried < folder_count());
    free(next);
    return false;
}

// --- Actions ---

static void toggle_pause(void) {
    paused = !paused;
    trace("paused %d", paused);
    if (current) movie_set_paused(current, paused);
    redraw_toolbar();
}

static void toggle_slideshow(void) {
    slideshow = !slideshow;
    trace("slideshow %d", slideshow);
    if (current) movie_set_slideshow(current, slideshow);
    redraw_toolbar();
}

static void toggle_fullscreen(void) {
    if (window.fullscreen)
        xdg_toplevel_unset_fullscreen(window.toplevel);
    else
        xdg_toplevel_set_fullscreen(window.toplevel, NULL);
}

static void draw_menu(void) {
    menu_draw(input.menu, input.menu == BUTTON_ORDER ? choices.order : choices.background, input.menu_row);
}

// BUTTON_NONE closes the menu.
static void show_menu(button of) {
    if (input.menu == of || drawing != READY) return;
    input.menu = of;
    input.menu_row = -1;
    trace("menu %d", menu_open());
    if (menu_open())
        draw_menu();
    else
        menu_hide();
    redraw_toolbar();
}

static void choose(button menu, int row) {
    if (menu == BUTTON_ORDER) {
        trace("order %d", row);
        folder_set_order(row);
        desktop_save_order(row);
    } else {
        trace("background %d", row);
        desktop_save_background(row);
        draw_backdrop();
    }
}

static void press_button(button b) {
    switch (b) {
        case BUTTON_PREVIOUS: move(false); break;
        case BUTTON_NEXT: move(true); break;
        case BUTTON_PAUSE: toggle_pause(); break;
        case BUTTON_SLIDESHOW: toggle_slideshow(); break;
        case BUTTON_FULLSCREEN: toggle_fullscreen(); break;
        case BUTTON_MINIMIZE: xdg_toplevel_set_minimized(window.toplevel); break;
        case BUTTON_MAXIMIZE:
            if (window.maximized)
                xdg_toplevel_unset_maximized(window.toplevel);
            else
                xdg_toplevel_set_maximized(window.toplevel);
            break;
        case BUTTON_CLOSE: quit(0); break;
        default: break;
    }
}

// --- Opening more windows ---

static char **chosen;
static int chosen_count;

// Lets the new windows take the focus.
static void on_token(void *data, struct xdg_activation_token_v1 *object, const char *token) {
    (void)data;
    xdg_activation_token_v1_destroy(object);
    for (int i = 0; i < chosen_count; i++) {
        spawn_viewer(chosen[i], token);
        free(chosen[i]);
    }
    free(chosen);
    chosen = NULL;
    chosen_count = 0;
}
static const struct xdg_activation_token_v1_listener token_listener = {on_token};

static void files_chosen(char **paths, int count) {
    if (count <= 0) return;
    if (!way.activation || !way.seat || chosen) {
        for (int i = 0; i < count; i++) spawn_viewer(paths[i], NULL);
        return;
    }
    chosen = checked_alloc(count * sizeof *chosen);
    chosen_count = count;
    for (int i = 0; i < count; i++) chosen[i] = checked_copy(paths[i]);
    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(way.activation);
    xdg_activation_token_v1_add_listener(token, &token_listener, NULL);
    xdg_activation_token_v1_set_serial(token, input.serial, way.seat);
    xdg_activation_token_v1_set_surface(token, window.surface);
    xdg_activation_token_v1_commit(token);
}

// --- Keyboard ---

static void on_repeat(void *data);
static timer repeat_timer = {.fire = on_repeat};

// The key's symbol. Letters for shortcuts also work in layouts without Latin
// letters, if another layout has them.
static xkb_keysym_t find_symbol(xkb_keycode_t key) {
    xkb_keysym_t symbol = xkb_state_key_get_one_sym(input.state, key);
    bool latin = symbol < 0x80, function = symbol >= 0xfd00 && symbol <= 0xffff;
    if (latin || function) return xkb_keysym_to_lower(symbol);
    xkb_layout_index_t count = xkb_keymap_num_layouts_for_key(input.keymap, key);
    for (xkb_layout_index_t i = 0; i < count; i++) {
        const xkb_keysym_t *symbols;
        if (xkb_keymap_key_get_syms_by_level(input.keymap, key, i, 0, &symbols) == 1 && symbols[0] < 0x80)
            return symbols[0];
    }
    return symbol;
}

static bool has_modifier(const char *modifier) {
    return xkb_state_mod_name_is_active(input.state, modifier, XKB_STATE_MODS_EFFECTIVE) > 0;
}

// Returns true for keys that repeat while held.
static bool handle_key(uint32_t key) {
    xkb_keysym_t symbol = find_symbol(key + 8);
    if (has_modifier(XKB_MOD_NAME_ALT) || has_modifier(XKB_MOD_NAME_LOGO)) return false;
    if (has_modifier(XKB_MOD_NAME_CTRL)) {
        if (symbol == XKB_KEY_o) desktop_choose_files(files_chosen);
        if (symbol == XKB_KEY_w || symbol == XKB_KEY_q) quit(0);
        return false;
    }
    if (symbol == XKB_KEY_Escape) {
        if (menu_open())
            show_menu(BUTTON_NONE);
        else if (window.fullscreen)
            toggle_fullscreen();
        return false;
    }
    show_menu(BUTTON_NONE);
    switch (symbol) {
        case XKB_KEY_Left: move(false); return true;
        case XKB_KEY_Right: move(true); return true;
        case XKB_KEY_space: toggle_pause(); break;
        case XKB_KEY_f:
        case XKB_KEY_F11: toggle_fullscreen(); break;
    }
    return false;
}

static void on_repeat(void *data) {
    (void)data;
    if (handle_key(input.repeat_key)) timer_set(&repeat_timer, 1000 * MS / input.repeat_rate);
}

static void on_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int fd, uint32_t size) {
    (void)data, (void)keyboard;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        char *text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (text != MAP_FAILED) {
            if (!input.xkb) input.xkb = xkb_context_new(XKB_CONTEXT_NO_DEFAULT_INCLUDES | XKB_CONTEXT_NO_ENVIRONMENT_NAMES);
            struct xkb_keymap *keymap = xkb_keymap_new_from_string(input.xkb, text, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
            if (keymap) {
                xkb_state_unref(input.state);
                xkb_keymap_unref(input.keymap);
                input.keymap = keymap;
                input.state = xkb_state_new(keymap);
            }
            munmap(text, size);
        }
    }
    close(fd);
}

static void on_keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface,
                              struct wl_array *keys) {
    (void)data, (void)keyboard, (void)surface, (void)keys;
    input.serial = serial;
    trace("focused");
}

static void on_keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface) {
    (void)data, (void)keyboard, (void)serial, (void)surface;
    timer_stop(&repeat_timer);
    show_menu(BUTTON_NONE);
}

static void on_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)data, (void)keyboard, (void)time;
    input.serial = serial;
    if (!input.state) return;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        if (key == input.repeat_key) timer_stop(&repeat_timer);
        return;
    }
    timer_stop(&repeat_timer);
    if (handle_key(key) && input.repeat_rate > 0) {
        input.repeat_key = key;
        timer_set(&repeat_timer, input.repeat_delay * MS);
    }
}

static void on_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t depressed, uint32_t latched,
                         uint32_t locked, uint32_t group) {
    (void)data, (void)keyboard, (void)serial;
    if (input.state) xkb_state_update_mask(input.state, depressed, latched, locked, 0, 0, group);
}

static void on_repeat_info(void *data, struct wl_keyboard *keyboard, int rate, int delay) {
    (void)data, (void)keyboard;
    input.repeat_rate = rate;
    input.repeat_delay = delay;
}
static const struct wl_keyboard_listener keyboard_listener = {on_keymap, on_keyboard_enter, on_keyboard_leave,
                                                              on_key,    on_modifiers,      on_repeat_info};

// --- Cursor ---

LOAD_POINTER(wl_cursor_theme_load)
LOAD_POINTER(wl_cursor_theme_get_cursor)
LOAD_POINTER(wl_cursor_image_get_buffer)

// For compositors without cursor-shape. Draws at the size for scale 1.
static void set_themed_cursor(const char *shape) {
    static struct wl_cursor_theme *cursors;
    static struct wl_surface *surface;
    if (!surface) {
        surface = wl_compositor_create_surface(way.compositor);
        void *library = dlopen("libwayland-cursor.so.0", RTLD_NOW | RTLD_LOCAL);
        bool ok = library != NULL;
        if (ok) {
            LOAD(wl_cursor_theme_load)
            LOAD(wl_cursor_theme_get_cursor)
            LOAD(wl_cursor_image_get_buffer)
        }
        const char *size = getenv("XCURSOR_SIZE");
        int pixels = size ? atoi(size) : 0;
        if (ok) cursors = p_wl_cursor_theme_load(getenv("XCURSOR_THEME"), pixels > 0 ? pixels : 24, way.shm);
    }
    struct wl_cursor *cursor = cursors ? p_wl_cursor_theme_get_cursor(cursors, shape) : NULL;
    if (!cursor && cursors) cursor = p_wl_cursor_theme_get_cursor(cursors, "left_ptr");
    if (!cursor) return;
    struct wl_cursor_image *picture = cursor->images[0];
    wl_surface_attach(surface, p_wl_cursor_image_get_buffer(picture), 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, picture->width, picture->height);
    wl_surface_commit(surface);
    wl_pointer_set_cursor(input.pointer, input.enter_serial, surface, picture->hotspot_x, picture->hotspot_y);
}

// Which edges of the window the pointer can resize. Compositors that draw the
// title bar handle this themselves.
static uint32_t resize_edge(void) {
    if (!window.own_title || window.fullscreen || window.maximized || window.tiled || input.x < 0) return 0;
    uint32_t edge = 0;
    if (input.y < RESIZE_EDGE / 2)
        edge |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    else if (input.y >= window.height - RESIZE_EDGE)
        edge |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    if (input.x < RESIZE_EDGE / 2)
        edge |= XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    else if (input.x >= window.width - RESIZE_EDGE / 2)
        edge |= XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    return edge;
}

static void set_cursor(bool visible) {
    static const struct {
        int shape;
        const char *name;
    } shapes[] = {
        [XDG_TOPLEVEL_RESIZE_EDGE_NONE] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT, "default"},
        [XDG_TOPLEVEL_RESIZE_EDGE_TOP] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE, "n-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE, "s-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_LEFT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE, "w-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_RIGHT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE, "e-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE, "nw-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE, "ne-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE, "sw-resize"},
        [XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT] = {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE, "se-resize"},
    };
    uint32_t edge = resize_edge();
    int shape = visible ? shapes[edge].shape : 0;
    if (shape == input.cursor || input.x < 0) return;
    input.cursor = shape;
    if (!visible)
        wl_pointer_set_cursor(input.pointer, input.enter_serial, NULL, 0, 0);
    else if (input.shapes)
        wp_cursor_shape_device_v1_set_shape(input.shapes, input.enter_serial, shape);
    else
        set_themed_cursor(shapes[edge].name);
}

// --- Pointer ---

static void on_tooltip(void *data) {
    (void)data;
    if (input.hovered == BUTTON_NONE || menu_open() || drawing != READY) return;
    struct toolbar state = toolbar_state();
    tooltip_draw(input.hovered, &state);
    commit();
}
static timer tooltip_timer = {.fire = on_tooltip};

static void on_idle(void *data) {
    (void)data;
    if (window.fullscreen && !input.bar_shown && !menu_open()) set_cursor(false);
}
static timer idle_timer = {.fire = on_idle};

static void pointer_moved(void) {
    set_cursor(true);
    if (window.fullscreen) timer_set(&idle_timer, 2000 * MS);
    if (drawing != READY) return;

    bool bar_shown = window.fullscreen && input.y >= 0 && input.y < (input.bar_shown ? TOOLBAR_HEIGHT : 4);
    bool changed = bar_shown != input.bar_shown;
    input.bar_shown = bar_shown;
    if (changed) redraw_toolbar();  // Before looking for its buttons.

    if (menu_open()) {
        int row = menu_hit(input.x, input.y);
        if (row != input.menu_row) {
            input.menu_row = row;
            draw_menu();
            commit();
        }
        return;
    }
    button hovered = resize_edge() ? BUTTON_NONE : toolbar_hit(input.x, input.y);
    if (hovered != input.hovered) {
        input.hovered = hovered;
        tooltip_hide();
        timer_stop(&tooltip_timer);
        if (hovered != BUTTON_NONE) timer_set(&tooltip_timer, 600 * MS);
        redraw_toolbar();
    }
}

static void on_pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface,
                             wl_fixed_t x, wl_fixed_t y) {
    (void)data, (void)pointer, (void)surface;
    input.enter_serial = serial;
    input.cursor = -1;
    input.x = wl_fixed_to_int(x);
    input.y = wl_fixed_to_int(y);
    pointer_moved();
}

static void on_pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface) {
    (void)data, (void)pointer, (void)serial, (void)surface;
    input.pressed = BUTTON_NONE;
    input.x = input.y = -1;
    timer_stop(&idle_timer);
    pointer_moved();
    timer_stop(&idle_timer);
}

static void on_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)data, (void)pointer, (void)time;
    input.x = wl_fixed_to_int(x);
    input.y = wl_fixed_to_int(y);
    pointer_moved();
}

// A press on the window itself, not on a button.
static void press_window(uint32_t serial, uint32_t time, uint32_t code) {
    uint32_t edge = resize_edge();
    bool on_bar = bar_visible() && !window.fullscreen && input.y < TOOLBAR_HEIGHT;
    if (code == BTN_LEFT && edge) {
        xdg_toplevel_resize(window.toplevel, way.seat, serial, edge);
    } else if (code == BTN_LEFT && on_bar) {
        bool twice = input.last_click && time - input.last_click < 400;
        input.last_click = twice ? 0 : time;
        if (twice)
            press_button(BUTTON_MAXIMIZE);
        else
            xdg_toplevel_move(window.toplevel, way.seat, serial);
    } else if (code == BTN_RIGHT && on_bar) {
        xdg_toplevel_show_window_menu(window.toplevel, way.seat, serial, input.x, input.y);
    }
}

static void on_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time, uint32_t code, uint32_t state) {
    (void)data, (void)pointer;
    input.serial = serial;
    if (state != WL_POINTER_BUTTON_STATE_PRESSED) {
        button pressed = input.pressed;
        if (code != BTN_LEFT || pressed == BUTTON_NONE) return;
        input.pressed = BUTTON_NONE;
        redraw_toolbar();
        if (pressed == input.hovered) press_button(pressed);
        return;
    }
    if (menu_open()) {
        int row = menu_hit(input.x, input.y);
        if (row >= 0) choose(input.menu, row);
        show_menu(BUTTON_NONE);
        pointer_moved();
        return;
    }
    tooltip_hide();
    timer_stop(&tooltip_timer);
    if (input.hovered == BUTTON_NONE) {
        press_window(serial, time, code);
        commit();
        return;
    }
    if (code != BTN_LEFT) return;
    if (input.hovered == BUTTON_ORDER || input.hovered == BUTTON_BACKGROUND) {
        show_menu(input.hovered);
        return;
    }
    input.pressed = input.hovered;
    redraw_toolbar();
}

static void on_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)data, (void)pointer, (void)time, (void)axis, (void)value;
}
static void on_pointer_frame(void *data, struct wl_pointer *pointer) { (void)data, (void)pointer; }
static void on_axis_source(void *data, struct wl_pointer *pointer, uint32_t source) {
    (void)data, (void)pointer, (void)source;
}
static void on_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis) {
    (void)data, (void)pointer, (void)time, (void)axis;
}
static void on_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int steps) {
    (void)data, (void)pointer, (void)axis, (void)steps;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = on_pointer_enter,
    .leave = on_pointer_leave,
    .motion = on_motion,
    .button = on_button,
    .axis = on_axis,
    .frame = on_pointer_frame,
    .axis_source = on_axis_source,
    .axis_stop = on_axis_stop,
    .axis_discrete = on_axis_discrete,
};

static uint32_t capabilities;  // Input devices can come and go.

static void update_devices(void) {
    struct wl_seat *seat = way.seat;
    bool pointer = capabilities & WL_SEAT_CAPABILITY_POINTER, keyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
    if (pointer && !input.pointer) {
        input.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(input.pointer, &pointer_listener, NULL);
        if (way.cursor_shapes) input.shapes = wp_cursor_shape_manager_v1_get_pointer(way.cursor_shapes, input.pointer);
    } else if (!pointer && input.pointer) {
        on_pointer_leave(NULL, input.pointer, 0, NULL);
        if (input.shapes) wp_cursor_shape_device_v1_destroy(input.shapes);
        wl_pointer_release(input.pointer);
        input.shapes = NULL;
        input.pointer = NULL;
    }
    if (keyboard && !input.keyboard) {
        input.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(input.keyboard, &keyboard_listener, NULL);
    } else if (!keyboard && input.keyboard) {
        timer_stop(&repeat_timer);
        wl_keyboard_release(input.keyboard);
        input.keyboard = NULL;
    }
}
static void on_capabilities(void *data, struct wl_seat *seat, uint32_t new_capabilities) {
    (void)data, (void)seat;
    capabilities = new_capabilities;
    // Loading the keyboard layout must not delay the first frame.
    if (window.mapped) update_devices();
}
static void on_seat_name(void *data, struct wl_seat *seat, const char *seat_name) {
    (void)data, (void)seat, (void)seat_name;
}
static const struct wl_seat_listener seat_listener = {on_capabilities, on_seat_name};

// --- After the first frame ---

static void *load_libraries(void *data) {
    (void)data;
    bool ok = toolbar_load();
    trace("text library loaded");
    atomic_store(&loading, ok ? 1 : 2);
    wake_main();
    desktop_connect();
    wake_main();
    return NULL;
}

static void complete_window(void) {
    pthread_t thread;
    if (!pthread_create(&thread, NULL, load_libraries, NULL)) pthread_detach(thread);
    if (way.seat) {
        update_devices();
    }
}

void viewer_wake(void) {
    int loaded = atomic_load(&loading);
    if (drawing == LOADING && loaded) {
        drawing = loaded == 1 ? READY : MISSING;
        if (drawing == READY) toolbar_create(window.surface);
        if (failure && drawing == MISSING) fprintf(stderr, "gifview: %s: %s\n", name, failure);
        layout();
        trace("toolbar ready");
    }
    // Messages may have arrived before the main loop polled for them.
    desktop_dispatch();
    if (current) movie_wake(current);
}

// --- Window events ---

static void watch_first_frame(void);

static void on_presented(void *data, struct wp_presentation_feedback *feedback, uint32_t high, uint32_t low, uint32_t ns,
                         uint32_t refresh, uint32_t high_count, uint32_t low_count, uint32_t flags) {
    (void)data, (void)high, (void)low, (void)ns, (void)refresh, (void)high_count, (void)low_count, (void)flags;
    wp_presentation_feedback_destroy(feedback);
    trace("first frame presented");
    if (getenv("GIFVIEW_EXIT")) quit(0);
}
static void on_discarded(void *data, struct wp_presentation_feedback *feedback) {
    (void)data;
    wp_presentation_feedback_destroy(feedback);
    // The next commit replaced it before the screen was updated.
    watch_first_frame();
    commit();
}
static void on_sync_output(void *data, struct wp_presentation_feedback *feedback, struct wl_output *output) {
    (void)data, (void)feedback, (void)output;
}
static const struct wp_presentation_feedback_listener feedback_listener = {on_sync_output, on_presented, on_discarded};

// While tracing: reports when the next commit is on screen.
static void watch_first_frame(void) {
    if (way.presentation)
        wp_presentation_feedback_add_listener(wp_presentation_feedback(way.presentation, window.surface),
                                              &feedback_listener, NULL);
}

static void show_first_frame(void) {
    window.mapped = true;
    watch_first_frame();
    if (current) {
        movie_set_hidden(current, window.suspended);
        movie_start(current, image.surface, movie_finished);
    }
    layout();
    const char *token = getenv("XDG_ACTIVATION_TOKEN");
    if (token && way.activation) xdg_activation_v1_activate(way.activation, token, window.surface);
    unsetenv("XDG_ACTIVATION_TOKEN");
    wl_display_flush(way.display);
    trace("first frame committed");
    complete_window();
}

static void on_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(surface, serial);
    if (!window.normal_width) choose_size();
    int width = window.wanted_width ? window.wanted_width : window.normal_width;
    int height = window.wanted_height ? window.wanted_height : window.normal_height;
    if (width != window.width || height != window.height) trace("size %d %d", width, height);
    window.width = width;
    window.height = height;
    if (!window.fullscreen && !window.maximized && !window.tiled) {
        window.normal_width = width;
        window.normal_height = height;
    }
    if (window.mapped)
        layout();
    else
        show_first_frame();
}
static const struct xdg_surface_listener surface_listener = {on_configure};

static void on_toplevel_configure(void *data, struct xdg_toplevel *toplevel, int width, int height, struct wl_array *states) {
    (void)data, (void)toplevel;
    bool fullscreen = false, suspended = false;
    window.maximized = window.tiled = false;
    window.wanted_width = width;
    window.wanted_height = height;
    uint32_t *state;
    wl_array_for_each(state, states) {
        switch (*state) {
            case XDG_TOPLEVEL_STATE_FULLSCREEN: fullscreen = true; break;
            case XDG_TOPLEVEL_STATE_MAXIMIZED: window.maximized = true; break;
            case XDG_TOPLEVEL_STATE_SUSPENDED: suspended = true; break;
            case XDG_TOPLEVEL_STATE_TILED_LEFT:
            case XDG_TOPLEVEL_STATE_TILED_RIGHT:
            case XDG_TOPLEVEL_STATE_TILED_TOP:
            case XDG_TOPLEVEL_STATE_TILED_BOTTOM: window.tiled = true; break;
        }
    }
    if (fullscreen != window.fullscreen) {
        trace("fullscreen %d", fullscreen);
        window.fullscreen = fullscreen;
        input.bar_shown = false;
        if (fullscreen)
            timer_set(&idle_timer, 2000 * MS);
        else
            set_cursor(true);
    }
    if (suspended != window.suspended) {
        trace("suspended %d", suspended);
        window.suspended = suspended;
        if (window.mapped) update_hidden();
    }
}
static void on_close(void *data, struct xdg_toplevel *toplevel) {
    (void)data, (void)toplevel;
    quit(0);
}
static void on_bounds(void *data, struct xdg_toplevel *toplevel, int width, int height) {
    (void)data, (void)toplevel;
    window.bounds_width = width;
    window.bounds_height = height;
}
static void on_wm_capabilities(void *data, struct xdg_toplevel *toplevel, struct wl_array *capabilities) {
    (void)data, (void)toplevel, (void)capabilities;
}
static const struct xdg_toplevel_listener toplevel_listener = {on_toplevel_configure, on_close, on_bounds,
                                                               on_wm_capabilities};

static void on_decoration(void *data, struct zxdg_toplevel_decoration_v1 *decoration, uint32_t mode) {
    (void)data, (void)decoration;
    // A configure event of the window always follows.
    window.own_title = mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
}
static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {on_decoration};

static void on_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t scale) {
    (void)data, (void)object;
    toolbar_set_scale(scale);
    if (drawing == READY) layout();
}
static const struct wp_fractional_scale_v1_listener scale_listener = {on_scale};

static void theme_changed(void) {
    // The menu and tooltip get the new colors when they are opened again.
    show_menu(BUTTON_NONE);
    layout();
}

void viewer_open(movie *m, const char *file) {
    window.surface = wl_compositor_create_surface(way.compositor);
    window.viewport = wp_viewporter_get_viewport(way.viewporter, window.surface);
    window.xdg = xdg_wm_base_get_xdg_surface(way.wm_base, window.surface);
    xdg_surface_add_listener(window.xdg, &surface_listener, NULL);
    window.toplevel = xdg_surface_get_toplevel(window.xdg);
    xdg_toplevel_add_listener(window.toplevel, &toplevel_listener, NULL);
    xdg_toplevel_set_app_id(window.toplevel, "gifview");
    xdg_toplevel_set_min_size(window.toplevel, MIN_WIDTH, MIN_HEIGHT + TOOLBAR_HEIGHT);
    // For testing: act as if the compositor drew no title bars, like GNOME.
    window.own_title = !way.decorations || getenv("GIFVIEW_OWN_TITLE");
    if (!window.own_title) {
        window.decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(way.decorations, window.toplevel);
        zxdg_toplevel_decoration_v1_add_listener(window.decoration, &decoration_listener, NULL);
        zxdg_toplevel_decoration_v1_set_mode(window.decoration, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (way.scales)
        wp_fractional_scale_v1_add_listener(
            wp_fractional_scale_manager_v1_get_fractional_scale(way.scales, window.surface), &scale_listener, NULL);

    struct wl_region *nothing = wl_compositor_create_region(way.compositor);
    layer *both[] = {&backdrop, &image};  // From bottom to top.
    for (int i = 0; i < 2; i++) {
        both[i]->surface = wl_compositor_create_surface(way.compositor);
        both[i]->sub = wl_subcompositor_get_subsurface(way.subcompositor, both[i]->surface, window.surface);
        both[i]->viewport = wp_viewporter_get_viewport(way.viewporter, both[i]->surface);
        wl_surface_set_input_region(both[i]->surface, nothing);
    }
    wl_region_destroy(nothing);

    // Now, because the only event with the capabilities comes next.
    if (way.seat) wl_seat_add_listener(way.seat, &seat_listener, NULL);

    folder_open(file);
    folder_set_order(choices.order);
    desktop_theme_changed = theme_changed;
    set_path(checked_copy(file));
    commit();  // Asks for the first configure event.
    wl_display_flush(way.display);

    const char *error = movie_wait(m);
    if (error) {
        failure = checked_copy(error);
        movie_free(m);
    } else {
        current = m;
    }
}
