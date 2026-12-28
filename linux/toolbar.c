#include "toolbar.h"
#include <pango/pangocairo.h>
#include <string.h>
#include "desktop.h"
#include "folder.h"
#include "library.h"
#include "presenter.h"
#include "shell.h"

#define FUNCTIONS(F)                           \
    F(cairo_arc)                               \
    F(cairo_close_path)                        \
    F(cairo_create)                            \
    F(cairo_destroy)                           \
    F(cairo_fill)                              \
    F(cairo_image_surface_create)              \
    F(cairo_image_surface_create_for_data)     \
    F(cairo_line_to)                           \
    F(cairo_move_to)                           \
    F(cairo_new_sub_path)                      \
    F(cairo_paint)                             \
    F(cairo_rectangle)                         \
    F(cairo_scale)                             \
    F(cairo_set_line_cap)                      \
    F(cairo_set_line_join)                     \
    F(cairo_set_line_width)                    \
    F(cairo_set_source_rgba)                   \
    F(cairo_stroke)                            \
    F(cairo_surface_destroy)                   \
    F(cairo_translate)                         \
    F(g_object_unref)                          \
    F(pango_cairo_create_layout)               \
    F(pango_cairo_show_layout)                 \
    F(pango_font_description_free)             \
    F(pango_font_description_from_string)      \
    F(pango_layout_get_pixel_size)             \
    F(pango_layout_set_alignment)              \
    F(pango_layout_set_ellipsize)              \
    F(pango_layout_set_font_description)       \
    F(pango_layout_set_text)                   \
    F(pango_layout_set_width)
FUNCTIONS(LOAD_POINTER)

enum {
    BUTTON_SIZE = 32,
    BUTTON_STEP = 34,
    GAP = 10,
    EDGE = 4,
    MENU_ROW = 30,
    PADDING = 8,
};

static const char *const names[BUTTON_COUNT] = {"previous", "next",       "pause",    "slideshow", "order",
                                                "background", "fullscreen", "minimize", "maximize",  "close"};

struct choice_list {
    const char *const *texts;
    int count;
};

static struct choice_list choices_of(button b) {
    static const char *const orders[ORDER_COUNT] = {
        [ORDER_NAME] = "Name",
        [ORDER_MODIFIED] = "Date Modified",
        [ORDER_CREATED] = "Date Created",
        [ORDER_SIZE] = "Size",
    };
    static const char *const backgrounds[BACKGROUND_COUNT] = {
        [BACKGROUND_WHITE] = "White",
        [BACKGROUND_BLACK] = "Black",
        [BACKGROUND_SYSTEM] = "System",
    };
    if (b == BUTTON_BACKGROUND) return (struct choice_list){backgrounds, BACKGROUND_COUNT};
    return (struct choice_list){orders, ORDER_COUNT};
}

// --- Text ---

static PangoLayout *make_text(cairo_t *cr, const char *text, int *width, int *height) {
    PangoLayout *layout = p_pango_cairo_create_layout(cr);
    PangoFontDescription *font = p_pango_font_description_from_string(theme_font);
    p_pango_layout_set_font_description(layout, font);
    p_pango_font_description_free(font);
    p_pango_layout_set_text(layout, text, -1);
    p_pango_layout_get_pixel_size(layout, width, height);
    return layout;
}

// Outside of a drawing, to choose the size of a surface.
static void measure(const char *text, int *width, int *height) {
    cairo_surface_t *surface = p_cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *cr = p_cairo_create(surface);
    p_g_object_unref(make_text(cr, text, width, height));
    p_cairo_destroy(cr);
    p_cairo_surface_destroy(surface);
}

bool toolbar_load(void) {
    void *library = dlopen("libpangocairo-1.0.so.0", RTLD_NOW | RTLD_LOCAL);
    bool ok = library != NULL;
    if (ok) FUNCTIONS(LOAD)
    if (!ok) return false;
    // The first text loads the font configuration, which takes a while too.
    int width, height;
    measure("Name", &width, &height);
    return true;
}

// --- Surfaces ---

typedef struct {
    struct wl_surface *surface;
    struct wl_subsurface *sub;
    struct wp_viewport *viewport;
    int x, y, width, height;  // No width: hidden.
} panel;

static panel bar, menu, tooltip, message;
static int scale = 120;

