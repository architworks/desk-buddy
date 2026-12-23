// The connection to the server. The messages are explained in protocol/README.md.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIRST_SERVER_TURN 32768   // our own turns have lower numbers

void link_init(void);
void link_open(void);      // returns at once. Posts NOTE_LINK_UP or NOTE_LINK_DOWN later
void link_close(void);
bool link_is_open(void);   // open, or busy opening

// These wait in a queue until the connection is up, so the first words of a
// question aren't lost while we connect. Messages stay in order.
void link_send(const char *json);
void link_send_sound(int turn, const int16_t *samples, int count);
