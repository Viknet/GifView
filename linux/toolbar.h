// Draws everything around the image: toolbar, menus, tooltip and messages.
//
// These are subsurfaces of the window. They stay synchronized, so changes show
// up with the next commit of the window's own surface.
#pragma once
#include <stdbool.h>
#include <wayland-client.h>

enum { TOOLBAR_HEIGHT = 40 };

typedef enum {
    BUTTON_NONE = -1,
    BUTTON_PREVIOUS,
    BUTTON_NEXT,
    BUTTON_PAUSE,
    BUTTON_SLIDESHOW,
    BUTTON_ORDER,
    BUTTON_BACKGROUND,
    BUTTON_FULLSCREEN,
    // Only if the compositor draws no title bar.
    BUTTON_MINIMIZE,
    BUTTON_MAXIMIZE,
    BUTTON_CLOSE,
    BUTTON_COUNT,
} button;

struct toolbar {
    int width;
    bool paused, slideshow, fullscreen;
    const char *title;  // NULL if the compositor draws a title bar.
    button hovered, pressed;
};

// Loads Pango and Cairo. Takes a while, so it may run on another thread
// before anything else here is called. Returns false if they are missing;
// then nothing else here may be used.
bool toolbar_load(void);
void toolbar_create(struct wl_surface *window);
void toolbar_set_scale(int scale);  // In 120ths.

void toolbar_draw(const struct toolbar *t);
void toolbar_hide(void);
button toolbar_hit(int x, int y);

// The menu of BUTTON_ORDER or BUTTON_BACKGROUND.
void menu_draw(button of, int chosen, int hovered);
void menu_hide(void);
int menu_hit(int x, int y);  // -1 if outside.

void tooltip_draw(button b, const struct toolbar *t);
void tooltip_hide(void);

// Centered in the given area.
void message_draw(const char *text, int x, int y, int width, int height);
void message_hide(void);
