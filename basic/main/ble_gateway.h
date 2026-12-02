#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"

#define LORA_MAX_PAYLOAD 255

extern MessageBufferHandle_t ble_to_lora;
extern MessageBufferHandle_t lora_to_ble;

void ble_gateway_task(void *arg);
