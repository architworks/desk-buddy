#include "state.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "ears.h"
#include "link.h"
#include "settings.h"
#include "setup_page.h"
#include "show.h"
#include "speaker.h"
#include "timers.h"
#include "weather.h"
#include "wifi.h"

// All in milliseconds
#define ANSWER_WAIT  50000         // the server gives up after 45 s, so this means it's gone
#define NOTICE_TIME   5000         // how long a problem stays on the screen
#define GOOD_NEWS_TIME 3000
#define RING_TIME    60000
#define LATER          300         // seconds, for "+5 min"
#define PAGE_TIME    25000         // how long a page about the weather or timers stays open

#define QUIETEST 10                // percent

typedef enum { SETUP, WAITING, LISTENING, THINKING, SPEAKING, FOLLOW_UP, RINGING } state_t;
static const char *NAMES[] = { "setup", "waiting", "listening", "thinking", "speaking", "follow-up", "ringing" };

typedef struct { note_t note; int number; char *text; } item_t;

static const char *TAG = "state";
static QueueHandle_t notes;
static state_t state = WAITING;
static int turn;                   // the question we're on
static bool words_come;            // the server sends the words of this answer one by one
static bool followup;              // it came without "Hey Buddy"
static bool listen_after;          // the server wants to hear a follow-up
static mood_t mood = MOOD_CONTENT; // of the last answer. It stays on until the next one, or the conversation ends.
static ring_t ring;
static page_id_t page, next_page;  // open now, and to open once the answer has been spoken
static int64_t page_over;          // when it closes
static int64_t give_up, notice_over;   // when, in ms since power-on. 0 = not waiting

static int64_t now(void) { return esp_timer_get_time() / 1000; }

void state_post(note_t note, int number)
{
    item_t item = { .note = note, .number = number };
    if (xQueueSend(notes, &item, 0) != pdTRUE) ESP_LOGE(TAG, "Too many notes, lost one");
}

void state_post_text(note_t note, char *text)
{
    item_t item = { .note = note, .text = text };
    if (xQueueSend(notes, &item, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "Too many notes, lost a message");
        free(text);
    }
}

// ---- Moving between states ---------------------------------------------

static const scene_t SCENES[] = {
    [SETUP] = SCENE_HOME, [WAITING] = SCENE_HOME, [LISTENING] = SCENE_LISTENING, [THINKING] = SCENE_THINKING,
    [SPEAKING] = SCENE_SPEAKING, [FOLLOW_UP] = SCENE_FOLLOW_UP, [RINGING] = SCENE_RINGING,
};

static void go(state_t next, mood_t face)
{
    if (next != state) ESP_LOGI(TAG, "%s -> %s", NAMES[state], NAMES[next]);
    state = next;
    give_up = notice_over = 0;
    show_scene(SCENES[next], face);
}

static void open_page(page_id_t which)
{
    page = which;
    next_page = NO_PAGE;
    page_over = now() + PAGE_TIME;
    show_open(page);
}

static void wait_for_wake(void)
{
    ears_rest();
    link_close();                  // connected only during a conversation
    speaker_expect(0);
    go(WAITING, MOOD_IDLE);
}

// Say something on the screen for a moment, while waiting
static void tell_you(mood_t face, const char *words, int how_long)
{
    show_notice(words);
    show_scene(SCENE_NOTICE, face);
    notice_over = now() + how_long;
}

// Say what went wrong, and go back to waiting
static void notice(mood_t face, const char *words)
{
    ESP_LOGW(TAG, "%s", words);
    speaker_stop();
    wait_for_wake();
    tell_you(face, words, NOTICE_TIME);
}

static void tell(const char *type, const char *reason)
{
    char json[96];
    if (reason) snprintf(json, sizeof(json), "{\"type\":\"%s\",\"turn\":%d,\"reason\":\"%s\"}", type, turn, reason);
    else snprintf(json, sizeof(json), "{\"type\":\"%s\",\"turn\":%d}", type, turn);
    link_send(json);
}

