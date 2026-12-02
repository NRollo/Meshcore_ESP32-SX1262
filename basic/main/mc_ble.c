#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "mc_crypto.h"
#include "mc_ble.h"

static const char *TAG = "MC_BLE";

#define FRAME_QUEUE_SIZE        8
#define RX_QUEUE_SIZE           8
#define BLE_WRITE_MIN_INTERVAL  30    /* ms between notifications */

/* Nordic UART service: 6E400001-B5A3-F393-E0A9-E50E24DCCA9E (RX = app writes, TX = app reads) */
static const ble_uuid128_t svc_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                                                      0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E);
static const ble_uuid128_t rx_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                                                     0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E);
static const ble_uuid128_t tx_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                                                     0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E);

typedef struct {
	uint8_t len;
	uint8_t buf[MC_MAX_FRAME_SIZE];
} frame_t;

void ble_store_config_init(void);

static uint32_t pairing_pin;
static uint8_t  own_addr_type;
static uint16_t tx_handle;
static bool     enabled;

/* Written by the NimBLE host task, read by the mesh task. */
static volatile uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool     secure;
static volatile bool     subscribed;

/* Name of the connected phone (its GAP Device Name), read once the link is encrypted. */
static char              peer_name[32];
static volatile bool     peer_name_valid;
static QueueHandle_t rx_queue;
static frame_t       send_queue[FRAME_QUEUE_SIZE];   /* mesh task only */
static int           send_queue_len;
static uint32_t      last_write_ms;
static bool          was_connected;

static int gap_event(struct ble_gap_event *event, void *arg);

static int on_peer_name(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
	if (error->status == 0 && attr && attr->om && conn_handle == conn) {
		char name[sizeof(peer_name)];
		uint16_t len = OS_MBUF_PKTLEN(attr->om);
		if (len >= sizeof(name)) len = sizeof(name) - 1;
		if (os_mbuf_copydata(attr->om, 0, len, name) == 0 && len > 0) {
			name[len] = 0;
			memcpy(peer_name, name, len + 1);
			peer_name_valid = true;
		}
	}
	return 0;
}

/* The phone's GATT server exposes the Generic Access "Device Name" characteristic (0x2A00). */
static void start_name_read(uint16_t handle)
{
	static const ble_uuid16_t device_name_uuid = BLE_UUID16_INIT(0x2A00);
	int rc = ble_gattc_read_by_uuid(handle, 1, 0xFFFF, &device_name_uuid.u, on_peer_name, NULL);
	if (rc != 0) ESP_LOGW(TAG, "Cannot read the phone's name: %d", rc);
}

/* Only one GATT client request can be outstanding, so the name is read after the MTU exchange. */
static int on_mtu_exchanged(uint16_t conn_handle, const struct ble_gatt_error *error, uint16_t mtu, void *arg)
{
	start_name_read(conn_handle);
	return 0;
}

static void advertise(void)
{
	struct ble_hs_adv_fields fields = {0};
	struct ble_hs_adv_fields rsp = {0};
	struct ble_gap_adv_params params = {0};
	const char *name = ble_svc_gap_device_name();

	fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
	fields.uuids128 = (ble_uuid128_t *)&svc_uuid;
	fields.num_uuids128 = 1;
	fields.uuids128_is_complete = 1;

	/* the 128-bit UUID leaves no room for the name in the advert, so it goes in the scan response */
	rsp.name = (uint8_t *)name;
	rsp.name_len = strlen(name) > 29 ? 29 : strlen(name);
	rsp.name_is_complete = strlen(name) <= 29;

	int rc = ble_gap_adv_set_fields(&fields);
	if (rc == 0) rc = ble_gap_adv_rsp_set_fields(&rsp);
	if (rc == 0) {
		params.conn_mode = BLE_GAP_CONN_MODE_UND;
		params.disc_mode = BLE_GAP_DISC_MODE_GEN;
		rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
	}
	if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGE(TAG, "Advertising failed: %d", rc);
}

