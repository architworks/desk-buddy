#include "icons.h"
#include <math.h>

#define PI 3.14159265f

static const colour_t SUN = { 255, 197, 61 }, GREY = { 213, 222, 236 }, RAIN = { 85, 184, 255 },
                      WHITE = { 255, 255, 255 }, BLACK = { 0, 0, 0 };

static void place(float x, float y, float size) { draw_view(x, y, size); }
static void done(void) { draw_view(0, 0, 1); }

void icon_sun(float x, float y, float size, colour_t c, float strength)
{
    place(x, y, size);
    draw_circle(0, 0, 4.6f, c, strength);
    for (int i = 0; i < 8; i++) {
        float a = i * PI / 4, s = sinf(a), k = cosf(a);
        draw_line(k * 8.3f, s * 8.3f, k * 10.5f, s * 10.5f, 1, c, strength);
    }
    done();
}

void icon_moon(float x, float y, float size, colour_t c, float strength)
{
    // Out along a big circle, and back along a smaller one
    dot_t p[24];
    for (int i = 0; i < 12; i++) {
        float a = 0.38f + (4.57f - 0.38f) * i / 11, b = 4.05f + (0.90f - 4.05f) * i / 11;
        p[i] = (dot_t){ cosf(a) * 9, sinf(a) * 9 };
        p[12 + i] = (dot_t){ 4 + cosf(b) * 7.2f, -3.2f + sinf(b) * 7.2f };
    }
    place(x, y, size);
    draw_solid(p, 24, 0.2f, c, strength);
    done();
}

static void cloud(float x, float y, float size, colour_t c, float strength)
{
    // One outline, so that a see-through cloud has no darker parts where circles overlap
    dot_t p[24];
    int n = 0;
    for (int i = 0; i < 8; i++) {                       // right side, going up
        float a = PI / 2 - i * (PI * 0.92f) / 7;
        p[n++] = (dot_t){ x + (6.2f + cosf(a) * 4.6f) * size, y + (2.4f + sinf(a) * 4.6f) * size };
    }
    for (int i = 0; i < 9; i++) {                       // the top
        float a = -0.28f - i * (PI - 0.42f) / 8;
        p[n++] = (dot_t){ x + (0.2f + cosf(a) * 7) * size, y + (-0.2f + sinf(a) * 7) * size };
    }
    for (int i = 0; i < 7; i++) {                       // left side, going down
        float a = -PI * 0.6f - i * (PI * 0.9f) / 6;
        p[n++] = (dot_t){ x + (-5.5f + cosf(a) * 4.2f) * size, y + (2.8f + sinf(a) * 4.2f) * size };
    }
    draw_solid(p, n, 0, c, strength);
}

void icon_cloud(float x, float y, float size, colour_t c, float strength)
{
    place(x, y, size);
    cloud(0, 0, 1, c, strength);
    done();
}

void icon_bell(float x, float y, float size, colour_t c, float strength)
{
    static const dot_t BELL[] = {
        { -8, 5 }, { -6.9f, 3.2f }, { -6.4f, 1 }, { -6.3f, -2 }, { -5.5f, -5.1f }, { -3.2f, -7.4f }, { 0, -8.3f },
        { 3.2f, -7.4f }, { 5.5f, -5.1f }, { 6.3f, -2 }, { 6.4f, 1 }, { 6.9f, 3.2f }, { 8, 5 },
    };
    place(x, y, size);
    draw_path(BELL, 13, true, 1, c, strength);
    draw_line(-2, 9, 2, 9, 1, c, strength);
    done();
}

void icon_volume(float x, float y, float size, colour_t c, float strength)
{
    static const dot_t BOX[] = { { -10, -3.5f }, { -6.5f, -3.5f }, { -1.5f, -8 }, { -1.5f, 8 }, { -6.5f, 3.5f }, { -10, 3.5f } };
    place(x, y, size);
    draw_solid(BOX, 6, 1, c, strength);
    for (int wave = 0; wave < 2; wave++) {
        dot_t p[9];
        for (int i = 0; i < 9; i++) {
            float a = (i / 8.0f - 0.5f) * 1.6f, r = wave ? 10.5f : 5.6f;
            p[i] = (dot_t){ -1 + cosf(a) * r, sinf(a) * r };
        }
        draw_path(p, 9, false, 1, c, strength);
    }
    done();
}

