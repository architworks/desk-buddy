#include "props.h"
#include <math.h>

#define PI 3.14159265f

static const colour_t ICE    = { 230, 242, 255 };
static const colour_t WHITE  = { 255, 255, 255 };
static const colour_t PINK   = { 255, 134, 163 };
static const colour_t YELLOW = { 255, 197, 61 };
static const colour_t AMBER  = { 199, 125, 14 };
static const colour_t BLUE   = { 85, 184, 255 };
static const colour_t RED    = { 255, 91, 71 };
static const colour_t GREEN  = { 99, 217, 91 };
static const colour_t VIOLET = { 120, 150, 245 };
static const colour_t PUFF   = { 255, 179, 166 };
static const colour_t GLASS  = { 16, 52, 70 };

// Most props sit in the top right corner
#define CORNER_X 194
#define CORNER_Y 42

static float limit(float v, float low, float high) { return fminf(fmaxf(v, low), high); }

// Goes 0 to 1 again and again, `speed` times a second. offset shifts the start.
static float cycle(float t, float speed, float offset)
{
    float v = t * speed + offset;
    return v - floorf(v);
}

// ---- The hand ----------------------------------------------------------

typedef struct { float x, y, c, s, mirror; } hand_t;

// From "along the pointing finger, across the hand" to a place on the screen
static dot_t on_hand(const hand_t *h, float along, float across)
{
    across *= h->mirror;
    return (dot_t){ h->x + along * h->c - across * h->s, h->y + along * h->s + across * h->c };
}

// One rounded piece: a dark, slightly bigger line first, so it gets an outline
static void piece(const hand_t *h, float a1, float b1, float a2, float b2, float radius, float edge)
{
    dot_t p = on_hand(h, a1, b1), q = on_hand(h, a2, b2);
    if (edge > 0) draw_line(p.x, p.y, q.x, q.y, radius + edge, AMBER, 1);
    draw_line(p.x, p.y, q.x, q.y, radius, YELLOW, 1);
}

static void draw_hand(float x, float y, float angle, float mirror, bool pointing, float bend)
{
    hand_t h = { x, y, cosf(angle), sinf(angle), mirror };

    if (pointing) {
        dot_t knuckle = on_hand(&h, 6, -9), joint = on_hand(&h, 21, -11), tip = on_hand(&h, 34, -9 + bend);
        draw_line(knuckle.x, knuckle.y, joint.x, joint.y, 8.3f, AMBER, 1);
        draw_taper(joint.x, joint.y, 8.3f, tip.x, tip.y, 7.8f, AMBER, 1);
        draw_line(knuckle.x, knuckle.y, joint.x, joint.y, 6.5f, YELLOW, 1);
        draw_taper(joint.x, joint.y, 6.5f, tip.x, tip.y, 6, YELLOW, 1);
    }
    piece(&h, -7, 1, 3, 1, 15.5f, 1.8f);               // palm
    piece(&h, 9, 11, 14, 11, 5.2f, 1.8f);              // curled fingers
    piece(&h, 10, 1.5f, 17, 1.5f, 5.8f, 1.8f);
    if (!pointing) piece(&h, 9, -8.5f, 16, -8.5f, 5.8f, 1.8f);
    piece(&h, -3, 1, 3, 1, 12.5f, 0);                  // hide where the fingers start
    piece(&h, -6, -7, 7, -1.5f, 5.4f, 1.6f);           // thumb folded across
    piece(&h, -9, -5, -6, -6, 6.6f, 0);
}

void props_hand(float x, float y, float angle) { draw_hand(x, y, angle, 1, false, 0); }

// ---- The props ---------------------------------------------------------

static void cheeks(float k, float x, float y)
{
    for (int side = -1; side <= 1; side += 2)
        draw_line(x + side * 76 - 4 * k, y + 27, x + side * 76 + 4 * k, y + 27, 6.5f * k, PINK, 1);
}

static void sparkles(float k, float x, float y, float t)
{
    float wiggle = sinf(t * 5) * 2;
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 2; i++)
            draw_line(x + side * (72 + i * 9 + wiggle), y + 22,
                      x + side * (70 + i * 9 + wiggle), y + 31, 2.6f * k, YELLOW, 1);
}

