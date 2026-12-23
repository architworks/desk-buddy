// The sky behind the buddy: sunrise, sunset, rain and night.
#pragma once
#include <stdbool.h>

// hour: 0 to 24. sunrise and sunset too. wet: 1 = rain clouds. light: 1 = as it is, 0 = black.
// Paints the backdrop, which takes a while, so call it only when something changed.
void sky_paint(float hour, float sunrise, float sunset, float wet, float light);

void sky_rain(float t, bool umbrella, float strength);   // the falling drops: every frame
void sky_umbrella(float x, float y, float open);     // x, y = between his eyes. open: 0 to 1
