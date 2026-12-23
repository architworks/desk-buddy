#include "ui.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "draw.h"
#include "ears.h"
#include "face.h"
#include "icons.h"
#include "show.h"
#include "speaker.h"
#include "text.h"

#define PI 3.14159265f

static const colour_t INK   = { 244, 246, 251 };
static const colour_t SUN   = { 255, 197, 61 };
static const colour_t NIGHT = { 159, 178, 207 };
#define FAINT 0.62f              // labels are the same colour, but quieter

static float limit(float v, float low, float high) { return fminf(fmaxf(v, low), high); }

// ---- What to show. Other tasks change this while we draw, so take turns ----

typedef enum { NO_CARD, WEATHER_CARD, TIMER_CARD } card_t;

typedef struct {
    scene_t scene;
    mood_t mood;
    char notice[64], title[56], page[160];
    timers_view_t timers;
    weather_t weather;
    bool wifi;
    card_t card;
    weather_card_t weather_card;
    int timer_card;
} picture_t;

static picture_t wanted = { .timers = { .seconds = -1 }, .mood = MOOD_IDLE };
static SemaphoreHandle_t lock;

#define SAID 1600                // letters in the longest answer we can show
EXT_RAM_BSS_ATTR static char said[SAID];       // the sentences, with \n in between
static int said_version;

#define CHANGE(what) do { xSemaphoreTake(lock, portMAX_DELAY); what; xSemaphoreGive(lock); } while (0)

void show_scene(scene_t scene, mood_t mood) { CHANGE(wanted.scene = scene; wanted.mood = mood); }
void show_notice(const char *text)          { CHANGE(text_plain(text, wanted.notice, sizeof(wanted.notice))); }
void show_ringing(const char *title)        { CHANGE(text_plain(title, wanted.title, sizeof(wanted.title))); }
void show_page(const char *text)            { CHANGE(strlcpy(wanted.page, text, sizeof(wanted.page))); }
void show_timers(const timers_view_t *t)    { CHANGE(wanted.timers = *t); }
void show_weather(const weather_t *w, bool wifi) { CHANGE(wanted.weather = *w; wanted.wifi = wifi); }
void show_weather_card(const weather_card_t *c)  { CHANGE(wanted.card = WEATHER_CARD; wanted.weather_card = *c); }
void show_timer_card(int seconds)           { CHANGE(wanted.card = TIMER_CARD; wanted.timer_card = seconds); }
void show_no_card(void)                     { CHANGE(wanted.card = NO_CARD); }

void show_said(const char *sentence)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!sentence) {
        said[0] = 0;
    } else {
        size_t used = strlen(said);
        text_plain(sentence, said + used, SAID - 1 - used);
        for (char *c = said + used; *c; c++) if (*c == '\n') *c = ' ';
        if (said[used]) strcat(said, "\n");
    }
    said_version++;
    xSemaphoreGive(lock);
}

// ---- Things that move or fade ------------------------------------------

typedef struct { float now, speed; } spring_t;

static void pull(spring_t *s, float to, float dt)
{
    s->speed += ((to - s->now) * 170 - s->speed * 24) * dt;
    s->now += s->speed * dt;
}

static spring_t face_x = { 240 }, face_y = { 112 }, face_size = { 1.3f };

// How visible each part is: 0 = gone, 1 = there
static float home_seen, night_seen, bars_seen, words_seen, card_seen, ring_seen, notice_seen;

static void fade(float *seen, bool on, float dt)
{
    *seen = limit(*seen + (on ? dt : -dt) / 0.2f, 0, 1);
}

static float t;                  // seconds, for things that repeat

// ---- Home --------------------------------------------------------------

static struct tm now_tm;
static bool clock_set;

static void clock_text(char *to, size_t size, const struct tm *at)
{
    snprintf(to, size, "%d:%02d", at->tm_hour % 12 ? at->tm_hour % 12 : 12, at->tm_min);
}