static int to_pixels(int size) { return (size * scale + 60) / 120; }

// The nearest smaller position that is on a whole pixel, to keep text sharp.
static int snap(int at) {
    for (int i = 0; i < 8 && i <= at; i++)
        if ((at - i) * scale % 120 == 0) return at - i;
    return at;
}

static void set_color(cairo_t *cr, uint32_t rgb, double alpha) {
    p_cairo_set_source_rgba(cr, (rgb >> 16) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    const double quarter = 1.5707963267948966;
    p_cairo_new_sub_path(cr);
    p_cairo_arc(cr, x + w - r, y + r, r, -quarter, 0);
    p_cairo_arc(cr, x + w - r, y + h - r, r, 0, quarter);
    p_cairo_arc(cr, x + r, y + h - r, r, quarter, 2 * quarter);
    p_cairo_arc(cr, x + r, y + r, r, 2 * quarter, 3 * quarter);
    p_cairo_close_path(cr);
}

static void make_surface(struct wl_surface **surface, struct wp_viewport **viewport) {
    *surface = wl_compositor_create_surface(way.compositor);
    *viewport = wp_viewporter_get_viewport(way.viewporter, *surface);
    // The window's own surface gets all pointer events.
    struct wl_region *nothing = wl_compositor_create_region(way.compositor);
    wl_surface_set_input_region(*surface, nothing);
    wl_region_destroy(nothing);
}

static cairo_t *start_drawing(buffer *b) {
    cairo_surface_t *image =
        p_cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_ARGB32, b->width, b->height, b->width * 4);
    cairo_t *cr = p_cairo_create(image);
    p_cairo_surface_destroy(image);  // The context keeps it.
    p_cairo_scale(cr, scale / 120.0, scale / 120.0);
    p_cairo_set_line_width(cr, 1.5);
    p_cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    p_cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    return cr;
}

// A new buffer each time: redrawing is rare, and the last one may be in use.
static void finish_drawing(cairo_t *cr, buffer *b, struct wl_surface *surface, struct wp_viewport *viewport, int width,
                           int height) {
    p_cairo_destroy(cr);
    buffer_attach(b, surface);
    buffer_drop(b);
    wp_viewport_set_destination(viewport, width, height);
    wl_surface_commit(surface);
}

static cairo_t *panel_start(panel *p, int x, int y, int width, int height, buffer **b) {
    *b = buffer_new(to_pixels(width), to_pixels(height));
    if (!*b) return NULL;
    p->x = x;
    p->y = y;
    p->width = width;
    p->height = height;
    wl_subsurface_set_position(p->sub, x, y);
    return start_drawing(*b);
}

static void panel_finish(panel *p, cairo_t *cr, buffer *b) {
    finish_drawing(cr, b, p->surface, p->viewport, p->width, p->height);
}

static void panel_hide(panel *p) {
    if (!p->width) return;
    p->width = 0;
    wl_surface_attach(p->surface, NULL, 0, 0);
    wl_surface_commit(p->surface);
}

static bool inside(const panel *p, int x, int y) {
    return p->width && x >= p->x && y >= p->y && x < p->x + p->width && y < p->y + p->height;
}

void toolbar_create(struct wl_surface *window) {
    // From bottom to top.
    panel *all[] = {&message, &bar, &menu, &tooltip};
    for (int i = 0; i < 4; i++) {
        make_surface(&all[i]->surface, &all[i]->viewport);
        all[i]->sub = wl_subcompositor_get_subsurface(way.subcompositor, all[i]->surface, window);
    }
}

void toolbar_set_scale(int new_scale) { scale = new_scale; }

// --- Icons, on a grid of 16 ---

static void lines(cairo_t *cr, int count, const double (*points)[2]) {
    p_cairo_move_to(cr, points[0][0], points[0][1]);
    for (int i = 1; i < count; i++) p_cairo_line_to(cr, points[i][0], points[i][1]);
}
#define LINES(...) lines(cr, sizeof((double[][2]){__VA_ARGS__}) / sizeof(double[2]), (const double[][2]){__VA_ARGS__})

