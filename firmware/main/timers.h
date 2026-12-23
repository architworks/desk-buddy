// Timers, alarms and the stopwatch. They run on the board, so they still work
// when the server is off.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <time.h>
#include "cJSON.h"

typedef struct { int id; bool alarm; char label[41]; } ring_t;

void timers_init(void);

// Carries out a command from the server. *data becomes the answer, or stays NULL.
bool timers_command(const char *name, const cJSON *args, cJSON **data);

bool timers_due(ring_t *ring);               // true once for each one that should ring now

// What the screen shows of all this
typedef struct {
    int seconds;           // left on the timer that ends first, or on the stopwatch. -1 = neither
    bool stopwatch;
    char label[41];        // the timer's name
    time_t alarm;          // when the next alarm rings, 0 = none
} timers_view_t;

timers_view_t timers_view(void);
