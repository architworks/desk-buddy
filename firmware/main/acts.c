#include "acts.h"
#include <math.h>
#include "esp_random.h"
#include "draw.h"
#include "props.h"

#define PI 3.14159265f

// In seconds
#define QUIET 180                 // this long without anyone needing him, and he finds something to do
#define REST_LOW  300             // after that he just looks around for a while
#define REST_HIGH 600

static const colour_t WHITE = { 255, 255, 255 }, YELLOW = { 255, 197, 61 }, AMBER = { 199, 125, 14 },
                      BLUE = { 116, 224, 255 }, ROSE = { 255, 143, 168 }, GREEN = { 166, 227, 106 };

static act_t doing, last;
static float at;                  // seconds since he started
static float lasts;               // and when he stops
static float waited, wait_for = QUIET;
static float shown[ACT_COUNT];    // how much of its things are there: 0 to 1. They slide in and out.
static float tilt, t;

static float limit(float v, float low, float high) { return fminf(fmaxf(v, low), high); }
static float cycle(float v) { return v - floorf(v); }
static float between(float low, float high) { return low + (high - low) * (esp_random() & 0xFFFF) / 65535.0f; }

// ---- Choosing ----------------------------------------------------------

static act_t choose(int hour)
{
    act_t choices[12];
    int count = 0;
    for (act_t a = READING; a < ACT_COUNT; a++) {
        if (a == last) continue;
        choices[count++] = a;
        bool fits = (a == CHAI && (hour < 11 || hour == 16 || hour == 17)) || (a == NAP && hour >= 13 && hour < 16) ||
                    (a == READING && hour >= 19);
        if (fits) choices[count++] = a;                    // twice as likely
    }
    return choices[esp_random() % count];
}

void acts_start(act_t act)
{
    doing = last = act;
    at = 0;
    lasts = act == COOKIE ? 13.5f : act == NAP ? between(50, 90) : between(60, 110);
}

static void stop(float rest)
{
    doing = NO_ACT;
    waited = 0;
    wait_for = rest;
}

// ---- What happens when -------------------------------------------------

static void ball_place(float *x, float *y)
{
    *x = 240 + 196 * sinf(at * 1.15f);
    *y = 204 - 142 * fabsf(sinf(at * 2.9f));
}

#define BITE_EVERY 2.8f
static int bites(void) { return limit((at + 1.2f) / BITE_EVERY, 0, 4); }     // taken so far
static float since_bite(void) { return fmodf(at + 1.2f, BITE_EVERY); }

mood_t acts_mood(void)
{
    float q = fmodf(at, 5);
    switch (doing) {
    case READING: return MOOD_READING;
    case MUSIC:   return MOOD_MUSIC;
    case COOKIE:  return at > 11.5f ? MOOD_HAPPY : MOOD_MUNCH;
    case CHAI:    return q > 1.2f && q < 2.6f ? MOOD_SIP : q >= 2.6f && q < 3.9f ? MOOD_CONTENT : MOOD_MUNCH;
    case BALL:    return MOOD_CHASE;
    case NAP:     return at < 3.5f ? MOOD_SLEEPY : at < lasts - 1.6f ? MOOD_ASLEEP : MOOD_SURPRISED;
    default:      return MOOD_IDLE;
    }
}

float acts_mouth(void)
{
    if (doing != COOKIE || at < 1.8f || at > 11.5f) return 0;
    return since_bite() < 0.15f || since_bite() > 2.45f ? 0.9f : 0.28f * fabsf(sinf(at * 8));
}

float acts_tilt(void) { return tilt; }
float acts_bounce(void) { return doing == MUSIC ? fabsf(sinf(at * PI * 1.9f)) * 5 : 0; }

act_t acts_update(float dt, bool free, int hour)
{
    t += dt;
    if (t > 3600) t -= 3600;
    if (doing) {
        at += dt;
        if (!free) stop(QUIET);
        else if (at > lasts) stop(between(REST_LOW, REST_HIGH));
    } else if (free) {
        waited += dt;
        if (waited > wait_for) acts_start(choose(hour));
    } else {
        waited = 0;
        wait_for = QUIET;
    }

    float lean = 0;
    if (doing == READING) {                                // along three lines, then the next page
        float line = fmodf(at, 4.6f) / 4.6f * 3;
        face_look(-0.75f + 1.5f * cycle(line), 0.25f + floorf(line) * 0.2f);
    } else if (doing == BALL) {
        float x, y;
        ball_place(&x, &y);
        face_look(limit((x - 240) / 110, -1.3f, 1.3f), limit((y - 122) / 70, -1.3f, 1.1f));
        lean = (x - 240) / 196 * 0.07f;
    } else if (doing) {
        face_look(0, 0);
        if (doing == MUSIC) lean = sinf(at * PI * 1.9f) * 0.075f;
    }
    tilt += (lean - tilt) * fminf(1, dt * 14);

    for (int a = READING; a < ACT_COUNT; a++) {
        bool on = a == (int)doing && at < lasts - 0.35f;
        shown[a] = limit(shown[a] + (on ? dt : -dt) / 0.4f, 0, 1);
    }
    return doing;
}

