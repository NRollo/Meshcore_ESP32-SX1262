#pragma once
#include "FreeRTOS.h"
static inline void vTaskDelay(int t) { (void)t; }
static inline int xTaskCreate(void (*fn)(void *), const char *n, int s, void *a, int p, TaskHandle_t *h) { return pdPASS; }
static inline void vTaskDelete(void *h) { (void)h; }
