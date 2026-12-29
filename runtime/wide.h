/* The wide picture, see wide.c. */
#ifndef WIDE_H
#define WIDE_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "runtime.h"
#include "ppu.h"

#define WIDE_MAX 598                    /* 8:3; pixels, always even */
extern int wide_width;                  /* PIC_W = only the original picture */
extern uint32_t wide_fb[WIDE_MAX * PIC_H];

/* How the picture that is being shown is continued. x is counted from the left edge of the original picture. */
typedef struct {
    int at;                             /* the original picture begins here in the wide one */
    int fixed;                          /* where x = 0 of what has its place on the screen is */
    int in_room;                        /* layer 1 is the map of a room */
    int far_room;                       /* layer 2 is the room's second map */
} wide_view_t;
extern wide_view_t wide_view;
extern int wide_unseen;                 /* nobody will look at the next picture */
/* for the checks: how many pixels of the middle are not like the original picture; the same in lines where that must be,
 * as there are sprites which the console leaves out or which belong to the screen while the picture is not in the middle */
extern long wide_differ, wide_excused;
extern long wide_full;                  /* how often there was no place for a new object */
void wide_log(FILE *f, long frame);     /* a line about all objects, for tools/appear.py */
extern int wide_misfits;                /* tiles of the original picture that are not as in the map, for --stats */

void wide_set_width(int w);              /* from the next picture on */
void wide_new_picture(void);            /* the sprites were copied: a new picture begins with the next line */
void wide_loaded(void);                 /* a save state */
void wide_line(int row);                /* a line was drawn: draw the wide one, too */
/* the tile at x, y of a layer (scrolling included, 10 bits), which is outside the original picture */
uint16_t grow_tile(const ppu_regs_t *r, int bg, int x, int y);     /* beside any other layer, grow.c */
const uint8_t *grow_pixels(const ppu_regs_t *r, int bg, int y, int *at);     /* what is not made of tiles, or NULL */
void grow_frame(void);
int grow_framed(const ppu_regs_t *r);   /* is there a wall with a frame? */
/* gen/scenery.bin, made by tools/scenery.py: scenery for the address of a room, or the number of a background, or walls */
const uint16_t *find_scenery(uint32_t at, int *rows);
uint16_t bar_tile(int game, int column, int row);     /* beside the status bar, bars.c */
uint16_t wide_tile(const ppu_regs_t *r, int bg, int x, int y);

/* sprites that the console cannot show: too far to the right, or too many */
typedef struct { int16_t x; uint8_t y, tile, attr, large, before, fixed; } far_sprite_t;
#define MOST_FAR 512
extern far_sprite_t wide_sprites[MOST_FAR];
extern int wide_nsprites;
extern uint8_t wide_fixed[128];         /* these sprites belong to the screen, not to the room */
#endif
