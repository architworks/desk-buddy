#include "draw.h"
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "esp_attr.h"
#include "screen.h"

// Every shape answers one question: how far is this pixel from your edge?
// Negative = inside, 0 = on the edge, positive = outside.
typedef float (*distance_fn)(const void *shape, float x, float y);

static inline float smaller(float a, float b) { return a < b ? a : b; }
static inline float larger(float a, float b)  { return a > b ? a : b; }
static inline float limit(float v, float low, float high) { return smaller(larger(v, low), high); }

// ---- Which tiles have something on them? ------------------------------

// One bit for each tile. Only tiles we painted need wiping, comparing and sending.
static uint16_t now[TILES_DOWN];       // painted in this frame
static uint16_t before[TILES_DOWN];    // painted in the last one

EXT_RAM_BSS_ATTR __attribute__((aligned(64))) static uint16_t backdrop[SCREEN_H][SCREEN_W];
static bool backdrop_on, backdrop_new = true;
static uint16_t (*canvas)[SCREEN_W] = picture;     // where shapes are painted

static void mark(int x0, int y0, int x1, int y1)
{
    if (canvas != picture) return;
    int first = x0 / TILE_W, last = x1 / TILE_W;
    uint16_t bits = (2 << last) - (1 << first);
    for (int row = y0 / TILE_H; row <= y1 / TILE_H; row++) now[row] |= bits;
}

uint16_t (*draw_backdrop(void))[SCREEN_W] { return backdrop; }

void draw_backdrop_show(bool on)
{
    backdrop_on = on;
    backdrop_new = true;
}

void draw_to_backdrop(bool on) { canvas = on ? backdrop : picture; }

void draw_begin(void)
{
    if (backdrop_new) memset(before, 0xFF, sizeof(before));
    backdrop_new = false;
    for (int row = 0; row < TILES_DOWN; row++) {
        if (!before[row]) continue;
        for (int y = row * TILE_H; y < (row + 1) * TILE_H; y++)
            for (int column = 0; column < TILES_ACROSS; column++) {
                if (!(before[row] >> column & 1)) continue;
                uint16_t *to = &picture[y][column * TILE_W];
                if (backdrop_on) memcpy(to, &backdrop[y][column * TILE_W], TILE_W * 2);
                else memset(to, 0, TILE_W * 2);
            }
    }
    memset(now, 0, sizeof(now));
}

void draw_end(void)
{
    // Send the tiles we painted, plus the ones we wiped
    uint16_t changed[TILES_DOWN];
    for (int row = 0; row < TILES_DOWN; row++) changed[row] = now[row] | before[row];
    screen_show(changed);
    memcpy(before, now, sizeof(before));
}

// ---- From view units to screen pixels ---------------------------------

typedef struct { float x, y, from_x, from_y, scale, c, s; } view_t;
static view_t view = { 0, 0, 0, 0, 1, 1, 0 }, outer;
static float dimmed = 1;

void draw_view(float left, float top, float scale)
{
    view.x = left;
    view.y = top;
    view.from_x = view.from_y = view.s = 0;
    view.scale = view.c = scale;
}

void draw_view_turned(float x, float y, float from_x, float from_y, float scale, float angle)
{
    view.x = x;
    view.y = y;
    view.from_x = from_x;
    view.from_y = from_y;
    view.scale = scale;
    view.c = scale * cosf(angle);
    view.s = scale * sinf(angle);
}

void draw_dim(float brightness) { dimmed = brightness; }

static inline dot_t on_screen(float x, float y)
{
    x -= view.from_x;
    y -= view.from_y;
    return (dot_t){ view.x + x * view.c - y * view.s, view.y + x * view.s + y * view.c };
}

void draw_view_push(float x, float y, float scale, float angle)
{
    dot_t at = on_screen(x, y);
    outer = view;
    float c = cosf(angle) * scale, s = sinf(angle) * scale;
    view = (view_t){ at.x, at.y, 0, 0, outer.scale * scale, outer.c * c - outer.s * s, outer.s * c + outer.c * s };
}

void draw_view_pop(void) { view = outer; }

// ---- Painting ----------------------------------------------------------

static struct { bool on; float x, y, radius; } clip;

