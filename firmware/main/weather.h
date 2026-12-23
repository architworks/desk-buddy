// The weather, from our own server every 15 minutes.
#pragma once
#include <stdbool.h>
#include <time.h>

typedef enum { SKY_CLEAR, SKY_PARTLY_CLOUDY, SKY_CLOUDY, SKY_FOG, SKY_DRIZZLE, SKY_RAIN, SKY_SNOW, SKY_STORM } sky_t;

#define UNKNOWN (-1000)      // in place of a number we don't have

typedef struct {
    time_t updated;          // 0 = we have no weather
    sky_t sky;
    bool daylight;
    int temp, high, low, rain;
    // Minutes after midnight. Saved on the board, so we know them without the server too.
    int sunrise, sunset;

    int hour_count, day_count;
    struct { int hour, temp; } hours[7];             // every second hour, starting with this one
    struct { int weekday, high, low; sky_t sky; } days[3];     // the days after today. weekday: 0 = Sunday
} weather_t;

void weather_init(void);
bool weather_tick(bool may_fetch);   // call often. true = there is something new
const weather_t *weather(void);
sky_t weather_sky(const char *name); // from the server's word for it
