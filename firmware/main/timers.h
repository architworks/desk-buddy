// Timers, alarms and the stopwatch. They run on the board, so they still work
// when the server is off.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

typedef struct { int id; bool alarm; char label[41]; } ring_t;

void timers_init(void);

// Carries out a command from the server. *data becomes the answer, or stays NULL.
bool timers_command(const char *name, const cJSON *args, cJSON **data);

bool timers_due(ring_t *ring);               // true once for each one that should ring now
void timers_words(char *text, size_t size);  // the countdown or stopwatch, or "" if neither runs
