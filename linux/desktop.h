// The rest of the desktop: theme and file dialog from the desktop portal, and
// settings saved between launches.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Colors as 0xRRGGBB.
struct theme {
    uint32_t bar, bar_text;    // Toolbar and window background.
    uint32_t menu, menu_text;  // Menus and tooltips.
    uint32_t accent;
};
extern struct theme theme;
extern char theme_font[128];     // Pango description.
extern char theme_buttons[128];  // Title bar layout, "left,left:right,right".

// What to show behind transparent pixels.
typedef enum { BACKGROUND_WHITE, BACKGROUND_BLACK, BACKGROUND_SYSTEM, BACKGROUND_COUNT } background;

// Choices that are kept between launches.
struct choices {
    int order;       // A folder_order.
    int background;
};
extern struct choices choices;

// Reads the saved choices, and the colors that were last seen.
void desktop_load_state(void);
void desktop_save_order(int order);
void desktop_save_background(int background);

// Connects to D-Bus and asks for the theme. Takes a while, so it may run on
// another thread, as long as nothing else here is called meanwhile. Without
// D-Bus everything else still works and does nothing.
void desktop_connect(void);
// Called on the main thread, by `desktop_dispatch`.
extern void (*desktop_theme_changed)(void);
int desktop_fd(void);  // To poll for reading, or -1.
void desktop_dispatch(void);

// Shows a file dialog. `done` gets a count of 0 if it was cancelled and -1 if
// there is none.
void desktop_choose_files(void (*done)(char **paths, int count));
