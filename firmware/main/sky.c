#include "sky.h"
#include <math.h>
#include <stdint.h>
#include "esp_attr.h"
#include "draw.h"
#include "icons.h"

#define PI 3.14159265f

// Four colours from the top to the horizon, then the far hill and the near hill.
// Made for a sunrise at 7:06 and a sunset at 17:30. table_hour() below moves it.
typedef struct { float hour; uint32_t colour[6]; } moment_t;
static const moment_t DAY[] = {
    { 0,    { 0x050914, 0x070d1c, 0x0b1428, 0x101b33, 0x0a1122, 0x060a16 } },
    { 5,    { 0x0a1030, 0x1a1f4a, 0x33305f, 0x4c3a68, 0x171736, 0x0c0d20 } },
    { 6.4f, { 0x25235c, 0x6b4488, 0xc9607f, 0xf08c6c, 0x3f2a5c, 0x1f1838 } },
    { 7.2f, { 0x2b4488, 0x7a6cae, 0xe8948c, 0xffc680, 0x4a3a68, 0x282447 } },
    { 8.6f, { 0x2a5fa3, 0x4a86c2, 0x82b2da, 0xc0d9e6, 0x35687a, 0x1f4457 } },
    { 12,   { 0x2059a6, 0x397cc2, 0x68a5d9, 0x9ccae6, 0x2f6d74, 0x1a4550 } },
    { 16,   { 0x2a5c9e, 0x4a80ba, 0x8aaecd, 0xdccaa8, 0x3a5f74, 0x223f55 } },
    { 17.3f,{ 0x2b3f82, 0x7a5a9a, 0xe07a6c, 0xffad5a, 0x4b3560, 0x251c3e } },
    { 18.1f,{ 0x1b2a5e, 0x5b3f86, 0xb84f6c, 0xe8724a, 0x34244f, 0x191430 } },
    { 19.4f,{ 0x0c1230, 0x1b1f48, 0x30285a, 0x3a2c55, 0x151530, 0x0b0c1c } },
    { 21,   { 0x050914, 0x070d1c, 0x0b1428, 0x101b33, 0x0a1122, 0x060a16 } },
    { 24,   { 0x050914, 0x070d1c, 0x0b1428, 0x101b33, 0x0a1122, 0x060a16 } },
};

static float limit(float v, float low, float high) { return fminf(fmaxf(v, low), high); }

static colour_t mix(colour_t a, colour_t b, float part)
{
    return (colour_t){ a.r + (b.r - a.r) * part, a.g + (b.g - a.g) * part, a.b + (b.b - a.b) * part };
}

static colour_t colour(uint32_t rgb) { return (colour_t){ rgb >> 16, (rgb >> 8) & 255, rgb & 255 }; }

// Today's sun rises and sets at other times than the table's. Around both, the
// clock only shifts. The hours in between stretch.
static float table_hour(float hour, float sunrise, float sunset)
{
    const float from[] = { 0, sunrise - 2, sunrise + 2, sunset - 2, sunset + 2, 24 };
    static const float to[] = { 0, 5.1f, 9.1f, 15.5f, 19.5f, 24 };
    for (int i = 0; i < 5; i++)
        if (hour < from[i + 1]) return to[i] + (to[i + 1] - to[i]) * limit((hour - from[i]) / fmaxf(from[i + 1] - from[i], 0.01f), 0, 1);
    return 24;
}

// ---- The hills ---------------------------------------------------------

// A curve through two pieces, each with a start, two points that pull on it, and an end
typedef struct { dot_t p[7]; } hill_t;
static const hill_t FAR = { { { 0, 236 }, { 70, 204 }, { 130, 210 }, { 200, 230 }, { 270, 250 }, { 360, 246 }, { 480, 200 } } };
static const hill_t NEAR = { { { 0, 258 }, { 110, 232 }, { 210, 246 }, { 290, 254 }, { 370, 262 }, { 420, 246 }, { 480, 234 } } };

