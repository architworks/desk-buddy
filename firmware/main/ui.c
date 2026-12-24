#include "ui.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "acts.h"
#include "controls.h"
#include "draw.h"
#include "ears.h"
#include "face.h"
#include "icons.h"
#include "show.h"
#include "sky.h"
#include "settings.h"
#include "speaker.h"
#include "state.h"
#include "text.h"

#define PI 3.14159265f

static const colour_t BLACK = { 0, 0, 0 };
static const colour_t INK   = { 244, 246, 251 };
static const colour_t SUN   = { 255, 197, 61 };
static const colour_t NIGHT = { 159, 178, 207 };
static const colour_t ROSE  = { 255, 143, 168 };
static const colour_t BROWN = { 42, 28, 0 };         // words on yellow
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
    int timer_card;              // for how many seconds it was set
    time_t timer_card_end;
    page_id_t open;
} picture_t;

static picture_t wanted = { .timers = { .seconds = -1 }, .mood = MOOD_IDLE };
static SemaphoreHandle_t lock;

#define SAID 1600                // letters in the longest answer we can show
EXT_RAM_BSS_ATTR static char said[SAID];
static int said_version;
static volatile bool sent_to_sleep;

#define CHANGE(what) do { xSemaphoreTake(lock, portMAX_DELAY); what; xSemaphoreGive(lock); } while (0)

void show_scene(scene_t scene, mood_t mood) { CHANGE(wanted.scene = scene; wanted.mood = mood); }
void show_notice(const char *text)          { CHANGE(text_plain(text, wanted.notice, sizeof(wanted.notice))); }
void show_ringing(const char *title)        { CHANGE(text_plain(title, wanted.title, sizeof(wanted.title))); }
void show_page(const char *text)            { CHANGE(strlcpy(wanted.page, text, sizeof(wanted.page))); }
void show_timers(const timers_view_t *t)    { CHANGE(wanted.timers = *t); }
void show_weather(const weather_t *w, bool wifi) { CHANGE(wanted.weather = *w; wanted.wifi = wifi); }
void show_weather_card(const weather_card_t *c)  { CHANGE(wanted.card = WEATHER_CARD; wanted.weather_card = *c); }
void show_timer_card(int seconds)           { CHANGE(wanted.card = TIMER_CARD; wanted.timer_card = seconds; wanted.timer_card_end = time(NULL) + seconds); }
void show_open(page_id_t page)              { CHANGE(wanted.open = page); }
void show_no_card(void)                     { CHANGE(wanted.card = NO_CARD); }

void show_nap(void) { sent_to_sleep = true; }

