/* The example of ESP-IDF
 *
 * This sample code is in the public domain.
 */

#include <stdio.h>
#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "ra01s.h"

#if CONFIG_BT_NIMBLE_ENABLED
#include "freertos/message_buffer.h"
#include "nvs_flash.h"
#include "ble_gateway.h"

MessageBufferHandle_t ble_to_lora;
MessageBufferHandle_t lora_to_ble;
#endif

static const char *TAG = "MAIN";

#if CONFIG_MESHCORE_COMPANION
#include "mc_companion.h"

void app_main()
{
	ESP_ERROR_CHECK(nvs_flash_init());
	if (!mc_companion_start()) {
		ESP_LOGE(TAG, "Failed to start the MeshCore companion");
	}
}
#else // !CONFIG_MESHCORE_COMPANION

#if CONFIG_SENDER
void task_tx(void *pvParameters)
{
	ESP_LOGI(pcTaskGetName(NULL), "Start");
	uint8_t buf[255]; // Maximum Payload size of SX1261/62/68 is 255
	while(1) {
#if CONFIG_BT_NIMBLE_ENABLED
		size_t txLen = xMessageBufferReceive(ble_to_lora, buf, sizeof(buf), portMAX_DELAY);
#else
		TickType_t nowTick = xTaskGetTickCount();
		int txLen = sprintf((char *)buf, "Hello World %"PRIu32, nowTick);
#endif

		// Wait for transmission to complete
		if (LoRaSend(buf, txLen, SX126x_TXMODE_SYNC) == false) {
			ESP_LOGE(pcTaskGetName(NULL),"LoRaSend fail");
		} else {
			ESP_LOGI(pcTaskGetName(NULL), "%u byte packet sent", (unsigned)txLen);
		}

		// Do not wait for the transmission to be completed
		//LoRaSend(buf, txLen, SX126x_TXMODE_ASYNC );

		int lost = GetPacketLost();
		if (lost != 0) {
			ESP_LOGW(pcTaskGetName(NULL), "%d packets lost", lost);
		}

#if !CONFIG_BT_NIMBLE_ENABLED
		vTaskDelay(pdMS_TO_TICKS(1000));
#endif
	} // end while

	// never reach here
	vTaskDelete( NULL );
}
#endif // CONFIG_SENDER



#if CONFIG_RECEIVER
void task_rx(void *pvParameters)
{
	ESP_LOGI(pcTaskGetName(NULL), "Start");
	uint8_t buf[255]; // Maximum Payload size of SX1261/62/68 is 255
	while(1) {
		uint8_t rxLen = LoRaReceive(buf, sizeof(buf));
		if ( rxLen > 0 ) { 
			ESP_LOGI(pcTaskGetName(NULL), "%d byte packet received:[%.*s]", rxLen, rxLen, buf);

			int8_t rssi, snr;
			GetPacketStatus(&rssi, &snr);
			ESP_LOGI(pcTaskGetName(NULL), "rssi=%d[dBm] snr=%d[dB]", rssi, snr);
#if CONFIG_BT_NIMBLE_ENABLED
			if (xMessageBufferSend(lora_to_ble, buf, rxLen, 0) != rxLen) {
				ESP_LOGE(pcTaskGetName(NULL), "BLE output buffer full; packet dropped");
			}
#endif
		}
		vTaskDelay(1); // Avoid WatchDog alerts
	} // end while

	// never reach here
	vTaskDelete( NULL );
}
#endif // CONFIG_RECEIVER

void app_main()
{
#if CONFIG_BT_NIMBLE_ENABLED
	ESP_ERROR_CHECK(nvs_flash_init());
	ble_to_lora = xMessageBufferCreate(1024);
	lora_to_ble = xMessageBufferCreate(1024);
	if (!ble_to_lora || !lora_to_ble) {
		ESP_LOGE(TAG, "Failed to create gateway message buffers");
		if (ble_to_lora) vMessageBufferDelete(ble_to_lora);
		if (lora_to_ble) vMessageBufferDelete(lora_to_ble);
		return;
	}
#endif
	// Initialize LoRa
	LoRaInit();
	int8_t txPowerInDbm = 22;

	uint32_t frequencyInHz = 0;
#if CONFIG_433MHZ
	frequencyInHz = 433000000;
	ESP_LOGI(TAG, "Frequency is 433MHz");
#elif CONFIG_866MHZ
	frequencyInHz = 866000000;
	ESP_LOGI(TAG, "Frequency is 866MHz");
#elif CONFIG_915MHZ
	frequencyInHz = 915000000;
	ESP_LOGI(TAG, "Frequency is 915MHz");
#elif CONFIG_OTHER
	ESP_LOGI(TAG, "Frequency is %dMHz", CONFIG_OTHER_FREQUENCY);
	frequencyInHz = CONFIG_OTHER_FREQUENCY * 1000000;
#endif

#if CONFIG_USE_TCXO
	ESP_LOGW(TAG, "Enable TCXO");
	float tcxoVoltage = 3.3; // use TCXO
	bool useRegulatorLDO = true; // use DCDC + LDO
#else
	ESP_LOGW(TAG, "Disable TCXO");
	float tcxoVoltage = 0.0; // don't use TCXO
	bool useRegulatorLDO = false; // use only LDO in all modes
#endif

	//LoRaDebugPrint(true);
	if (LoRaBegin(frequencyInHz, txPowerInDbm, tcxoVoltage, useRegulatorLDO) != 0) {
		ESP_LOGE(TAG, "Does not recognize the module");
		while(1) {
			vTaskDelay(1);
		}
	}
	
	uint8_t spreadingFactor = 7;
	uint8_t bandwidth = 4;
	uint8_t codingRate = 1;
	uint16_t preambleLength = 8;
	uint8_t payloadLen = 0;
	bool crcOn = true;
	bool invertIrq = false;
#if CONFIG_ADVANCED
	spreadingFactor = CONFIG_SF_RATE;
	bandwidth = CONFIG_BANDWIDTH;
	codingRate = CONFIG_CODING_RATE;
#endif
	LoRaConfig(spreadingFactor, bandwidth, codingRate, preambleLength, payloadLen, crcOn, invertIrq);

#if CONFIG_BT_NIMBLE_ENABLED
	BaseType_t ble_task_created = xTaskCreate(ble_gateway_task, "BLE", 4096, NULL, 5, NULL);
	if (ble_task_created != pdPASS) {
		ESP_LOGE(TAG, "Failed to create BLE task");
		return;
	}
#endif
#if CONFIG_SENDER
	xTaskCreate(&task_tx, "TX", 1024*4, NULL, 5, NULL);
#endif
#if CONFIG_RECEIVER
	xTaskCreate(&task_rx, "RX", 1024*4, NULL, 5, NULL);
#endif
}

#endif // CONFIG_MESHCORE_COMPANION