// ---- His things --------------------------------------------------------

static float eased(float k) { return k * k * (3 - 2 * k); }     // starts and stops softly

static void small_hand(float x, float y, float angle)
{
    draw_view_push(x, y, 0.8f, 0);
    props_hand(0, 0, angle);
    draw_view_pop();
}

static void fist(float x, float y)
{
    draw_circle(x, y, 12, AMBER, 1);
    draw_circle(x, y, 10.2f, YELLOW, 1);
}

static void note(float x, float y, colour_t c, float k, bool two)
{
    draw_circle(x, y, 5, c, k);
    draw_line(x + 4, y, x + 4, y - 20, 1.5f, c, k);
    if (!two) { draw_line(x + 4, y - 20, x + 12, y - 13, 2, c, k); return; }
    draw_circle(x + 17, y - 3, 5, c, k);
    draw_line(x + 21, y - 3, x + 21, y - 23, 1.5f, c, k);
    draw_line(x + 4, y - 20, x + 21, y - 23, 2.5f, c, k);
}

static void draw_headphones(float k)
{
    static const colour_t CORAL = { 255, 111, 97 }, DARK = { 176, 58, 52 };
    float y = (1 - eased(k)) * -90;                        // they come down from above
    dot_t band[27];
    for (int i = 0; i < 27; i++) {
        float a = PI * (1.03f + 0.94f * i / 26);
        band[i] = (dot_t){ 120 + cosf(a) * 88, 98 + y + sinf(a) * 88 };
    }
    draw_path(band, 27, false, 5.5f, CORAL, k);
    for (int side = -1; side <= 1; side += 2) {
        draw_box(120 + side * 88 - 10, 78 + y, 20, 52, 9.9f, DARK, k);
        draw_box(120 + side * 95 - 8, 83 + y, 16, 42, 7.9f, CORAL, k);
    }
    const colour_t colours[4] = { YELLOW, BLUE, ROSE, GREEN };
    for (int i = 0; i < 4; i++) {
        float f = cycle(at * 0.32f + i / 4.0f), side = i % 2 ? 1 : -1;
        note(120 + side * (116 + f * 26) + sinf(f * 8 + i) * 6 - 8, 112 - f * 92, colours[i], k * sinf(PI * f), i % 2);
    }
}

// One page. side: -1 = left. rise: how far its outer edge is lifted.
static void leaf(float y, float side, float width, colour_t c, float rise, float k)
{
    dot_t p[12];
    for (int i = 0; i < 6; i++) {
        float u = i / 5.0f, v = 1 - u, x = 120 + side * width * (v * u + u * u);
        p[i]      = (dot_t){ x, y + v * v * -42 + 2 * v * u * (-53 - rise) + u * u * (-46 - rise) };
        p[11 - i] = (dot_t){ x, y + 2 * v * u * (-11 - rise) + u * u * (-4 - rise) };
    }
    draw_solid(p, 12, 0.3f, c, k);
}

static void draw_book(float k)
{
    static const colour_t COVER = { 196, 69, 60 }, PAPER = { 246, 239, 223 }, INK = { 186, 172, 148 },
                          SHADE = { 233, 223, 200 }, BRIGHT = { 255, 250, 240 };
    float y = 196 + (1 - eased(k)) * 80;
    draw_box(59, y - 48, 122, 50, 6, COVER, k);
    for (int side = -1; side <= 1; side += 2) {
        leaf(y, side, 56, PAPER, 0, k);
        for (int i = 0; i < 4; i++)
            draw_line(120 + side * 10, y - 37 + i * 8, 120 + side * (i == 3 ? 32 : 47), y - 40 + i * 8, 1.3f, INK, k);
    }
    float q = (fmodf(at, 4.6f) - 3.9f) / 0.7f;             // a page on its way over
    if (q > 0 && q < 1) {
        float c = cosf(PI * q);
        leaf(y, c > 0 ? 1 : -1, 56 * fabsf(c), c > 0 ? SHADE : BRIGHT, 14 * sinf(PI * q), k);
    }
    fist(60, y - 16);
    fist(180, y - 16);
}

