#include "timers.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_timer.h"
#include "settings.h"

#define MOST 16
#define LATE (10 * 60)             // an alarm missed by more than ten minutes doesn't ring

#define OFF 128

typedef enum { NONE, TIMER, ONCE, WEEKLY } kind_t;

typedef struct {
    kind_t kind;
    int id;
    char label[41];
    int64_t ends;                  // timers: seconds since power-on
    int64_t rings_at;              // alarms: seconds since 1970
    int hour, minute;
    uint8_t days;                  // weekly: bit 0 = Sunday, bit 6 = Saturday. OFF: switched off for now
} entry_t;

static entry_t list[MOST];
static int last_id;
static int set_for[MOST];           // seconds. Not in entry_t, because saved alarms have its old shape
static int64_t watch_started = -1, watch_total;   // stopwatch, in milliseconds

static int64_t uptime(void) { return esp_timer_get_time() / 1000000; }
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static bool clock_is_set(void) { return time(NULL) > 1700000000; }   // otherwise it says 1970

static const char *DAYS[7] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };

// The next moment it is hour:minute on one of the days
static int64_t next_ring(const entry_t *e, time_t after)
{
    for (int ahead = 0; ahead <= 7; ahead++) {
        struct tm t;
        localtime_r(&after, &t);
        t.tm_mday += ahead;        // mktime copes with "32 December"
        t.tm_hour = e->hour;
        t.tm_min = e->minute;
        t.tm_sec = 0;
        t.tm_isdst = -1;
        time_t ring = mktime(&t);
        if (ring > after && (e->days >> t.tm_wday & 1)) return ring;
    }
    return 0;
}

static void save_alarms(void)
{
    entry_t alarms[MOST];
    int count = 0;
    for (int i = 0; i < MOST; i++)
        if (list[i].kind == ONCE || list[i].kind == WEEKLY) alarms[count++] = list[i];
    settings_write_blob("alarms", alarms, count * sizeof(entry_t));
}

void timers_init(void)
{
    size_t size = settings_read_blob("alarms", list, sizeof(list));
    if (size % sizeof(entry_t)) memset(list, 0, sizeof(list));    // saved by a different version
    for (int i = 0; i < MOST; i++) {
        list[i].label[40] = 0;
        if (list[i].id > last_id) last_id = list[i].id;
    }
}

static int64_t seconds_left(const entry_t *e)
{
    int64_t left = e->kind == TIMER ? e->ends - uptime() : e->rings_at - time(NULL);
    return left > 0 ? left : 0;
}

static cJSON *describe(const entry_t *e)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", e->id);
    cJSON_AddStringToObject(o, "kind", e->kind == TIMER ? "timer" : "alarm");
    cJSON_AddStringToObject(o, "label", e->label);
    if (clock_is_set()) {
        time_t at = e->kind == TIMER ? time(NULL) + seconds_left(e) : e->rings_at;
        struct tm t;
        char text[40];
        localtime_r(&at, &t);
        strftime(text, sizeof(text), "%a %d %b %H:%M:%S", &t);
        cJSON_AddStringToObject(o, "rings_at", text);
    }
    cJSON_AddNumberToObject(o, "seconds_left", seconds_left(e));
    if (e->days & OFF) cJSON_AddBoolToObject(o, "on", false);
    if (e->kind == WEEKLY) {
        cJSON *days = cJSON_AddArrayToObject(o, "repeat");
        for (int d = 0; d < 7; d++)
            if (e->days >> d & 1) cJSON_AddItemToArray(days, cJSON_CreateString(DAYS[d]));
    }
    return o;
}

static bool no(cJSON **data, const char *why)
{
    *data = cJSON_CreateString(why);
    return false;
}

static int number(const cJSON *args, const char *name, int otherwise)
{
    const cJSON *n = cJSON_GetObjectItem(args, name);
    return cJSON_IsNumber(n) ? n->valueint : otherwise;
}