static void draw_icon(cairo_t *cr, button b, const struct toolbar *t) {
    switch (b) {
        case BUTTON_PREVIOUS: LINES({10, 3}, {5, 8}, {10, 13}); break;
        case BUTTON_NEXT: LINES({6, 3}, {11, 8}, {6, 13}); break;
        case BUTTON_PAUSE:
            if (t->paused) {
                LINES({4.5, 2.5}, {13, 8}, {4.5, 13.5});
                p_cairo_close_path(cr);
            } else {
                p_cairo_rectangle(cr, 3.5, 2.5, 3, 11);
                p_cairo_rectangle(cr, 9.5, 2.5, 3, 11);
            }
            p_cairo_fill(cr);
            return;
        case BUTTON_SLIDESHOW:
            if (t->slideshow) {
                p_cairo_rectangle(cr, 3, 3, 10, 10);
                p_cairo_fill(cr);
                return;
            }
            // A stack of pictures with a play sign.
            LINES({4, 1.5}, {12, 1.5});
            LINES({2.5, 4}, {13.5, 4});
            rounded(cr, 1, 6.5, 14, 8.5, 1.5);
            p_cairo_stroke(cr);
            LINES({6.5, 8.3}, {10.3, 10.75}, {6.5, 13.2});
            p_cairo_close_path(cr);
            p_cairo_fill(cr);
            return;
        case BUTTON_ORDER:
            LINES({4.5, 13}, {4.5, 3});
            LINES({2, 5.5}, {4.5, 3}, {7, 5.5});
            LINES({11.5, 3}, {11.5, 13});
            LINES({9, 10.5}, {11.5, 13}, {14, 10.5});
            break;
        case BUTTON_BACKGROUND:
            // Two overlapping sheets, the back one filled.
            p_cairo_rectangle(cr, 1.5, 1.5, 9, 9);
            p_cairo_fill(cr);
            LINES({13, 5.5}, {14.5, 5.5}, {14.5, 14.5}, {5.5, 14.5}, {5.5, 13});
            break;
        case BUTTON_FULLSCREEN:
            if (t->fullscreen) {
                LINES({7, 2.5}, {7, 7}, {2.5, 7});
                LINES({9, 13.5}, {9, 9}, {13.5, 9});
            } else {
                LINES({2.5, 7}, {2.5, 2.5}, {7, 2.5});
                LINES({13.5, 9}, {13.5, 13.5}, {9, 13.5});
            }
            break;
        case BUTTON_MINIMIZE: LINES({4, 11.5}, {12, 11.5}); break;
        case BUTTON_MAXIMIZE: p_cairo_rectangle(cr, 4, 4, 8, 8); break;
        case BUTTON_CLOSE:
            LINES({4, 4}, {12, 12});
            LINES({12, 4}, {4, 12});
            break;
        default: break;
    }
    p_cairo_stroke(cr);
}

// --- Toolbar ---

static int positions[BUTTON_COUNT];  // Left edges; -1: not shown.

static void place(button b, int *at, int step) {
    if (step < 0) *at -= BUTTON_STEP;
    positions[b] = *at;
    if (step > 0) *at += BUTTON_STEP;
}

// Places the window buttons of one side of a layout like "a,b:c". From the
// right edge this goes backwards.
static bool place_window_buttons(const char *layout, bool right, int *at) {
    const char *colon = strchrnul(layout, ':');
    const char *start = right ? (*colon ? colon + 1 : colon) : layout, *end = right ? colon + strlen(colon) : colon;
    bool any = false;
    while (start < end) {
        const char *word, *next;
        if (right) {
            for (word = end; word > start && word[-1] != ',';) word--;
        } else {
            word = start;
            while (word < end && *word == ',') word++;
        }
        for (next = word; next < end && *next != ',';) next++;
        for (button b = BUTTON_MINIMIZE; b <= BUTTON_CLOSE; b++) {
            if (positions[b] < 0 && strlen(names[b]) == (size_t)(next - word) && !strncmp(names[b], word, next - word)) {
                place(b, at, right ? -1 : 1);
                any = true;
            }
        }
        if (right)
            end = word > start ? word - 1 : start;
        else
            start = next;
    }
    return any;
}

