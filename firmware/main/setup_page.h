// First-time setup: a web page the buddy serves to your phone.
#pragma once
#include <stdbool.h>

void setup_start(void);

// Is it safe to send our token to this address? Encrypted (wss://) always is.
// Unencrypted (ws://) only inside the home.
bool setup_address_ok(const char *address);
