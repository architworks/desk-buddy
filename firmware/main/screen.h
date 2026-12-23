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
void screen_brightness(int percent);

// The picture is split into tiles, and only tiles that changed are sent.
#define TILE_W 32      // 32 pixels are 64 bytes: one block of the PSRAM's cache
#define TILE_H 16
#define TILES_ACROSS (SCREEN_W / TILE_W)
#define TILES_DOWN   (SCREEN_H / TILE_H)

// Send the new picture. maybe_changed has a bit for each tile that was drawn on:
// a row of tiles in each number, the lowest bit on the left. The sending goes on
// in the background, so the next picture can be drawn meanwhile.
void screen_show(const uint16_t maybe_changed[TILES_DOWN]);