void draw_clip(float x, float y, float radius)
{
    clip.on = true;
    dot_t at = on_screen(x, y);
    clip.x = at.x;
    clip.y = at.y;
    clip.radius = radius * view.scale;
}

void draw_clip_off(void) { clip.on = false; }

// Paint any shape, looking only at pixels inside the box around it.
// strength: 1 = solid, 0 = invisible
// From here on, everything is in screen pixels.
static void paint(distance_fn distance, const void *shape,
                  float left, float top, float right, float bottom,
                  colour_t c, float strength)
{
    if (clip.on) {
        left = larger(left, clip.x - clip.radius);   right  = smaller(right, clip.x + clip.radius);
        top  = larger(top, clip.y - clip.radius);    bottom = smaller(bottom, clip.y + clip.radius);
    }
    int x0 = larger(left - 1, 0), x1 = smaller(right + 1, SCREEN_W - 1);
    int y0 = larger(top - 1, 0),  y1 = smaller(bottom + 1, SCREEN_H - 1);
    if (strength <= 0.01f || x1 < x0 || y1 < y0) return;
    strength = smaller(strength, 1);

    mark(x0, y0, x1, y1);

    // The colour in RGB565 sizes: red 0-31, green 0-63, blue 0-31
    float cr = limit(c.r * dimmed, 0, 255) * (31 / 255.0f);
    float cg = limit(c.g * dimmed, 0, 255) * (63 / 255.0f);
    float cb = limit(c.b * dimmed, 0, 255) * (31 / 255.0f);
    uint16_t solid = (int)(cr + 0.5f) << 11 | (int)(cg + 0.5f) << 5 | (int)(cb + 0.5f);

    for (int y = y0; y <= y1; y++) {
        int x = x0;
        while (x <= x1) {
            float d = distance(shape, x, y);
            if (clip.on) {
                float ex = x - clip.x, ey = y - clip.y;
                d = larger(d, sqrtf(ex * ex + ey * ey) - clip.radius);
            }

            // Smooth edge: a pixel the edge passes through is only partly covered
            float amount = limit(0.5f - d, 0, 1) * strength;

            // Shortcut: moving one pixel changes the distance by 1 at most. So if
            // the edge is 10 pixels away, the next 9 pixels give the same answer.
            // (0.9 is a safety margin, because tapered lines change a little faster.)
            int same = ((d < 0 ? -d : d) - 0.5f) * 0.9f;
            if (same < 1) same = 1;
            if (same > x1 - x + 1) same = x1 - x + 1;

            uint16_t *p = &canvas[y][x];
            x += same;
            if (amount <= 0) continue;                     // outside: nothing to do
            if (amount >= 1) {                             // fully inside: just copy
                while (same--) *p++ = solid;
                continue;
            }
            for (; same--; p++) {                          // in between: mix with what's there
                float r = *p >> 11, g = (*p >> 5) & 63, b = *p & 31;
                r += (cr - r) * amount;
                g += (cg - g) * amount;
                b += (cb - b) * amount;
                *p = (int)(r + 0.5f) << 11 | (int)(g + 0.5f) << 5 | (int)(b + 0.5f);
            }
        }
    }
}

// ---- Shape 1: a thick line --------------------------------------------

typedef struct { float ax, ay, dx, dy, inv, radius, grow; } line_t;

static float line_distance(const void *shape, float x, float y)
{
    const line_t *l = shape;
    float fx = x - l->ax, fy = y - l->ay;

    // How far along the line is the nearest point? 0 = start, 1 = end
    float along = limit((fx * l->dx + fy * l->dy) * l->inv, 0, 1);

    float ex = fx - l->dx * along, ey = fy - l->dy * along;
    return sqrtf(ex * ex + ey * ey) - (l->radius + l->grow * along);
}

void draw_taper(float ax, float ay, float a_radius,
                float bx, float by, float b_radius, colour_t c, float strength)
{
    dot_t a = on_screen(ax, ay), b = on_screen(bx, by);
    ax = a.x;  ay = a.y;  a_radius *= view.scale;
    bx = b.x;  by = b.y;  b_radius *= view.scale;
    float r = larger(a_radius, b_radius);
    if (r < 0.3f) return;
    float dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
    line_t l = { ax, ay, dx, dy, length2 > 0 ? 1 / length2 : 0, a_radius, b_radius - a_radius };
    paint(line_distance, &l, smaller(ax, bx) - r, smaller(ay, by) - r,
          larger(ax, bx) + r, larger(ay, by) + r, c, strength);
}