static void exclamation(float x, float y, float lean, float k)
{
    draw_taper(x + lean * 7, y - 14 * k, 4.8f * k, x, y + 4 * k, 3.4f * k, YELLOW, 1);
    draw_circle(x - lean * 3, y + 15 * k, 4 * k, YELLOW, 1);
}

static void question(float k, float t)
{
    float x = 46, y = 40 + sinf(t * 2.2f) * 3, turn = sinf(t * 1.7f) * 0.14f;
    float c = cosf(turn) * k, s = sinf(turn) * k;
    dot_t p[15];
    for (int i = 0; i < 13; i++) {                          // the hook: most of a circle
        float a = PI * (1.05f + 1.35f * i / 12);
        p[i] = (dot_t){ cosf(a) * 11, -6 + sinf(a) * 11 };
    }
    p[13] = (dot_t){ 1, 4 };                                // the stem
    p[14] = (dot_t){ 0, 11 };
    for (int i = 0; i < 15; i++)
        p[i] = (dot_t){ x + p[i].x * c - p[i].y * s, y + p[i].x * s + p[i].y * c };
    draw_path(p, 15, false, 3.8f * k, YELLOW, 1);
    draw_circle(x - 22 * s, y + 22 * c, 4.2f * k, YELLOW, 1);
}

static void dotdotdot(float k, float t, colour_t c)
{
    for (int i = 0; i < 3; i++) {
        float up = fmaxf(0, sinf(t * 4 - i * 0.9f));        // each dot a little after the last
        draw_circle(168 + i * 19, 36 - up * 6, (4.5f + up * 2) * k, c, 0.45f + 0.55f * up);
    }
}

static void zzz(float k, float t)
{
    for (int i = 0; i < 3; i++) {
        float f = cycle(t, 0.25f, i / 3.0f);                // 0 = just left the head, 1 = gone
        float size = (4 + f * 7) * k, x = 158 + f * 58 + sinf(f * 7) * 4, y = 88 - f * 66;
        dot_t z[4] = { { x - size, y - size }, { x + size, y - size },
                       { x - size, y + size }, { x + size, y + size } };
        draw_path(z, 4, false, 1.8f + f * 1.6f, BLUE, fminf(fminf(f * 5, (1 - f) * 3), 1));
    }
}

static void tears(float k, float x, float y, float t)
{
    for (int side = -1; side <= 1; side += 2) {
        float f = cycle(t, 0.45f, side > 0 ? 0.5f : 0);
        float grown = fminf(f * 4, 1), falling = fmaxf(0, f - 0.3f);
        float tx = x + side * 53, ty = y + 25 + falling * falling * 180;   // faster and faster
        draw_taper(tx, ty, 6 * grown * k, tx, ty - 10 * grown, 1.2f, BLUE, 1);
        draw_circle(tx - 2, ty + 1, 1.6f * grown * k, WHITE, 0.9f);
    }
}

static void brows(float k, float x, float y)
{
    for (int side = -1; side <= 1; side += 2) {
        dot_t p[3] = { { x + side * 66, y - 15 }, { x + side * 50, y - 20 }, { x + side * 34, y - 30 } };
        draw_path(p, 3, false, 3 * k, ICE, k);
    }
}

static void anger(float k, float t)
{
    float size = (1 + 0.12f * sinf(t * 7)) * k;
    for (int corner = 0; corner < 4; corner++) {
        float a = corner & 1 ? 1 : -1, b = corner & 2 ? 1 : -1;
        dot_t p[6];
        for (int i = 0; i < 6; i++) {
            float q = PI / 2 * i / 5;
            p[i] = (dot_t){ CORNER_X + 2 + a * (15 - 11 * sinf(q)) * size,
                            CORNER_Y + b * (15 - 11 * cosf(q)) * size };
        }
        draw_path(p, 6, false, 2.6f * k, RED, 1);
    }
}