static bool add(entry_t *e, const cJSON *args, cJSON **data)
{
    const char *label = cJSON_GetStringValue(cJSON_GetObjectItem(args, "label"));
    strlcpy(e->label, label ? label : "", sizeof(e->label));
    for (int i = 0; i < MOST; i++) {
        if (list[i].kind != NONE) continue;
        e->id = ++last_id;
        list[i] = *e;
        set_for[i] = e->kind == TIMER ? e->ends - uptime() : 0;
        if (e->kind != TIMER) save_alarms();
        *data = describe(e);
        return true;
    }
    return no(data, "there is no room for more timers");
}

static bool set_timer(const cJSON *args, cJSON **data)
{
    int seconds = number(args, "seconds", 0);
    if (seconds < 1 || seconds > 24 * 3600) return no(data, "a timer can be 1 second to 24 hours");
    entry_t e = { .kind = TIMER, .ends = uptime() + seconds };
    return add(&e, args, data);
}

static bool set_alarm(const cJSON *args, cJSON **data)
{
    if (!clock_is_set()) return no(data, "I don't know what time it is yet");
    entry_t e = { .kind = WEEKLY, .hour = number(args, "hour", -1), .minute = number(args, "minute", -1) };
    if (e.hour < 0 || e.hour > 23 || e.minute < 0 || e.minute > 59) return no(data, "that isn't a time of day");

    const cJSON *day;
    cJSON_ArrayForEach(day, cJSON_GetObjectItem(args, "repeat"))
        for (int d = 0; d < 7; d++)
            if (cJSON_IsString(day) && strcmp(day->valuestring, DAYS[d]) == 0) e.days |= 1 << d;

    if (e.days) {
        e.rings_at = next_ring(&e, time(NULL));
    } else {
        const char *date = cJSON_GetStringValue(cJSON_GetObjectItem(args, "date"));
        struct tm t = { .tm_hour = e.hour, .tm_min = e.minute, .tm_isdst = -1 };
        if (!date || sscanf(date, "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) != 3) return no(data, "which day?");
        t.tm_year -= 1900;
        t.tm_mon -= 1;
        e.kind = ONCE;
        e.rings_at = mktime(&t);
    }
    if (e.rings_at <= time(NULL)) return no(data, "that time has passed");
    return add(&e, args, data);
}

static bool cancel(const cJSON *args, cJSON **data)
{
    int id = number(args, "id", 0);
    for (int i = 0; i < MOST; i++) {
        if (list[i].kind == NONE || list[i].id != id) continue;
        bool alarm = list[i].kind != TIMER;
        list[i].kind = NONE;
        if (alarm) save_alarms();
        return true;
    }
    return no(data, "there is no timer or alarm with that id");
}

static int64_t watch_ms(void) { return watch_total + (watch_started >= 0 ? now_ms() - watch_started : 0); }

static bool stopwatch(const char *action, cJSON **data)
{
    if (strcmp(action, "start") == 0) {
        if (watch_started < 0) watch_started = now_ms();
    } else if (strcmp(action, "stop") == 0) {
        watch_total = watch_ms();
        watch_started = -1;
    } else if (strcmp(action, "reset") == 0) {
        watch_total = 0;
        watch_started = -1;
    } else if (strcmp(action, "read") != 0) {
        return no(data, "unknown command");
    }
    *data = cJSON_CreateObject();
    cJSON_AddNumberToObject(*data, "seconds", watch_ms() / 1000);
    cJSON_AddBoolToObject(*data, "running", watch_started >= 0);
    return true;
}

bool timers_command(const char *name, const cJSON *args, cJSON **data)
{
    if (strcmp(name, "timer.set") == 0) return set_timer(args, data);
    if (strcmp(name, "alarm.set") == 0) return set_alarm(args, data);
    if (strcmp(name, "timers.cancel") == 0) return cancel(args, data);
    if (strncmp(name, "stopwatch.", 10) == 0) return stopwatch(name + 10, data);
    if (strcmp(name, "timers.list") == 0) {
        *data = cJSON_CreateArray();
        for (int i = 0; i < MOST; i++)
            if (list[i].kind != NONE) cJSON_AddItemToArray(*data, describe(&list[i]));
        return true;
    }
    return no(data, "unknown command");
}

bool timers_due(ring_t *ring)
{
    for (int i = 0; i < MOST; i++) {
        entry_t *e = &list[i];
        if (e->kind == NONE || (e->kind != TIMER && !clock_is_set()) || seconds_left(e) > 0) continue;

        bool too_late = (e->days & OFF) || (e->kind != TIMER && time(NULL) - e->rings_at > LATE);   // or the power was off
        *ring = (ring_t){ .id = e->id, .alarm = e->kind != TIMER };
        strlcpy(ring->label, e->label, sizeof(ring->label));
        if (e->kind == WEEKLY) e->rings_at = next_ring(e, time(NULL));
        else e->kind = NONE;
        if (ring->alarm) save_alarms();
        if (!too_late) return true;
    }
    return false;
}

timers_view_t timers_view(void)
{
    timers_view_t v = { .seconds = -1 };
    for (int i = 0; i < MOST; i++) {
        const entry_t *e = &list[i];
        if (e->kind == TIMER && (v.seconds < 0 || seconds_left(e) < v.seconds)) {
            v.id = e->id;
            v.seconds = seconds_left(e);
            v.total = set_for[i];
            strlcpy(v.label, e->label, sizeof(v.label));
        } else if (e->kind == ONCE || e->kind == WEEKLY) {
            int place = v.alarm_count;                     // keep the first two, in order
            while (place > 0 && e->rings_at < v.alarms[place - 1].at) place--;
            if (place > 1) continue;
            if (place == 0) v.alarms[1] = v.alarms[0];
            v.alarms[place].at = e->rings_at;
            v.alarms[place].id = e->id;
            v.alarms[place].on = !(e->days & OFF);
            v.alarms[place].days = e->kind == WEEKLY ? e->days & ~OFF : 0;
            if (v.alarm_count < 2) v.alarm_count++;
        }
    }
    v.stopwatch_seconds = watch_ms() / 1000;
    v.stopwatch_runs = watch_started >= 0;
    if (v.seconds < 0 && (watch_started >= 0 || watch_total > 0)) {
        v.stopwatch = true;
        v.seconds = watch_ms() / 1000;
    }
    return v;
}

// ---- The buttons on the screen -----------------------------------------

static entry_t *find(int id)
{
    for (int i = 0; i < MOST; i++)
        if (list[i].kind != NONE && list[i].id == id) return &list[i];
    return NULL;
}

void timers_add(int id, int seconds)
{
    entry_t *e = find(id);
    if (!e || e->kind != TIMER) return;
    e->ends += seconds;
    int *total = &set_for[e - list];
    if (seconds_left(e) > *total) *total = seconds_left(e);
}

void timers_remove(int id)
{
    entry_t *e = find(id);
    if (!e) return;
    bool alarm = e->kind != TIMER;
    e->kind = NONE;
    if (alarm) save_alarms();
}

void timers_switch(int id)
{
    entry_t *e = find(id);
    if (!e || e->kind == TIMER) return;
    e->days ^= OFF;
    if (!(e->days & OFF)) {                  // its time may have passed meanwhile
        if (e->kind == WEEKLY) e->rings_at = next_ring(e, time(NULL));
        while (e->kind == ONCE && e->rings_at <= time(NULL)) e->rings_at += 24 * 3600;
    }
    save_alarms();
}

void timers_stopwatch_tap(void)
{
    if (watch_started >= 0) {
        watch_total = watch_ms();
        watch_started = -1;
    } else {
        watch_total = 0;
        watch_started = now_ms();
    }
}

void timers_start(int seconds, const char *label)
{
    for (int i = 0; i < MOST; i++) {
        if (list[i].kind != NONE) continue;
        list[i] = (entry_t){ .kind = TIMER, .id = ++last_id, .ends = uptime() + seconds };
        strlcpy(list[i].label, label, sizeof(list[i].label));
        set_for[i] = seconds;
        return;
    }
}
