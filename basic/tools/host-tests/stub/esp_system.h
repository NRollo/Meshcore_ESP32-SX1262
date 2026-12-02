#pragma once
#include <stdio.h>
#include <stdlib.h>
static inline void esp_restart(void) { printf("RESTART\n"); exit(0); }