static void draw_cookie(float k)
{
    static const colour_t EDGE = { 168, 104, 46 }, DOUGH = { 222, 160, 88 }, CHIP = { 92, 52, 30 };
    static const float CHIPS[6][2] = { { -10, -12 }, { 8, -15 }, { 16, -2 }, { -3, 2 }, { 3, 16 }, { -17, 7 } };
    if (at > 11.7f) return;
    int eaten = bites();
    float q = since_bite();
    float up = eaten < 4 ? limit(1 - fabsf(q - BITE_EVERY) / 0.5f, 0, 1) + limit(1 - q / 0.45f, 0, 1) : limit(1 - q / 0.45f, 0, 1);
    float x = 168 - up * 20, y = 178 - up * 14 + (1 - eased(k)) * 60;
    if (eaten < 4) {
        dot_t gone[3];
        for (int i = 0; i < eaten; i++) {
            float a = 2.9f + 0.8f * i;
            gone[i] = (dot_t){ x + cosf(a) * 25, y + sinf(a) * 25 };
        }
        draw_bitten(x, y, 29, gone, eaten, 15, EDGE, k);
        draw_bitten(x, y, 26.5f, gone, eaten, 15, DOUGH, k);
        for (int i = 0; i < 6; i++) draw_bitten(x + CHIPS[i][0], y + CHIPS[i][1], 4, gone, eaten, 15, CHIP, k);
        small_hand(x + 25, y + 22, -PI * 0.75f);
    }
    if (eaten > 0 && q < 0.9f)                             // crumbs
        for (int i = 0; i < 6; i++)
            draw_circle(128 + i * 7 + sinf(i * 9) * 5 + q * (i - 2) * 9, 150 + q * q * 95 + i % 3 * 5, 2, DOUGH, k * (1 - q / 0.9f));
}

static void draw_chai(float k)
{
    static const colour_t GLASS = { 235, 240, 248 }, TEA = { 190, 112, 58 };
    float q = fmodf(at, 5);
    float up = limit(q < 1.2f ? (q - 0.7f) / 0.5f : q < 2.6f ? 1 : (3 - q) / 0.4f, 0, 1);
    float x = 166 - up * 40, y = 182 - up * 24 + (1 - eased(k)) * 60;
    draw_view_push(x, y, 1, -up * 0.5f);
    if (up < 0.5f)
        for (int side = -1; side <= 1; side += 2) {        // steam
            float f = cycle(t * 0.45f + side * 0.25f);
            dot_t p[9];
            for (int n = 0; n < 9; n++) p[n] = (dot_t){ side * 7 + sinf(n * 0.9f + t * 2.5f) * 3, -26 - n * 2.8f - f * 8 };
            draw_path(p, 9, false, 1.8f, WHITE, k * (1 - up * 2) * 0.55f * sinf(PI * f));
        }
    draw_ring(20, 0, 9, 2.5f, GLASS, k);
    draw_box(-19, -20, 38, 40, 8, GLASS, k);
    draw_box(-16, -21.5f, 32, 7, 3.4f, TEA, k);
    draw_box(-19, -3, 38, 6, 0, ROSE, k);
    draw_view_pop();
    small_hand(x + 25, y + 9, -PI * 0.9f);
}

void acts_draw(void)
{
    if (shown[MUSIC] > 0.02f) draw_headphones(shown[MUSIC]);
    if (shown[READING] > 0.02f) draw_book(shown[READING]);
    if (shown[COOKIE] > 0.02f) draw_cookie(shown[COOKIE]);
    if (shown[CHAI] > 0.02f) draw_chai(shown[CHAI]);
}

void acts_draw_ball(void)
{
    static const colour_t FELT = { 212, 234, 63 };
    float k = shown[BALL], x, y;
    if (k < 0.02f) return;
    ball_place(&x, &y);
    float low = limit((y - 150) / 54, 0, 1);               // near the ground it has a shadow
    draw_box(x - 20, 222.5f, 40, 7, 3.4f, WHITE, 0.12f * k * low);
    draw_view_push(x, y, k, at * 3 * cosf(at * 1.15f));
    draw_circle(0, 0, 19, FELT, 1);
    draw_clip(0, 0, 19);
    draw_ring(-21, 0, 17, 1.3f, WHITE, k);
    draw_ring(21, 0, 17, 1.3f, WHITE, k);
    draw_clip_off();
    draw_view_pop();
}
