/* super-star.ini, see settings.c */
#ifndef SETTINGS_H
#define SETTINGS_H
#include <SDL.h>

#define MAX_BINDINGS 4
#define BUTTONS 12
typedef struct {
    int scale;                              /* initial window height = 224 * scale */
    int fullscreen;
    int aspect_w, aspect_h;                 /* shape of the picture; 0: the window's; -1: the original one */
    int steady, all_sprites;                /* better than the console, see super-star.ini */
    int volume;                             /* 0..100 */
    int keys[2][BUTTONS][MAX_BINDINGS];     /* SDL scancodes per player and button, 0 = none */
    int pads[BUTTONS][MAX_BINDINGS];        /* SDL controller buttons per button, -1 = none */
} settings_t;
extern settings_t settings;

int settings_aspect(const char *v);         /* window, original or W:H; 0 = not understood */
void settings_load(const char *path);       /* writes a default file if there is none */
#endif