void draw_line(float ax, float ay, float bx, float by, float radius, colour_t c, float strength)
{
    draw_taper(ax, ay, radius, bx, by, radius, c, strength);
}

void draw_circle(float x, float y, float radius, colour_t c, float strength)
{
    draw_taper(x, y, radius, x, y, radius, c, strength);
}

// ---- Shape 2: a ring ---------------------------------------------------

typedef struct { float x, y, radius, pen; } ring_t;

static float ring_distance(const void *shape, float x, float y)
{
    const ring_t *r = shape;
    float ex = x - r->x, ey = y - r->y;
    return fabsf(sqrtf(ex * ex + ey * ey) - r->radius) - r->pen;
}

void draw_ring(float x, float y, float radius, float pen, colour_t c, float strength)
{
    dot_t at = on_screen(x, y);
    x = at.x;  y = at.y;  radius *= view.scale;  pen *= view.scale;
    ring_t r = { x, y, radius, pen };
    float out = radius + pen;
    paint(ring_distance, &r, x - out, y - out, x + out, y + out, c, strength);
}

typedef struct { float x, y, radius, bite; int count; dot_t bites[4]; } bitten_t;

static float bitten_distance(const void *shape, float x, float y)
{
    const bitten_t *b = shape;
    float ex = x - b->x, ey = y - b->y, d = sqrtf(ex * ex + ey * ey) - b->radius;
    for (int i = 0; i < b->count; i++) {
        ex = x - b->bites[i].x;
        ey = y - b->bites[i].y;
        d = larger(d, b->bite - sqrtf(ex * ex + ey * ey));
    }
    return d;
}

void draw_bitten(float x, float y, float radius, const dot_t *bites, int count, float bite, colour_t c, float strength)
{
    dot_t at = on_screen(x, y);
    bitten_t b = { .x = at.x, .y = at.y, .radius = radius * view.scale, .bite = bite * view.scale };
    b.count = count < 4 ? count : 4;
    for (int i = 0; i < b.count; i++) b.bites[i] = on_screen(bites[i].x, bites[i].y);
    paint(bitten_distance, &b, at.x - b.radius, at.y - b.radius, at.x + b.radius, at.y + b.radius, c, strength);
}

// Part of a ring, from the top and clockwise. The ends are round.
typedef struct { ring_t ring; float half, mid_x, mid_y, end_x, end_y; } arc_t;

static float arc_distance(const void *shape, float x, float y)
{
    const arc_t *a = shape;
    float ex = x - a->ring.x, ey = y - a->ring.y;
    // Fold it over, so that both ends are the same end
    float along = ex * a->mid_x + ey * a->mid_y, aside = fabsf(ex * a->mid_y - ey * a->mid_x);
    float angle = atan2f(aside, along);
    if (angle <= a->half) return ring_distance(&a->ring, x, y);
    float fx = along - a->ring.radius * a->end_x, fy = aside - a->ring.radius * a->end_y;
    return sqrtf(fx * fx + fy * fy) - a->ring.pen;
}

void draw_arc(float x, float y, float radius, float pen, float part, colour_t c, float strength)
{
    if (part <= 0) return;
    if (part >= 1) { draw_ring(x, y, radius, pen, c, strength); return; }
    dot_t at = on_screen(x, y);
    float half = part * (float)M_PI;
    arc_t a = { { at.x, at.y, radius * view.scale, pen * view.scale }, half,
                sinf(half), -cosf(half), cosf(half), sinf(half) };
    float out = a.ring.radius + a.ring.pen;
    paint(arc_distance, &a, at.x - out, at.y - out, at.x + out, at.y + out, c, strength);
}

// ---- A box with round corners -----------------------------------------

typedef struct { float x, y, half_w, half_h, corner, c, s; } box_t;

static float box_distance(const void *shape, float x, float y)
{
    const box_t *b = shape;
    x -= b->x;
    y -= b->y;
    float ax = fabsf(x * b->c + y * b->s) - b->half_w, ay = fabsf(y * b->c - x * b->s) - b->half_h;
    float ox = larger(ax, 0), oy = larger(ay, 0);
    return sqrtf(ox * ox + oy * oy) + smaller(larger(ax, ay), 0) - b->corner;
}