void show_said(const char *words)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (words) {
        size_t used = strlen(said);
        text_plain(words, said + used, SAID - used);
        for (char *c = said + used; *c; c++) if (*c == '\n') *c = ' ';
    } else {
        said[0] = 0;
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

static spring_t face_x = { 240, 0 }, face_y = { 112, 0 }, face_size = { 1.3f, 0 };

// How visible each part is: 0 = gone, 1 = there
static float rain_seen, umbrella_open;
static float home_seen, night_seen, bars_seen, words_seen, card_seen, ring_seen, notice_seen, page_seen, controls_seen, corner_seen;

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

static time_t next_alarm(const picture_t *p)       // 0 = none
{
    for (int i = 0; i < p->timers.alarm_count; i++)
        if (p->timers.alarms[i].on) return p->timers.alarms[i].at;
    return 0;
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

    float x = 236;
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

    if (settings.mic_off) icon_mic_off(30, p->timers.seconds >= 0 ? 100 : 28, 0.95f, ROSE, seen);
    time_t next = next_alarm(p);
    icon_bell(360, 274, 1.05f, INK, next ? seen : seen * 0.4f);
    if (next) {
        struct tm at;
        localtime_r(&next, &at);
        clock_text(text, sizeof(text), &at);
        text_draw(text, 382, 276, PX27, LEFT, INK, seen);
        day_text(text, sizeof(text), &at);
        text_draw(text, 382, 300, PX18, LEFT, INK, seen * FAINT);
    } else {
        text_draw("Off", 382, 276, PX27, LEFT, INK, seen);
        text_draw("No alarm", 382, 300, PX18, LEFT, INK, seen * FAINT);
    }
}

// The timer has one place, on every screen that isn't a page: the top left corner
static float cross_x(const timers_view_t *v) { return v->seconds >= 3600 ? 152 : 122; }

// A new timer starts as a big ring while he says so. Then it shrinks into its corner.
static float grown = 1;          // 0 = the big ring, 1 = the small time
static float ring_in;            // how far the ring has slid in

static float between(float from, float to, float part) { return from + (to - from) * part; }

static void draw_new_timer(const picture_t *p, const timers_view_t *v, float seen)
{
    int left = limit(p->timer_card_end - time(NULL), 0, p->timer_card);
    char big[16], small[16];
    countdown_text(big, sizeof(big), left);
    countdown_text(small, sizeof(small), v->seconds);
    bool hours = strlen(big) > 5;

    float m = 1 - powf(1 - grown, 3);                      // starts fast, ends softly
    float x = between(130, 22 + text_width(small, PX27) / 2, m) - (1 - ring_in) * 30;
    float y = between(104, 31, m), radius = between(66, 34, m), pen = between(3, 1.5f, m);
    float ring = seen * limit((1 - m) * 2, 0, 1);
    draw_ring(x, y, radius, pen, INK, ring * 0.12f);
    draw_arc(x, y, radius, pen, p->timer_card > 0 ? (float)left / p->timer_card : 1, SUN, ring);

    // The letters come in fixed sizes, so one size fades into the other on the way
    float swap = limit((m - 0.3f) / 0.4f, 0, 1), line = between(hours ? 113 : 118, 40, m);
    colour_t c = { between(INK.r, SUN.r, m), between(INK.g, SUN.g, m), between(INK.b, SUN.b, m) };
    if (swap < 1) text_draw(big, x, line, hours ? PX27 : PX40, CENTRE, c, seen * (1 - swap));
    if (swap > 0) text_draw(small, x, line, PX27, CENTRE, c, seen * swap);
}

static void draw_timer(const picture_t *p, const timers_view_t *v, float seen, float cross)
{
    char text[48];
    if (grown < 1) {
        draw_new_timer(p, v, fminf(seen, ring_in));
        seen *= limit((grown - 0.7f) / 0.3f, 0, 1);        // the name comes last
        if (seen <= 0) return;
    } else {
        countdown_text(text, sizeof(text), v->seconds);
        text_draw(text, 22, 40, PX27, LEFT, SUN, seen);
    }
    text_plain(v->stopwatch ? "Stopwatch" : v->label[0] ? v->label : "Timer", text, sizeof(text));
    text[0] = toupper((unsigned char)text[0]);
    while (text_width(text, PX18) > 96 && strlen(text) > 4) strcpy(text + strlen(text) - 4, "...");
    text_draw(text, 22, 63, PX18, LEFT, INK, seen * FAINT);
    if (cross > 0 && !v->stopwatch) {
        draw_box(cross_x(v) - 20, 14, 40, 40, 19.9f, INK, seen * cross * 0.12f);
        icon_cross(cross_x(v), 34, 0.8f, INK, seen * cross);
    }
}

static void draw_night(const picture_t *p, float seen)
{
    char text[16];
    clock_text(text, sizeof(text), &now_tm);
    text_draw(text, 456, 192, PX80, RIGHT, NIGHT, seen);
    time_t next = next_alarm(p);
    if (!next) return;
    struct tm at;
    localtime_r(&next, &at);
    clock_text(text, sizeof(text), &at);
    text_draw(text, 456, 227, PX18, RIGHT, NIGHT, seen * 0.8f);
    icon_bell(456 - text_width(text, PX18) - 18, 221, 0.75f, NIGHT, seen * 0.8f);
}

// ---- The sky behind it all ---------------------------------------------

#define UNDER_UMBRELLA 160       // how low his eyes are then
#define AROUND 40                // minutes before and after sunrise and sunset

static bool umbrella_painted;

static bool is_wet(const picture_t *p)
{
    int old;
    return have_weather(p, &old) && old < 2 &&
           (p->weather.sky == SKY_DRIZZLE || p->weather.sky == SKY_RAIN || p->weather.sky == SKY_STORM);
}

// Painting a whole sky takes a moment, and so does sending it. So it's painted
// once a minute, and it fades in steps.
static void update_sky(const picture_t *p, int minute, bool on, bool wet, bool talking, float dt)
{
    static float light, wetness;
    static int painted_minute = -1, painted_step = 0, painted_wet = -1;
    // Once the umbrella is open it stands still, so it can be part of the picture behind him
    bool umbrella = umbrella_open >= 1 && fabsf(face_y.now - UNDER_UMBRELLA) < 0.4f && fabsf(face_x.now - 240) < 0.4f;
    float to = !on ? 0 : talking ? 0.38f : 1;              // darker behind words, so they stay readable
    float step = dt * 2;
    light += limit(to - light, -step, step);
    if (light == 0) wetness = wet;                         // nobody sees it change
    else wetness += limit((wet ? 1 : 0) - wetness, -dt / 2, dt / 2);

    int steps = ceilf(light * 6), wet_steps = roundf(wetness * 4);
    if (steps == 0) {
        if (painted_step) draw_backdrop_show(false);
        painted_step = 0;
        umbrella_painted = false;
        return;
    }
    if (light == to) steps |= 0x100;                       // the last step is exact
    if (umbrella) steps |= 0x200;
    if (steps == painted_step && minute == painted_minute && wet_steps == painted_wet) return;
    sky_paint(minute / 60.0f, p->weather.sunrise / 60.0f, p->weather.sunset / 60.0f, wet_steps / 4.0f,
              light == to ? to : (steps & 15) / 6.0f);
    umbrella_painted = umbrella;
    if (umbrella) {
        draw_to_backdrop(true);
        sky_umbrella(240, UNDER_UMBRELLA, 1);
        draw_to_backdrop(false);
    }
    painted_step = steps;
    painted_minute = minute;
    painted_wet = wet_steps;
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

// Where the sentence that starts here ends: after its . ! or ?
static int sentence_end(int at)
{
    for (; script[at]; at++)
        if (strchr(".!?", script[at]) && (script[at + 1] == ' ' || !script[at + 1])) return at + 1;
    return at;
}

// Runs again whenever more words arrive. The page on the glass may grow, but
// what's already on it stays on its line.
static void make_pages(void)
{
    int showing = page_count ? page_now : -1;
    page_t old = pages[page_now];
    page_count = 0;
    int at = 0;
    while (script[at] == ' ') at++;
    while (script[at] && page_count < PAGES) {
        int end = sentence_end(at);                        // each sentence starts a new page
        while (at < end && page_count < PAGES) {
            bool shown = page_count == showing && old.start[0] == at;
            page_t *p = &pages[page_count++];
            int first = shown && old.length[1] ? old.length[0] : fitting(script + at, end - at), rest = at + first;
            while (rest < end && script[rest] == ' ') rest++;
            int second = rest < end ? fitting(script + rest, end - rest) : 0;

            if (second && rest + second < end) {
                // It goes on on the next page. Better to turn the page at a comma, if there's one on this line.
                for (int i = second; i > 8 && !shown; i--)
                    if (strchr(",;:-", script[rest + i - 1])) { second = i; break; }
            } else if (second && second < first / 2 && !shown) {
                // Two lines of about the same length look better than a long and a short one
                int half = (end - at) / 2;
                for (int i = half; i < first; i++) {
                    if (script[at + i] != ' ' || text_width_of(script + at + i + 1, end - at - i - 1, PX27) > ROOM) continue;
                    first = i;
                    rest = at + first + 1;
                    second = end - rest;
                    break;
                }
            }
            *p = (page_t){ { at, rest }, { first, second }, second ? rest + second : at + first };
            at = p->end;
            while (script[at] == ' ') at++;
        }
    }
}

// Nobody tells us when each word is spoken. But we know how much sound has been
// played, and his voice takes about the same time for every letter.
#define LETTER 0.08f             // seconds, measured on his own answers
#define LAST_SILENCE 0.3f        // each answer ends with this much

static void follow_the_voice(float dt)
{
    static float played;
    float now = speaker_played(), step = now - played;
    played = now;
    if (step < 0 || step > 1) step = 0;                    // a new answer started

    float letter = LETTER;
    if (speaker_has_all()) {                               // now we know exactly how long the rest takes
        int left = 0;
        for (const char *c = script + (int)spoken; *c; c++) left += isalnum((unsigned char)*c) != 0;
        letter = limit((speaker_waiting() + step - LAST_SILENCE) / fmaxf(left, 1), 0.02f, 0.12f);
    }
    static float owed;                                     // letters he has said before we knew them
    if (!spoken) owed = 0;
    float letters = step / letter + owed;
    while (script[(int)spoken] && letters > 0) {
        if (isalnum((unsigned char)script[(int)spoken])) {
            float part = fminf(letters, (int)spoken + 1 - spoken);
            spoken += part;
            letters -= part;
        } else {
            spoken = (int)spoken + 1;                      // spaces and commas take no time
        }
    }
    owed = fminf(letters, 25);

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
    static float line_x[2];                                // more words make a line longer: let it glide, not jump
    for (int line = 0; line < lines; line++) {
        const char *text = script + p->start[line];
        int length = p->length[line];
        float middle = 240 - text_width_of(text, length, PX27) / 2, y = lines == 2 ? 250 + line * 36 : 268;
        line_x[line] = page_age < 0.1f || fabsf(line_x[line] - middle) < 0.5f ? middle : line_x[line] + (middle - line_x[line]) * 0.3f;
        float x = line_x[line];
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

// ---- Whole pages -------------------------------------------------------

static const char *DAYS[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

static void draw_rule(float x, float y, float width, float seen)
{
    draw_box(x, y, width, 1.2f, 0, INK, seen * 0.16f);
}

static void draw_weather_page(const picture_t *p, float seen)
{
    static const char *WORDS[] = { "Clear", "Partly cloudy", "Cloudy", "Foggy", "Drizzle", "Raining", "Snowing", "Stormy" };
    const weather_t *w = &p->weather;
    char text[48];
    int old;
    if (!have_weather(p, &old)) {
        icon_cloud(240, 112, 2.6f, INK, seen * 0.4f);
        text_draw("No weather right now", 240, 186, PX27, CENTRE, INK, seen);
        text_draw("I'll keep trying", 240, 218, PX18, CENTRE, INK, seen * FAINT);
        return;
    }
    icon_sky(w->sky, w->daylight, 50, 58, 2.3f, seen);
    snprintf(text, sizeof(text), "%d" DEGREE, w->temp);
    text_draw(text, 88, 80, PX60, LEFT, INK, seen);
    float x = fmaxf(200, 88 + text_width(text, PX60) + 18);
    text_draw(WORDS[w->sky], x, 56, PX27, LEFT, INK, seen);
    if (old >= 1) {
        snprintf(text, sizeof(text), old == 1 ? "From an hour ago" : "From %d hours ago", old);
        text_draw(text, x, 80, PX18, LEFT, SUN, seen);
    } else if (w->high != UNKNOWN && w->low != UNKNOWN) {
        snprintf(text, sizeof(text), "High %d" DEGREE ", low %d" DEGREE, w->high, w->low);
        text_draw(text, x, 80, PX18, LEFT, INK, seen * FAINT);
    }

    // The next twelve hours, as one smooth line
    int low = 100, high = -100;
    for (int i = 0; i < w->hour_count; i++) {
        low = w->hours[i].temp < low ? w->hours[i].temp : low;
        high = w->hours[i].temp > high ? w->hours[i].temp : high;
    }
    float per_degree = 42.0f / (high - low > 6 ? high - low : 6), before = 0;
    for (int i = 0; i < w->hour_count; i++) {
        float px = 36 + i * 68, py = 190 - (w->hours[i].temp - low) * per_degree;
        if (i) {
            dot_t line[9];
            for (int n = 0; n < 9; n++) {                  // level at both ends, so the pieces join smoothly
                float u = n / 8.0f, v = 1 - u, end = 3 * v * u * u + u * u * u;
                line[n] = (dot_t){ px - 68 + 68 * u, before + (py - before) * end };
            }
            draw_path(line, 9, false, 1.5f, SUN, seen);
        }
        before = py;
    }
    for (int i = 0; i < w->hour_count; i++) {
        float px = 36 + i * 68, py = 190 - (w->hours[i].temp - low) * per_degree;
        int hour = w->hours[i].hour;
        draw_circle(px, py, 4, SUN, seen);
        snprintf(text, sizeof(text), "%d" DEGREE, w->hours[i].temp);
        text_draw(text, px + 2, py - 14, PX18, CENTRE, INK, seen);
        if (i) snprintf(text, sizeof(text), "%d %s", hour % 12 ? hour % 12 : 12, hour < 12 ? "am" : "pm");
        text_draw(i ? text : "Now", px, 226, PX18, CENTRE, INK, seen * FAINT);
    }

    draw_rule(24, 246, 432, seen);
    for (int i = 0; i < w->day_count; i++) {
        float dx = 24 + i * 152;
        text_draw(DAYS[w->days[i].weekday], dx, 288, PX18, LEFT, INK, seen * FAINT);
        icon_sky(w->days[i].sky, true, dx + 50, 282, 0.95f, seen);
        if (w->days[i].high == UNKNOWN || w->days[i].low == UNKNOWN) continue;
        snprintf(text, sizeof(text), "%d" DEGREE, w->days[i].high);
        text_draw(text, dx + 70, 288, PX18, LEFT, INK, seen);
        snprintf(text, sizeof(text), "%d" DEGREE, w->days[i].low);
        text_draw(text, dx + 103, 288, PX18, LEFT, INK, seen * FAINT);
    }
}

static void draw_timers_page(const picture_t *p, float seen)
{
    const timers_view_t *v = &p->timers;
    char text[48];
    bool timing = v->seconds >= 0 && !v->stopwatch;
    draw_ring(120, 126, 86, 3.5f, INK, seen * 0.12f);
    if (timing) {
        draw_arc(120, 126, 86, 3.5f, v->total ? (float)v->seconds / v->total : 1, SUN, seen);
        countdown_text(text, sizeof(text), v->seconds);
        text_draw(text, 120, 136, strlen(text) > 5 ? PX27 : PX40, CENTRE, INK, seen);
        text_plain(v->label[0] ? v->label : "Timer", text, sizeof(text));
        text[0] = toupper((unsigned char)text[0]);
        while (text_width(text, PX18) > 130 && strlen(text) > 4) strcpy(text + strlen(text) - 4, "...");
        text_draw(text, 120, 162, PX18, CENTRE, INK, seen * FAINT);
        if (touch_works()) {
            draw_box(24, 244, 92, 52, 25.9f, INK, seen * 0.12f);
            text_draw("+1 min", 70, 276, PX18, CENTRE, INK, seen);
            draw_box(124, 244, 92, 52, 25.9f, INK, seen * 0.12f);
            text_draw("Cancel", 170, 276, PX18, CENTRE, ROSE, seen);
        }
    } else {
        text_draw("No timer", 120, 134, PX27, CENTRE, INK, seen);
        text_draw("Ask me for one", 120, 260, PX18, CENTRE, INK, seen * FAINT);
    }

    if (!v->alarm_count) {
        text_draw("No alarm", 264, 102, PX27, LEFT, INK, seen);
        text_draw("Ask me to wake you", 264, 126, PX18, LEFT, INK, seen * FAINT);
        draw_rule(264, 143, 192, seen);
    }
    for (int i = 0; i < v->alarm_count; i++) {
        float y = 66 + i * 78;
        struct tm at;
        localtime_r(&v->alarms[i].at, &at);
        snprintf(text, sizeof(text), "%d:%02d %s", at.tm_hour % 12 ? at.tm_hour % 12 : 12, at.tm_min, at.tm_hour < 12 ? "am" : "pm");
        bool on = v->alarms[i].on;
        text_draw(text, 264, y + 36, PX27, LEFT, INK, on ? seen : seen * FAINT);
        if (touch_works()) {
            draw_box(404, y + 22, 52, 30, 14.9f, on ? SUN : INK, on ? seen : seen * 0.2f);
            draw_circle(on ? 441 : 419, y + 37, 11.5f, on ? BROWN : INK, seen);
        }
        int days = v->alarms[i].days;
        if (days == 127) strcpy(text, "Every day");
        else if (days == 62) strcpy(text, "Weekdays");
        else if (days == 65) strcpy(text, "Weekends");
        else if (!days) day_text(text, sizeof(text), &at);
        else {
            text[0] = 0;
            for (int d = 0; d < 7; d++)
                if (days >> d & 1) { strcat(text, text[0] ? " " : ""); strcat(text, DAYS[d]); }
        }
        text_draw(text, 264, y + 60, PX18, LEFT, INK, seen * FAINT);
        draw_rule(264, y + 77, 192, seen);
    }
    countdown_text(text, sizeof(text), v->stopwatch_seconds);
    text_draw(text, 264, 258, PX27, LEFT, INK, seen);
    text_draw("Stopwatch", 264, 282, PX18, LEFT, INK, seen * FAINT);
    if (touch_works()) (v->stopwatch_runs ? icon_pause : icon_play)(431, 260, 1, INK, seen);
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
    }
}

static void draw_ringing(const picture_t *p, float seen)
{
    size_e size = text_width(p->title, PX40) < 450 ? PX40 : PX27;
    text_draw(p->title, 240, 206, size, CENTRE, INK, seen);
    if (!touch_works()) {
        text_draw("Press the button to stop", 240, 262, PX18, CENTRE, INK, seen * FAINT);
        return;
    }
    draw_box(24, 238, 278, 60, 29.9f, SUN, seen);
    text_draw("Stop", 163, 277, PX27, CENTRE, BROWN, seen);
    draw_box(314, 238, 142, 60, 29.9f, INK, seen * 0.14f);
    text_draw("+5 min", 385, 274, PX18, CENTRE, INK, seen);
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

// ---- Fingers -----------------------------------------------------------

static bool controls_open;
static bool touching;            // a finger is on the glass
static float petted;             // seconds left of enjoying it
static float awake;              // seconds he stays up at night after a conversation

static bool in(const touch_t *t, int left, int top, int width, int height)
{
    return t->x >= left && t->x < left + width && t->y >= top && t->y < top + height;
}

static void open_page(page_id_t page) { state_post(NOTE_PAGE, page); }

static void touch_timers_page(const picture_t *p, const touch_t *t)
{
    const timers_view_t *v = &p->timers;
    if (v->seconds >= 0 && !v->stopwatch) {
        if (in(t, 16, 236, 104, 76)) state_post(NOTE_MORE_TIME, v->id);
        else if (in(t, 120, 236, 104, 76)) state_post(NOTE_CANCEL_TIMER, v->id);
    }
    for (int i = 0; i < v->alarm_count; i++)
        if (in(t, 252, 66 + i * 78, 228, 76)) state_post(NOTE_SWITCH_ALARM, v->alarms[i].id);
    if (in(t, 252, 222, 228, 98)) state_post(NOTE_STOPWATCH, 0);
}

void ui_touch(const touch_t *t, float dt)
{
    petted = fmaxf(petted - dt, 0);
    touching = t->down;
    if (!t->down && !t->gesture && !controls_open) return;

    static picture_t p;
    CHANGE(p = wanted);
    if (p.page[0]) return;
    if (p.scene != SCENE_HOME && !(p.scene == SCENE_FOLLOW_UP && p.open)) {
        controls_open = false;
        if (t->gesture != TAP) return;
        if (p.scene == SCENE_RINGING && in(t, 308, 230, 172, 90)) state_post(NOTE_LATER, 0);
        else if (p.scene != SCENE_NOTICE) state_post(NOTE_STOP, 0);
        return;
    }
    if (controls_open) {
        if (controls_touch(t)) controls_open = false;
        return;
    }
    if (p.open && t->down) state_post(NOTE_BUSY, 0);
    if (!p.open && night_seen > 0.5f) {                    // the first touch only wakes him
        if (t->gesture || t->turns) awake = 9;
        return;
    }
    if (!p.open && t->turns && t->y < 230) petted = 1.8f;

    switch (t->gesture) {
    case SWIPE_LEFT:  open_page(p.open == TIMERS_PAGE ? NO_PAGE : WEATHER_PAGE); break;
    case SWIPE_RIGHT: open_page(p.open == WEATHER_PAGE ? NO_PAGE : TIMERS_PAGE); break;
    case SWIPE_DOWN:  open_page(NO_PAGE); controls_open = true; break;
    case TAP:
        if (p.open) {
            if (in(t, 380, 0, 100, 66)) open_page(NO_PAGE);
            else if (p.open == TIMERS_PAGE) touch_timers_page(&p, t);
        } else if (p.timers.seconds >= 0 && t->y < 76 && t->x < cross_x(&p.timers) + 32) {
            bool cross = !p.timers.stopwatch && t->x >= cross_x(&p.timers) - 27;
            if (cross) state_post(NOTE_CANCEL_TIMER, p.timers.id);
            else open_page(TIMERS_PAGE);
        } else if (t->y < 230) {
            if (in(t, 90, 0, 300, 230)) state_post(NOTE_TALK, 0);
        } else if (t->x >= 346) {
            open_page(TIMERS_PAGE);
        } else if (t->x >= 226) {
            open_page(WEATHER_PAGE);
        }
        break;
    default: break;
    }
}

#if CONFIG_BUDDY_TOUR
// Where the time in a frame goes
static int64_t spent_on[4], clock_at;
static void lap(int part)
{
    int64_t now = esp_timer_get_time();
    if (part >= 0) spent_on[part] += now - clock_at;
    clock_at = now;
}

// Every screen in turn, for looking at them and timing them. See Kconfig.projbuild.
static void tour(picture_t *p, float dt)
{
    static const struct { const char *name; short minute; sky_t sky; scene_t scene; mood_t mood; act_t act; page_id_t page; } STOPS[] = {
        { "home", 12 * 60, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, NO_PAGE },
        { "sunrise", 398, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, NO_PAGE },
        { "sunset", 1075, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, NO_PAGE },
        { "rain", 15 * 60, SKY_RAIN, SCENE_HOME, MOOD_IDLE, NO_ACT, NO_PAGE },
        { "night", 1, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, NO_PAGE },
        { "listening", 12 * 60, SKY_CLEAR, SCENE_LISTENING, MOOD_LISTENING, NO_ACT, NO_PAGE },
        { "thinking", 12 * 60, SKY_CLEAR, SCENE_THINKING, MOOD_THINKING, NO_ACT, NO_PAGE },
        { "ringing", 12 * 60, SKY_CLEAR, SCENE_RINGING, MOOD_EXCITED, NO_ACT, NO_PAGE },
        { "reading", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, READING, NO_PAGE },
        { "music", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, MUSIC, NO_PAGE },
        { "cookie", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, COOKIE, NO_PAGE },
        { "chai", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, CHAI, NO_PAGE },
        { "ball", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, BALL, NO_PAGE },
        { "nap", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NAP, NO_PAGE },
        { "weather page", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, WEATHER_PAGE },
        { "timers page", 720, SKY_CLEAR, SCENE_HOME, MOOD_IDLE, NO_ACT, TIMERS_PAGE },
    };
    static int stop, frames;
    static float spent;
    spent += dt;
    frames++;
    if (spent > 12) {
        ESP_LOGI("tour", "%s: %.1f frames a second. In ms: wipe %.1f, words %.1f, face %.1f, compare and wait %.1f",
                 STOPS[stop].name, frames / spent, spent_on[0] / 1e3 / frames, spent_on[1] / 1e3 / frames,
                 spent_on[2] / 1e3 / frames, spent_on[3] / 1e3 / frames);
        memset(spent_on, 0, sizeof(spent_on));
        stop = (stop + 1) % (sizeof(STOPS) / sizeof(STOPS[0]));
        spent = frames = 0;
        if (STOPS[stop].act) acts_start(STOPS[stop].act);
    }
    if (p->scene != SCENE_HOME) return;
    now_tm.tm_hour = STOPS[stop].minute / 60;
    now_tm.tm_min = STOPS[stop].minute % 60;
    clock_set = true;
    p->weather.sky = STOPS[stop].sky;
    p->weather.updated = time(NULL);
    if (p->weather.temp == UNKNOWN) p->weather.temp = 21;
    p->scene = STOPS[stop].scene;
    p->mood = STOPS[stop].mood;
    p->open = STOPS[stop].page;
    strcpy(p->title, "Pasta's done");
}
#endif

#if !CONFIG_BUDDY_TOUR
static void lap(int part) { }
#endif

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
#if CONFIG_BUDDY_TOUR
    tour(&p, dt);
#endif
    int minute = now_tm.tm_hour * 60 + now_tm.tm_min;

    // 1. What kind of moment is it?
    bool page = p.open != NO_PAGE && (p.scene == SCENE_HOME || p.scene == SCENE_FOLLOW_UP);
    bool controls = controls_open && p.scene == SCENE_HOME;
    if (p.scene != SCENE_HOME || page || controls) awake = fmaxf(awake, 6);
    else awake = fmaxf(awake - dt, 0);
    bool night = clock_set && (minute >= 22 * 60 || minute < p.weather.sunrise - 14);
    bool asleep = p.scene == SCENE_HOME && night && awake <= 0;
    bool home = p.scene == SCENE_HOME && !asleep && !page, wet = is_wet(&p);
    bool sunrise = clock_set && !wet && abs(minute - p.weather.sunrise) <= AROUND;
    bool sunset = clock_set && !wet && abs(minute - p.weather.sunset) <= AROUND;

    if (sent_to_sleep && p.scene == SCENE_HOME) {
        sent_to_sleep = false;
        if (night) awake = 0;
        else if (home && !sunrise && !sunset) acts_start(NAP);
    }
    act_t act = acts_update(dt, home && !controls && !petted && !touching && !night && !sunrise && !sunset, now_tm.tm_hour);

    mood_t mood = p.mood;
    if (p.scene == SCENE_HOME) mood = act ? acts_mood() : petted > 0 ? MOOD_RUBBED : asleep ? MOOD_ASLEEP : night ? MOOD_SLEEPY : sunrise ? MOOD_CALM : sunset ? MOOD_CONTENT : MOOD_IDLE;
    static mood_t mood_now = MOOD_IDLE;
    if (mood != mood_now) face_set_mood(mood_now = mood);

    // 2. Where does everything go?
    bool speaking = p.scene == SCENE_SPEAKING, card = speaking && p.card == WEATHER_CARD;
    bool timing = p.timers.seconds >= 0 && p.scene != SCENE_RINGING && !page;
    if (p.card == TIMER_CARD && p.scene == SCENE_THINKING && corner_seen <= 0) timing = false;   // the ring comes first
    bool big = timing && speaking && p.card == TIMER_CARD;
    float x = 240, y = 112, size = 1.3f;
    switch (p.scene) {
    case SCENE_HOME:
        if (asleep) { x = 122; y = 176; size = 0.95f; }
        else if (act == BALL) size = 1.18f;
        else if (act == NAP) { y = 126; size = 1.18f; }
        else if (act == MUSIC) { y = 124 + acts_bounce(); size = 1.08f; }
        else if (act) size = 1.08f;
        else if (wet) { y = UNDER_UMBRELLA; size = 1.02f; }           // room for the umbrella
        break;
    case SCENE_LISTENING: case SCENE_FOLLOW_UP: case SCENE_THINKING:
        y = 122; size = 1.4f;
        break;
    case SCENE_SPEAKING: case SCENE_NOTICE:
        y = 104; size = 1.12f;
        if (card) { x = 116; size = 0.86f; }
        if (big)  { x = 364; size = 0.86f; }
        break;
    case SCENE_RINGING:
        y = 88; size = 1;
        break;
    }
    if (page) { x = 438; y = 30; size = 0.3f; }
    for (int i = 0; i < 4; i++) {                          // small steps keep the springs steady
        pull(&face_x, x, dt / 4);
        pull(&face_y, y, dt / 4);
        pull(&face_size, size, dt / 4);
    }
    fade(&home_seen, home, dt);
    fade(&rain_seen, wet && p.scene != SCENE_RINGING, dt / 3);
    fade(&umbrella_open, wet && home && !act, dt / 2);
    fade(&night_seen, asleep, dt);
    fade(&bars_seen, p.scene == SCENE_LISTENING || (p.scene == SCENE_FOLLOW_UP && !page), dt);
    fade(&page_seen, page, dt);
    fade(&controls_seen, controls, dt);
    fade(&words_seen, speaking, dt);
    fade(&card_seen, card, dt);
    fade(&ring_seen, p.scene == SCENE_RINGING, dt);
    fade(&corner_seen, timing, dt);
    if (big && grown >= 1) ring_in = 0;
    if (big) grown = 0;
    else if (timing) grown = fminf(grown + dt / 0.6f, 1);
    else if (corner_seen <= 0) grown = 1;
    fade(&ring_in, true, dt);
    static timers_view_t last_timer;
    if (timing) last_timer = p.timers;
    fade(&notice_seen, p.scene == SCENE_NOTICE, dt);
    static card_t last_card;                               // still needed while it fades out
    static bool follow_up;
    static page_id_t last_page;
    if (page) last_page = p.open;
    if (card) last_card = p.card;
    if (bars_seen > 0 && p.scene != SCENE_THINKING) follow_up = p.scene == SCENE_FOLLOW_UP;

    face_talk(act ? acts_mouth() : speaker_loudness(), dt);
    for (int i = 0; i < 2; i++) face_update(dt / 2);       // its springs want small steps too
    follow_the_voice(dt);

    // 3. Draw it, from back to front
    update_sky(&p, minute, (night || sunrise || sunset || wet) && p.scene != SCENE_RINGING && !controls, wet, !home && !asleep, dt);
    lap(-1);
    draw_begin();
    lap(0);
    draw_view(0, 0, 1);
    if (controls_seen >= 1) {                              // they cover everything
        controls_draw(1);
        draw_end();
        return;
    }
    if (rain_seen > 0) sky_rain(t, umbrella_open > 0.5f, rain_seen * (home || asleep ? 1 : 0.4f));
    if (home_seen > 0) draw_home(&p, home_seen);
    if (night_seen > 0) draw_night(&p, night_seen);
    if (corner_seen > 0) draw_timer(&p, &last_timer, corner_seen, touch_works() ? home_seen : 0);
    if (card_seen > 0) draw_card(&p, last_card, card_seen);
    if (bars_seen > 0) draw_bars(follow_up, bars_seen, dt);
    if (page_seen > 0 && last_page == WEATHER_PAGE) draw_weather_page(&p, page_seen);
    if (page_seen > 0 && last_page == TIMERS_PAGE) draw_timers_page(&p, page_seen);
    if (words_seen > 0) draw_words(words_seen);
    if (notice_seen > 0) draw_notice(p.notice, notice_seen);

    lap(1);
    if (umbrella_open > 0 && !umbrella_painted) sky_umbrella(face_x.now, face_y.now, umbrella_open);
    draw_dim(1 - night_seen * 0.38f);
    draw_view_turned(face_x.now, face_y.now, FACE_SIZE / 2, 106, face_size.now, acts_tilt());
    face_draw();
    acts_draw();
    draw_view(0, 0, 1);
    draw_dim(1);
    acts_draw_ball();

    if (ring_seen > 0) draw_ringing(&p, ring_seen);
    if (controls_seen > 0) {
        draw_box(0, 0, SCREEN_W, SCREEN_H, 0, BLACK, controls_seen);
        controls_draw(controls_seen);
    }
    lap(2);
    draw_end();                                            // waits here while the last picture goes out
    lap(3);
}