void icon_mic(float x, float y, float size, colour_t c, float strength)
{
    dot_t body[18], stand[13];
    for (int i = 0; i < 9; i++) {
        float a = PI * i / 8;
        body[i] = (dot_t){ -cosf(a) * 3.5f, -6.5f - sinf(a) * 3.5f };
        body[9 + i] = (dot_t){ cosf(a) * 3.5f, -1 + sinf(a) * 3.5f };
    }
    for (int i = 0; i < 13; i++) stand[i] = (dot_t){ -cosf(PI * i / 12) * 7.5f, -1.5f + sinf(PI * i / 12) * 7.5f };
    place(x, y, size);
    draw_path(body, 18, true, 1, c, strength);
    draw_path(stand, 13, false, 1, c, strength);
    draw_line(0, 6, 0, 10, 1, c, strength);
    done();
}

void icon_mic_off(float x, float y, float size, colour_t c, float strength)
{
    icon_mic(x, y, size, c, strength);
    place(x, y, size);
    draw_line(-9, -9, 9, 10, 1, c, strength);
    done();
}

void icon_words(float x, float y, float size, colour_t c, float strength)
{
    static const dot_t BUBBLE[] = { { -10, -8.5f }, { 10, -8.5f }, { 10, 5 }, { 0, 5 }, { -5, 9.5f }, { -5, 5 }, { -10, 5 } };
    place(x, y, size);
    draw_path(BUBBLE, 7, true, 1, c, strength);
    draw_line(-5, -3.5f, 5, -3.5f, 1, c, strength);
    draw_line(-5, 0.5f, 2, 0.5f, 1, c, strength);
    done();
}

void icon_cross(float x, float y, float size, colour_t c, float strength)
{
    static const dot_t A[] = { { -6, -6 }, { 6, 6 } }, B[] = { { 6, -6 }, { -6, 6 } };
    place(x, y, size);
    draw_path(A, 2, false, 1, c, strength);
    draw_path(B, 2, false, 1, c, strength);
    done();
}

void icon_play(float x, float y, float size, colour_t c, float strength)
{
    static const dot_t P[] = { { -4, -7 }, { 7, 0 }, { -4, 7 } };
    place(x, y, size);
    draw_solid(P, 3, 1, c, strength);
    done();
}

void icon_pause(float x, float y, float size, colour_t c, float strength)
{
    place(x, y, size);
    draw_line(-4, -6, -4, 6, 2, c, strength);
    draw_line(4, -6, 4, 6, 2, c, strength);
    done();
}

static void drops(int kind, float strength)             // 0 = rain, 1 = snow, 2 = lightning
{
    if (kind == 2) {
        static const dot_t BOLT[] = { { 1.5f, 4 }, { -2.5f, 8 }, { 1.5f, 8 }, { -1, 12 } };
        draw_path(BOLT, 4, false, 1.1f, SUN, strength);
        return;
    }
    for (int i = 0; i < 3; i++) {
        float x = -4 + i * 5;
        if (kind) draw_circle(x - 0.5f, 8.5f + (i % 2) * 2, 1.3f, WHITE, strength);
        else draw_line(x, 7, x - 1.3f, 10.5f, 1, RAIN, strength);
    }
}

void icon_sky(sky_t sky, bool daylight, float x, float y, float size, float strength)
{
    if (sky == SKY_CLEAR) {
        if (daylight) icon_sun(x, y, size, SUN, strength);
        else icon_moon(x, y, size * 0.9f, GREY, strength);
        return;
    }
    if (sky == SKY_CLOUDY) { icon_cloud(x, y - size, size, GREY, strength); return; }
    if (sky == SKY_PARTLY_CLOUDY) {
        if (daylight) icon_sun(x + 4 * size, y - 4 * size, size * 0.85f, SUN, strength);
        else icon_moon(x + 5 * size, y - 5 * size, size * 0.7f, GREY, strength);
        place(x - 1.5f * size, y + 2 * size, size);
        cloud(0, 0, 1.0f, BLACK, strength);             // a dark edge, so the cloud stands out
        cloud(0, 0.4f, 0.86f, GREY, strength);
        done();
        return;
    }
    place(x, y, size);
    cloud(0, -3, 0.9f, GREY, strength);
    if (sky == SKY_FOG) {
        draw_line(-7, 7, 5, 7, 1, GREY, strength);
        draw_line(-4, 10.5f, 8, 10.5f, 1, GREY, strength);
    } else {
        drops(sky == SKY_SNOW ? 1 : sky == SKY_STORM ? 2 : 0, strength);
    }
    done();
}