void draw_box(float left, float top, float width, float height, float corner, colour_t c, float strength)
{
    dot_t at = on_screen(left + width / 2, top + height / 2);
    float k = view.scale;
    box_t b = { at.x, at.y, (width / 2 - corner) * k, (height / 2 - corner) * k, corner * k,
                view.c / k, view.s / k };
    float w = fabsf(b.c) * b.half_w + fabsf(b.s) * b.half_h + b.corner;
    float h = fabsf(b.s) * b.half_w + fabsf(b.c) * b.half_h + b.corner;
    paint(box_distance, &b, at.x - w, at.y - h, at.x + w, at.y + h, c, strength);
}

// ---- Shape 3: points joined up ----------------------------------------

typedef struct {
    int count;                        // how many pieces of outline
    float x[MOST_DOTS], y[MOST_DOTS];           // where each piece starts
    float dx[MOST_DOTS], dy[MOST_DOTS];         // the step to its other end
    float inv[MOST_DOTS];                  // 1 / length squared, worked out once
    float left, right, top, bottom;   // the box around it
    float pen;
    float cut_x, cut_y, cut_radius;   // only for draw_circle_inside

    // Things that stay the same along a whole row of pixels, so we work them
    // out once per row and not once per pixel
    float row;
    float py[MOST_DOTS], py_dy[MOST_DOTS];
    // Only pieces within reach of the row can matter. Further away than that, we
    // only need to know that it's far.
    float reach;
    int near[MOST_DOTS], near_count;
    int crossings;
    float cross_x[MOST_DOTS];              // where this row crosses the outline
} placed_t;

static void place(placed_t *l, const dot_t *points, int count, bool closed,
                  float cx, float cy, float pen)
{
    pen *= view.scale;
    l->left = l->top = 1e9f;
    l->right = l->bottom = -1e9f;
    l->pen = pen;
    l->row = -1e9f;
    l->count = 0;
    l->reach = pen + 16;

    for (int i = 0; i < count; i++) {
        dot_t at = on_screen(cx + points[i].x, cy + points[i].y);
        float x = at.x, y = at.y;
        l->left = smaller(l->left, x - pen);   l->right  = larger(l->right, x + pen);
        l->top  = smaller(l->top, y - pen);    l->bottom = larger(l->bottom, y + pen);

        if (i == count - 1 && !closed) break;
        const dot_t *next = &points[(i + 1) % count];
        dot_t end = on_screen(cx + next->x, cy + next->y);
        float dx = end.x - x, dy = end.y - y;
        float length2 = dx * dx + dy * dy;
        if (length2 < 1e-6f && l->count > 0) continue;    // two dots in the same place

        int n = l->count++;
        l->x[n] = x;    l->y[n] = y;
        l->dx[n] = dx;  l->dy[n] = dy;
        l->inv[n] = length2 > 1e-6f ? 1 / length2 : 0;
    }
}

static void start_row(placed_t *l, float y)
{
    l->row = y;
    l->crossings = l->near_count = 0;
    for (int i = 0; i < l->count; i++) {
        l->py[i] = y - l->y[i];
        l->py_dy[i] = l->py[i] * l->dy[i];
        float other = l->py[i] - l->dy[i];             // the same, for its other end
        float gap = l->py[i] * other <= 0 ? 0 : smaller(fabsf(l->py[i]), fabsf(other));
        if (gap < l->reach) l->near[l->near_count++] = i;
        int j = i + 1 < l->count ? i + 1 : 0;
        if ((l->y[i] > y) != (l->y[j] > y))
            l->cross_x[l->crossings++] = l->x[i] + l->dx[i] * l->py[i] / l->dy[i];
    }
}

static inline float piece_distance2(const placed_t *l, int i, float x)
{
    float fx = x - l->x[i];
    float along = limit((fx * l->dx[i] + l->py_dy[i]) * l->inv[i], 0, 1);
    float ex = fx - l->dx[i] * along, ey = l->py[i] - l->dy[i] * along;
    return ex * ex + ey * ey;
}

