// Fingers on the glass. Turns them into taps, holds and swipes.
#pragma once

typedef enum { NO_TOUCH, TAP, HOLD, SWIPE_LEFT, SWIPE_RIGHT, SWIPE_UP, SWIPE_DOWN } gesture_t;
typedef struct { gesture_t gesture; int x, y; } touch_t;   // where the finger landed, in screen pixels

void touch_init(void);             // if the touch chip doesn't answer, Buddy goes on without it
touch_t touch_check(float dt);     // call once a frame. Reports each gesture once.
