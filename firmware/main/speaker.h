// Plays the server's voice, and rings.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ANY_SERVER_TURN (-1)

void speaker_init(void);
void speaker_expect(int turn);     // from now on, only accept sound that belongs to this turn
void speaker_add(int turn, const uint8_t *data, size_t bytes);   // 16-bit samples, 24 kHz
void speaker_finish(int turn);     // no more is coming: posts NOTE_PLAYED once it has been heard
void speaker_stop(void);           // silence, now
void speaker_ring(bool on);
void speaker_chime(void);          // a soft "I'm listening"
float speaker_loudness(void);      // 0 to 1, for moving the mouth

// For showing words while they are heard. In seconds of this answer's sound.
float speaker_played(void);
float speaker_waiting(void);       // here, but not heard yet
bool speaker_has_all(void);        // no more sound is coming
