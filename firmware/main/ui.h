// Draws the screens: what goes where, and how one turns into the next.
#pragma once

#include "touch.h"

void ui_init(void);
void ui_touch(const touch_t *touch, float dt);   // once a frame, before drawing it
void ui_frame(float dt);     // draw the next picture. dt = seconds since the last one