static void countdown_text(char *to, size_t size, int s)
{
    if (s >= 3600) snprintf(to, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(to, size, "%d:%02d", s / 60, s % 60);
}

// "Thu 2 Jan". strftime can't leave out the space or zero in front of the 2.
static void date_text(char *to, size_t size, const struct tm *at)
{
    char day[8], month[8];
    strftime(day, sizeof(day), "%a", at);
    strftime(month, sizeof(month), "%b", at);
    snprintf(to, size, "%s %d %s", day, at->tm_mday, month);
}

// "Today", "Tomorrow", "Friday" or "Thu 2 Jan"
static void day_text(char *to, size_t size, const struct tm *at)
{
    struct tm today = now_tm, day = *at;
    today.tm_hour = day.tm_hour = 12;              // noon to noon, so a clock change doesn't matter
    today.tm_min = day.tm_min = today.tm_sec = day.tm_sec = 0;
    int ahead = lroundf(difftime(mktime(&day), mktime(&today)) / 86400);
    if (ahead <= 0) snprintf(to, size, "Today");
    else if (ahead == 1) snprintf(to, size, "Tomorrow");
    else if (ahead < 7) strftime(to, size, "%A", at);
    else date_text(to, size, at);
}

static const char *sky_word(sky_t sky)             // at most about 75 pixels wide
{
    static const char *WORDS[] = { "Clear", "Fair", "Cloudy", "Fog", "Drizzle", "Rain", "Snow", "Storm" };
    return WORDS[sky];
}

// Has weather that is worth showing, and how old is it in hours?
static bool have_weather(const picture_t *p, int *hours_old)
{
    *hours_old = clock_set ? (time(NULL) - p->weather.updated) / 3600 : 0;
    return p->weather.updated && p->weather.temp != UNKNOWN && *hours_old < 24;
}

static void draw_home(const picture_t *p, float seen)
{
    char text[48];
    if (clock_set) {
        clock_text(text, sizeof(text), &now_tm);
        text_draw(text, 22, 284, PX60, LEFT, INK, seen);
        date_text(text, sizeof(text), &now_tm);
        text_draw(text, 25, 307, PX18, LEFT, INK, seen * FAINT);
    } else {
        text_draw("--:--", 22, 284, PX60, LEFT, INK, seen * 0.4f);
        text_draw("Setting the clock", 25, 307, PX18, LEFT, INK, seen * FAINT);
    }

    bool timing = p->timers.seconds >= 0;
    float x = timing ? 202 : 236;
    int old;
    if (have_weather(p, &old)) {
        float k = old >= 1 ? seen * 0.7f : seen;
        icon_sky(p->weather.sky, p->weather.daylight, x + 12, 274, 1.15f, k);
        snprintf(text, sizeof(text), "%d" DEGREE, p->weather.temp);
        text_draw(text, x + 34, 276, PX27, LEFT, INK, k);
        if (!p->wifi) snprintf(text, sizeof(text), "Offline");
        else if (old >= 1) snprintf(text, sizeof(text), "%d h ago", old);
        else snprintf(text, sizeof(text), "%s", sky_word(p->weather.sky));
        text_draw(text, x + 34, 300, PX18, LEFT, INK, seen * FAINT);
    } else {
        icon_cloud(x + 12, 272, 1.05f, INK, seen * 0.4f);
        text_draw("--" DEGREE, x + 34, 276, PX27, LEFT, INK, seen * FAINT);
        text_draw(p->wifi ? "No data" : "Offline", x + 34, 300, PX18, LEFT, INK, seen * FAINT);
    }

    if (timing) {
        countdown_text(text, sizeof(text), p->timers.seconds);
        text_draw(text, 322, 276, PX27, LEFT, SUN, seen);
        text_plain(p->timers.stopwatch ? "Stopwatch" : p->timers.label[0] ? p->timers.label : "Timer", text, sizeof(text));
        text[0] = toupper((unsigned char)text[0]);
        while (text_width(text, PX18) > 150 && strlen(text) > 4) strcpy(text + strlen(text) - 4, "...");
        text_draw(text, 322, 300, PX18, LEFT, INK, seen * FAINT);
        return;
    }
    icon_bell(360, 274, 1.05f, INK, p->timers.alarm ? seen : seen * 0.4f);
    if (p->timers.alarm) {
        struct tm at;
        localtime_r(&p->timers.alarm, &at);
        clock_text(text, sizeof(text), &at);
        text_draw(text, 382, 276, PX27, LEFT, INK, seen);
        day_text(text, sizeof(text), &at);
        text_draw(text, 382, 300, PX18, LEFT, INK, seen * FAINT);
    } else {
        text_draw("Off", 382, 276, PX27, LEFT, INK, seen);
        text_draw("No alarm", 382, 300, PX18, LEFT, INK, seen * FAINT);
    }
}

static void draw_night(const picture_t *p, float seen)
{
    char text[16];
    clock_text(text, sizeof(text), &now_tm);
    text_draw(text, 456, 192, PX80, RIGHT, NIGHT, seen);
    if (!p->timers.alarm) return;
    struct tm at;
    localtime_r(&p->timers.alarm, &at);
    clock_text(text, sizeof(text), &at);
    text_draw(text, 456, 227, PX18, RIGHT, NIGHT, seen * 0.8f);
    icon_bell(456 - text_width(text, PX18) - 18, 221, 0.75f, NIGHT, seen * 0.8f);
}

// ---- Listening ---------------------------------------------------------

static void draw_bars(bool follow_up, float seen, float dt)
{
    static float loud;
    float to = ears_loudness();
    loud += (to - loud) * fminf(dt * (to > loud ? 25 : 8), 1);
    float tall = follow_up ? 0.45f : 1;
    for (int i = 0; i < 7; i++) {
        float shape = 0.4f + 0.6f * sinf((i + 1) / 8.0f * PI);              // tallest in the middle
        float wave = fabsf(sinf(t * (5 + i * 0.7f) + i * 1.9f));
        float h = 3 + 20 * tall * shape * (0.12f + 0.88f * loud) * (0.35f + 0.65f * wave);
        draw_line(240 + (i - 3) * 13, 268 - h, 240 + (i - 3) * 13, 268 + h, 2.6f, face_eye_colour(),
                  follow_up ? seen * 0.7f : seen);
    }
}

// ---- His words, lighting up as he says them ----------------------------

#define ROOM 432                 // pixels in a line
#define PAGES 40
#define PACE 15.0f               // letters a second, until we know better

typedef struct { short start[2], length[2]; short end; } page_t;   // one or two lines. All are places in `script`.
EXT_RAM_BSS_ATTR static char script[SAID];
EXT_RAM_BSS_ATTR static page_t pages[PAGES];
static int page_count, script_version = -1;
static float spoken;             // how many letters he has said
static float page_age;
static int page_now;

// How many letters fit on one line, stopping between words?
static int fitting(const char *text, int length)
{
    int fits = 0;
    for (int i = 1; i <= length; i++) {
        if (i < length && text[i] != ' ') continue;
        if (text_width_of(text, i, PX27) > ROOM) break;
        fits = i;
    }
    return fits ? fits : length < 24 ? length : 24;        // one enormous word
}

static void make_pages(void)
{
    page_count = 0;
    int at = 0;
    while (script[at] && page_count < PAGES) {
        int end = at + strcspn(script + at, "\n");         // each sentence starts a new page
        while (at < end && page_count < PAGES) {
            page_t *p = &pages[page_count++];
            int first = fitting(script + at, end - at), rest = at + first;
            while (rest < end && script[rest] == ' ') rest++;
            int second = rest < end ? fitting(script + rest, end - rest) : 0;

            if (second && rest + second < end) {
                // It goes on on the next page. Better to turn the page at a comma, if there's one on this line.
                for (int i = second; i > 8; i--)
                    if (strchr(",;:-", script[rest + i - 1])) { second = i; break; }
            } else if (second && second < first / 2) {
                // Two lines of about the same length look better than a long and a short one
                int half = (end - at) / 2, best = first;
                for (int i = 1; i < first; i++)
                    if (script[at + i] == ' ' && i >= half && text_width_of(script + at + i + 1, end - at - i - 1, PX27) <= ROOM) {
                        best = i;
                        break;
                    }
                first = best;
                rest = at + first;
                while (script[rest] == ' ') rest++;
                second = end - rest;
            }
            *p = (page_t){ { at, rest }, { first, second }, second ? rest + second : at + first };
            at = p->end;
            while (at < end && script[at] == ' ') at++;
        }
        at = end + (script[end] == '\n');
    }
}

// Nobody tells us when each word is spoken. But we know how much sound has been
// played, and people say about the same number of letters every second.
static void follow_the_voice(float dt)
{
    static float played;
    float now = speaker_played(), step = now - played;
    played = now;
    if (step < 0 || step > 1) step = 0;                    // a new answer started
    float left = strlen(script) - spoken;
    float pace = PACE;
    // Once all the sound is here, we know exactly how long the rest will take
    if (speaker_has_all()) pace = limit(left / fmaxf(speaker_waiting() + 0.05f, 0.05f), 8, 40);
    spoken = fminf(spoken + step * pace, strlen(script));

    int page = 0;
    while (page < page_count - 1 && spoken >= pages[page].end) page++;
    page_age = page == page_now ? page_age + dt : 0;
    page_now = page;
}

static void draw_words(float seen)
{
    if (!page_count) return;
    const page_t *p = &pages[page_now];
    seen *= limit(page_age * 6, 0, 1);
    int lines = p->length[1] ? 2 : 1;
    for (int line = 0; line < lines; line++) {
        const char *text = script + p->start[line];
        int length = p->length[line];
        float x = 240 - text_width_of(text, length, PX27) / 2, y = lines == 2 ? 250 + line * 36 : 268;
        for (int i = 0; i < length; ) {
            char word[64];
            int n = 0;
            while (i + n < length && text[i + n] != ' ' && n < 62) { word[n] = text[i + n]; n++; }
            while (i + n < length && text[i + n] == ' ' && n < 62) { word[n] = ' '; n++; }
            word[n] = 0;
            float lit = limit((spoken - (p->start[line] + i)) / 4 + 0.6f, 0, 1);
            text_draw(word, x, y, PX27, LEFT, INK, seen * (0.36f + 0.64f * lit));
            x += text_width(word, PX27);
            i += n;
        }
    }
}

// ---- Beside him, and ringing -------------------------------------------

static void draw_card(const picture_t *p, card_t card, float seen)
{
    char text[24];
    float x = (1 - seen) * 30;                             // slides in a little
    if (card == WEATHER_CARD) {
        const weather_card_t *w = &p->weather_card;
        icon_sky(w->sky, w->daylight, 286 + x, 104, 3.2f, seen);
        if (w->temp != UNKNOWN) {
            snprintf(text, sizeof(text), "%d" DEGREE, w->temp);
            text_draw(text, 336 + x, 130, PX80, LEFT, INK, seen);
        }
        if (w->low != UNKNOWN) {
            snprintf(text, sizeof(text), "Low %d" DEGREE, w->low);
            text_draw(text, 256 + x, 176, PX18, LEFT, INK, seen * FAINT);
        }
        if (w->rain != UNKNOWN) {
            snprintf(text, sizeof(text), "Rain %d%%", w->rain);
            text_draw(text, 342 + x, 176, PX18, LEFT, INK, seen * FAINT);
        }
    } else if (card == TIMER_CARD) {
        draw_ring(350 + x, 104, 66, 3, SUN, seen);
        countdown_text(text, sizeof(text), p->timer_card);
        text_draw(text, 350 + x, 118, strlen(text) > 5 ? PX27 : PX40, CENTRE, INK, seen);
    }
}

static void draw_ringing(const picture_t *p, float seen)
{
    size_e size = text_width(p->title, PX40) < 450 ? PX40 : PX27;
    text_draw(p->title, 240, 206, size, CENTRE, INK, seen);
    text_draw("Press the button to stop", 240, 262, PX18, CENTRE, INK, seen * FAINT);
}

static void draw_notice(const char *text, float seen)
{
    const char *second = strchr(text, '\n');
    char line[64];
    strlcpy(line, text, sizeof(line));
    if (second) line[second - text] = 0;
    text_draw(line, 240, second ? 250 : 268, PX27, CENTRE, INK, seen);
    if (second) text_draw(second + 1, 240, 286, PX27, CENTRE, INK, seen);
}

static void draw_page(const char *text)
{
    for (int y = 32; ; y += 36) {
        char line[64];
        size_t length = strcspn(text, "\n");
        strlcpy(line, text, length + 1 < sizeof(line) ? length + 1 : sizeof(line));
        text_draw(line, 240, y, PX27, CENTRE, INK, 1);
        if (!text[length]) return;
        text += length + 1;
    }
}

// ------------------------------------------------------------------------

void ui_init(void)
{
    lock = xSemaphoreCreateMutex();
    face_init();
}

void ui_frame(float dt)
{
    static picture_t p;
    xSemaphoreTake(lock, portMAX_DELAY);
    p = wanted;
    if (script_version != said_version) {
        script_version = said_version;
        strcpy(script, said);
        make_pages();
        if (!script[0]) spoken = page_age = page_now = 0;
    }
    xSemaphoreGive(lock);

    if (p.page[0]) {
        draw_begin();
        draw_page(p.page);
        draw_end();
        return;
    }

    t += dt;
    if (t > 3600) t -= 3600;
    time_t now = time(NULL);
    clock_set = now > 1700000000;                          // otherwise it says 1970
    localtime_r(&now, &now_tm);
    int minute = now_tm.tm_hour * 60 + now_tm.tm_min;

    // 1. What kind of moment is it?
    static float awake;                                    // seconds he stays up after a conversation at night
    if (p.scene != SCENE_HOME) awake = 6;
    else awake = fmaxf(awake - dt, 0);
    bool night = clock_set && (minute >= 22 * 60 || minute < p.weather.sunrise - 14);
    bool asleep = p.scene == SCENE_HOME && night && awake <= 0;

    mood_t mood = p.mood;
    if (p.scene == SCENE_HOME) mood = asleep ? MOOD_ASLEEP : night ? MOOD_SLEEPY : MOOD_IDLE;
    static mood_t mood_now = MOOD_IDLE;
    if (mood != mood_now) face_set_mood(mood_now = mood);

    // 2. Where does everything go?
    bool speaking = p.scene == SCENE_SPEAKING, card = speaking && p.card != NO_CARD;
    float x = 240, y = 112, size = 1.3f;
    switch (p.scene) {
    case SCENE_HOME:
        if (asleep) { x = 122; y = 176; size = 0.95f; }
        break;
    case SCENE_LISTENING: case SCENE_FOLLOW_UP: case SCENE_THINKING:
        y = 122; size = 1.4f;
        break;
    case SCENE_SPEAKING: case SCENE_NOTICE:
        y = 104; size = 1.12f;
        if (card) { x = 116; size = 0.86f; }
        break;
    case SCENE_RINGING:
        y = 88; size = 1;
        break;
    }
    for (int i = 0; i < 4; i++) {                          // small steps keep the springs steady
        pull(&face_x, x, dt / 4);
        pull(&face_y, y, dt / 4);
        pull(&face_size, size, dt / 4);
    }
    fade(&home_seen, p.scene == SCENE_HOME && !asleep, dt);
    fade(&night_seen, asleep, dt);
    fade(&bars_seen, p.scene == SCENE_LISTENING || p.scene == SCENE_FOLLOW_UP, dt);
    fade(&words_seen, speaking, dt);
    fade(&card_seen, card, dt);
    fade(&ring_seen, p.scene == SCENE_RINGING, dt);
    fade(&notice_seen, p.scene == SCENE_NOTICE, dt);
    static card_t last_card;                               // still needed while it fades out
    static bool follow_up;
    if (card) last_card = p.card;
    if (bars_seen > 0 && p.scene != SCENE_THINKING) follow_up = p.scene == SCENE_FOLLOW_UP;

    face_talk(speaker_loudness(), dt);
    for (int i = 0; i < 2; i++) face_update(dt / 2);       // its springs want small steps too
    follow_the_voice(dt);

    // 3. Draw it, from back to front
    draw_begin();
    draw_view(0, 0, 1);
    if (home_seen > 0) draw_home(&p, home_seen);
    if (night_seen > 0) draw_night(&p, night_seen);
    if (card_seen > 0) draw_card(&p, last_card, card_seen);
    if (bars_seen > 0) draw_bars(follow_up, bars_seen, dt);
    if (words_seen > 0) draw_words(words_seen);
    if (notice_seen > 0) draw_notice(p.notice, notice_seen);

    draw_dim(1 - night_seen * 0.38f);
    draw_view_turned(face_x.now, face_y.now, FACE_SIZE / 2, 106, face_size.now, 0);
    face_draw();
    draw_view(0, 0, 1);
    draw_dim(1);

    if (ring_seen > 0) draw_ringing(&p, ring_seen);
    draw_end();                                            // waits here while the last picture goes out
}
