// What should be on the screen. Any part may call these; buddy.c does the drawing.
#pragma once
#include "face.h"

void show_mood(mood_t mood);
void show_words(const char *big, const char *small);   // under the face. "" = nothing
void show_page(const char *text);                      // words instead of the face. "" = back to the face
