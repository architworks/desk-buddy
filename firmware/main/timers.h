// Timers, alarms and the stopwatch. They run on the board, so they still work
// when the server is off.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "cJSON.h"

typedef struct { int id; bool alarm; char label[41]; } ring_t;

void timers_init(void);

// Carries out a command from the server. *data becomes the answer, or stays NULL.
bool timers_command(const char *name, const cJSON *args, cJSON **data);

bool timers_due(ring_t *ring);               // true once for each one that should ring now

// What the screen shows of all this
typedef struct {
    int id;                // of that timer
    int seconds;           // left on the timer that ends first, or on the stopwatch. -1 = neither
    bool stopwatch, stopwatch_runs;
    char label[41];        // the timer's name
    int total;             // how long the timer was set for
    int stopwatch_seconds; // also when a timer runs
    int alarm_count;       // at most the next two
    struct { int id; time_t at; uint8_t days; bool on; } alarms[2];   // days: 0 = only once, bit 0 = every Sunday, ...
} timers_view_t;

timers_view_t timers_view(void);

// For the buttons on the screen
void timers_add(int id, int seconds);
void timers_remove(int id);
void timers_switch(int id);                  // an alarm on or off
void timers_stopwatch_tap(void);             // start, stop, and start again from zero
void timers_start(int seconds, const char *label);