static void question(const char *reason)
{
    if (settings.mic_off) {
        speaker_stop();
        wait_for_wake();
        open_page(NO_PAGE);
        tell_you(MOOD_CONFUSED, "My mic is off.\nSwipe down to turn it on.", NOTICE_TIME);
        return;
    }
    if (!wifi_is_up()) {
        notice(MOOD_CONFUSED, "I can't find\nthe Wi-Fi");
        return;
    }
    speaker_stop();
    if (!link_is_open()) link_open();
    turn = turn % (FIRST_SERVER_TURN - 1) + 1;
    speaker_expect(turn);
    followup = strcmp(reason, "followup") == 0;
    tell("listen.start", reason);
    ears_send(turn);
    go(LISTENING, followup ? mood : MOOD_LISTENING);
    mood = MOOD_CONTENT;           // in case the answer comes without one
    show_said(NULL);
    words_come = false;
    show_no_card();
    open_page(NO_PAGE);
}

// ---- Ringing -----------------------------------------------------------

static void start_ringing(void)
{
    ESP_LOGI(TAG, "%s %d is ringing", ring.alarm ? "Alarm" : "Timer", ring.id);
    speaker_stop();
    ears_rest();
    open_page(NO_PAGE);
    go(RINGING, MOOD_EXCITED);
    give_up = now() + RING_TIME;
    char title[56];                // "Pasta's done", "Timer's done" or "Wake up"
    snprintf(title, sizeof(title), ring.alarm ? "%s" : "%s's done",
             ring.label[0] ? ring.label : ring.alarm ? "Alarm" : "Timer");
    title[0] = toupper((unsigned char)title[0]);
    show_ringing(title);

    // Ask the server to say what it's for. If it can't, we ring anyway.
    speaker_expect(ANY_SERVER_TURN);
    if (wifi_is_up()) {
        if (!link_is_open()) link_open();
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "type", "event");
        cJSON_AddStringToObject(o, "kind", ring.alarm ? "alarm.rang" : "timer.rang");
        cJSON_AddNumberToObject(o, "id", ring.id);
        cJSON_AddStringToObject(o, "label", ring.label);
        char *text = cJSON_PrintUnformatted(o);
        if (text) link_send(text);
        cJSON_free(text);
        cJSON_Delete(o);
    }
    speaker_ring(true);
}

static void stop_ringing(void)
{
    speaker_stop();
    wait_for_wake();
}

// ---- Messages from the server ------------------------------------------

static const char *text_of(const cJSON *o, const char *name)
{
    const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(o, name));
    return text ? text : "";
}

static mood_t mood_called(const char *name)
{
    for (int m = 0; m < MOOD_COUNT; m++)
        if (strcmp(face_mood_name(m), name) == 0) return m;
    return MOOD_HAPPY;
}

static void set_clock(const cJSON *hello)
{
    const char *rule = text_of(hello, "clock_rule");
    if (rule[0] && strlen(rule) < sizeof(settings.clock_rule) && strcmp(rule, settings.clock_rule) != 0) {
        strcpy(settings.clock_rule, rule);
        settings_save();
        setenv("TZ", rule, 1);
        tzset();
    }
    const cJSON *t = cJSON_GetObjectItem(hello, "time");
    if (cJSON_IsNumber(t) && time(NULL) < 1700000000) {     // the internet's time wins if we have it
        struct timeval tv = { .tv_sec = (time_t)t->valuedouble };
        settimeofday(&tv, NULL);
    }
}

