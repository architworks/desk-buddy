#include "face.h"
#include <math.h>
#include "esp_random.h"
#include "moods.h"

#define PI 3.14159265f

static const colour_t BLACK = { 0, 0, 0 };
static const colour_t WHITE = { 255, 255, 255 };

// Everything we see, as numbers. Every field is a float (loops are floats too),
// so the springs can treat the whole thing as one long array.
typedef struct {
    loop_t left, right, mouth;
    colour_t eye_colour, mouth_colour;
    float fill;                       // eyes: 1 = solid, 0 = outline
    float left_pupil, right_pupil, look_x, look_y;
    float eyes_y, mouth_x, mouth_y, face_x;
    float size;                       // 1 = normal, 0 = no face
    float blinks;                     // 1 = this mood blinks
    float bob, bob_speed;
    float glance_x, glance_y;         // the idle looking around, -1 to 1
    float props[PROP_COUNT];
} face_t;

#define NUMBERS ((int)(sizeof(face_t) / sizeof(float)))

static face_t goal[2];                // the two poses of the current mood
static face_t current;                // what is on the screen right now
static face_t speed;                  // how fast each of those numbers is changing

static mood_t mood = MOOD_IDLE;
static float t;                       // seconds, for everything that repeats
static float breath;                  // where we are in the breathing cycle
static float pose_time;               // how long we have been in this mood
static float next_blink = 2, blink_time = -1;
static float next_glance = 1.5f;
static float talk;                    // how far speaking opens the mouth, 0 to 1

// ---- From the mood table to numbers -----------------------------------

static colour_t colour(uint32_t rgb)
{
    if (rgb == 0) rgb = 0xE6F2FF;     // icy white
    return (colour_t){ rgb >> 16, (rgb >> 8) & 255, rgb & 255 };
}

// Put a pose into a face. Anything the pose leaves out stays as it was.
static void apply(const pose_t *p, face_t *f)
{
    if (p->pupil) f->left_pupil = f->right_pupil = p->pupil;
    if (p->eye.kind) {
        shape_make(&p->eye, &f->left);
        f->right = f->left;
        shape_mirror(&f->right);
    }
    if (p->right_eye.kind) {
        shape_make(&p->right_eye, &f->right);
        shape_mirror(&f->right);
        f->right_pupil = p->right_eye.kind == ROUND_ ? f->left_pupil : 0;   // none in a wink
    }
    if (p->mouth.kind) shape_make(&p->mouth, &f->mouth);
    if (p->look_x)  f->look_x = p->look_x;
    if (p->look_y)  f->look_y = p->look_y;
    if (p->eyes_y)  f->eyes_y = p->eyes_y;
    if (p->mouth_x) f->mouth_x = p->mouth_x;
    if (p->mouth_y) f->mouth_y = p->mouth_y;
    if (p->face_x)  f->face_x = p->face_x;
}

void face_set_mood(mood_t new_mood)
{
    const mood_info_t *m = &mood_table[new_mood];
    mood = new_mood;
    pose_time = 0;
    next_blink = 2;
    next_glance = 1.2f;

    goal[0] = (face_t){
        .eye_colour = colour(m->eye_colour),
        .mouth_colour = colour(m->mouth_colour),
        .fill = m->outline ? 0 : 1,
        .size = m->no_face ? 0 : 1,
        .blinks = m->blinks ? 1 : 0,
        .bob = m->bob,
        .bob_speed = m->bob_speed,
    };
    for (int i = 0; i < PROP_COUNT; i++) goal[0].props[i] = m->props[i];
    apply(&m->pose, &goal[0]);

    goal[1] = goal[0];                // the second pose starts as a copy of the first
    apply(&m->second, &goal[1]);
}

void face_init(void)
{
    face_set_mood(MOOD_IDLE);
    current = goal[0];
}

const char *face_mood_name(mood_t m) { return mood_table[m].name; }

// ---- Movement ----------------------------------------------------------

#define STIFFNESS 150.0f   // how hard the springs pull
#define DAMPING    19.0f   // how much they are slowed down, so they don't wobble

static float between(float low, float high)   // a random number from low to high
{
    return low + (high - low) * (esp_random() & 0xFFFF) / 65535.0f;
}

// Opens fast and closes slower, like a real mouth
void face_talk(float loudness, float dt)
{
    talk += (loudness - talk) * fminf(dt * (loudness > talk ? 30 : 12), 1);
}

void face_look(float x, float y)
{
    goal[0].glance_x = goal[1].glance_x = x;
    goal[0].glance_y = goal[1].glance_y = y;
    next_glance = 0.5f;
}

