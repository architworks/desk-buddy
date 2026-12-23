// Things the buddy does on his own when nobody needs him: he reads, eats, plays...
#pragma once
#include <stdbool.h>
#include "face.h"

typedef enum { NO_ACT, READING, MUSIC, COOKIE, CHAI, BALL, NAP, ACT_COUNT } act_t;

// Once a frame. free: nobody needs him, so he may start or carry on. If not, he
// drops everything at once. hour: he likes some things at some times of the day.
act_t acts_update(float dt, bool free, int hour);
void acts_start(act_t act);       // now, instead of when he feels like it

mood_t acts_mood(void);
float acts_mouth(void);           // how far his mouth is open: chewing
float acts_tilt(void);            // how far his head leans, as an angle
float acts_bounce(void);          // and how far it goes up and down, in pixels

void acts_draw(void);             // in front of his face, in the same view as the face
void acts_draw_ball(void);        // in screen pixels
