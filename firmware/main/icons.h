// Small pictures made of lines. x, y is their middle, and they fit in a box of 24 pixels when size is 1.
#pragma once
#include "draw.h"
#include "weather.h"

void icon_sun(float x, float y, float size, colour_t c, float strength);
void icon_moon(float x, float y, float size, colour_t c, float strength);
void icon_cloud(float x, float y, float size, colour_t c, float strength);
void icon_bell(float x, float y, float size, colour_t c, float strength);
void icon_volume(float x, float y, float size, colour_t c, float strength);
void icon_mic(float x, float y, float size, colour_t c, float strength);
void icon_mic_off(float x, float y, float size, colour_t c, float strength);
void icon_words(float x, float y, float size, colour_t c, float strength);
void icon_cross(float x, float y, float size, colour_t c, float strength);
void icon_play(float x, float y, float size, colour_t c, float strength);
void icon_pause(float x, float y, float size, colour_t c, float strength);
void icon_sky(sky_t sky, bool daylight, float x, float y, float size, float strength);
