#include "moods.h"

#define PINK  0xFF86A3
#define AQUA  0x74E0FF
#define LILAC 0xCDB8FF
#define PEACH 0xFFC48A
#define CORAL 0xFF7A66

const mood_info_t mood_table[MOOD_COUNT] = {
    [MOOD_IDLE] = {
        .name = "idle",
        .pose = { .eye = ROUND(19, 24), .mouth = BOWL(11, 6), .pupil = 12 },
        .blinks = true, .bob = 2, .bob_speed = 0.3f,
        .props = { [CHEEKS] = 0.8f },
    },
    [MOOD_HAPPY] = {                    // laughing: the mouth opens and closes
        .name = "happy",
        .pose   = { .eye = HILL(20, 20), .mouth = GRIN(21, 22), .mouth_y = 2 },
        .second = { .eye = HILL(20, 16), .mouth = GRIN(19, 14), .mouth_y = 1 },
        .hold = 0.7f, .hold_second = 0.25f,
        .mouth_colour = PINK, .bob = 3, .bob_speed = 1,
        .props = { [SPARKLES] = 1 },
    },
    [MOOD_CALM] = {                     // slow breathing
        .name = "calm",
        .pose = { .eye = BOWL(20, 15), .mouth = BOWL(12, 6) },
        .bob = 4, .bob_speed = 0.2f,
        .props = { [CHEEKS] = 1 },
    },
    [MOOD_EXCITED] = {
        .name = "excited",
        .pose   = { .eye = ARROW(8.5f, 16), .mouth = GRIN(17, 24), .mouth_y = 4 },
        .second = { .eye = ARROW(8.5f, 12), .mouth = GRIN(19, 17), .mouth_y = 3 },
        .hold = 0.3f, .hold_second = 0.2f,
        .mouth_colour = PINK, .bob = 5, .bob_speed = 2.2f,
        .props = { [DOUBLE_BANG] = 1 },
    },
    [MOOD_CONTENT] = {                  // the smile grows and relaxes
        .name = "content",
        .pose   = { .eye = HILL(20, 17), .mouth = BOWL(15, 10) },
        .second = { .eye = HILL(20, 20), .mouth = BOWL(18, 13) },
        .hold = 1.6f, .hold_second = 1.2f,
        .bob = 2.5f, .bob_speed = 0.35f,
        .props = { [CHEEKS] = 1, [HEART] = 1 },
    },
    [MOOD_RUBBED] = {                   // sways along with the finger, eyes shut
        .name = "rubbed",
        .pose   = { .eye = HILL(21, 20), .mouth = GRIN(20, 20), .mouth_y = 3, .face_x = -7 },
        .second = { .eye = HILL(21, 17), .mouth = GRIN(22, 24), .face_x = 7 },
        .hold = 0.4f, .hold_second = 0.4f,
        .mouth_colour = PINK, .bob = 3, .bob_speed = 1.2f,
        .props = { [CHEEKS] = 1.4f, [HEART] = 1.3f },
    },
    [MOOD_SHY] = {                      // turns away one side, then the other
        .name = "shy",
        .pose   = { .eye = HILL(19, 15), .mouth = BOWL(9, 4), .eyes_y = 4, .mouth_y = 2, .face_x = -8 },
        .second = { .face_x = 8 },
        .hold = 1.8f, .hold_second = 1.8f,
        .bob = 1.5f, .bob_speed = 0.5f,
        .props = { [CHEEKS] = 1.35f },
    },
    [MOOD_WINK] = {                     // the right eye keeps opening and winking
        .name = "wink",
        .pose   = { .eye = ROUND(19, 24), .right_eye = ARROW(8.5f, 16), .mouth = GRIN(16, 14),
                    .pupil = 12, .mouth_y = 2 },
        .second = { .right_eye = ROUND(19, 24) },
        .hold = 1.1f, .hold_second = 1.3f,
        .mouth_colour = PINK, .bob = 2, .bob_speed = 0.5f,
        .props = { [STAR] = 1 },
    },
    [MOOD_CURIOUS] = {
        .name = "curious",
        .pose = { .eye = ROUND(18, 27), .mouth = BOWL(9, 5), .mouth_x = -14, .mouth_y = 10 },
        .eye_colour = AQUA, .mouth_colour = AQUA,
        .blinks = true, .bob = 1.2f, .bob_speed = 0.3f,
        .props = { [LENS] = 1 },
    },
    [MOOD_THINKING] = {                 // looks up to one side, then the other
        .name = "thinking",
        .pose   = { .eye = ROUND(19, 24), .mouth = FLAT(8, -2.5f), .pupil = 12,
                    .look_x = 6, .look_y = -9, .eyes_y = -4, .mouth_x = 4, .mouth_y = -2 },
        .second = { .mouth = FLAT(7, 1.5f), .look_x = -6 },
        .hold = 2.4f, .hold_second = 1.6f,
        .eye_colour = LILAC, .mouth_colour = LILAC,
        .blinks = true, .bob = 1.5f, .bob_speed = 0.3f,
        .props = { [CHIN] = 1, [DOTDOTDOT] = 1 },
    },
    [MOOD_CONFUSED] = {
        .name = "confused",
        .pose   = { .eye = ROUND(19, 24), .mouth = HILL(8, 5), .pupil = 12,
                    .look_x = 4, .look_y = -6, .eyes_y = 14, .mouth_y = 14 },
        .second = { .mouth = FLAT(8, 2), .look_x = -5 },
        .hold = 1.8f, .hold_second = 1.2f,
        .eye_colour = PEACH, .mouth_colour = PEACH,
        .blinks = true, .bob = 1.5f, .bob_speed = 0.3f,
        .props = { [SCRATCH] = 1, [QUESTION] = 1 },
    },
    [MOOD_FOCUSED] = {
        .name = "focused",
        .pose = { .eye = ROUND(4.5f, 5.5f), .mouth = FLAT(6, 0.1f), .mouth_y = 2 },
        .blinks = true, .bob = 0.8f, .bob_speed = 0.3f,
        .props = { [GLASSES] = 1, [LAPTOP] = 1 },
    },
    [MOOD_SURPRISED] = {                // the eyes widen
        .name = "surprised",
        .pose   = { .eye = ROUND(15, 23), .mouth = ROUND(6, 9), .mouth_y = 6 },
        .second = { .eye = ROUND(17, 26), .mouth = ROUND(7, 12) },
        .hold = 0.8f, .hold_second = 0.5f,
        .mouth_colour = PINK, .outline = true, .blinks = true, .bob = 1.5f, .bob_speed = 0.6f,
        .props = { [BANG] = 1 },
    },
    [MOOD_BORED] = {                    // the pupils drift from side to side
        .name = "bored",
        .pose   = { .eye = LID(20, -5, -5, 15), .mouth = FLAT(8, -1.5f), .pupil = 6,
                    .look_x = 8, .look_y = -2, .mouth_y = -2 },
        .second = { .mouth = FLAT(8, 1.5f), .look_x = -8 },
        .hold = 2.2f, .hold_second = 2.2f,
        .blinks = true, .bob = 2, .bob_speed = 0.15f,
    },
    [MOOD_SAD] = {                      // the lip trembles
        .name = "sad",
        .pose   = { .eye = LID(15, 3, -7, 15), .mouth = HILL(9, 5), .pupil = 7,
                    .look_y = 4, .eyes_y = 4, .mouth_y = 6 },
        .second = { .mouth = HILL(7, 3) },
        .hold = 0.35f, .hold_second = 0.25f,
        .blinks = true, .bob = 2, .bob_speed = 0.25f,
        .props = { [BROWS] = 1, [TEARS] = 1 },
    },
    [MOOD_GRUMPY] = {                   // squints now and then
        .name = "grumpy",
        .pose   = { .eye = LID(20, -19, -1, 17), .mouth = HILL(13, 6), .eyes_y = 4, .mouth_y = 8 },
        .second = { .eye = LID(20, -12, 3, 15), .mouth = HILL(15, 8) },
        .hold = 1.8f, .hold_second = 0.7f,
        .eye_colour = CORAL, .mouth_colour = CORAL,
        .blinks = true, .bob = 1.2f, .bob_speed = 0.5f,
        .props = { [ANGER] = 1, [STEAM] = 1 },
    },
    [MOOD_SLEEPY] = {                   // a big yawn every few seconds
        .name = "sleepy",
        .pose   = { .eye = BOWL(18, 12), .mouth = ROUND(5, 3), .eyes_y = 4, .mouth_y = 6 },
        .second = { .eye = BOWL(18, 7), .mouth = ROUND(10, 14), .mouth_y = 11 },
        .hold = 2.2f, .hold_second = 1.3f,
        .mouth_colour = PINK, .bob = 3, .bob_speed = 0.22f,
        .props = { [ZZZ] = 1 },
    },
    [MOOD_ASLEEP] = {                   // breathing in and out
        .name = "asleep",
        .pose   = { .eye = BOWL(18, 9), .mouth = HILL(6, 4), .eyes_y = 12, .mouth_y = 14 },
        .second = { .mouth = ROUND(4, 3) },
        .hold = 2, .hold_second = 1.6f,
        .bob = 5, .bob_speed = 0.16f,
        .props = { [ZZZ] = 1 },
    },

    [MOOD_LISTENING] = {
        .name = "listening",
        .pose = { .eye = ROUND(18, 27), .mouth = BOWL(9, 5), .mouth_y = 4 },
        .eye_colour = AQUA, .mouth_colour = AQUA,
        .blinks = true, .bob = 1.2f, .bob_speed = 0.3f,
    },

    // What he looks like while he's busy on his own: see acts.c
    [MOOD_READING] = {
        .name = "reading",
        .pose = { .eye = ROUND(19, 24), .mouth = BOWL(8, 4), .pupil = 11, .look_y = 10, .mouth_y = -2 },
        .blinks = true, .bob = 1, .bob_speed = 0.3f,
        .props = { [GLASSES] = 1 },
    },
    [MOOD_MUSIC] = {
        .name = "music",
        .pose = { .eye = HILL(19, 17), .mouth = BOWL(14, 9) },
        .props = { [CHEEKS] = 1 },
    },
    [MOOD_MUNCH] = {
        .name = "munch",
        .pose = { .eye = ROUND(19, 24), .mouth = BOWL(9, 5), .pupil = 12, .look_x = 5, .look_y = 8 },
        .blinks = true, .bob = 1, .bob_speed = 0.3f,
        .props = { [CHEEKS] = 1.2f },
    },
    [MOOD_SIP] = {
        .name = "sip",
        .pose = { .eye = BOWL(19, 13), .mouth = ROUND(5, 4) },
        .bob = 1, .bob_speed = 0.3f,
        .props = { [CHEEKS] = 1.2f },
    },
    [MOOD_CHASE] = {
        .name = "chase",
        .pose = { .eye = ROUND(19, 24), .mouth = GRIN(15, 14), .pupil = 13, .mouth_y = 2 },
        .mouth_colour = PINK, .blinks = true, .bob = 2, .bob_speed = 1.2f,
        .props = { [CHEEKS] = 0.8f },
    },

    // Special states: a symbol in place of the face
    [MOOD_CHARGING] = {
        .name = "charging", .no_face = true,
        .pose = { .eye = BOWL(18, 9), .mouth = BOWL(11, 6) },
        .props = { [BATTERY] = 1 },
    },
    [MOOD_BUSY] = {
        .name = "busy", .no_face = true,
        .pose = { .eye = ROUND(19, 24), .mouth = FLAT(8, 0.1f) },
        .props = { [SPINNER] = 1 },
    },
    [MOOD_ERROR] = {
        .name = "error", .no_face = true,
        .pose = { .eye = ROUND(15, 23), .mouth = HILL(9, 5) },
        .props = { [WARNING] = 1 },
    },
};