static void hill_heights(const hill_t *hill, float heights[SCREEN_W])
{
    int x = 0;
    dot_t last = hill->p[0];
    for (int i = 1; i <= 80; i++) {
        const dot_t *p = &hill->p[i <= 40 ? 0 : 3];
        float u = (i <= 40 ? i : i - 40) / 40.0f, v = 1 - u;
        float a = v * v * v, b = 3 * v * v * u, c = 3 * v * u * u, d = u * u * u;
        dot_t at = { a * p[0].x + b * p[1].x + c * p[2].x + d * p[3].x, a * p[0].y + b * p[1].y + c * p[2].y + d * p[3].y };
        for (; x < SCREEN_W && x <= at.x; x++)
            heights[x] = last.y + (at.y - last.y) * (x - last.x) / fmaxf(at.x - last.x, 0.01f);
        last = at;
    }
    for (; x < SCREEN_W; x++) heights[x] = last.y;
}

// ---- Painting ----------------------------------------------------------

// The screen has only 32 steps of red and blue, so a smooth sky would show bands.
// Rounding neighbouring pixels differently hides them: this is the pattern.
static const uint8_t PATTERN[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

static uint16_t pixel(colour_t c, int x, int y)
{
    float round = (PATTERN[y & 3][x & 3] + 0.5f) / 16;
    return (int)(c.r * (31 / 255.0f) + round) << 11 | (int)(c.g * (63 / 255.0f) + round) << 5 | (int)(c.b * (31 / 255.0f) + round);
}

static void sun_and_stars(float hour, float clear)
{
    static const colour_t STAR = { 195, 210, 234 }, MOON = { 213, 222, 236 };
    float dark = hour < 5 || hour > 21 ? 1 : hour < 6.4f ? 1 - (hour - 5) / 1.4f : limit((hour - 18.6f) / 2.4f, 0, 1);
    if (dark * clear > 0.02f) {
        for (int i = 0; i < 34; i++) {
            float x = fmodf(i * 137.5f, 480), y = fmodf(i * 61.8f + i * i * 3, 190);
            if (x > 250 && y > 120) continue;              // the clock goes here
            draw_circle(x, y, i % 4 ? 0.8f : 1.4f, STAR, dark * clear * 0.8f);
        }
        icon_moon(418, 54, 2.3f, MOON, dark * clear);
    }
    float q = (hour - 7.1f) / (17.5f - 7.1f);              // 0 = sunrise, 1 = sunset
    if (q > -0.12f && q < 1.12f && clear > 0.02f) {
        float x = 66 + q * 348, y = 236 - sinf(PI * q) * (q < 0 || q > 1 ? 330 : 206), low = fabsf(q - 0.5f) * 2;
        colour_t c = mix((colour_t){ 255, 250, 226 }, (colour_t){ 255, 212, 130 }, limit(low * 1.2f - 0.2f, 0, 1));
        draw_circle(x, y, 44, c, 0.14f * clear);
        draw_circle(x, y, 34, c, 0.2f * clear);
        draw_circle(x, y, 25, c, clear);
    }
}

void sky_paint(float hour, float sunrise, float sunset, float wet, float light)
{
    uint16_t (*to)[SCREEN_W] = draw_backdrop();
    hour = table_hour(hour, sunrise, sunset);

    int i = 0;
    while (i < 10 && DAY[i + 1].hour < hour) i++;
    float part = (hour - DAY[i].hour) / (DAY[i + 1].hour - DAY[i].hour);
    colour_t k[6];
    for (int n = 0; n < 6; n++) {
        k[n] = mix(colour(DAY[i].colour[n]), colour(DAY[i + 1].colour[n]), part);
        float grey = (k[n].r + k[n].g + k[n].b) / 3;       // under rain clouds, everything is bluish grey
        k[n] = mix(k[n], (colour_t){ grey * 0.42f + 14, grey * 0.5f + 20, grey * 0.6f + 30 }, wet * 0.92f);
    }

    // 1. The sky. A row has one colour, so four pixels of the pattern are enough to fill it.
    static const float STOP[4] = { 0, 0.4f, 0.75f, 1 };
    for (int y = 0; y < SCREEN_H; y++) {
        float down = fminf(y / 250.0f, 1);
        int s = down < STOP[1] ? 0 : down < STOP[2] ? 1 : 2;
        colour_t c = mix(k[s], k[s + 1], (down - STOP[s]) / (STOP[s + 1] - STOP[s]));
        c = (colour_t){ c.r * light, c.g * light, c.b * light };
        uint16_t four[4];
        for (int x = 0; x < 4; x++) four[x] = pixel(c, x, y);
        for (int x = 0; x < SCREEN_W; x++) to[y][x] = four[x & 3];
    }

    // 2. What's in it
    draw_to_backdrop(true);
    draw_dim(light);
    sun_and_stars(hour, 1 - wet);
    draw_dim(1);
    draw_to_backdrop(false);

    // 3. The hills, in front of the sun
    EXT_RAM_BSS_ATTR static float far[SCREEN_W], near[SCREEN_W];
    if (far[0] == 0) {
        hill_heights(&FAR, far);
        hill_heights(&NEAR, near);
    }
    for (int n = 0; n < 6; n++) k[n] = (colour_t){ k[n].r * light, k[n].g * light, k[n].b * light };
    for (int y = 196; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            float a = limit(y - far[x] + 0.5f, 0, 1), b = limit(y - near[x] + 0.5f, 0, 1);
            if (a <= 0) continue;
            if (b >= 1) { to[y][x] = pixel(k[5], x, y); continue; }
            uint16_t p = to[y][x];
            colour_t under = { (p >> 11) * (255 / 31.0f), ((p >> 5) & 63) * (255 / 63.0f), (p & 31) * (255 / 31.0f) };
            to[y][x] = pixel(mix(a >= 1 ? k[4] : mix(under, k[4], a), k[5], b), x, y);
        }
    draw_backdrop_show(true);
}

// ---- Things that move --------------------------------------------------

void sky_rain(float t, bool umbrella, float strength)
{
    static const colour_t DROP = { 169, 207, 238 };
    for (int i = 0; i < 16; i++) {                         // each one falls at its own speed
        float x = fmodf(i * 97, 500), y = fmodf(i * 53 + i * i * 7, 300), speed = 0.8f + (i % 5) * 0.12f;
        y = fmodf(y + t * 340 * speed, 344) - 14;
        x -= y * 0.14f;
        if (umbrella && y > 0 && x > 105 && x < 375) continue;     // dry under there
        draw_line(x, y, x - 2.4f, y + 15, 0.9f, DROP, 0.6f * strength);
    }
}

void sky_umbrella(float x, float y, float open)
{
    static const colour_t YELLOW = { 255, 197, 61 }, AMBER = { 199, 125, 14 };
    static dot_t cloth[48], rib[13];
    if (cloth[0].x == 0) {
        for (int i = 0; i < 25; i++) {                     // the dome, left to right
            float u = (1 - cosf(PI * i / 24)) / 2, v = 1 - u, b = 3 * v * v * u, c = 3 * v * u * u;
            cloth[i] = (dot_t){ -128 * v * v * v - 124 * b + 124 * c + 128 * u * u * u, -94 * (b + c) };
        }
        for (int i = 0; i < 23; i++) {                     // back along the edge, in four waves
            float u = (i % 6 + 1) / 6.0f;
            cloth[25 + i] = (dot_t){ 128 - 64 * (i / 6 + u), -13.5f * 4 * u * (1 - u) };
        }
        for (int i = 0; i < 13; i++) rib[i] = (dot_t){ -64 * cosf(PI * i / 12), -73 * sinf(PI * i / 12) };
    }
    draw_view(x, y - 58, open * 1.05f);
    draw_line(0, -82, 0, -70, 3, YELLOW, open);
    draw_solid(cloth, 48, 2.5f, YELLOW, open);
    draw_path(rib, 13, false, 1.25f, AMBER, open * 0.75f);
    draw_line(0, -73, 0, -1, 1.25f, AMBER, open * 0.75f);
    draw_view(0, 0, 1);
}