// Distance to the outline itself, never negative
static float outline_distance(placed_t *l, float x, float y)
{
    if (y != l->row) start_row(l, y);
    float far2 = l->reach * l->reach, nearest2 = far2;
    for (int i = 0; i < l->near_count; i++) nearest2 = smaller(nearest2, piece_distance2(l, l->near[i], x));
    return nearest2 < far2 ? sqrtf(nearest2) : l->reach;
}

static float path_distance(const void *shape, float x, float y)
{
    placed_t *l = (placed_t *)shape;
    return outline_distance(l, x, y) - l->pen;
}

static float solid_distance(const void *shape, float x, float y)
{
    placed_t *l = (placed_t *)shape;
    float d = outline_distance(l, x, y);

    // Walk right from the pixel. Crossing the outline an odd number of times
    // means we started inside it.
    int inside = 0;
    for (int i = 0; i < l->crossings; i++)
        if (l->cross_x[i] > x) inside = !inside;
    return (inside ? -d : d) - l->pen;
}

static float inside_distance(const void *shape, float x, float y)
{
    const placed_t *l = shape;
    float ex = x - l->cut_x, ey = y - l->cut_y;
    float circle = sqrtf(ex * ex + ey * ey) - l->cut_radius;
    if (circle > 1) return circle;                         // outside the circle anyway
    return larger(circle, solid_distance(shape, x, y) + 2.5f * view.scale);
}

void draw_path(const dot_t *points, int count, bool closed, float pen, colour_t c, float strength)
{
    placed_t l;
    place(&l, points, count, closed, 0, 0, pen);
    paint(path_distance, &l, l.left, l.top, l.right, l.bottom, c, strength);
}

void draw_solid(const dot_t *points, int count, float pen, colour_t c, float strength)
{
    placed_t l;
    place(&l, points, count, true, 0, 0, pen);
    paint(solid_distance, &l, l.left, l.top, l.right, l.bottom, c, strength);
}

void draw_circle_inside(const loop_t *loop, float cx, float cy, float pen,
                        float x, float y, float radius, colour_t c)
{
    if (radius < 0.5f) return;
    placed_t l;
    place(&l, loop->dot, DOTS, true, cx, cy, pen);

    // Usually the eye is wide open and nothing needs cutting off
    dot_t at = on_screen(x, y);
    float sx = at.x, sy = at.y, sr = radius * view.scale;
    l.reach += sr;                             // so far away has to be exact here
    if (solid_distance(&l, sx, sy) + 2.5f * view.scale < -sr) {
        draw_circle(x, y, radius, c, 1);
        return;
    }
    l.cut_x = sx;
    l.cut_y = sy;
    l.cut_radius = sr;
    paint(inside_distance, &l, sx - sr, sy - sr, sx + sr, sy + sr, c, 1);
}

// ---- Letters -----------------------------------------------------------

void draw_mask(const uint8_t *shades, int width, int height, int left, int top, colour_t c, float strength)
{
    int x0 = left < 0 ? 0 : left, x1 = left + width > SCREEN_W ? SCREEN_W : left + width;
    int y0 = top < 0 ? 0 : top, y1 = top + height > SCREEN_H ? SCREEN_H : top + height;
    int solid = limit(strength, 0, 1) * 256;           // sums with whole numbers are faster here
    if (x1 <= x0 || y1 <= y0 || solid < 4) return;
    mark(x0, y0, x1 - 1, y1 - 1);

    int cr = c.r * dimmed * 31 / 255, cg = c.g * dimmed * 63 / 255, cb = c.b * dimmed * 31 / 255;
    int amount[16];
    for (int i = 0; i < 16; i++) amount[i] = i * solid / 15;
    for (int y = y0; y < y1; y++) {
        int i = (y - top) * width + x0 - left;
        for (int x = x0; x < x1; x++, i++) {
            if (!(i & 1) && !shades[i / 2]) { x++; i++; continue; }     // two empty pixels at once
            int a = amount[i & 1 ? shades[i / 2] & 15 : shades[i / 2] >> 4];
            if (!a) continue;
            uint16_t *p = &canvas[y][x];
            int r = *p >> 11, g = (*p >> 5) & 63, b = *p & 31;
            r += (cr - r) * a >> 8;
            g += (cg - g) * a >> 8;
            b += (cb - b) * a >> 8;
            *p = r << 11 | g << 5 | b;
        }
    }
}