void toolbar_draw(const struct toolbar *t) {
    buffer *b;
    cairo_t *cr = panel_start(&bar, 0, 0, t->width, TOOLBAR_HEIGHT, &b);
    if (!cr) return;
    set_color(cr, theme.bar, 1);
    p_cairo_paint(cr);

    int left = EDGE, right = t->width - EDGE;
    for (int i = 0; i < BUTTON_COUNT; i++) positions[i] = -1;
    if (t->title && !t->fullscreen) {
        if (place_window_buttons(theme_buttons, false, &left)) left += GAP;
        if (place_window_buttons(theme_buttons, true, &right)) right -= GAP;
    }
    place(BUTTON_PREVIOUS, &left, 1);
    place(BUTTON_NEXT, &left, 1);
    left += GAP;
    place(BUTTON_PAUSE, &left, 1);
    place(BUTTON_SLIDESHOW, &left, 1);
    left += GAP;
    place(BUTTON_ORDER, &left, 1);
    place(BUTTON_BACKGROUND, &left, 1);
    place(BUTTON_FULLSCREEN, &right, -1);

    if (t->title && right - left > 2 * GAP + 20) {
        int width, height;
        PangoLayout *layout = make_text(cr, t->title, &width, &height);
        int room = right - left - 2 * GAP;
        if (width > room) {
            width = room;
            p_pango_layout_set_width(layout, room * PANGO_SCALE);
            p_pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
        }
        // Centered in the window if there is room, else between the buttons.
        int x = (t->width - width) / 2;
        if (x < left + GAP) x = left + GAP;
        if (x + width > right - GAP) x = right - GAP - width;
        set_color(cr, theme.bar_text, 1);
        p_cairo_move_to(cr, x, (TOOLBAR_HEIGHT - height) / 2);
        p_pango_cairo_show_layout(cr, layout);
        p_g_object_unref(layout);
    }

    for (int i = 0; i < BUTTON_COUNT; i++) {
        if (positions[i] < 0) continue;
        double x = positions[i], y = (TOOLBAR_HEIGHT - BUTTON_SIZE) / 2;
        bool on = i == BUTTON_SLIDESHOW && t->slideshow;
        if (i == t->hovered) {
            rounded(cr, x, y, BUTTON_SIZE, BUTTON_SIZE, 5);
            set_color(cr, theme.bar_text, i == t->pressed ? 0.2 : 0.1);
            p_cairo_fill(cr);
        }
        set_color(cr, on ? theme.accent : theme.bar_text, 1);
        p_cairo_translate(cr, x + 8, y + 8);
        draw_icon(cr, i, t);
        p_cairo_translate(cr, -x - 8, -y - 8);
    }
    panel_finish(&bar, cr, b);

    static int traced[BUTTON_COUNT];
    if (!tracing || !memcmp(traced, positions, sizeof traced)) return;
    memcpy(traced, positions, sizeof traced);
    for (int i = 0; i < BUTTON_COUNT; i++)
        if (positions[i] >= 0) trace("button %s %d %d", names[i], positions[i] + BUTTON_SIZE / 2, TOOLBAR_HEIGHT / 2);
}

void toolbar_hide(void) { panel_hide(&bar); }

button toolbar_hit(int x, int y) {
    if (!inside(&bar, x, y) || y < EDGE || y >= TOOLBAR_HEIGHT - EDGE) return BUTTON_NONE;
    for (int i = 0; i < BUTTON_COUNT; i++)
        if (positions[i] >= 0 && x >= positions[i] && x < positions[i] + BUTTON_SIZE) return i;
    return BUTTON_NONE;
}

// --- Menu ---

static void draw_box(cairo_t *cr, int width, int height) {
    rounded(cr, 0.5, 0.5, width - 1, height - 1, 6);
    set_color(cr, theme.menu_text, 0.25);
    p_cairo_set_line_width(cr, 1);
    p_cairo_stroke(cr);
    rounded(cr, 1, 1, width - 2, height - 2, 5.5);
    set_color(cr, theme.menu, 1);
    p_cairo_fill(cr);
}

static int menu_rows;

