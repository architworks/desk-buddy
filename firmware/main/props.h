// The extras around the face. Each one has an amount: 0 = hidden, 1 = fully there.
#pragma once
#include "draw.h"

typedef enum {
    CHEEKS, SPARKLES, BANG, DOUBLE_BANG, QUESTION, DOTDOTDOT, ZZZ, TEARS, BROWS,
    ANGER, STEAM, STAR, HEART, GLASSES, LAPTOP, SCRATCH, CHIN, LENS,
    BATTERY, SPINNER, WARNING,
    PROP_COUNT
} prop_t;

// x, y = middle of the face. t = seconds, which is what makes them move.
void props_draw(const float amount[PROP_COUNT], float x, float y, float t, colour_t eye_colour);

void props_hand(float x, float y, float angle);      // a closed hand, holding something

// The magnifying glass is drawn in two halves, with the enlarged eyes in between
#define LENS_RADIUS 43
void lens_back(float x, float y);
void lens_front(float x, float y);
