// Fingers on the glass. Turns them into taps, holds and swipes.
#pragma once
#include <stdbool.h>

typedef enum { NO_TOUCH, TAP, HOLD, SWIPE_LEFT, SWIPE_RIGHT, SWIPE_UP, SWIPE_DOWN } gesture_t;

typedef struct {
    gesture_t gesture;             // each finger gives one at most. Taps and swipes when it leaves, a hold while it's down.
    bool down;                     // there is a finger now
    int x, y;                      // where it landed, in screen pixels
    int now_x, now_y;              // where it is
    int turns;                     // how often it went back the way it came: rubbing
} touch_t;

void touch_init(void);             // if the touch chip doesn't answer, Buddy goes on without it
bool touch_works(void);
touch_t touch_check(float dt);     // call once a frame