void face_update(float dt)
{
    const mood_info_t *m = &mood_table[mood];
    t += dt;
    if (t > 3600) t -= 3600;          // keep it small, so it stays precise
    pose_time += dt;

    // 1. Which of the two poses are we heading for?
    int pose = 0;
    if (m->hold > 0) pose = fmodf(pose_time, m->hold + m->hold_second) >= m->hold;
    face_t *to = &goal[pose];

    // 2. Now and then, look somewhere else. Half the time, look back at the viewer.
    next_glance -= dt;
    if (next_glance < 0) {
        bool away = between(0, 1) < 0.6f;
        goal[0].glance_x = goal[1].glance_x = away ? between(-1, 1) : 0;
        goal[0].glance_y = goal[1].glance_y = away ? between(-1, 1) : 0;
        next_glance = between(0.9f, 3.2f);
    }

    // 3. Blink every few seconds, sometimes twice in a row
    next_blink -= dt;
    if (next_blink < 0) {
        blink_time = 0;
        next_blink = between(0, 1) < 0.2f ? 0.3f : between(2, 5);
    }
    if (blink_time >= 0) blink_time += dt;
    if (blink_time > 0.24f) blink_time = -1;

    // 4. The springs: pull every number towards its goal
    float *now = (float *)&current, *v = (float *)&speed;
    const float *target = (const float *)to;
    for (int i = 0; i < NUMBERS; i++) {
        float pull = (target[i] - now[i]) * STIFFNESS - v[i] * DAMPING;
        v[i] += pull * dt;
        now[i] += v[i] * dt;
    }

    // 5. Breathing
    breath += current.bob_speed * dt;
    breath -= floorf(breath);
}

// How closed are the eyes? 0 = open, 1 = shut. Closes fast, opens slower.
static float blink_amount(void)
{
    if (blink_time < 0) return 0;
    if (blink_time < 0.08f) return blink_time / 0.08f;
    if (blink_time < 0.11f) return 1;
    return fmaxf(0, 1 - (blink_time - 0.11f) / 0.13f);
}

// ---- Drawing -----------------------------------------------------------

#define PEN 4.0f        // thickness of the lines (half)
#define EYES_APART 46   // from the middle of the face to each eye

static void draw_eye(const loop_t *shape, float pupil, float cx, float cy, float zoom)
{
    const face_t *f = &current;
    float shut = blink_amount() * fminf(fmaxf(f->blinks, 0), 1);
    float size = f->size * zoom, pen = PEN * size;
    if (size < 0.03f) return;

    loop_t eye;                       // squash it flat to blink
    shape_scale(shape, size * (1 + 0.1f * shut), size * (1 - 0.97f * shut), &eye);
    dot_t placed[DOTS];
    for (int i = 0; i < DOTS; i++) placed[i] = (dot_t){ cx + eye.dot[i].x, cy + eye.dot[i].y };

    draw_solid(placed, DOTS, pen, f->eye_colour, f->fill);
    if (f->fill < 0.99f) draw_path(placed, DOTS, true, pen, f->eye_colour, 1);

    float r = pupil * size * (1 - shut);
    float x = cx + (f->look_x + f->glance_x * 6) * size;
    float y = cy + (f->look_y + f->glance_y * 5) * size;
    draw_circle_inside(&eye, cx, cy, pen, x, y, r, BLACK);
    if (r > 8) draw_circle(x + r * 0.34f, y - r * 0.36f, r * 0.3f, WHITE, 1);   // shine
}

colour_t face_eye_colour(void) { return current.eye_colour; }

void face_draw(void)
{
    const face_t *f = &current;
    float x = FACE_SIZE / 2 + f->face_x + f->glance_x * 7;
    float y = 106 + f->glance_y * 3 + sinf(2 * PI * breath) * f->bob;
    float eyes_y = y + f->eyes_y;

    draw_eye(&f->left, f->left_pupil, x - EYES_APART, eyes_y, 1);
    draw_eye(&f->right, f->right_pupil, x + EYES_APART, eyes_y, 1);

    if (f->size > 0.03f) {
        float mx = x + f->mouth_x, my = y + 38 + f->mouth_y;
        dot_t mouth[DOTS];
        for (int i = 0; i < DOTS; i++) {
            // The dots along the bottom drop when speaking, most in the middle
            float drop = 0;
            if (i >= DOTS / 2) {
                float along = (i - DOTS / 2) / (DOTS / 2 - 1.0f);
                drop = 40 * along * (1 - along) * talk;
            }
            mouth[i] = (dot_t){ mx + f->mouth.dot[i].x * f->size, my + (f->mouth.dot[i].y + drop) * f->size };
        }
        draw_solid(mouth, DOTS, PEN * 0.9f * f->size, f->mouth_colour, 1);
    }

    float lens = f->props[LENS];
    if (lens > 0.02f) {               // it moves from eye to eye, and enlarges what is under it
        float side = fminf(fmaxf(sinf(t * 0.9f) * 4, -1), 1);
        float lx = x + EYES_APART * side + (1 - lens) * 170;
        float ly = eyes_y + 1 + cosf(t * 2.2f) * 2 + (1 - lens) * 60;
        const float zoom = 1.3f;

        lens_back(lx, ly);
        draw_clip(lx, ly, LENS_RADIUS - 1);
        draw_eye(&f->left, f->left_pupil, lx + (x - EYES_APART - lx) * zoom, ly + (eyes_y - ly) * zoom, zoom);
        draw_eye(&f->right, f->right_pupil, lx + (x + EYES_APART - lx) * zoom, ly + (eyes_y - ly) * zoom, zoom);
        draw_clip_off();
        lens_front(lx, ly);
    }
    props_draw(f->props, x, y, t, f->eye_colour);
}
