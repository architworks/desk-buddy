// What the buddy remembers when the power is off.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char wifi_name[33];
    char wifi_password[65];
    char server[128];      // such as ws://my-mac.local:8000/ws
    char token[128];       // proves to the server that we are the buddy
    char clock_rule[48];   // the time zone, in the short form C understands
    int volume;            // 0 to 100
    int brightness;        // 10 to 100
    bool mic_off;
    bool words_only;       // answers appear on the screen, without the sound
} settings_t;

extern settings_t settings;

void settings_load(void);
void settings_save(void);
bool settings_complete(void);   // enough to get online?

// Timers and alarms keep their own list in the same place
size_t settings_read_blob(const char *name, void *data, size_t size);
void settings_write_blob(const char *name, const void *data, size_t size);
