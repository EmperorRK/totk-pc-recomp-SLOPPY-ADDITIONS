// The loading window's row of hearts: twelve, filling a quarter at a time with the share of the start that is done.
// The next quarter sweeps in, a new one flashes white, a full heart jumps and glows, the one being filled beats. When the
// game window opens, a white flash runs along the row and the panel fades away. Only numbers and pixels, no window.
#pragma once
#include <stdint.h>

enum { HEARTS = 12, HEART_QUARTERS = 4 * HEARTS };

typedef struct {
    double age;                      // seconds
    double shown;                    // the share the row stands for; follows the given one within half a second
    int quarters;                    // how many have come, and when; those of a jump come one after the other
    double came[HEART_QUARTERS];
    double part;                     // 0..1, how far the next one is swept in
    int swept;                       // the last one that was swept in, -1 none
    double leaving;                  // seconds since the game window opened, negative before
} HeartRow;

void hearts_init(HeartRow *r);
void hearts_share(HeartRow *r, double share, double dt);   // dt seconds later, with share done
void hearts_leave(HeartRow *r);                            // the game window is there
void hearts_stay(HeartRow *r);                             // takes that back
double hearts_opacity(const HeartRow *r);                  // the panel's, 1 until it fades; 0: it is over
// Draws the row over px (0xRRGGBB, w times h) with its middle at cx, cy. scale: pixels per 96-DPI unit.
void hearts_draw(const HeartRow *r, uint32_t *px, int w, int h, double cx, double cy, double scale);