// "to" is a level, "by" is a step up or down. Neither only reads it.
static bool volume_command(const cJSON *args, cJSON **data)
{
    const cJSON *to = cJSON_GetObjectItem(args, "to"), *by = cJSON_GetObjectItem(args, "by");
    int volume = settings.volume;
    if (cJSON_IsNumber(to)) volume = to->valueint;
    else if (cJSON_IsNumber(by)) {
        volume += by->valueint;
        if (volume < QUIETEST) volume = QUIETEST;     // "quieter" never makes it silent
    }
    volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    if (volume != settings.volume) {
        settings.volume = volume;
        settings_save();
    }
    *data = cJSON_CreateObject();
    cJSON_AddNumberToObject(*data, "volume", volume);
    return true;
}

// The server looked something up: show it beside the face
static void weather_card(const cJSON *m)
{
    const cJSON *temp = cJSON_GetObjectItem(m, "temp");
    if (!cJSON_IsNumber(temp)) temp = cJSON_GetObjectItem(m, "high");       // not today
    const cJSON *low = cJSON_GetObjectItem(m, "low"), *rain = cJSON_GetObjectItem(m, "rain");
    weather_card_t card = {
        .sky = weather_sky(text_of(m, "sky")),
        .daylight = !cJSON_IsFalse(cJSON_GetObjectItem(m, "daylight")),
        .temp = cJSON_IsNumber(temp) ? temp->valueint : UNKNOWN,
        .low = cJSON_IsNumber(low) ? low->valueint : UNKNOWN,
        .rain = cJSON_IsNumber(rain) ? rain->valueint : UNKNOWN,
    };
    show_weather_card(&card);
}

static bool page_command(const cJSON *args)
{
    const char *name = text_of(args, "page");
    if (strcmp(name, "home") == 0) { open_page(NO_PAGE); return true; }
    next_page = strcmp(name, "weather") == 0 ? WEATHER_PAGE : strcmp(name, "timers") == 0 ? TIMERS_PAGE : NO_PAGE;
    return next_page != NO_PAGE;
}

static void do_command(const cJSON *m)
{
    cJSON *data = NULL, *result = cJSON_CreateObject();
    const cJSON *args = cJSON_GetObjectItem(m, "args");
    bool ok = strcmp(text_of(m, "name"), "volume") == 0 ? volume_command(args, &data)
            : strcmp(text_of(m, "name"), "screen.show") == 0 ? page_command(args)
            : timers_command(text_of(m, "name"), args, &data);
    if (ok && strcmp(text_of(m, "name"), "timer.set") == 0)
        show_timer_card(cJSON_GetNumberValue(cJSON_GetObjectItem(args, "seconds")));
    if (ok && strcmp(text_of(m, "name"), "timers.cancel") == 0) show_no_card();
    ESP_LOGI(TAG, "Command %s: %s", text_of(m, "name"), ok ? "done" : "refused");
    cJSON_AddStringToObject(result, "type", "command.result");
    cJSON_AddNumberToObject(result, "id", cJSON_GetNumberValue(cJSON_GetObjectItem(m, "id")));
    cJSON_AddBoolToObject(result, "ok", ok);
    if (data) cJSON_AddItemToObject(result, "data", data);
    char *text = cJSON_PrintUnformatted(result);
    if (text) link_send(text);
    cJSON_free(text);
    cJSON_Delete(result);
}

static void on_error(const char *code)
{
    if (strcmp(code, "voice_down") == 0) { ESP_LOGW(TAG, "The voice isn't working"); return; }
    if (strcmp(code, "daily_limit") == 0) notice(MOOD_SLEEPY, "I've hit today's\nspending limit");
    else if (strcmp(code, "not_understood") == 0) notice(MOOD_CONFUSED, "I didn't catch that");
    else if (strcmp(code, "wrong_protocol") == 0) notice(MOOD_ERROR, "I need an update");
    else notice(MOOD_CONFUSED, "Something went\nwrong. Try again?");
}