static bool link_is_secure(uint16_t handle)
{
	struct ble_gap_conn_desc desc;
	if (ble_gap_conn_find(handle, &desc) != 0) return false;
	if (!desc.sec_state.encrypted) return false;
	return pairing_pin == 0 || desc.sec_state.authenticated;   /* with a PIN, "just works" pairing is not enough */
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
	switch (event->type) {
	case BLE_GAP_EVENT_CONNECT:
		if (event->connect.status == 0) {
			conn = event->connect.conn_handle;
			secure = false;
			subscribed = false;
			peer_name_valid = false;
			ESP_LOGI(TAG, "Connected");
			ble_gap_security_initiate(conn);
		} else {
			advertise();
		}
		break;
	case BLE_GAP_EVENT_DISCONNECT:
		ESP_LOGI(TAG, "Disconnected (reason %d)", event->disconnect.reason);
		conn = BLE_HS_CONN_HANDLE_NONE;
		secure = false;
		subscribed = false;
		peer_name_valid = false;
		if (enabled) advertise();
		break;
	case BLE_GAP_EVENT_ADV_COMPLETE:
		if (enabled && conn == BLE_HS_CONN_HANDLE_NONE) advertise();
		break;
	case BLE_GAP_EVENT_ENC_CHANGE:
		if (event->enc_change.status == 0 && link_is_secure(event->enc_change.conn_handle)) {
			secure = true;
			if (ble_gattc_exchange_mtu(event->enc_change.conn_handle, on_mtu_exchanged, NULL) != 0) {
				start_name_read(event->enc_change.conn_handle);   /* the phone already negotiated the MTU */
			}
		} else {
			ESP_LOGW(TAG, "Pairing/encryption failed (%d)", event->enc_change.status);
			secure = false;
			ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
		}
		break;
	case BLE_GAP_EVENT_PASSKEY_ACTION:
		if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
			struct ble_sm_io io = { .action = BLE_SM_IOACT_DISP, .passkey = pairing_pin };
			ble_sm_inject_io(event->passkey.conn_handle, &io);
		}
		break;
	case BLE_GAP_EVENT_REPEAT_PAIRING: {
		/* the phone lost its bond: drop ours and let it pair again */
		struct ble_gap_conn_desc desc;
		if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) ble_store_util_delete_peer(&desc.peer_id_addr);
		return BLE_GAP_REPEAT_PAIRING_RETRY;
	}
	case BLE_GAP_EVENT_SUBSCRIBE:
		if (event->subscribe.attr_handle == tx_handle) subscribed = event->subscribe.cur_notify;
		break;
	case BLE_GAP_EVENT_MTU:
		ESP_LOGI(TAG, "MTU %u", event->mtu.value);
		break;
	default:
		break;
	}
	return 0;
}

static int rx_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
	if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
	if (!link_is_secure(conn_handle)) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;

	uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
	if (len == 0 || len > MC_MAX_FRAME_SIZE) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;

	frame_t frame;
	frame.len = (uint8_t)len;
	if (os_mbuf_copydata(ctxt->om, 0, len, frame.buf) != 0) return BLE_ATT_ERR_UNLIKELY;
	if (xQueueSend(rx_queue, &frame, 0) != pdTRUE) {
		ESP_LOGW(TAG, "Receive queue full; frame dropped");
		return BLE_ATT_ERR_INSUFFICIENT_RES;
	}
	return 0;
}

static int tx_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
	/* data is only ever delivered through notifications */
	return link_is_secure(conn_handle) ? 0 : BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
}

static const struct ble_gatt_svc_def services[] = {
	{
		.type = BLE_GATT_SVC_TYPE_PRIMARY,
		.uuid = &svc_uuid.u,
		.characteristics = (struct ble_gatt_chr_def[]) {
			{
				.uuid = &tx_uuid.u,
				.access_cb = tx_access,
				.val_handle = &tx_handle,
				.flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY,
			},
			{
				.uuid = &rx_uuid.u,
				.access_cb = rx_access,
				.flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC,
			},
			{0}
		},
	},
	{0}
};

static void on_reset(int reason)
{
	ESP_LOGE(TAG, "NimBLE reset: %d", reason);
	conn = BLE_HS_CONN_HANDLE_NONE;
	secure = false;
	subscribed = false;
}

static void on_sync(void)
{
	int rc = ble_hs_util_ensure_addr(0);
	if (rc == 0) rc = ble_hs_id_infer_auto(0, &own_addr_type);
	if (rc != 0) {
		ESP_LOGE(TAG, "Cannot determine BLE address: %d", rc);
		return;
	}
	if (enabled) advertise();
}

static void host_task(void *arg)
{
	nimble_port_run();
	nimble_port_freertos_deinit();
}