void menu_draw(button of, int chosen, int hovered) {
    struct choice_list list = choices_of(of);
    menu_rows = list.count;
    int widest = 0;
    for (int i = 0; i < list.count; i++) {
        int width, height;
        measure(list.texts[i], &width, &height);
        if (width > widest) widest = width;
    }
    int width = widest + 28 + 2 * PADDING, height = list.count * MENU_ROW + 8;
    buffer *b;
    cairo_t *cr = panel_start(&menu, snap(positions[of]), TOOLBAR_HEIGHT, width, height, &b);
    if (!cr) return;
    draw_box(cr, width, height);
    for (int i = 0; i < list.count; i++) {
        int y = 4 + i * MENU_ROW, text_width, text_height;
        if (i == hovered) {
            rounded(cr, 4, y, width - 8, MENU_ROW, 4);
            set_color(cr, theme.accent, 0.35);
            p_cairo_fill(cr);
        }
        set_color(cr, theme.menu_text, 1);
        if (i == chosen) {
            p_cairo_arc(cr, 18, y + MENU_ROW / 2, 3.5, 0, 6.3);
            p_cairo_fill(cr);
        }
        PangoLayout *layout = make_text(cr, list.texts[i], &text_width, &text_height);
        p_cairo_move_to(cr, 32, y + (MENU_ROW - text_height) / 2);
        p_pango_cairo_show_layout(cr, layout);
        p_g_object_unref(layout);
    }
    panel_finish(&menu, cr, b);
}

void menu_hide(void) { panel_hide(&menu); }

int menu_hit(int x, int y) {
    if (!inside(&menu, x, y)) return -1;
    int row = (y - menu.y - 4) / MENU_ROW;
    return row < 0 ? 0 : row >= menu_rows ? menu_rows - 1 : row;
}

// --- Tooltip and messages ---

static const char *tip(button b, const struct toolbar *t) {
    switch (b) {
        case BUTTON_PREVIOUS: return "Previous GIF (←)";
        case BUTTON_NEXT: return "Next GIF (→)";
        case BUTTON_PAUSE: return t->paused ? "Play (Space)" : "Pause (Space)";
        case BUTTON_SLIDESHOW: return t->slideshow ? "Stop slideshow" : "Start slideshow";
        case BUTTON_ORDER: return "Order of files";
        case BUTTON_BACKGROUND: return "Color behind transparent images";
        case BUTTON_FULLSCREEN: return t->fullscreen ? "Leave full screen (Esc)" : "Full screen (F11)";
        case BUTTON_MINIMIZE: return "Minimize";
        case BUTTON_MAXIMIZE: return "Maximize";
        case BUTTON_CLOSE: return "Close (Ctrl+W)";
        default: return "";
    }
}

static void draw_label(cairo_t *cr, const char *text, int width, int height) {
    draw_box(cr, width, height);
    int text_width, text_height;
    PangoLayout *layout = make_text(cr, text, &text_width, &text_height);
    set_color(cr, theme.menu_text, 1);
    p_cairo_move_to(cr, PADDING, (height - text_height) / 2);
    p_pango_cairo_show_layout(cr, layout);
    p_g_object_unref(layout);
}

void tooltip_draw(button at, const struct toolbar *t) {
    const char *text = tip(at, t);
    int width, height;
    measure(text, &width, &height);
    width += 2 * PADDING + 2;
    height += PADDING;
    int x = positions[at] + BUTTON_SIZE / 2 - width / 2;
    if (x > t->width - width - 2) x = t->width - width - 2;
    if (x < 2) x = 2;
    buffer *b;
    cairo_t *cr = panel_start(&tooltip, snap(x), TOOLBAR_HEIGHT + 2, width, height, &b);
    if (!cr) return;
    draw_label(cr, text, width, height);
    panel_finish(&tooltip, cr, b);
    trace("tooltip %s", text);
}

void tooltip_hide(void) { panel_hide(&tooltip); }

void message_draw(const char *text, int x, int y, int width, int height) {
    buffer *b;
    cairo_t *cr = panel_start(&message, x, y, width, height, &b);
    if (!cr) return;
    int text_width, text_height;
    PangoLayout *layout = make_text(cr, text, &text_width, &text_height);
    p_pango_layout_set_width(layout, (width - 2 * PADDING) * PANGO_SCALE);
    p_pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    p_pango_layout_get_pixel_size(layout, &text_width, &text_height);
    set_color(cr, theme.bar_text, 1);
    p_cairo_move_to(cr, PADDING, (height - text_height) / 2);
    p_pango_cairo_show_layout(cr, layout);
    p_g_object_unref(layout);
    panel_finish(&message, cr, b);
}

void message_hide(void) { panel_hide(&message); }
