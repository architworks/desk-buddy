// The screen: knows about pins and SPI, and nothing about faces.
#pragma once
#include <stdint.h>

#define SCREEN_W 240
#define SCREEN_H 240

// Our picture, one RGB565 number per pixel. Drawing changes this array.
// Nothing appears on the glass until screen_show() sends it.
extern uint16_t picture[SCREEN_H][SCREEN_W];

void screen_init(void);
void screen_show(int top, int bottom);   // send these rows, both included