static void steam(float k, float x, float y, float t)
{
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 2; i++) {
            float f = cycle(t, 0.8f, i / 2.0f);
            draw_circle(x + side * (80 + f * 20), y - 16 - f * 24, (3 + f * 7) * k, PUFF, (1 - f) * 1.5f);
        }
}

static void star(float k, float t)
{
    float size = k * (1 + 0.18f * sinf(t * 5));
    dot_t p[8];
    for (int i = 0; i < 8; i++) {                           // long point, short point, ...
        float a = i * PI / 4 + sinf(t * 1.5f) * 0.2f, r = (i % 2 ? 5 : 16) * size;
        p[i] = (dot_t){ CORNER_X + sinf(a) * r, CORNER_Y - cosf(a) * r };
    }
    draw_solid(p, 8, 1.5f * k, YELLOW, 1);
}

static void heart(float k, float t)
{
    float size = k * (1 + 0.13f * fmaxf(0, sinf(t * 6)));   // the beat
    float y = CORNER_Y + sinf(t * 1.6f) * 3;
    for (int side = -1; side <= 1; side += 2)
        draw_taper(CORNER_X + side * 6.5f * size, y - 5 * size, 7.5f * size,
                   CORNER_X, y + 7 * size, 2.5f * size, PINK, 1);
}

static void glasses(float k, float x, float y, float t)
{
    y -= (1 - k) * 120;                                     // slide down from above
    for (int side = -1; side <= 1; side += 2) {
        dot_t p[20];
        for (int i = 0; i < 20; i++) {                      // four corners of five points each
            float a = PI / 2 * (i / 5) + PI / 8 * (i % 5);
            float sx = (i / 5 == 0 || i / 5 == 3) ? 1 : -1, sy = i / 5 < 2 ? 1 : -1;
            p[i] = (dot_t){ x + side * 46 + sx * 20 + cosf(a) * 11, y + sy * 14 + sinf(a) * 11 };
        }
        draw_path(p, 20, true, 3.6f, ICE, 1);
        if (sinf(t * 0.8f + side * 0.3f) > 0.93f)           // a glint now and then
            draw_line(x + side * 46 + 8, y - 14, x + side * 46 + 18, y - 4, 2, WHITE, 0.8f);
    }
    draw_line(x - 12, y - 3, x + 12, y - 3, 3.4f, ICE, 1);
}

static void laptop(float k, float t)
{
    float x = 186, y = 200 + (1 - k) * 60;
    dot_t lid[4] = { { x - 19, y - 26 }, { x + 19, y - 26 }, { x + 19, y }, { x - 19, y } };
    draw_path(lid, 4, true, 2.6f, VIOLET, 1);
    draw_line(x - 28, y + 6, x + 28, y + 6, 3.6f, VIOLET, 1);
    for (int i = 0; i < 3; i++) {                           // lines of text being typed
        float w = limit(sinf(t * 3 - i) * 14 + 12, 0, 24);
        draw_line(x - 12, y - 20 + i * 7, x - 12 + w, y - 20 + i * 7, 1.4f, ICE, 0.8f);
    }
}

static void scratch(float k, float t)
{
    float out = (1 - k) * 90;                               // slides in from the right
    float g = sinf(t * 1.9f) > -0.45f ? sinf(t * 15) : 0;   // scratch, pause, scratch
    draw_hand(196 + g * 2 + out, 39 - out * 0.5f, PI * 0.83f, -1, true, g * 5);
    for (int i = 0; i < 2; i++)
        draw_line(141 - i * 8, 24 + i * 15, 133 - i * 9, 19 + i * 14, 2.3f * k, YELLOW,
                  fminf(fabsf(g) * 1.6f, 1));
}

static void chin(float k, float t)
{
    float g = sinf(t * 2.4f);
    draw_hand(146 + g, 180 + (1 - k) * 90, -PI * 0.93f, 1, true, g * 2);   // up from below
}

