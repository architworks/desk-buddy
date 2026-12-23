#include "controls.h"
#include <string.h>
#include "draw.h"
#include "icons.h"
#include "screen.h"
#include "settings.h"
#include "state.h"
#include "text.h"

static const colour_t INK = { 244, 246, 251 }, DARK = { 21, 23, 28 }, SUN = { 255, 197, 61 }, BROWN = { 42, 28, 0 };

#define LEFT_EDGE 24
#define WIDTH 432
#define TALL 56
#define VOLUME_Y 66
#define LIGHT_Y 134
#define BUTTONS_Y 206

static void slider(float y, int percent, void (*icon)(float, float, float, colour_t, float), const char *name, float seen)
{
    float full = TALL + (WIDTH - TALL) * percent / 100.0f;     // never narrower than it is tall
    draw_box(LEFT_EDGE, y, WIDTH, TALL, 18, INK, 0.12f * seen);
    draw_box(LEFT_EDGE, y, full, TALL, 18, INK, 0.94f * seen);
    icon(54, y + 28, 1, DARK, seen);
    float x = 84;
    for (; *name; name++) {                                    // dark on the full part, light on the rest
        char one[2] = { *name, 0 };
        float width = text_width(one, PX18);
        text_draw(one, x, y + 34, PX18, LEFT, x + width / 2 < LEFT_EDGE + full ? DARK : INK, seen);
        x += width;
    }
}

static void button(float x, bool on, void (*icon)(float, float, float, colour_t, float), const char *name, float seen)
{
    draw_box(x, BUTTONS_Y, 210, 72, 18, on ? SUN : INK, (on ? 1 : 0.12f) * seen);
    icon(x + 36, BUTTONS_Y + 36, 1.1f, on ? BROWN : INK, seen);
    text_draw(name, x + 64, BUTTONS_Y + 42, PX18, LEFT, on ? BROWN : INK, seen);
}

void controls_draw(float seen)
{
    text_draw("Controls", LEFT_EDGE, 44, PX27, LEFT, INK, seen);
    slider(VOLUME_Y, settings.volume, icon_volume, "Volume", seen);
    slider(LIGHT_Y, settings.brightness, icon_sun, "Brightness", seen);
    button(24, settings.mic_off, settings.mic_off ? icon_mic_off : icon_mic, settings.mic_off ? "Mic is off" : "Mic is on", seen);
    button(246, settings.words_only, settings.words_only ? icon_words : icon_volume,
           settings.words_only ? "Words only" : "Voice is on", seen);
    draw_box(216, 300, 48, 5, 2.5f, INK, 0.35f * seen);
}

static bool inside(const touch_t *t, int left, int top, int width, int height)
{
    return t->x >= left && t->x < left + width && t->y >= top && t->y < top + height;
}

bool controls_touch(const touch_t *t)
{
    static bool sliding;
    bool volume = inside(t, 0, VOLUME_Y - 4, 480, TALL + 8), light = inside(t, 0, LIGHT_Y - 4, 480, TALL + 8);
    if (t->down && (volume || light)) {
        int percent = (t->now_x - LEFT_EDGE - TALL / 2) * 100 / (WIDTH - TALL);
        percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        if (volume) settings.volume = percent;
        else screen_brightness(settings.brightness = percent < 10 ? 10 : percent);
        sliding = true;
        return false;
    }
    if (sliding) {                                             // the finger left: now it's worth saving
        sliding = false;
        state_post(NOTE_SETTINGS, 0);
        return false;
    }
    if (t->gesture == SWIPE_UP) return true;
    if (t->gesture != TAP) return false;
    if (inside(t, 380, 0, 100, 60)) return true;
    if (inside(t, 20, BUTTONS_Y - 6, 218, 84)) settings.mic_off = !settings.mic_off;
    else if (inside(t, 242, BUTTONS_Y - 6, 218, 84)) settings.words_only = !settings.words_only;
    else return false;
    state_post(NOTE_SETTINGS, 0);
    return false;
}
