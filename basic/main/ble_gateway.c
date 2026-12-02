#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "ble_gateway.h"

#define DEVICE_NAME "ESP_NIMBLE_SERVER"
#define SERVICE_UUID 0xABF0
#define CHARACTERISTIC_UUID 0xABF1

static const char *TAG = "BLE";
static uint8_t own_addr_type;
static uint16_t characteristic_handle;
static uint16_t subscribers[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
static portMUX_TYPE subscribers_lock = portMUX_INITIALIZER_UNLOCKED;

void ble_store_config_init(void);

static void set_subscription(uint16_t conn_handle, bool subscribed)
{
	portENTER_CRITICAL(&subscribers_lock);
	for (size_t i = 0; i < CONFIG_BT_NIMBLE_MAX_CONNECTIONS; i++) {
		if (subscribers[i] == conn_handle) {
			if (!subscribed) subscribers[i] = BLE_HS_CONN_HANDLE_NONE;
			portEXIT_CRITICAL(&subscribers_lock);
			return;
		}
	}
	if (subscribed) {
		for (size_t i = 0; i < CONFIG_BT_NIMBLE_MAX_CONNECTIONS; i++) {
			if (subscribers[i] == BLE_HS_CONN_HANDLE_NONE) {
				subscribers[i] = conn_handle;
				portEXIT_CRITICAL(&subscribers_lock);
				return;
			}
		}
	}
	portEXIT_CRITICAL(&subscribers_lock);
	if (subscribed) ESP_LOGE(TAG, "No free subscription slot");
}

static int gap_event(struct ble_gap_event *event, void *arg);

static void advertise(void)
{
	struct ble_hs_adv_fields fields = {0};
	struct ble_gap_adv_params params = {0};
	const char *name = ble_svc_gap_device_name();
	ble_uuid16_t uuid = BLE_UUID16_INIT(SERVICE_UUID);

	fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
	fields.name = (uint8_t *)name;
	fields.name_len = strlen(name);
	fields.name_is_complete = 1;
	fields.uuids16 = &uuid;
	fields.num_uuids16 = 1;
	fields.uuids16_is_complete = 1;
	int rc = ble_gap_adv_set_fields(&fields);
	if (rc == 0) {
		params.conn_mode = BLE_GAP_CONN_MODE_UND;
		params.disc_mode = BLE_GAP_DISC_MODE_GEN;
		rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
	}
	if (rc != 0) ESP_LOGE(TAG, "Advertising failed: %d", rc);
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
	switch (event->type) {
	case BLE_GAP_EVENT_CONNECT:
		ESP_LOGI(TAG, "Connection status: %d", event->connect.status);
		if (event->connect.status != 0 || CONFIG_BT_NIMBLE_MAX_CONNECTIONS > 1) {
			advertise();
		}
		break;
	case BLE_GAP_EVENT_DISCONNECT:
		set_subscription(event->disconnect.conn.conn_handle, false);
		advertise();
		break;
	case BLE_GAP_EVENT_ADV_COMPLETE:
		advertise();
		break;
	case BLE_GAP_EVENT_SUBSCRIBE:
		if (event->subscribe.attr_handle == characteristic_handle) {
			set_subscription(event->subscribe.conn_handle, event->subscribe.cur_notify);
		}
		break;
	default:
		break;
	}
	return 0;
}

static void on_reset(int reason)
{
	ESP_LOGE(TAG, "NimBLE reset: %d", reason);
	portENTER_CRITICAL(&subscribers_lock);
	for (size_t i = 0; i < CONFIG_BT_NIMBLE_MAX_CONNECTIONS; i++) {
		subscribers[i] = BLE_HS_CONN_HANDLE_NONE;
	}
	portEXIT_CRITICAL(&subscribers_lock);
}

static void on_sync(void)
{
	int rc = ble_hs_util_ensure_addr(0);
	if (rc == 0) rc = ble_hs_id_infer_auto(0, &own_addr_type);
	if (rc != 0) {
		ESP_LOGE(TAG, "Cannot determine BLE address: %d", rc);
		return;
	}
	advertise();
}

static int characteristic_access(uint16_t conn_handle, uint16_t attr_handle,
		struct ble_gatt_access_ctxt *ctxt, void *arg)
{
	if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return 0;
	if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
#if CONFIG_SENDER
	uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
	uint8_t input[LORA_MAX_PAYLOAD];
	uint8_t output[LORA_MAX_PAYLOAD];
	if (length > sizeof(input)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
	if (os_mbuf_copydata(ctxt->om, 0, length, input) != 0) return BLE_ATT_ERR_UNLIKELY;
	size_t output_len = 0;
	for (size_t i = 0; i < length; i++) {
		if (input[i] != '\r' && input[i] != '\n') output[output_len++] = input[i];
	}
	if (output_len && xMessageBufferSend(ble_to_lora, output, output_len, 0) != output_len) {
		ESP_LOGE(TAG, "LoRa output buffer full; BLE write rejected");
		return BLE_ATT_ERR_INSUFFICIENT_RES;
	}
	return 0;
#else
	return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
#endif
}

static const struct ble_gatt_svc_def services[] = {
	{
		.type = BLE_GATT_SVC_TYPE_PRIMARY,
		.uuid = BLE_UUID16_DECLARE(SERVICE_UUID),
		.characteristics = (struct ble_gatt_chr_def[]) {
			{
				.uuid = BLE_UUID16_DECLARE(CHARACTERISTIC_UUID),
				.access_cb = characteristic_access,
				.val_handle = &characteristic_handle,
				.flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
			},
			{0}
		},
	},
	{0}
};

static void host_task(void *arg)
{
	nimble_port_run();
	nimble_port_freertos_deinit();
}

void ble_gateway_task(void *arg)
{
	for (size_t i = 0; i < CONFIG_BT_NIMBLE_MAX_CONNECTIONS; i++) {
		subscribers[i] = BLE_HS_CONN_HANDLE_NONE;
	}
	esp_err_t err = nimble_port_init();
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "NimBLE initialization failed: %s", esp_err_to_name(err));
		vTaskDelete(NULL);
		return;
	}
	ble_hs_cfg.reset_cb = on_reset;
	ble_hs_cfg.sync_cb = on_sync;
	ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
	ble_svc_gap_init();
	ble_svc_gatt_init();
	int rc = ble_gatts_count_cfg(services);
	if (rc == 0) rc = ble_gatts_add_svcs(services);
	if (rc == 0) rc = ble_svc_gap_device_name_set(DEVICE_NAME);
	if (rc != 0) {
		ESP_LOGE(TAG, "BLE service initialization failed: %d", rc);
		vTaskDelete(NULL);
		return;
	}
	ble_store_config_init();
	nimble_port_freertos_init(host_task);

	uint8_t buf[LORA_MAX_PAYLOAD + 2];
	while (1) {
		size_t length = xMessageBufferReceive(lora_to_ble, buf, LORA_MAX_PAYLOAD, portMAX_DELAY);
		buf[length++] = '\r';
		buf[length++] = '\n';
		uint16_t handles[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
		portENTER_CRITICAL(&subscribers_lock);
		memcpy(handles, subscribers, sizeof(handles));
		portEXIT_CRITICAL(&subscribers_lock);
		for (size_t i = 0; i < CONFIG_BT_NIMBLE_MAX_CONNECTIONS; i++) {
			if (handles[i] == BLE_HS_CONN_HANDLE_NONE) continue;
			uint16_t mtu = ble_att_mtu(handles[i]);
			if (mtu <= 3) {
				ESP_LOGW(TAG, "Cannot notify connection %u: invalid MTU", handles[i]);
				continue;
			}
			for (size_t offset = 0; offset < length;) {
				size_t chunk = length - offset;
				if (chunk > mtu - 3) chunk = mtu - 3;
				struct os_mbuf *om = ble_hs_mbuf_from_flat(buf + offset, chunk);
				if (!om) {
					ESP_LOGE(TAG, "Cannot allocate BLE notification");
					break;
				}
				rc = ble_gatts_notify_custom(handles[i], characteristic_handle, om);
				if (rc != 0) {
					ESP_LOGW(TAG, "Notification failed for %u: %d", handles[i], rc);
					break;
				}
				offset += chunk;
			}
		}
	}
}
