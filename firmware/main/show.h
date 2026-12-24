// What should be on the screen. state.c calls these, and ui.c does the drawing.
#pragma once
#include "face.h"
#include "timers.h"
#include "weather.h"

typedef enum {
    SCENE_HOME,             // nothing going on: clock, weather, next alarm. The screen picks the face.
    SCENE_LISTENING, SCENE_FOLLOW_UP, SCENE_THINKING, SCENE_SPEAKING,
    SCENE_RINGING,
    SCENE_NOTICE,           // something the buddy has to say without a voice
} scene_t;

void show_scene(scene_t scene, mood_t mood);

void show_said(const char *words);           // the next few words of the answer, spaces included. NULL = forget them all
void show_notice(const char *text);          // for SCENE_NOTICE. \n starts a new line
void show_ringing(const char *title);

void show_timers(const timers_view_t *timers);
void show_weather(const weather_t *weather, bool wifi);

// Beside the face while he talks, until show_no_card
typedef struct { sky_t sky; bool daylight; int temp, low, rain; } weather_card_t;
void show_weather_card(const weather_card_t *card);
void show_timer_card(int seconds);            // a new timer: big first, then it shrinks into its corner
void show_no_card(void);

void show_nap(void);                         // he was sent to sleep: doze off once home is back

// A whole page about one thing, with the face small in a corner
typedef enum { NO_PAGE, WEATHER_PAGE, TIMERS_PAGE } page_id_t;
void show_open(page_id_t page);

void show_page(const char *text);            // only words, for setting up Wi-Fi. "" = back to the face
