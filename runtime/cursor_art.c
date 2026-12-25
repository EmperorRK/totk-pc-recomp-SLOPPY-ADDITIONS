// The mouse pointer in the game's window: a gold arrowhead with a notch at its back, a dark edge, a turquoise gem and a
// soft shadow. It is painted here at the size the screen's scale asks for; input_win.c and input_sdl.c make the system's
// cursor of it. Nothing of it comes from the game.
//
// The picture is described on a square of 32 units and made of layers, each a polygon grown or shrunk by a distance.
// A pixel averages 16 points of it.
#include <math.h>
#include <stdint.h>

#include "input_wsys.h"

enum { CORNERS = 4, GRID = 4 };
#define UNITS 32.0f
#define TIP 1.5f         // the arrow's tip, right and down from the corner: the point that clicks
#define EDGE 1.7f        // the dark edge, inside the arrow's outline
#define SHADOW_AT 1.6f   // how far the shadow falls to the right and down
#define SHADOW_SOFT 0.8f // how far its edge fades to either side

typedef struct { float x, y; } Point;
typedef struct { float r, g, b, a; } Color;   // a: how much it covers

static const Point arrow[CORNERS] = {{TIP, TIP}, {25, 10.5f}, {14.5f, 14.5f}, {10.5f, 25}};   // tip, wing, notch, wing
static const Point gem[CORNERS] = {{10.4f, 7.6f}, {13, 10.2f}, {10.4f, 12.8f}, {7.8f, 10.2f}};

static float unit(float v) { return fminf(fmaxf(v, 0), 1); }

// How deep p lies in the polygon: its distance to the nearest side, below 0 outside
static float depth(const Point corner[CORNERS], float x, float y) {
    float nearest = INFINITY;
    int inside = 0;
    for (int i = 0; i < CORNERS; i++) {
        Point a = corner[i], b = corner[(i + 1) % CORNERS];
        float sx = b.x - a.x, sy = b.y - a.y, px = x - a.x, py = y - a.y;
        float along = unit((px * sx + py * sy) / (sx * sx + sy * sy));
        nearest = fminf(nearest, hypotf(px - along * sx, py - along * sy));
        // A ray to the right crosses this side: p is level with it, and left of it
        float side = sx * py - sy * px;
        if ((a.y > y) != (b.y > y) && (sy > 0 ? side < 0 : side > 0)) inside = !inside;
    }
    return inside ? nearest : -nearest;
}

static Color point(float x, float y) {
    float in = depth(arrow, x, y);
    if (in <= 0) {
        float shade = depth(arrow, x - SHADOW_AT, y - SHADOW_AT);
        return (Color){0, 0, 0, 0.38f * unit((shade + SHADOW_SOFT) / (2 * SHADOW_SOFT))};
    }
    if (in < EDGE) return (Color){0.17f, 0.11f, 0.04f, 1};
    if (depth(gem, x, y) > 0) {   // light at its top left
        float t = unit((x + y - 17.8f) / 5.2f);
        return (Color){0.62f - 0.42f * t, 0.98f - 0.22f * t, 0.92f - 0.12f * t, 1};
    }
    // Gold, pale at the tip and deep at the wings, with a line of light along the edge
    float t = unit((x + y) / 34), light = in < EDGE + 1 ? 0.12f : 0;
    return (Color){unit(1 - 0.12f * t + light), unit(0.93f - 0.32f * t + light), unit(0.7f - 0.52f * t + light), 1};
}

static uint32_t byte(float v) { return (uint32_t)lrintf(v * 255); }

void cursor_art(uint32_t *argb, int size, int *hot) {
    float step = UNITS / (float)(size * GRID);
    for (int at = 0; at < size * size; at++) {
        Color sum = {0};
        for (int i = 0; i < GRID * GRID; i++) {
            float x = (float)(at % size * GRID + i % GRID) + 0.5f, y = (float)(at / size * GRID + i / GRID) + 0.5f;
            Color c = point(x * step, y * step);
            sum.r += c.r * c.a, sum.g += c.g * c.a, sum.b += c.b * c.a, sum.a += c.a;
        }
        // Windows and SDL want the colour as it is, not darkened by what it covers
        argb[at] = !(sum.a > 0) ? 0 : byte(sum.a / (GRID * GRID)) << 24 | byte(sum.r / sum.a) << 16 |
                                      byte(sum.g / sum.a) << 8 | byte(sum.b / sum.a);
    }
    *hot = (int)(TIP * (float)size / UNITS);
}