static void on_message(const char *text)
{
    cJSON *m = cJSON_Parse(text);
    if (!m) { ESP_LOGW(TAG, "The server sent something I can't read"); return; }
    const char *type = text_of(m, "type");
    const cJSON *t = cJSON_GetObjectItem(m, "turn");
    int its_turn = cJSON_IsNumber(t) ? t->valueint : 0;

    bool answering = its_turn == turn && (state == THINKING || state == SPEAKING);
    bool announcing = its_turn >= FIRST_SERVER_TURN && state == RINGING;

    if (strcmp(type, "hello") == 0) set_clock(m);
    else if (strcmp(type, "command") == 0) do_command(m);
    else if (strcmp(type, "error") == 0) {
        if (answering || strcmp(text_of(m, "code"), "wrong_protocol") == 0) on_error(text_of(m, "code"));
    } else if (strcmp(type, "reply.start") == 0) {
        if (answering) {
            mood = mood_called(text_of(m, "mood"));
            go(SPEAKING, mood);
        }
    } else if (strcmp(type, "reply.text") == 0) {
        // An older server sends only this: whole sentences
        if (answering && !words_come) { show_said(text_of(m, "text")); show_said(" "); }
    } else if (strcmp(type, "reply.words") == 0) {
        if (answering) { words_come = true; show_said(text_of(m, "text")); }
    } else if (strcmp(type, "weather") == 0) {
        if (answering) weather_card(m);
    } else if (strcmp(type, "reply.end") == 0) {
        listen_after = cJSON_IsTrue(cJSON_GetObjectItem(m, "listen"));
        if (answering || announcing) speaker_finish(its_turn);
    }
    if (answering && (state == THINKING || state == SPEAKING)) give_up = now() + ANSWER_WAIT;
    cJSON_Delete(m);
}

// ---- One note at a time ------------------------------------------------

static void handle(const item_t *item)
{
    if (state == SETUP) return;    // a restart ends setup
    switch (item->note) {
    case NOTE_STOP:
        if (state == RINGING) stop_ringing();
        else if (state != WAITING) { speaker_stop(); wait_for_wake(); }
        break;
    case NOTE_LATER:
        if (state != RINGING) break;
        timers_start(LATER, ring.label[0] ? ring.label : ring.alarm ? "Alarm" : "");
        stop_ringing();
        break;
    case NOTE_PAGE:
        open_page(item->number);
        break;
    case NOTE_BUSY:
        page_over = now() + PAGE_TIME;
        break;
    case NOTE_MORE_TIME:    timers_add(item->number, 60); break;
    case NOTE_CANCEL_TIMER: timers_remove(item->number); break;
    case NOTE_SWITCH_ALARM: timers_switch(item->number); break;
    case NOTE_STOPWATCH:    timers_stopwatch_tap(); break;
    case NOTE_SETTINGS:     settings_save(); break;
    case NOTE_TALK:
        if (state == WAITING) question("wake");
        break;
    case NOTE_WAKE:
    case NOTE_BUTTON:
        if (state == RINGING) stop_ringing();
        else if (item->note == NOTE_BUTTON && state == SPEAKING) { speaker_stop(); wait_for_wake(); }
        else if (item->note == NOTE_BUTTON && (state == FOLLOW_UP || (state == LISTENING && followup)))
            wait_for_wake();       // "I'm done talking to you". Closing the link drops the recording.
        else if (state != LISTENING) {
            ESP_LOGI(TAG, "Started by %s", item->note == NOTE_WAKE ? "Hey Buddy" : "BOOT");
            question("wake");
        }
        break;
    case NOTE_BUTTON_HELD:
        link_close();
        speaker_stop();
        settings.wifi_name[0] = 0;             // starts in setup next time. The rest is kept.
        settings_save();
        esp_restart();
        break;
    case NOTE_NOTHING_YET:
        if (state == LISTENING) speaker_chime();
        break;
    case NOTE_SPEECH:
        if (state == FOLLOW_UP) question("followup");
        break;
    case NOTE_SPEECH_DONE:
        if (state != LISTENING) break;
        ears_rest();
        tell("listen.end", item->number ? "too_long" : "silence");
        go(THINKING, MOOD_THINKING);
        give_up = now() + ANSWER_WAIT;
        break;
    case NOTE_NO_SPEECH:
        if (state == LISTENING) notice(MOOD_CONFUSED, "I didn't hear\na question");
        else if (state == FOLLOW_UP) wait_for_wake();
        break;
    case NOTE_MESSAGE:
        on_message(item->text);
        break;
    case NOTE_PLAYED:
        if (state != SPEAKING && state != THINKING) break;   // THINKING: an answer without any sound
        if (item->number != turn) break;
        if (listen_after) {
            ears_follow_up();
            go(FOLLOW_UP, mood);
        } else {
            if (mood == MOOD_SLEEPY) show_nap();     // "go to sleep"
            wait_for_wake();
        }
        break;
    case NOTE_LINK_UP:
        ESP_LOGI(TAG, "The server answered");
        break;
    case NOTE_LINK_DOWN:
        if (state == LISTENING || state == THINKING || state == SPEAKING)
            notice(MOOD_CONFUSED, "I can't reach\nmy server");
        break;
    case NOTE_WIFI_UP:
        if (state != WAITING) break;
        tell_you(MOOD_HAPPY, "Connected to Wi-Fi", GOOD_NEWS_TIME);
        break;
    case NOTE_WIFI_DOWN:
        break;                     // home shows it, in place of the weather
    }
}

