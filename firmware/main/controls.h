// The page with volume, brightness, the microphone and "words only".
#pragma once
#include <stdbool.h>
#include "touch.h"

void controls_draw(float seen);
bool controls_touch(const touch_t *t);   // true = close the page
