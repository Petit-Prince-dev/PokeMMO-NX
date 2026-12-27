#pragma once
#include <stdbool.h>

// Install or update before the client owns the window or opens files.
// Only return true when a client is ready to launch.
bool clientUpdateBeforeLaunch(bool network_ready);
const char *clientUpdateFailure(void);