static void battery(float k, float t)
{
    dot_t box[4] = { { 72, 92 }, { 158, 92 }, { 158, 144 }, { 72, 144 } };
    draw_path(box, 4, true, 4.5f * k, ICE, k);
    draw_line(170, 110, 170, 126, 5 * k, ICE, k);
    float level = cycle(t, 0.9f / 4.6f, 0) * 4.6f;          // fills up, then starts again
    for (int i = 0; i < 4; i++)
        draw_line(84 + i * 20.5f, 105, 84 + i * 20.5f, 131, 6.5f * k, GREEN, limit(level - i, 0, 1) * k);
    float w = sinf(t * 6) * 1.5f;
    draw_line(182, 78, 188 + w, 68, 2.6f, GREEN, k);
    draw_line(190, 88, 201 + w, 82, 2.6f, GREEN, k);
}

static void spinner(float k, float t)
{
    for (int i = 0; i < 8; i++) {
        float a = i * PI / 4, f = 1 - cycle(t, 1.1f, -i / 8.0f);
        draw_circle(120 + sinf(a) * 40, 118 - cosf(a) * 40, (4.5f + 5 * f) * k, ICE, (0.25f + 0.75f * f) * k);
    }
}

static void warning(float k, float t)
{
    float pulse = (0.75f + 0.25f * sinf(t * 4)) * k;
    dot_t p[3] = { { 120, 72 }, { 168, 154 }, { 72, 154 } };
    draw_path(p, 3, true, 5 * k, RED, k);
    draw_taper(120, 102, 5 * k, 120, 124, 3.6f * k, RED, pulse);
    draw_circle(120, 139, 4.6f * k, RED, pulse);
    draw_line(178, 84, 186, 75, 2.8f, RED, pulse);
    draw_line(186, 95, 198, 90, 2.8f, RED, pulse);
}

void lens_back(float x, float y) { draw_circle(x, y, LENS_RADIUS - 1, GLASS, 1); }

void lens_front(float x, float y)
{
    draw_line(x + 32, y + 36, x + 50, y + 66, 6, AMBER, 1);  // handle
    draw_ring(x, y, LENS_RADIUS, 4, ICE, 1);
    dot_t p[9];
    for (int i = 0; i < 9; i++) {                            // a curved shine on the glass
        float a = 3.6f + 0.9f * i / 8;
        p[i] = (dot_t){ x + cosf(a) * 33, y + sinf(a) * 33 };
    }
    draw_path(p, 9, false, 2.4f, WHITE, 0.75f);
    draw_hand(x + 50, y + 66, -PI * 0.98f, 1, false, 0);
}

void props_draw(const float amount[PROP_COUNT], float x, float y, float t, colour_t eye_colour)
{
    for (int i = 0; i < PROP_COUNT; i++) {
        float k = limit(amount[i], 0, 1.4f);
        if (k < 0.02f) continue;

        switch (i) {
        case CHEEKS:      cheeks(k, x, y); break;
        case SPARKLES:    sparkles(k, x, y, t); break;
        case BANG:        exclamation(CORNER_X + 2, CORNER_Y + sinf(t * 6) * 1.5f, 0.4f, k * 1.1f); break;
        case DOUBLE_BANG:
            exclamation(CORNER_X - 9, CORNER_Y + sinf(t * 12) * 1.5f, 0.7f, k);
            exclamation(CORNER_X + 9, CORNER_Y - sinf(t * 12) * 1.5f, 0.7f, k);
            break;
        case QUESTION:    question(k, t); break;
        case DOTDOTDOT:   dotdotdot(k, t, eye_colour); break;
        case ZZZ:         zzz(k, t); break;
        case TEARS:       tears(k, x, y, t); break;
        case BROWS:       brows(k, x, y); break;
        case ANGER:       anger(k, t); break;
        case STEAM:       steam(k, x, y, t); break;
        case STAR:        star(k, t); break;
        case HEART:       heart(k, t); break;
        case GLASSES:     glasses(k, x, y, t); break;
        case LAPTOP:      laptop(k, t); break;
        case SCRATCH:     scratch(k, t); break;
        case CHIN:        chin(k, t); break;
        case BATTERY:     battery(k, t); break;
        case SPINNER:     spinner(k, t); break;
        case WARNING:     warning(k, t); break;
        }
    }
}
