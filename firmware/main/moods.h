// The mood table. To add a mood: a name in face.h, and an entry in moods.c.
#pragma once
#include <stdint.h>
#include "face.h"
#include "props.h"
#include "shapes.h"

// One position of the face. Anything left out is 0, or "same as the first pose".
typedef struct {
    shape_t eye, right_eye, mouth;    // right_eye: only when it differs from the left one
    float pupil, look_x, look_y;      // pupil size, and where it looks
    float eyes_y, mouth_x, mouth_y;   // nudge from the usual place
    float face_x;                     // lean the whole face to one side
} pose_t;

typedef struct {
    const char *name;
    pose_t pose, second;              // the face goes back and forth between these two
    float hold, hold_second;          // seconds in each (hold = 0: only the first)
    uint32_t eye_colour, mouth_colour;   // 0xRRGGBB, left out = icy white
    float bob, bob_speed;             // breathing: pixels up and down, times a second
    bool outline, blinks, no_face;    // outline: eyes are rings
    float props[PROP_COUNT];
} mood_info_t;

extern const mood_info_t mood_table[MOOD_COUNT];
