/* Settings file: "name = value" lines, # comments. Unknown or invalid entries
 * are reported and leave the default in place. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "settings.h"

settings_t settings;

static const char default_ini[] =
    "# Kirby Super Star settings. Delete this file to get the defaults back.\n"
    "\n"
    "# Window height in steps of 224 pixels (3 = 672).\n"
    "scale = 3\n"
    "\n"
    "# yes or no. F11 or Alt+Enter switches while playing.\n"
    "fullscreen = no\n"
    "\n"
    "# Shape of the picture. window: fills the window, up to 8:3; original: as on the\n"
    "# console; or for example 16:9\n"
    "aspect = window\n"
    "\n"
    "# 0 to 100\n"
    "volume = 100\n"
    "\n"
    "# The game does not slow down when much happens at once (no: as on the console)\n"
    "steady = yes\n"
    "# Sprites do not flicker or vanish when many are side by side (no: as on the console)\n"
    "all_sprites = yes\n"
    "\n"
    "# Keyboard: up to 4 keys per button, separated by commas. Names as printed on a\n"
    "# US keyboard: A, 1, Space, Return, Left Shift, Up, Keypad 0, ...\n"
    "key.b      = X\n"
    "key.y      = Z\n"
    "key.a      = S\n"
    "key.x      = A\n"
    "key.l      = Q\n"
    "key.r      = W\n"
    "key.select = Right Shift, Backspace\n"
    "key.start  = Return\n"
    "key.up     = Up\n"
    "key.down   = Down\n"
    "key.left   = Left\n"
    "key.right  = Right\n"
    "\n"
    "# The same for the second player, who has no keys at first\n"
    "key2.b     =\n"
    "key2.y     =\n"
    "key2.a     =\n"
    "key2.x     =\n"
    "key2.l     =\n"
    "key2.r     =\n"
    "key2.select =\n"
    "key2.start =\n"
    "key2.up    =\n"
    "key2.down  =\n"
    "key2.left  =\n"
    "key2.right =\n"
    "\n"
    "# Gamepads: a, b, x, y, back, start, leftshoulder, rightshoulder, leftstick,\n"
    "# rightstick, dpup, dpdown, dpleft, dpright. The left stick always moves.\n"
    "# The first gamepad is for the first player, the second one for the second.\n"
    "# The names are those of an Xbox gamepad: its a is where the SNES has b.\n"
    "pad.b      = a\n"
    "pad.y      = x\n"
    "pad.a      = b\n"
    "pad.x      = y\n"
    "pad.l      = leftshoulder\n"
    "pad.r      = rightshoulder\n"
    "pad.select = back\n"
    "pad.start  = start\n"
    "pad.up     = dpup\n"
    "pad.down   = dpdown\n"
    "pad.left   = dpleft\n"
    "pad.right  = dpright\n";

static const char *const buttons[BUTTONS] = {"b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r"};

static int number(const char *v, int lo, int hi, int *out) {
    char *end;
    long n = SDL_strtol(v, &end, 10);
    if (end == v || *end || n < lo || n > hi) return 0;
    *out = (int)n;
    return 1;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    *e = 0;
    return s;
}

static int bindings(char *v, int is_key, int out[MAX_BINDINGS]) {
    int found[MAX_BINDINGS], n = 0;
    for (char *next; v; v = next) {
        next = strchr(v, ',');
        if (next) *next++ = 0;
        char *name = trim(v);
        if (!*name) continue;
        int code = is_key ? (int)SDL_GetScancodeFromName(name) : (int)SDL_GameControllerGetButtonFromString(name);
        if (n == MAX_BINDINGS || code == (is_key ? 0 : -1)) return 0;
        found[n++] = code;
    }
    for (int i = 0; i < MAX_BINDINGS; i++) out[i] = i < n ? found[i] : is_key ? 0 : -1;
    return 1;
}

int settings_aspect(const char *v) {
    int w, h, n = 0;
    if (!SDL_strcasecmp(v, "window")) { settings.aspect_w = settings.aspect_h = 0; return 1; }
    if (!SDL_strcasecmp(v, "original")) { settings.aspect_w = settings.aspect_h = -1; return 1; }
    if (SDL_sscanf(v, "%d : %d%n", &w, &h, &n) != 2 || v[n] || w < 1 || h < 1 || w > 10000 || h > 10000) return 0;
    settings.aspect_w = w;
    settings.aspect_h = h;
    return 1;
}

static int set(const char *name, char *v) {
    if (!strcmp(name, "aspect")) return settings_aspect(v);
    if (!strcmp(name, "scale")) return number(v, 1, 20, &settings.scale);
    if (!strcmp(name, "volume")) return number(v, 0, 100, &settings.volume);
    int *option = !strcmp(name, "fullscreen") ? &settings.fullscreen : !strcmp(name, "steady") ? &settings.steady :
                  !strcmp(name, "all_sprites") ? &settings.all_sprites : NULL;
    if (option) {
        int yes = !SDL_strcasecmp(v, "yes") || !SDL_strcasecmp(v, "true") || !strcmp(v, "1");
        int no = !SDL_strcasecmp(v, "no") || !SDL_strcasecmp(v, "false") || !strcmp(v, "0");
        if (yes || no) *option = yes;
        return yes || no;
    }
    for (int i = 0; i < BUTTONS; i++) {
        if (!strncmp(name, "key.", 4) && !strcmp(name + 4, buttons[i])) return bindings(v, 1, settings.keys[0][i]);
        if (!strncmp(name, "key2.", 5) && !strcmp(name + 5, buttons[i])) return bindings(v, 1, settings.keys[1][i]);
        if (!strncmp(name, "pad.", 4) && !strcmp(name + 4, buttons[i])) return bindings(v, 0, settings.pads[i]);
    }
    return 0;
}

static void line(char *text, const char *where, int number) {
    char original[256];
    snprintf(original, sizeof original, "%s", trim(text));
    char *t = trim(text);
    if (!*t || *t == '#' || *t == ';' || *t == '[') return;
    char *eq = strchr(t, '=');
    if (eq) *eq = 0;
    if (!eq || !set(trim(t), trim(eq + 1)))
        fprintf(stderr, "%s line %d not understood: %s\n", where, number, original);
}

void settings_load(const char *path) {
    char buf[256];
    int n = 0;
    for (const char *p = default_ini; *p;) {
        size_t len = strcspn(p, "\n");
        snprintf(buf, sizeof buf, "%.*s", (int)len, p);
        line(buf, "defaults", ++n);
        p += len + (p[len] == '\n');
    }
    if (!path) return;
    FILE *f = fopen(path, "r");
    if (!f) {
        if ((f = fopen(path, "w"))) { fputs(default_ini, f); fclose(f); }
        return;
    }
    for (n = 0; fgets(buf, sizeof buf, f);) line(buf, path, ++n);
    fclose(f);
}