static void every_moment(void)     // about ten times a second
{
    if (state == SETUP) return;
    if (give_up && now() > give_up) {
        if (state == RINGING) stop_ringing();
        else notice(MOOD_CONFUSED, "That took too long");
    }
    if (notice_over && now() > notice_over) {
        notice_over = 0;
        if (state == WAITING) show_scene(SCENE_HOME, MOOD_IDLE);
    }
    if (state != LISTENING && state != RINGING && timers_due(&ring)) {
        start_ringing();
        return;
    }
    if (next_page && (state == FOLLOW_UP || state == WAITING)) open_page(next_page);
    if (page && now() > page_over) open_page(NO_PAGE);
    timers_view_t timers = timers_view();
    show_timers(&timers);
    weather_tick(state == WAITING && wifi_is_up());
    show_weather(weather(), wifi_is_up());

    static int64_t report;
    if (now() - report > 60000) {
        report = now();
        char clock[32];
        time_t at = time(NULL);
        struct tm t;
        localtime_r(&at, &t);
        strftime(clock, sizeof(clock), "%a %d %b %Y %H:%M:%S", &t);
        ESP_LOGI(TAG, "The clock says %s", clock);
        ESP_LOGI(TAG, "Free memory: %u KB inside (lowest %u), %u KB in PSRAM",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    }
}

static void state_task(void *unused)
{
    while (1) {
        item_t item;
        if (xQueueReceive(notes, &item, pdMS_TO_TICKS(100)) == pdTRUE) {
            handle(&item);
            free(item.text);
        }
        every_moment();
    }
}

static void *in_psram(size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM); }

void state_start(void)
{
    notes = xQueueCreate(32, sizeof(item_t));
    assert(notes);
    setenv("TZ", settings.clock_rule[0] ? settings.clock_rule : "UTC0", 1);
    tzset();
    ESP_LOGI(TAG, "Started, reset reason %d", esp_reset_reason());   // see esp_reset_reason_t
    // Reading a message takes many small pieces of memory. There is plenty in PSRAM.
    cJSON_Hooks hooks = { .malloc_fn = in_psram, .free_fn = free };
    cJSON_InitHooks(&hooks);
    timers_init();
    weather_init();
    speaker_init();

    if (settings_complete()) {
        link_init();
        wifi_join();
        ears_init();
    } else {
        state = SETUP;
        setup_start();
    }
    xTaskCreatePinnedToCore(state_task, "state", 6144, NULL, 5, NULL, 0);
    esp_ota_mark_app_valid_cancel_rollback();     // we got this far, so this version works
}
