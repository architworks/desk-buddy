// The screen: knows about pins and SPI, and nothing about faces.
#pragma once
#include <stdint.h>

// The screen lies on its side
#define SCREEN_W 480
#define SCREEN_H 320

// Our picture, one RGB565 number per pixel. Drawing changes this array.
// Nothing appears on the glass until screen_show() sends it.
extern uint16_t picture[SCREEN_H][SCREEN_W];

void screen_init(void);

// Send what changed in these rows, both included. The sending goes on in the
// background, so the next picture can be drawn meanwhile.
void screen_show(int top, int bottom);
