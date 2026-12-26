// Moves the pointer inside a nested KWin for run_dnd.py. Commands on stdin, one per line:
// "move X Y", "button 0|1", "key LINUX_KEYCODE 0|1". Answers "ok" after each.
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>

#include "fake-input-client.h"

static struct org_kde_kwin_fake_input* fake;

static void global(void* d, struct wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    if (!strcmp(iface, org_kde_kwin_fake_input_interface.name)) fake = wl_registry_bind(r, name, &org_kde_kwin_fake_input_interface, 4);
}
static void globalRemove(void* d, struct wl_registry* r, uint32_t name) {}
static const struct wl_registry_listener listener = {global, globalRemove};

int main(void) {
    struct wl_display* d = wl_display_connect(NULL);
    if (!d) return 1;
    wl_registry_add_listener(wl_display_get_registry(d), &listener, NULL);
    wl_display_roundtrip(d);
    if (!fake) return 2;
    org_kde_kwin_fake_input_authenticate(fake, "burrow-e2e", "tests");
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        double x, y;
        unsigned a, b;
        if (sscanf(line, "move %lf %lf", &x, &y) == 2)
            org_kde_kwin_fake_input_pointer_motion_absolute(fake, wl_fixed_from_double(x), wl_fixed_from_double(y));
        else if (sscanf(line, "button %u", &a) == 1) org_kde_kwin_fake_input_button(fake, 0x110, a);
        else if (sscanf(line, "key %u %u", &a, &b) == 2) org_kde_kwin_fake_input_keyboard_key(fake, a, b);
        wl_display_roundtrip(d);
        puts("ok");
        fflush(stdout);
    }
    return 0;
}
