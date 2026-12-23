// Joins your Wi-Fi and stays on it, or makes a network of its own for setup.
#pragma once
#include <stdbool.h>
#include <stddef.h>

void wifi_join(void);                      // posts NOTE_WIFI_UP and NOTE_WIFI_DOWN
bool wifi_is_up(void);
void wifi_host(const char *name, const char *password);
void wifi_nearby(char *names, size_t size);  // the networks in range, one per line
