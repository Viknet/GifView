// Sends input to KWin. Reads "move X Y", "button CODE STATE" and
// "key CODE STATE" lines, and answers each with "ok".
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>
#include "fake-input.h"

static struct org_kde_kwin_fake_input *fake;

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    (void)data, (void)version;
    if (!strcmp(interface, org_kde_kwin_fake_input_interface.name))
        fake = wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, 4);
}
static void on_remove(void *data, struct wl_registry *registry, uint32_t name) { (void)data, (void)registry, (void)name; }

int main(void) {
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) return 1;
    wl_registry_add_listener(wl_display_get_registry(display), &(struct wl_registry_listener){on_global, on_remove}, NULL);
    wl_display_roundtrip(display);
    if (!fake) return 1;
    org_kde_kwin_fake_input_authenticate(fake, "gifview", "tests");
    char line[100], what[20];
    int a, b;
    while (fgets(line, sizeof line, stdin)) {
        if (sscanf(line, "%19s %d %d", what, &a, &b) != 3) return 1;
        if (!strcmp(what, "move"))
            org_kde_kwin_fake_input_pointer_motion_absolute(fake, wl_fixed_from_int(a), wl_fixed_from_int(b));
        else if (!strcmp(what, "button"))
            org_kde_kwin_fake_input_button(fake, a, b);
        else
            org_kde_kwin_fake_input_keyboard_key(fake, a, b);
        if (wl_display_roundtrip(display) < 0) return 1;
        puts("ok");
        fflush(stdout);
    }
    return 0;
}
