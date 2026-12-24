// The face: moods, how one turns into the next, and what keeps them alive.
#pragma once
#include "draw.h"

typedef enum {
    MOOD_IDLE, MOOD_HAPPY, MOOD_CALM, MOOD_EXCITED, MOOD_CONTENT, MOOD_SHY, MOOD_WINK,
    MOOD_CURIOUS, MOOD_THINKING, MOOD_CONFUSED, MOOD_FOCUSED, MOOD_SURPRISED, MOOD_BORED,
    MOOD_SAD, MOOD_GRUMPY, MOOD_SLEEPY, MOOD_ASLEEP,
    MOOD_LISTENING, MOOD_READING, MOOD_MUSIC, MOOD_MUNCH, MOOD_SIP, MOOD_CHASE,
    MOOD_RUBBED,
    MOOD_CHARGING, MOOD_BUSY, MOOD_ERROR,
    MOOD_COUNT        // not a mood: always equals how many there are
} mood_t;

void face_init(void);
void face_set_mood(mood_t mood);
const char *face_mood_name(mood_t mood);
void face_talk(float loudness, float dt);   // open the mouth while speaking: 0 to 1
void face_look(float x, float y);           // look there for now, instead of around: -1 to 1
void face_update(float dt);   // move everything on by dt seconds

// Draws in a square of 240 x 240 units. draw_view() decides how big that is on
// the screen, and where. Some extras slide in from outside the square.
#define FACE_SIZE 240
void face_draw(void);
colour_t face_eye_colour(void);