bool mc_ble_start(const char *device_name, uint32_t pin)
{
	pairing_pin = pin;
	rx_queue = xQueueCreate(RX_QUEUE_SIZE, sizeof(frame_t));
	if (!rx_queue) return false;

	esp_err_t err = nimble_port_init();
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "NimBLE initialization failed: %s", esp_err_to_name(err));
		return false;
	}

	ble_hs_cfg.reset_cb = on_reset;
	ble_hs_cfg.sync_cb = on_sync;
	ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
	ble_hs_cfg.sm_bonding = 1;
	ble_hs_cfg.sm_sc = 1;
	ble_hs_cfg.sm_mitm = pin != 0;
	ble_hs_cfg.sm_io_cap = pin != 0 ? BLE_HS_IO_DISPLAY_ONLY : BLE_HS_IO_NO_INPUT_OUTPUT;
	ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
	ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

	ble_svc_gap_init();
	ble_svc_gatt_init();
	int rc = ble_gatts_count_cfg(services);
	if (rc == 0) rc = ble_gatts_add_svcs(services);
	if (rc == 0) rc = ble_svc_gap_device_name_set(device_name);
	if (rc != 0) {
		ESP_LOGE(TAG, "BLE service initialization failed: %d", rc);
		return false;
	}
	ble_store_config_init();
	enabled = true;
	nimble_port_freertos_init(host_task);
	return true;
}

void mc_ble_disable(void)
{
	enabled = false;
	ble_gap_adv_stop();
	if (conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

bool mc_ble_is_connected(void)
{
	return conn != BLE_HS_CONN_HANDLE_NONE && secure && subscribed;
}

bool mc_ble_peer_name(char *dest, size_t size)
{
	if (!mc_ble_is_connected() || !peer_name_valid || size == 0) return false;
	strncpy(dest, peer_name, size - 1);
	dest[size - 1] = 0;
	return true;
}

size_t mc_ble_write_frame(const uint8_t *src, size_t len)
{
	if (len == 0 || len > MC_MAX_FRAME_SIZE || !mc_ble_is_connected()) return 0;
	if (send_queue_len >= FRAME_QUEUE_SIZE) {
		ESP_LOGW(TAG, "Send queue full");
		return 0;
	}
	send_queue[send_queue_len].len = (uint8_t)len;
	memcpy(send_queue[send_queue_len].buf, src, len);
	send_queue_len++;
	return len;
}

bool mc_ble_is_write_busy(void)
{
	return (int32_t)(mc_millis() - last_write_ms) < BLE_WRITE_MIN_INTERVAL || send_queue_len >= FRAME_QUEUE_SIZE - 1;
}

static void pump_send_queue(void)
{
	if (send_queue_len == 0 || (int32_t)(mc_millis() - last_write_ms) < BLE_WRITE_MIN_INTERVAL) return;

	uint16_t handle = conn;
	if (!mc_ble_is_connected()) {
		send_queue_len = 0;
		return;
	}
	frame_t *f = &send_queue[0];
	bool done = true;
	if (ble_att_mtu(handle) < f->len + 3) {
		ESP_LOGW(TAG, "Frame of %u bytes exceeds MTU %u; dropped", f->len, ble_att_mtu(handle));
	} else {
		struct os_mbuf *om = ble_hs_mbuf_from_flat(f->buf, f->len);
		int rc = om ? ble_gatts_notify_custom(handle, tx_handle, om) : BLE_HS_ENOMEM;
		if (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY) {
			done = false;   /* controller buffers are full: retry on the next pass */
		} else if (rc != 0) {
			ESP_LOGW(TAG, "Notification failed: %d", rc);
		}
	}
	last_write_ms = mc_millis();
	if (done) {
		send_queue_len--;
		memmove(&send_queue[0], &send_queue[1], send_queue_len * sizeof(frame_t));
	}
}

size_t mc_ble_check_recv_frame(uint8_t dest[MC_MAX_FRAME_SIZE])
{
	bool connected = mc_ble_is_connected();
	if (connected != was_connected) {
		was_connected = connected;
		if (!connected) {   /* drop leftovers from the previous connection */
			send_queue_len = 0;
			xQueueReset(rx_queue);
		}
	}

	pump_send_queue();

	frame_t frame;
	if (xQueueReceive(rx_queue, &frame, 0) == pdTRUE) {
		memcpy(dest, frame.buf, frame.len);
		return frame.len;
	}
	return 0;
}
