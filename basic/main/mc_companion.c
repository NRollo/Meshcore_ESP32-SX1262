#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "mc_ble.h"
#include "mc_chat.h"
#include "mc_companion.h"
#include "mc_crypto.h"
#include "mc_mesh.h"
#include "mc_packet.h"
#include "mc_platform.h"
#include "mc_radio.h"
#include "mc_store.h"
#include "mc_ui.h"

static const char *TAG = "MC_COMPANION";

#define FIRMWARE_VER_CODE     14
#define FIRMWARE_VERSION      "v1.18.0-esp-idf"
#define FIRMWARE_BUILD_DATE   __DATE__
#define FIRMWARE_MANUFACTURER "ESP32 + SX126x"
#define BLE_NAME_PREFIX       "MeshCore-"

#ifndef CONFIG_MESHCORE_MAX_TX_POWER
#define CONFIG_MESHCORE_MAX_TX_POWER 22
#endif
#ifndef CONFIG_MESHCORE_BLE_PIN
#define CONFIG_MESHCORE_BLE_PIN 123456
#endif
#ifndef CONFIG_MESHCORE_DEFAULT_FREQ_KHZ
#define CONFIG_MESHCORE_DEFAULT_FREQ_KHZ 869618
#endif
#ifndef CONFIG_MESHCORE_DEFAULT_BW_HZ
#define CONFIG_MESHCORE_DEFAULT_BW_HZ 62500
#endif
#ifndef CONFIG_MESHCORE_DEFAULT_SF
#define CONFIG_MESHCORE_DEFAULT_SF 8
#endif
#ifndef CONFIG_MESHCORE_DEFAULT_CR
#define CONFIG_MESHCORE_DEFAULT_CR 5
#endif

/* ---------------------------------------------------------------- protocol codes */

#define CMD_APP_START                 1
#define CMD_SEND_TXT_MSG              2
#define CMD_SEND_CHANNEL_TXT_MSG      3
#define CMD_GET_CONTACTS              4
#define CMD_GET_DEVICE_TIME           5
#define CMD_SET_DEVICE_TIME           6
#define CMD_SEND_SELF_ADVERT          7
#define CMD_SET_ADVERT_NAME           8
#define CMD_ADD_UPDATE_CONTACT        9
#define CMD_SYNC_NEXT_MESSAGE         10
#define CMD_SET_RADIO_PARAMS          11
#define CMD_SET_RADIO_TX_POWER        12
#define CMD_RESET_PATH                13
#define CMD_SET_ADVERT_LATLON         14
#define CMD_REMOVE_CONTACT            15
#define CMD_SHARE_CONTACT             16
#define CMD_EXPORT_CONTACT            17
#define CMD_IMPORT_CONTACT            18
#define CMD_REBOOT                    19
#define CMD_GET_BATT_AND_STORAGE      20
#define CMD_SET_TUNING_PARAMS         21
#define CMD_DEVICE_QUERY              22
#define CMD_EXPORT_PRIVATE_KEY        23
#define CMD_IMPORT_PRIVATE_KEY        24
#define CMD_SEND_RAW_DATA             25
#define CMD_SEND_LOGIN                26
#define CMD_SEND_STATUS_REQ           27
#define CMD_HAS_CONNECTION            28
#define CMD_LOGOUT                    29
#define CMD_GET_CONTACT_BY_KEY        30
#define CMD_GET_CHANNEL               31
#define CMD_SET_CHANNEL               32
#define CMD_SIGN_START                33
#define CMD_SIGN_DATA                 34
#define CMD_SIGN_FINISH               35
#define CMD_SEND_TRACE_PATH           36
#define CMD_SET_DEVICE_PIN            37
#define CMD_SET_OTHER_PARAMS          38
#define CMD_SEND_TELEMETRY_REQ        39
#define CMD_GET_CUSTOM_VARS           40
#define CMD_SET_CUSTOM_VAR            41
#define CMD_GET_ADVERT_PATH           42
#define CMD_GET_TUNING_PARAMS         43
#define CMD_SEND_BINARY_REQ           50
#define CMD_FACTORY_RESET             51
#define CMD_SEND_PATH_DISCOVERY_REQ   52
#define CMD_SET_FLOOD_SCOPE_KEY       54
#define CMD_SEND_CONTROL_DATA         55
#define CMD_GET_STATS                 56
#define CMD_SEND_ANON_REQ             57
#define CMD_SET_AUTOADD_CONFIG        58
#define CMD_GET_AUTOADD_CONFIG        59
#define CMD_GET_ALLOWED_REPEAT_FREQ   60
#define CMD_SET_PATH_HASH_MODE        61
#define CMD_SEND_CHANNEL_DATA         62
#define CMD_SET_DEFAULT_FLOOD_SCOPE   63
#define CMD_GET_DEFAULT_FLOOD_SCOPE   64
#define CMD_SEND_RAW_PACKET           65
#define CMD_RUN_CLI_COMMAND           66

#define STATS_TYPE_CORE               0
#define STATS_TYPE_RADIO              1
#define STATS_TYPE_PACKETS            2

#define RESP_CODE_OK                  0
#define RESP_CODE_ERR                 1
#define RESP_CODE_CONTACTS_START      2
#define RESP_CODE_CONTACT             3
#define RESP_CODE_END_OF_CONTACTS     4
#define RESP_CODE_SELF_INFO           5
#define RESP_CODE_SENT                6
#define RESP_CODE_CONTACT_MSG_RECV    7
#define RESP_CODE_CHANNEL_MSG_RECV    8
#define RESP_CODE_CURR_TIME           9
#define RESP_CODE_NO_MORE_MESSAGES    10
#define RESP_CODE_EXPORT_CONTACT      11
#define RESP_CODE_BATT_AND_STORAGE    12
#define RESP_CODE_DEVICE_INFO         13
#define RESP_CODE_PRIVATE_KEY         14
#define RESP_CODE_DISABLED            15
#define RESP_CODE_CONTACT_MSG_RECV_V3 16
#define RESP_CODE_CHANNEL_MSG_RECV_V3 17
#define RESP_CODE_CHANNEL_INFO        18
#define RESP_CODE_SIGN_START          19
#define RESP_CODE_SIGNATURE           20
#define RESP_CODE_CUSTOM_VARS         21
#define RESP_CODE_ADVERT_PATH         22
#define RESP_CODE_TUNING_PARAMS       23
#define RESP_CODE_STATS               24
#define RESP_CODE_AUTOADD_CONFIG      25
#define RESP_ALLOWED_REPEAT_FREQ      26
#define RESP_CODE_CHANNEL_DATA_RECV   27
#define RESP_CODE_DEFAULT_FLOOD_SCOPE 28
#define RESP_CODE_CLI_REPLY           29

#define PUSH_CODE_ADVERT                  0x80
#define PUSH_CODE_PATH_UPDATED            0x81
#define PUSH_CODE_SEND_CONFIRMED          0x82
#define PUSH_CODE_MSG_WAITING             0x83
#define PUSH_CODE_RAW_DATA                0x84
#define PUSH_CODE_LOGIN_SUCCESS           0x85
#define PUSH_CODE_LOGIN_FAIL              0x86
#define PUSH_CODE_STATUS_RESPONSE         0x87
#define PUSH_CODE_LOG_RX_DATA             0x88
#define PUSH_CODE_TRACE_DATA              0x89
#define PUSH_CODE_NEW_ADVERT              0x8A
#define PUSH_CODE_TELEMETRY_RESPONSE      0x8B
#define PUSH_CODE_BINARY_RESPONSE         0x8C
#define PUSH_CODE_PATH_DISCOVERY_RESPONSE 0x8D
#define PUSH_CODE_CONTROL_DATA            0x8E
#define PUSH_CODE_CONTACT_DELETED         0x8F
#define PUSH_CODE_CONTACTS_FULL           0x90

#define ERR_CODE_UNSUPPORTED_CMD  1
#define ERR_CODE_NOT_FOUND        2
#define ERR_CODE_TABLE_FULL       3
#define ERR_CODE_BAD_STATE        4
#define ERR_CODE_FILE_IO_ERROR    5
#define ERR_CODE_ILLEGAL_ARG      6

#define MAX_CHANNEL_DATA_LENGTH   (MC_MAX_FRAME_SIZE - 9)
#define MAX_SIGN_DATA_LEN         (8 * 1024)
#define DATA_TYPE_RESERVED        0x0000

#define SEND_TIMEOUT_BASE_MILLIS         500
#define FLOOD_SEND_TIMEOUT_FACTOR        16.0f
#define DIRECT_SEND_PERHOP_FACTOR        6.0f
#define DIRECT_SEND_PERHOP_EXTRA_MILLIS  250
#define LAZY_CONTACTS_WRITE_DELAY        5000

#define OFFLINE_QUEUE_SIZE        16
#define EXPECTED_ACK_TABLE_SIZE   8
#define ADVERT_PATH_TABLE_SIZE    16

#define TELEM_MODE_DENY           0
#define TELEM_MODE_ALLOW_FLAGS    1
#define TELEM_MODE_ALLOW_ALL      2
#define TELEM_PERM_BASE           0x01
#define TELEM_PERM_LOCATION       0x02
#define TELEM_PERM_ENVIRONMENT    0x04

#define ADVERT_LOC_NONE           0

/* auto-add config bitmask */
#define AUTO_ADD_OVERWRITE_OLDEST (1 << 0)
#define AUTO_ADD_CHAT             (1 << 1)
#define AUTO_ADD_REPEATER         (1 << 2)
#define AUTO_ADD_ROOM_SERVER      (1 << 3)
#define AUTO_ADD_SENSOR           (1 << 4)

/* ---------------------------------------------------------------- state */

#define PREFS_MAGIC 0x4D435002u

typedef struct {
	uint32_t magic;
	char     node_name[32];
	uint32_t freq_khz, bw_hz;
	uint8_t  sf, cr;
	int8_t   tx_power_dbm;
	float    airtime_factor, rx_delay_base, tx_delay_factor, direct_tx_delay_factor;
	uint8_t  multi_acks;
	uint8_t  manual_add_contacts;
	uint8_t  telemetry_mode_base, telemetry_mode_loc, telemetry_mode_env;
	uint8_t  advert_loc_policy;
	uint8_t  autoadd_config, autoadd_max_hops;
	uint8_t  path_hash_mode;
	uint8_t  repeat_enabled;
	uint8_t  rx_boosted_gain;
	uint32_t ble_pin;
	int32_t  node_lat, node_lon;        /* degrees * 1e6 */
	char     default_scope_name[31];
	uint8_t  default_scope_key[16];
} mc_prefs_t;

typedef struct { uint8_t len; uint8_t buf[MC_MAX_FRAME_SIZE]; } frame_t;

typedef struct {
	uint32_t      ack;
	uint32_t      msg_sent;
	mc_contact_t *contact;
} expected_ack_t;

typedef struct {
	uint8_t  pubkey_prefix[7];
	char     name[32];
	uint32_t recv_timestamp;
	uint8_t  path_len;
	uint8_t  path[MC_MAX_PATH_SIZE];
} advert_path_t;

static mc_prefs_t prefs;
static uint8_t cmd_frame[MC_MAX_FRAME_SIZE + 1];
static uint8_t out_frame[MC_MAX_FRAME_SIZE + 1];

static uint8_t app_target_ver;
static frame_t offline_queue[OFFLINE_QUEUE_SIZE];
static int     offline_queue_len;

static expected_ack_t expected_ack_table[EXPECTED_ACK_TABLE_SIZE];
static int            next_ack_idx;
static advert_path_t  advert_paths[ADVERT_PATH_TABLE_SIZE];

static uint32_t pending_login, pending_status, pending_telemetry, pending_req, pending_discovery;

static bool     iter_started;
static int      iter_idx;
static uint32_t iter_filter_since, most_recent_lastmod;

static uint32_t dirty_contacts_expiry;   /* 0 = nothing to write */
static uint8_t *sign_data;
static size_t   sign_data_len;

static uint8_t send_scope_key[16];       /* set by the app, overrides the default scope */
static uint32_t active_ble_pin;          /* the PIN BLE was started with; a changed PIN applies after a reboot */
static bool    send_unscoped;

/* Frequencies on which client repeat may be enabled (kHz ranges). */
static const struct { uint32_t lower, upper; } repeat_freq_ranges[] = {
	{ 433000, 433000 }, { 869495, 869495 }, { 918000, 918000 },
};

/* ---------------------------------------------------------------- little helpers */

static void put_u32(uint8_t *buf, int *i, uint32_t v) { memcpy(&buf[*i], &v, 4); *i += 4; }
static void put_i32(uint8_t *buf, int *i, int32_t v)  { memcpy(&buf[*i], &v, 4); *i += 4; }

static void put_str(uint8_t *buf, int *i, const char *s, int n)   /* zero padded */
{
	memset(&buf[*i], 0, n);
	strncpy((char *)&buf[*i], s, n - 1);
	*i += n;
}

static void write_frame(const uint8_t *buf, size_t len)
{
	mc_ble_write_frame(buf, len);
}

static void write_ok(void)  { uint8_t b[1] = { RESP_CODE_OK }; write_frame(b, 1); }
static inline void write_disabled(void) { uint8_t b[1] = { RESP_CODE_DISABLED }; write_frame(b, 1); }
static void write_err(uint8_t code)
{
	uint8_t b[2] = { RESP_CODE_ERR, code };
	write_frame(b, 2);
}

static void write_sent(int result, uint32_t tag, uint32_t est_timeout)
{
	out_frame[0] = RESP_CODE_SENT;
	out_frame[1] = (result == MC_MSG_SEND_SENT_FLOOD) ? 1 : 0;
	memcpy(&out_frame[2], &tag, 4);
	memcpy(&out_frame[6], &est_timeout, 4);
	write_frame(out_frame, 10);
}

static bool app_connected(void)
{
	return mc_ble_is_connected();
}

static void save_prefs(void)
{
	if (!mc_store_save_prefs(&prefs, sizeof(prefs))) ESP_LOGE(TAG, "Saving preferences failed");
}

static void mark_contacts_dirty(void)
{
	dirty_contacts_expiry = mc_millis() + LAZY_CONTACTS_WRITE_DELAY;
	if (dirty_contacts_expiry == 0) dirty_contacts_expiry = 1;
}

static void save_contacts(void)
{
	for (int i = MC_MAX_ANON_CONTACTS; i < num_contacts; i++) {
		if (contacts[i].type != ADV_TYPE_NONE) mc_store_save_contact(&contacts[i]);   /* transient anon entries are not kept */
	}
	mc_store_commit();
}

static void save_channels(void)
{
	for (int i = 0; i < MC_MAX_CHANNELS; i++) mc_store_save_channel(i, channels[i].name, channels[i].channel.secret);
}

/* ---------------------------------------------------------------- preferences */

static void prefs_set_defaults(mc_prefs_t *p)
{
	memset(p, 0, sizeof(*p));
	p->magic = PREFS_MAGIC;
	char hex[10];
	mc_to_hex(hex, mc_self_id.pub_key, 4);   /* default node name: first 4 bytes of the public key */
	strcpy(p->node_name, hex);
	p->freq_khz = CONFIG_MESHCORE_DEFAULT_FREQ_KHZ;
	p->bw_hz = CONFIG_MESHCORE_DEFAULT_BW_HZ;
	p->sf = CONFIG_MESHCORE_DEFAULT_SF;
	p->cr = CONFIG_MESHCORE_DEFAULT_CR;
	p->tx_power_dbm = CONFIG_MESHCORE_MAX_TX_POWER < 20 ? CONFIG_MESHCORE_MAX_TX_POWER : 20;
	p->airtime_factor = 1.0f;
	p->tx_delay_factor = 0.5f;
	p->direct_tx_delay_factor = 0.2f;
	p->rx_boosted_gain = 1;
	p->ble_pin = CONFIG_MESHCORE_BLE_PIN;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void prefs_sanitise(void)
{
	prefs.node_name[sizeof(prefs.node_name) - 1] = 0;
	prefs.rx_delay_base = clampf(prefs.rx_delay_base, 0, 20.0f);
	prefs.tx_delay_factor = clampf(prefs.tx_delay_factor, 0, 2.0f);
	prefs.direct_tx_delay_factor = clampf(prefs.direct_tx_delay_factor, 0, 2.0f);
	prefs.airtime_factor = clampf(prefs.airtime_factor, 0, 9.0f);
	if (prefs.freq_khz < 150000 || prefs.freq_khz > 960000) prefs.freq_khz = CONFIG_MESHCORE_DEFAULT_FREQ_KHZ;
	if (prefs.bw_hz < 7000 || prefs.bw_hz > 500000) prefs.bw_hz = CONFIG_MESHCORE_DEFAULT_BW_HZ;
	if (prefs.sf < 5 || prefs.sf > 12) prefs.sf = CONFIG_MESHCORE_DEFAULT_SF;
	if (prefs.cr < 5 || prefs.cr > 8) prefs.cr = CONFIG_MESHCORE_DEFAULT_CR;
	if (prefs.tx_power_dbm < -9) prefs.tx_power_dbm = -9;
	if (prefs.tx_power_dbm > CONFIG_MESHCORE_MAX_TX_POWER) prefs.tx_power_dbm = CONFIG_MESHCORE_MAX_TX_POWER;
	if (prefs.path_hash_mode > 2) prefs.path_hash_mode = 0;
	if (prefs.autoadd_max_hops > 64) prefs.autoadd_max_hops = 64;
	prefs.default_scope_name[sizeof(prefs.default_scope_name) - 1] = 0;
}

static void apply_prefs_to_mesh(void)
{
	mc_mesh_cfg.airtime_factor = prefs.airtime_factor;
	mc_mesh_cfg.rx_delay_base = prefs.rx_delay_base;
	mc_mesh_cfg.tx_delay_factor = prefs.tx_delay_factor;
	mc_mesh_cfg.direct_tx_delay_factor = prefs.direct_tx_delay_factor;
	mc_mesh_cfg.multi_acks = prefs.multi_acks;
	mc_mesh_cfg.repeat_enabled = prefs.repeat_enabled != 0;
}

static bool is_valid_client_repeat_freq(uint32_t freq_khz)
{
	for (size_t i = 0; i < sizeof(repeat_freq_ranges) / sizeof(repeat_freq_ranges[0]); i++) {
		if (freq_khz >= repeat_freq_ranges[i].lower && freq_khz <= repeat_freq_ranges[i].upper) return true;
	}
	return false;
}

/* ---------------------------------------------------------------- flood scope */

static bool scope_is_null(const uint8_t key[16])
{
	for (int i = 0; i < 16; i++) if (key[i]) return false;
	return true;
}

static uint16_t calc_transport_code(const uint8_t key[16], const mc_packet_t *pkt)
{
	uint8_t buf[1 + MC_MAX_PACKET_PAYLOAD];
	uint8_t mac[32];
	uint16_t code;
	buf[0] = mc_pkt_payload_type(pkt);
	memcpy(&buf[1], pkt->payload, pkt->payload_len);
	mc_hmac_sha256(mac, key, 16, buf, 1 + pkt->payload_len);
	memcpy(&code, mac, 2);
	if (code == 0) code++;                 /* codes 0000 and FFFF are reserved */
	else if (code == 0xFFFF) code--;
	return code;
}

static void send_flood_with_scope(const uint8_t scope_key[16], mc_packet_t *pkt, uint32_t delay_ms)
{
	if (scope_is_null(scope_key)) {
		mc_mesh_send_flood(pkt, delay_ms, prefs.path_hash_mode + 1);
	} else {
		uint16_t codes[2] = { calc_transport_code(scope_key, pkt), 0 };
		mc_mesh_send_flood_scoped(pkt, codes, delay_ms, prefs.path_hash_mode + 1);
	}
}

void cc_send_flood_scoped(mc_packet_t *pkt, uint32_t delay_ms)
{
	if (send_unscoped) {   /* the app explicitly asked for unscoped floods */
		mc_mesh_send_flood(pkt, delay_ms, prefs.path_hash_mode + 1);
	} else {
		send_flood_with_scope(scope_is_null(send_scope_key) ? prefs.default_scope_key : send_scope_key, pkt, delay_ms);
	}
}

/* ---------------------------------------------------------------- offline message queue */

static bool is_channel_msg(const frame_t *f)
{
	return f->buf[0] == RESP_CODE_CHANNEL_MSG_RECV || f->buf[0] == RESP_CODE_CHANNEL_MSG_RECV_V3 ||
	       f->buf[0] == RESP_CODE_CHANNEL_DATA_RECV;
}

static void add_to_offline_queue(const uint8_t *frame, int len)
{
	if (offline_queue_len >= OFFLINE_QUEUE_SIZE) {
		for (int pos = 0; pos < offline_queue_len; pos++) {
			if (is_channel_msg(&offline_queue[pos])) {   /* make room by dropping the oldest channel message */
				memmove(&offline_queue[pos], &offline_queue[pos + 1], (offline_queue_len - 1 - pos) * sizeof(frame_t));
				offline_queue[offline_queue_len - 1].len = len;
				memcpy(offline_queue[offline_queue_len - 1].buf, frame, len);
				return;
			}
		}
		ESP_LOGW(TAG, "Offline queue full; message dropped");
		return;
	}
	offline_queue[offline_queue_len].len = len;
	memcpy(offline_queue[offline_queue_len].buf, frame, len);
	offline_queue_len++;
}

static int get_from_offline_queue(uint8_t *frame)
{
	if (offline_queue_len == 0) return 0;
	int len = offline_queue[0].len;
	memcpy(frame, offline_queue[0].buf, len);
	offline_queue_len--;
	memmove(&offline_queue[0], &offline_queue[1], offline_queue_len * sizeof(frame_t));
	return len;
}

static void push_msg_waiting(void)
{
	if (app_connected()) {
		uint8_t frame[1] = { PUSH_CODE_MSG_WAITING };
		write_frame(frame, 1);
	}
}

/* ---------------------------------------------------------------- policy hooks (from the chat layer) */

bool cc_should_auto_add_type(uint8_t type)
{
	if ((prefs.manual_add_contacts & 1) == 0) return true;   /* auto-add everything */
	uint8_t bit;
	switch (type) {
	case ADV_TYPE_CHAT:     bit = AUTO_ADD_CHAT; break;
	case ADV_TYPE_REPEATER: bit = AUTO_ADD_REPEATER; break;
	case ADV_TYPE_ROOM:     bit = AUTO_ADD_ROOM_SERVER; break;
	case ADV_TYPE_SENSOR:   bit = AUTO_ADD_SENSOR; break;
	default:                return false;
	}
	return (prefs.autoadd_config & bit) != 0;
}

bool cc_should_overwrite_when_full(void)  { return (prefs.autoadd_config & AUTO_ADD_OVERWRITE_OLDEST) != 0; }
uint8_t cc_auto_add_max_hops(void)        { return prefs.autoadd_max_hops; }
void cc_mark_contacts_dirty(void)         { mark_contacts_dirty(); }

uint32_t cc_calc_flood_timeout_ms(uint32_t pkt_airtime_ms)
{
	return SEND_TIMEOUT_BASE_MILLIS + (uint32_t)(FLOOD_SEND_TIMEOUT_FACTOR * pkt_airtime_ms);
}

uint32_t cc_calc_direct_timeout_ms(uint32_t pkt_airtime_ms, uint8_t path_len)
{
	uint8_t hash_count = path_len & 63;
	return SEND_TIMEOUT_BASE_MILLIS +
	       (uint32_t)((pkt_airtime_ms * DIRECT_SEND_PERHOP_FACTOR + DIRECT_SEND_PERHOP_EXTRA_MILLIS) * (hash_count + 1));
}

void cc_on_contact_overwrite(const uint8_t *pub_key)
{
	mc_store_delete_contact(pub_key);
	if (app_connected()) {
		out_frame[0] = PUSH_CODE_CONTACT_DELETED;
		memcpy(&out_frame[1], pub_key, MC_PUB_KEY_SIZE);
		write_frame(out_frame, 1 + MC_PUB_KEY_SIZE);
	}
}

void cc_on_contacts_full(void)
{
	if (app_connected()) {
		uint8_t b[1] = { PUSH_CODE_CONTACTS_FULL };
		write_frame(b, 1);
	}
}

/* ---------------------------------------------------------------- frames sent to the app */

static void write_contact_frame(uint8_t code, const mc_contact_t *c)
{
	int i = 0;
	out_frame[i++] = code;
	memcpy(&out_frame[i], c->id.pub_key, MC_PUB_KEY_SIZE); i += MC_PUB_KEY_SIZE;
	out_frame[i++] = c->type;
	out_frame[i++] = c->flags;
	out_frame[i++] = c->out_path_len;
	memcpy(&out_frame[i], c->out_path, MC_MAX_PATH_SIZE); i += MC_MAX_PATH_SIZE;
	put_str(out_frame, &i, c->name, 32);
	put_u32(out_frame, &i, c->last_advert_timestamp);
	put_i32(out_frame, &i, c->gps_lat);
	put_i32(out_frame, &i, c->gps_lon);
	put_u32(out_frame, &i, c->lastmod);
	write_frame(out_frame, i);
}

void cc_on_discovered_contact(const mc_contact_t *contact, bool is_new, uint8_t path_len, const uint8_t *path)
{
	mc_ui_post_advert(contact->name, contact->type, path_len & 63, is_new);
	if (app_connected()) {
		if (is_new) {
			write_contact_frame(PUSH_CODE_NEW_ADVERT, contact);
		} else {
			out_frame[0] = PUSH_CODE_ADVERT;
			memcpy(&out_frame[1], contact->id.pub_key, MC_PUB_KEY_SIZE);
			write_frame(out_frame, 1 + MC_PUB_KEY_SIZE);
		}
	}

	if (path && mc_path_len_valid(path_len)) {   /* remember the inbound path, evicting the oldest entry */
		advert_path_t *p = advert_paths;
		uint32_t oldest = 0xFFFFFFFF;
		for (int i = 0; i < ADVERT_PATH_TABLE_SIZE; i++) {
			if (memcmp(advert_paths[i].pubkey_prefix, contact->id.pub_key, sizeof(advert_paths[i].pubkey_prefix)) == 0) {
				p = &advert_paths[i];
				break;
			}
			if (advert_paths[i].recv_timestamp < oldest) {
				oldest = advert_paths[i].recv_timestamp;
				p = &advert_paths[i];
			}
		}
		memcpy(p->pubkey_prefix, contact->id.pub_key, sizeof(p->pubkey_prefix));
		strncpy(p->name, contact->name, sizeof(p->name) - 1);
		p->name[sizeof(p->name) - 1] = 0;
		p->recv_timestamp = mc_rtc_get();
		p->path_len = mc_path_copy(p->path, path, path_len);
	}

	if (!is_new) mark_contacts_dirty();   /* only contacts that are stored get a lazy write */
}

void cc_on_contact_path_updated(const mc_contact_t *contact)
{
	if (app_connected()) {
		out_frame[0] = PUSH_CODE_PATH_UPDATED;
		memcpy(&out_frame[1], contact->id.pub_key, MC_PUB_KEY_SIZE);
		write_frame(out_frame, 1 + MC_PUB_KEY_SIZE);
	}
	mark_contacts_dirty();
}

mc_contact_t *cc_process_ack(const uint8_t *data)
{
	for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE; i++) {
		if (expected_ack_table[i].ack != 0 && memcmp(data, &expected_ack_table[i].ack, 4) == 0) {
			out_frame[0] = PUSH_CODE_SEND_CONFIRMED;
			memcpy(&out_frame[1], data, 4);
			uint32_t trip_time = mc_millis() - expected_ack_table[i].msg_sent;
			memcpy(&out_frame[5], &trip_time, 4);
			write_frame(out_frame, 9);

			expected_ack_table[i].ack = 0;   /* the same ACK can arrive several times */
			return expected_ack_table[i].contact;
		}
	}
	return NULL;
}

static void queue_message(const mc_contact_t *from, uint8_t txt_type, const mc_packet_t *pkt, uint32_t sender_timestamp,
                          const uint8_t *extra, int extra_len, const char *text)
{
	int i = 0;
	if (app_target_ver >= 3) {
		out_frame[i++] = RESP_CODE_CONTACT_MSG_RECV_V3;
		out_frame[i++] = (uint8_t)pkt->snr;
		out_frame[i++] = 0;   /* reserved */
		out_frame[i++] = 0;
	} else {
		out_frame[i++] = RESP_CODE_CONTACT_MSG_RECV;
	}
	memcpy(&out_frame[i], from->id.pub_key, 6); i += 6;   /* 6 byte key prefix */
	out_frame[i++] = mc_pkt_is_flood(pkt) ? pkt->path_len : 0xFF;
	out_frame[i++] = txt_type;
	put_u32(out_frame, &i, sender_timestamp);
	if (extra_len > 0) {
		memcpy(&out_frame[i], extra, extra_len);
		i += extra_len;
	}
	int tlen = strlen(text);
	if (i + tlen > MC_MAX_FRAME_SIZE) tlen = MC_MAX_FRAME_SIZE - i;
	memcpy(&out_frame[i], text, tlen);
	i += tlen;
	add_to_offline_queue(out_frame, i);
	push_msg_waiting();
	if (txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN) {
		mc_ui_post_message(from->name, text, false, mc_pkt_is_flood(pkt) ? pkt->path_len : 0xFF, pkt->snr);
	}
}

void cc_on_message_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text)
{
	chat_mark_connection_active(from);
	queue_message(from, TXT_TYPE_PLAIN, pkt, sender_timestamp, NULL, 0, text);
}

void cc_on_command_data_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text)
{
	chat_mark_connection_active(from);
	queue_message(from, TXT_TYPE_CLI_DATA, pkt, sender_timestamp, NULL, 0, text);
}

static bool handle_command(const char *command, char *reply);

void cc_on_cli_command_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text, char *reply)
{
	chat_mark_connection_active(from);
	if (mc_contact_remote_cli_allowed(from)) {
		if (!handle_command(text, reply)) strcat(reply, "Unknown command");
	} else {
		queue_message(from, TXT_TYPE_CLI_COMMAND, pkt, sender_timestamp, NULL, 0, text);
	}
}

void cc_on_signed_message_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const uint8_t *sender_prefix, const char *text)
{
	chat_mark_connection_active(from);
	mark_contacts_dirty();   /* sync_since changed */
	queue_message(from, TXT_TYPE_SIGNED_PLAIN, pkt, sender_timestamp, sender_prefix, 4, text);
}

void cc_on_channel_message_recv(const mc_group_channel_t *channel, mc_packet_t *pkt, uint32_t timestamp, const char *text)
{
	int i = 0;
	if (app_target_ver >= 3) {
		out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV_V3;
		out_frame[i++] = (uint8_t)pkt->snr;
		out_frame[i++] = 0;
		out_frame[i++] = 0;
	} else {
		out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV;
	}
	out_frame[i++] = (uint8_t)chat_find_channel_idx(channel);
	out_frame[i++] = mc_pkt_is_flood(pkt) ? pkt->path_len : 0xFF;
	out_frame[i++] = TXT_TYPE_PLAIN;
	put_u32(out_frame, &i, timestamp);
	int tlen = strlen(text);
	if (i + tlen > MC_MAX_FRAME_SIZE) tlen = MC_MAX_FRAME_SIZE - i;
	memcpy(&out_frame[i], text, tlen);
	i += tlen;
	add_to_offline_queue(out_frame, i);
	push_msg_waiting();

	int channel_idx = chat_find_channel_idx(channel);
	mc_ui_post_message(channel_idx >= 0 ? channels[channel_idx].name : "channel", text, true,
	                   mc_pkt_is_flood(pkt) ? pkt->path_len : 0xFF, pkt->snr);
}

void cc_on_channel_data_recv(const mc_group_channel_t *channel, mc_packet_t *pkt, uint16_t data_type, const uint8_t *data, size_t len)
{
	if (len > MAX_CHANNEL_DATA_LENGTH) return;

	int i = 0;
	out_frame[i++] = RESP_CODE_CHANNEL_DATA_RECV;
	out_frame[i++] = (uint8_t)pkt->snr;
	out_frame[i++] = 0;
	out_frame[i++] = 0;
	out_frame[i++] = (uint8_t)chat_find_channel_idx(channel);
	out_frame[i++] = mc_pkt_is_flood(pkt) ? pkt->path_len : 0xFF;
	out_frame[i++] = (uint8_t)(data_type & 0xFF);
	out_frame[i++] = (uint8_t)(data_type >> 8);
	out_frame[i++] = (uint8_t)len;
	if (len > 0) {
		memcpy(&out_frame[i], data, len);
		i += len;
	}
	add_to_offline_queue(out_frame, i);
	push_msg_waiting();
}

/* A node asking us for data. Only base telemetry (no battery sensor here) is answered. */
uint8_t cc_on_contact_request(const mc_contact_t *contact, uint32_t sender_timestamp, const uint8_t *data, uint8_t len, uint8_t *reply)
{
	if (data[0] != REQ_TYPE_GET_TELEMETRY_DATA || len < 2) return 0;

	uint8_t permissions = 0;
	uint8_t cp = contact->flags >> 1;   /* the lowest flag bit is "favourite" */

	if (prefs.telemetry_mode_base == TELEM_MODE_ALLOW_ALL) permissions = TELEM_PERM_BASE;
	else if (prefs.telemetry_mode_base == TELEM_MODE_ALLOW_FLAGS) permissions = cp & TELEM_PERM_BASE;

	if (prefs.telemetry_mode_loc == TELEM_MODE_ALLOW_ALL) permissions |= TELEM_PERM_LOCATION;
	else if (prefs.telemetry_mode_loc == TELEM_MODE_ALLOW_FLAGS) permissions |= cp & TELEM_PERM_LOCATION;

	if (prefs.telemetry_mode_env == TELEM_MODE_ALLOW_ALL) permissions |= TELEM_PERM_ENVIRONMENT;
	else if (prefs.telemetry_mode_env == TELEM_MODE_ALLOW_FLAGS) permissions |= cp & TELEM_PERM_ENVIRONMENT;

	permissions &= (uint8_t)~data[1];   /* the requester's inverse permission mask */
	if (!(permissions & TELEM_PERM_BASE)) return 0;

	memcpy(reply, &sender_timestamp, 4);   /* reflected back as a tag; no sensor data to append */
	return 4;
}

static void clear_pending_reqs(void)
{
	pending_login = pending_status = pending_telemetry = pending_req = pending_discovery = 0;
}

void cc_on_contact_response(const mc_contact_t *contact, const uint8_t *data, uint8_t len)
{
	uint32_t tag;
	if (len < 4) return;
	memcpy(&tag, data, 4);

	if (pending_login && memcmp(&pending_login, contact->id.pub_key, 4) == 0 && len >= 5) {   /* answer to a login */
		int i = 0;
		pending_login = 0;
		if (len >= 6 && memcmp(&data[4], "OK", 2) == 0) {   /* legacy repeater login */
			out_frame[i++] = PUSH_CODE_LOGIN_SUCCESS;
			out_frame[i++] = 0;
			memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
		} else if (data[4] == RESP_SERVER_LOGIN_OK && len >= 13) {
			uint16_t keep_alive_secs = (uint16_t)data[5] * 16;
			if (keep_alive_secs > 0) chat_start_connection(contact, keep_alive_secs);
			out_frame[i++] = PUSH_CODE_LOGIN_SUCCESS;
			out_frame[i++] = data[6];   /* permissions (is admin) */
			memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
			put_u32(out_frame, &i, tag);   /* server timestamp */
			out_frame[i++] = data[7];      /* ACL permissions */
			out_frame[i++] = data[12];     /* firmware version level */
		} else {
			out_frame[i++] = PUSH_CODE_LOGIN_FAIL;
			out_frame[i++] = 0;
			memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
		}
		write_frame(out_frame, i);
	} else if (len > 4 && pending_status && memcmp(&pending_status, contact->id.pub_key, 4) == 0) {
		int i = 0;
		pending_status = 0;
		out_frame[i++] = PUSH_CODE_STATUS_RESPONSE;
		out_frame[i++] = 0;
		memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
		memcpy(&out_frame[i], &data[4], len - 4); i += len - 4;
		write_frame(out_frame, i);
	} else if (len > 4 && pending_telemetry && tag == pending_telemetry) {
		int i = 0;
		pending_telemetry = 0;
		out_frame[i++] = PUSH_CODE_TELEMETRY_RESPONSE;
		out_frame[i++] = 0;
		memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
		memcpy(&out_frame[i], &data[4], len - 4); i += len - 4;
		write_frame(out_frame, i);
	} else if (len > 4 && pending_req && tag == pending_req) {
		int i = 0;
		pending_req = 0;
		out_frame[i++] = PUSH_CODE_BINARY_RESPONSE;
		out_frame[i++] = 0;
		memcpy(&out_frame[i], &tag, 4); i += 4;   /* the app matches this to RESP_CODE_SENT's tag */
		memcpy(&out_frame[i], &data[4], len - 4); i += len - 4;
		write_frame(out_frame, i);
	} else {   /* unknown or unsolicited response: let the app see it */
		int i = 0;
		out_frame[i++] = PUSH_CODE_BINARY_RESPONSE;
		out_frame[i++] = 0;
		if (i + len > MC_MAX_FRAME_SIZE) len = MC_MAX_FRAME_SIZE - i;
		memcpy(&out_frame[i], data, len); i += len;
		write_frame(out_frame, i);
	}
}

bool cc_on_contact_path_recv(mc_contact_t *contact, const uint8_t *in_path, uint8_t in_path_len, const uint8_t *out_path, uint8_t out_path_len,
                             uint8_t extra_type, const uint8_t *extra, uint8_t extra_len)
{
	if (extra_type == PAYLOAD_TYPE_RESPONSE && extra_len > 4) {
		uint32_t tag;
		memcpy(&tag, extra, 4);
		if (pending_discovery && tag == pending_discovery) {   /* answer to a path discovery request */
			pending_discovery = 0;
			if (mc_path_len_valid(in_path_len) && mc_path_len_valid(out_path_len)) {
				int i = 0;
				out_frame[i++] = PUSH_CODE_PATH_DISCOVERY_RESPONSE;
				out_frame[i++] = 0;
				memcpy(&out_frame[i], contact->id.pub_key, 6); i += 6;
				out_frame[i++] = out_path_len;
				i += mc_path_write(&out_frame[i], out_path, out_path_len);
				out_frame[i++] = in_path_len;
				i += mc_path_write(&out_frame[i], in_path, in_path_len);
				write_frame(out_frame, i);
			}
			return false;   /* do not send a reciprocal path */
		}
	}
	return chat_default_on_contact_path_recv(contact, in_path, in_path_len, out_path, out_path_len, extra_type, extra, extra_len);
}

/* ---------------------------------------------------------------- other mesh events */

void mc_app_on_control(mc_packet_t *packet)
{
	if (packet->payload_len + 4 > MC_MAX_FRAME_SIZE || !app_connected()) return;
	int i = 0;
	out_frame[i++] = PUSH_CODE_CONTROL_DATA;
	out_frame[i++] = (uint8_t)mc_radio_last_snr_x4();
	out_frame[i++] = (uint8_t)mc_radio_last_rssi();
	out_frame[i++] = packet->path_len;
	memcpy(&out_frame[i], packet->payload, packet->payload_len);
	i += packet->payload_len;
	write_frame(out_frame, i);
}

void mc_app_on_raw(mc_packet_t *packet)
{
	if (packet->payload_len + 4 > MC_MAX_FRAME_SIZE || !app_connected()) return;
	int i = 0;
	out_frame[i++] = PUSH_CODE_RAW_DATA;
	out_frame[i++] = (uint8_t)mc_radio_last_snr_x4();
	out_frame[i++] = (uint8_t)mc_radio_last_rssi();
	out_frame[i++] = 0xFF;   /* reserved (possibly the path length in future) */
	memcpy(&out_frame[i], packet->payload, packet->payload_len);
	i += packet->payload_len;
	write_frame(out_frame, i);
}

void mc_app_on_trace(mc_packet_t *packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                     const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len)
{
	uint8_t path_sz = flags & 0x03;
	if (!app_connected() || 12 + path_len + (path_len >> path_sz) + 1 > MC_MAX_FRAME_SIZE) return;

	int i = 0;
	out_frame[i++] = PUSH_CODE_TRACE_DATA;
	out_frame[i++] = 0;
	out_frame[i++] = path_len;
	out_frame[i++] = flags;
	put_u32(out_frame, &i, tag);
	put_u32(out_frame, &i, auth_code);
	memcpy(&out_frame[i], path_hashes, path_len); i += path_len;
	memcpy(&out_frame[i], path_snrs, path_len >> path_sz); i += path_len >> path_sz;
	out_frame[i++] = (uint8_t)packet->snr;   /* final SNR, to this node */
	write_frame(out_frame, i);
}

void mc_app_log_rx_raw(int8_t snr_x4, int8_t rssi, const uint8_t *raw, int len)
{
	/* the RX log is informational: never let it crowd out real traffic */
	if (!app_connected() || mc_ble_is_write_busy() || len + 3 > MC_MAX_FRAME_SIZE) return;
	int i = 0;
	out_frame[i++] = PUSH_CODE_LOG_RX_DATA;
	out_frame[i++] = (uint8_t)snr_x4;
	out_frame[i++] = (uint8_t)rssi;
	memcpy(&out_frame[i], raw, len);
	i += len;
	write_frame(out_frame, i);
}

/* ---------------------------------------------------------------- CLI */

static bool handle_command(const char *command, char *reply)
{
	while (*command == ' ') command++;

	if (strlen(command) > 4 && command[2] == '|') {   /* optional prefix, reflected back to the caller */
		memcpy(reply, command, 3);
		reply += 3;
		*reply = 0;
		command += 3;
	}

	if (strcmp(command, "ver") == 0) {
		strcpy(reply, FIRMWARE_VERSION " (" FIRMWARE_BUILD_DATE ")");
		return true;
	}
	if (strcmp(command, "clock") == 0) {
		sprintf(reply, "%u", (unsigned)mc_rtc_get());
		return true;
	}
	if (strcmp(command, "reboot") == 0) {
		if (dirty_contacts_expiry) save_contacts();
		esp_restart();
	}
	return false;
}

/* ---------------------------------------------------------------- command handling */

static mc_packet_t *create_self_advert(void)
{
	return chat_create_self_advert(prefs.node_name, prefs.advert_loc_policy != ADVERT_LOC_NONE, prefs.node_lat, prefs.node_lon);
}

static void update_contact_from_frame(mc_contact_t *c, uint32_t *last_mod, const uint8_t *frame, int len)
{
	int i = 1;   /* skip the command code */
	memcpy(c->id.pub_key, &frame[i], MC_PUB_KEY_SIZE); i += MC_PUB_KEY_SIZE;
	c->type = frame[i++];
	c->flags = frame[i++];
	c->out_path_len = frame[i++];
	memcpy(c->out_path, &frame[i], MC_MAX_PATH_SIZE); i += MC_MAX_PATH_SIZE;
	memcpy(c->name, &frame[i], 32); i += 32;
	c->name[31] = 0;
	memcpy(&c->last_advert_timestamp, &frame[i], 4); i += 4;
	if (len >= i + 8) {   /* optional fields */
		memcpy(&c->gps_lat, &frame[i], 4); i += 4;
		memcpy(&c->gps_lon, &frame[i], 4); i += 4;
		if (len >= i + 4) memcpy(last_mod, &frame[i], 4);
	}
}

#define CONTACT_FRAME_MIN_LEN (1 + MC_PUB_KEY_SIZE + 3 + MC_MAX_PATH_SIZE + 32 + 4)

static void handle_app_start(size_t len)
{
	cmd_frame[len] = 0;
	ESP_LOGI(TAG, "App \"%s\" connected", (char *)&cmd_frame[8]);

	iter_started = false;   /* stop any left-over contacts iterator */
	int i = 0;
	out_frame[i++] = RESP_CODE_SELF_INFO;
	out_frame[i++] = ADV_TYPE_CHAT;
	out_frame[i++] = prefs.tx_power_dbm;
	out_frame[i++] = CONFIG_MESHCORE_MAX_TX_POWER;
	memcpy(&out_frame[i], mc_self_id.pub_key, MC_PUB_KEY_SIZE); i += MC_PUB_KEY_SIZE;
	put_i32(out_frame, &i, prefs.node_lat);
	put_i32(out_frame, &i, prefs.node_lon);
	out_frame[i++] = prefs.multi_acks;
	out_frame[i++] = prefs.advert_loc_policy;
	out_frame[i++] = (prefs.telemetry_mode_env << 4) | (prefs.telemetry_mode_loc << 2) | prefs.telemetry_mode_base;
	out_frame[i++] = prefs.manual_add_contacts;
	put_u32(out_frame, &i, prefs.freq_khz);
	put_u32(out_frame, &i, prefs.bw_hz);
	out_frame[i++] = prefs.sf;
	out_frame[i++] = prefs.cr;
	int tlen = strlen(prefs.node_name);
	memcpy(&out_frame[i], prefs.node_name, tlen);
	i += tlen;
	write_frame(out_frame, i);
}

static void handle_device_query(void)
{
	int i = 0;
	out_frame[i++] = RESP_CODE_DEVICE_INFO;
	out_frame[i++] = FIRMWARE_VER_CODE;
	out_frame[i++] = MC_MAX_CONTACTS / 2;
	out_frame[i++] = MC_MAX_CHANNELS;
	put_u32(out_frame, &i, prefs.ble_pin);
	put_str(out_frame, &i, FIRMWARE_BUILD_DATE, 12);
	put_str(out_frame, &i, FIRMWARE_MANUFACTURER, 40);
	put_str(out_frame, &i, FIRMWARE_VERSION, 20);
	out_frame[i++] = prefs.repeat_enabled ? 1 : 0;
	out_frame[i++] = prefs.path_hash_mode;
	write_frame(out_frame, i);
}

static void handle_send_txt_msg(size_t len)
{
	int i = 1;
	uint8_t txt_type = cmd_frame[i++];
	uint8_t attempt = cmd_frame[i++];
	uint32_t msg_timestamp;
	memcpy(&msg_timestamp, &cmd_frame[i], 4); i += 4;
	uint8_t *pub_key_prefix = &cmd_frame[i]; i += 6;

	mc_contact_t *recipient = chat_lookup_contact(pub_key_prefix, 6);
	if (!recipient) { write_err(ERR_CODE_NOT_FOUND); return; }
	if (txt_type != TXT_TYPE_PLAIN && txt_type != TXT_TYPE_CLI_DATA && txt_type != TXT_TYPE_CLI_COMMAND) {
		write_err(ERR_CODE_UNSUPPORTED_CMD);
		return;
	}

	char *text = (char *)&cmd_frame[i];
	cmd_frame[len] = 0;
	uint32_t est_timeout = 0, expected_ack = 0;
	int result;
	if (txt_type == TXT_TYPE_CLI_DATA || txt_type == TXT_TYPE_CLI_COMMAND) {
		msg_timestamp = mc_rtc_get_unique();   /* the node's clock, to avoid tripping replay protection */
		result = chat_send_command_data(recipient, msg_timestamp, attempt, txt_type, text, &est_timeout);
	} else {
		result = chat_send_message(recipient, msg_timestamp, attempt, text, &expected_ack, &est_timeout);
	}
	if (result == MC_MSG_SEND_FAILED) {
		write_err(ERR_CODE_TABLE_FULL);
		return;
	}
	if (expected_ack) {
		expected_ack_table[next_ack_idx].msg_sent = mc_millis();
		expected_ack_table[next_ack_idx].ack = expected_ack;
		expected_ack_table[next_ack_idx].contact = recipient;
		next_ack_idx = (next_ack_idx + 1) % EXPECTED_ACK_TABLE_SIZE;
	}
	write_sent(result, expected_ack, est_timeout);
}

static void handle_send_request_result(int result, uint32_t tag, uint32_t est_timeout)
{
	if (result == MC_MSG_SEND_FAILED) write_err(ERR_CODE_TABLE_FULL);
	else write_sent(result, tag, est_timeout);
}

static void handle_set_radio_params(size_t len)
{
	if (len < 11) { write_err(ERR_CODE_ILLEGAL_ARG); return; }
	int i = 1;
	uint32_t freq, bw;
	memcpy(&freq, &cmd_frame[i], 4); i += 4;
	memcpy(&bw, &cmd_frame[i], 4); i += 4;
	uint8_t sf = cmd_frame[i++];
	uint8_t cr = cmd_frame[i++];
	uint8_t repeat = (len > (size_t)i) ? cmd_frame[i++] : 0;

	if (repeat && !is_valid_client_repeat_freq(freq)) { write_err(ERR_CODE_ILLEGAL_ARG); return; }
	if (freq < 150000 || freq > 960000 || sf < 5 || sf > 12 || cr < 5 || cr > 8 || bw < 7000 || bw > 500000) {
		write_err(ERR_CODE_ILLEGAL_ARG);   /* the SX126x covers 150-960 MHz */
		return;
	}
	if (!mc_radio_set_params(freq, bw, sf, cr)) { write_err(ERR_CODE_ILLEGAL_ARG); return; }
	prefs.freq_khz = freq;
	prefs.bw_hz = bw;
	prefs.sf = sf;
	prefs.cr = cr;
	prefs.repeat_enabled = repeat != 0;
	apply_prefs_to_mesh();
	mc_radio_set_rx_boosted_gain(prefs.rx_boosted_gain);
	save_prefs();
	write_ok();
}

static void handle_get_stats(size_t len)
{
	uint8_t stats_type = cmd_frame[1];
	int i = 0;
	out_frame[i++] = RESP_CODE_STATS;
	out_frame[i++] = stats_type;
	if (stats_type == STATS_TYPE_CORE) {
		uint16_t battery_mv = 0;   /* no battery sensing on this board */
		uint32_t uptime_secs = mc_millis() / 1000;
		uint16_t err_flags = mc_mesh_err_flags();
		memcpy(&out_frame[i], &battery_mv, 2); i += 2;
		put_u32(out_frame, &i, uptime_secs);
		memcpy(&out_frame[i], &err_flags, 2); i += 2;
		out_frame[i++] = mc_mesh_outbound_total();
	} else if (stats_type == STATS_TYPE_RADIO) {
		int16_t noise_floor = mc_radio_noise_floor();
		memcpy(&out_frame[i], &noise_floor, 2); i += 2;
		out_frame[i++] = (uint8_t)mc_radio_last_rssi();
		out_frame[i++] = (uint8_t)mc_radio_last_snr_x4();
		put_u32(out_frame, &i, mc_mesh_total_air_time_ms() / 1000);
		put_u32(out_frame, &i, mc_mesh_rx_air_time_ms() / 1000);
	} else if (stats_type == STATS_TYPE_PACKETS) {
		put_u32(out_frame, &i, mc_radio_packets_recv());
		put_u32(out_frame, &i, mc_radio_packets_sent());
		put_u32(out_frame, &i, mc_mesh_n_sent_flood());
		put_u32(out_frame, &i, mc_mesh_n_sent_direct());
		put_u32(out_frame, &i, mc_mesh_n_recv_flood());
		put_u32(out_frame, &i, mc_mesh_n_recv_direct());
		put_u32(out_frame, &i, mc_radio_packets_recv_errors());
	} else {
		write_err(ERR_CODE_ILLEGAL_ARG);
		return;
	}
	write_frame(out_frame, i);
	(void)len;
}

static void handle_cmd_frame(size_t len)
{
	uint8_t cmd = cmd_frame[0];

	switch (cmd) {
	case CMD_DEVICE_QUERY:
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		app_target_ver = cmd_frame[1];   /* the protocol version the app understands */
		handle_device_query();
		break;

	case CMD_APP_START:
		if (len < 8) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		handle_app_start(len);
		break;

	case CMD_RUN_CLI_COMMAND: {
		if (len < 3) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		char reply[MC_MAX_FRAME_SIZE] = {0};
		cmd_frame[len] = 0;
		if (!handle_command((char *)&cmd_frame[1], reply)) strcat(reply, "Unknown command");
		out_frame[0] = RESP_CODE_CLI_REPLY;
		int rlen = strlen(reply);
		if (rlen > MC_MAX_FRAME_SIZE - 1) rlen = MC_MAX_FRAME_SIZE - 1;
		memcpy(&out_frame[1], reply, rlen);
		write_frame(out_frame, 1 + rlen);
		break;
	}

	case CMD_SEND_TXT_MSG:
		if (len < 14) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		handle_send_txt_msg(len);
		break;

	case CMD_SEND_CHANNEL_TXT_MSG: {
		if (len < 7) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint8_t txt_type = cmd_frame[1];
		uint8_t channel_idx = cmd_frame[2];
		uint32_t msg_timestamp;
		memcpy(&msg_timestamp, &cmd_frame[3], 4);
		const char *text = (char *)&cmd_frame[7];
		mc_channel_t channel;
		if (txt_type != TXT_TYPE_PLAIN) {
			write_err(ERR_CODE_UNSUPPORTED_CMD);
		} else if (chat_get_channel(channel_idx, &channel) &&
		           chat_send_group_message(msg_timestamp, &channel.channel, prefs.node_name, text, len - 7)) {
			write_ok();
		} else {
			write_err(ERR_CODE_NOT_FOUND);   /* bad channel index */
		}
		break;
	}

	case CMD_SEND_CHANNEL_DATA: {
		if (len < 4) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		int i = 1;
		uint8_t channel_idx = cmd_frame[i++];
		uint8_t path_len = cmd_frame[i++];
		if (!mc_path_len_valid(path_len) && path_len != MC_OUT_PATH_UNKNOWN) { write_err(ERR_CODE_ILLEGAL_ARG); break; }

		uint8_t path[MC_MAX_PATH_SIZE];
		if (path_len != MC_OUT_PATH_UNKNOWN) {
			size_t plen = (size_t)(path_len & 63) * ((path_len >> 6) + 1);
			if (i + plen + 2 > len) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
			i += mc_path_write(path, &cmd_frame[i], path_len);
		}
		if (i + 2 > (int)len) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint16_t data_type = (uint16_t)cmd_frame[i] | ((uint16_t)cmd_frame[i + 1] << 8);
		i += 2;
		int payload_len = (int)len - i;

		mc_channel_t channel;
		if (!chat_get_channel(channel_idx, &channel)) write_err(ERR_CODE_NOT_FOUND);
		else if (data_type == DATA_TYPE_RESERVED) write_err(ERR_CODE_ILLEGAL_ARG);
		else if (payload_len > MC_MAX_GROUP_DATA_LEN) write_err(ERR_CODE_ILLEGAL_ARG);
		else if (chat_send_group_data(&channel.channel, path, path_len, data_type, &cmd_frame[i], payload_len)) write_ok();
		else write_err(ERR_CODE_TABLE_FULL);
		break;
	}

	case CMD_GET_CONTACTS:
		if (iter_started) {
			write_err(ERR_CODE_BAD_STATE);   /* iterator is busy */
		} else {
			iter_filter_since = 0;
			if (len >= 5) memcpy(&iter_filter_since, &cmd_frame[1], 4);
			uint8_t reply[5] = { RESP_CODE_CONTACTS_START };
			uint32_t count = chat_get_num_contacts();   /* total, not the filtered count */
			memcpy(&reply[1], &count, 4);
			write_frame(reply, 5);
			iter_idx = MC_MAX_ANON_CONTACTS;
			iter_started = true;
			most_recent_lastmod = 0;
		}
		break;

	case CMD_SET_ADVERT_NAME: {
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		int nlen = len - 1;
		if (nlen > (int)sizeof(prefs.node_name) - 1) nlen = sizeof(prefs.node_name) - 1;
		memset(prefs.node_name, 0, sizeof(prefs.node_name));
		memcpy(prefs.node_name, &cmd_frame[1], nlen);
		save_prefs();
		write_ok();
		break;
	}

	case CMD_SET_ADVERT_LATLON: {
		if (len < 9) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		int32_t lat, lon;
		memcpy(&lat, &cmd_frame[1], 4);
		memcpy(&lon, &cmd_frame[5], 4);   /* an optional altitude may follow (unused) */
		if (lat <= 90000000 && lat >= -90000000 && lon <= 180000000 && lon >= -180000000) {
			prefs.node_lat = lat;
			prefs.node_lon = lon;
			save_prefs();
			write_ok();
		} else {
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;
	}

	case CMD_GET_DEVICE_TIME: {
		uint8_t reply[5] = { RESP_CODE_CURR_TIME };
		uint32_t now = mc_rtc_get();
		memcpy(&reply[1], &now, 4);
		write_frame(reply, 5);
		break;
	}

	case CMD_SET_DEVICE_TIME: {
		if (len < 5) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint32_t secs;
		memcpy(&secs, &cmd_frame[1], 4);
		if (secs >= mc_rtc_get()) {   /* the clock never goes backwards */
			mc_rtc_set(secs);
			write_ok();
		} else {
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;
	}

	case CMD_SEND_SELF_ADVERT: {
		mc_packet_t *pkt = create_self_advert();
		if (!pkt) { write_err(ERR_CODE_TABLE_FULL); break; }
		if (len >= 2 && cmd_frame[1] == 1) {   /* 1 = flood, 0 = zero hop */
			send_flood_with_scope(prefs.default_scope_key, pkt, 0);
		} else {
			mc_mesh_send_zero_hop(pkt, 0);
		}
		write_ok();
		break;
	}

	case CMD_RESET_PATH: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (c) {
			c->out_path_len = MC_OUT_PATH_UNKNOWN;
			mark_contacts_dirty();
			write_ok();
		} else {
			write_err(ERR_CODE_NOT_FOUND);
		}
		break;
	}

	case CMD_ADD_UPDATE_CONTACT: {
		if (len < CONTACT_FRAME_MIN_LEN) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *existing = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		uint32_t last_mod = mc_rtc_get();   /* fallback when the frame has none */
		if (existing) {
			update_contact_from_frame(existing, &last_mod, cmd_frame, len);
			existing->lastmod = last_mod;
			mark_contacts_dirty();
			write_ok();
		} else {
			mc_contact_t contact;
			memset(&contact, 0, sizeof(contact));
			update_contact_from_frame(&contact, &last_mod, cmd_frame, len);
			contact.lastmod = last_mod;
			contact.sync_since = 0;
			if (chat_add_contact(&contact)) {
				mark_contacts_dirty();
				write_ok();
			} else {
				write_err(ERR_CODE_TABLE_FULL);
			}
		}
		break;
	}

	case CMD_REMOVE_CONTACT: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint8_t key[MC_PUB_KEY_SIZE];
		memcpy(key, &cmd_frame[1], MC_PUB_KEY_SIZE);
		mc_contact_t *c = chat_lookup_contact(key, MC_PUB_KEY_SIZE);
		if (c && chat_remove_contact(c)) {
			mc_store_delete_contact(key);
			mark_contacts_dirty();
			write_ok();
		} else {
			write_err(ERR_CODE_NOT_FOUND);
		}
		break;
	}

	case CMD_SHARE_CONTACT: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (!c) write_err(ERR_CODE_NOT_FOUND);
		else if (chat_share_contact_zero_hop(c)) write_ok();
		else write_err(ERR_CODE_TABLE_FULL);
		break;
	}

	case CMD_GET_CONTACT_BY_KEY: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (c) write_contact_frame(RESP_CODE_CONTACT, c);
		else write_err(ERR_CODE_NOT_FOUND);
		break;
	}

	case CMD_EXPORT_CONTACT: {
		if (len < 1 + MC_PUB_KEY_SIZE) {   /* export SELF */
			mc_packet_t *pkt = create_self_advert();
			if (!pkt) { write_err(ERR_CODE_TABLE_FULL); break; }
			pkt->header |= ROUTE_TYPE_FLOOD;   /* how it would normally be sent */
			out_frame[0] = RESP_CODE_EXPORT_CONTACT;
			uint8_t out_len = mc_pkt_write_to(pkt, &out_frame[1]);
			mc_mesh_release(pkt);
			write_frame(out_frame, out_len + 1);
		} else {
			mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
			uint8_t out_len;
			if (c && (out_len = chat_export_contact(c, &out_frame[1])) > 0) {
				out_frame[0] = RESP_CODE_EXPORT_CONTACT;
				write_frame(out_frame, out_len + 1);
			} else {
				write_err(ERR_CODE_NOT_FOUND);
			}
		}
		break;
	}

	case CMD_IMPORT_CONTACT:
		if (len <= 2 + MC_PUB_KEY_SIZE + MC_SIGNATURE_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		if (chat_import_contact(&cmd_frame[1], len - 1)) write_ok();
		else write_err(ERR_CODE_ILLEGAL_ARG);
		break;

	case CMD_SYNC_NEXT_MESSAGE: {
		int out_len = get_from_offline_queue(out_frame);
		if (out_len > 0) {
			write_frame(out_frame, out_len);
		} else {
			out_frame[0] = RESP_CODE_NO_MORE_MESSAGES;
			write_frame(out_frame, 1);
		}
		break;
	}

	case CMD_SET_RADIO_PARAMS:
		handle_set_radio_params(len);
		break;

	case CMD_SET_RADIO_TX_POWER: {
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		int8_t power = (int8_t)cmd_frame[1];
		if (power < -9 || power > CONFIG_MESHCORE_MAX_TX_POWER) {
			write_err(ERR_CODE_ILLEGAL_ARG);
		} else {
			prefs.tx_power_dbm = power;
			save_prefs();
			mc_radio_set_tx_power(power);
			write_ok();
		}
		break;
	}

	case CMD_SET_TUNING_PARAMS: {
		if (len < 9) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint32_t rx, af;
		memcpy(&rx, &cmd_frame[1], 4);
		memcpy(&af, &cmd_frame[5], 4);
		prefs.rx_delay_base = (float)rx / 1000.0f;
		prefs.airtime_factor = (float)af / 1000.0f;
		prefs_sanitise();
		apply_prefs_to_mesh();
		save_prefs();
		write_ok();
		break;
	}

	case CMD_GET_TUNING_PARAMS: {
		int i = 0;
		out_frame[i++] = RESP_CODE_TUNING_PARAMS;
		put_u32(out_frame, &i, (uint32_t)(prefs.rx_delay_base * 1000));
		put_u32(out_frame, &i, (uint32_t)(prefs.airtime_factor * 1000));
		write_frame(out_frame, i);
		break;
	}

	case CMD_SET_OTHER_PARAMS:
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		prefs.manual_add_contacts = cmd_frame[1];
		if (len >= 3) {
			prefs.telemetry_mode_base = cmd_frame[2] & 0x03;
			prefs.telemetry_mode_loc = (cmd_frame[2] >> 2) & 0x03;
			prefs.telemetry_mode_env = (cmd_frame[2] >> 4) & 0x03;
			if (len >= 4) {
				prefs.advert_loc_policy = cmd_frame[3];
				if (len >= 5) prefs.multi_acks = cmd_frame[4];
			}
		}
		apply_prefs_to_mesh();
		save_prefs();
		write_ok();
		break;

	case CMD_SET_PATH_HASH_MODE:
		if (len < 3 || cmd_frame[1] != 0 || cmd_frame[2] >= 3) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		prefs.path_hash_mode = cmd_frame[2];
		save_prefs();
		write_ok();
		break;

	case CMD_REBOOT:
		if (len < 7 || memcmp(&cmd_frame[1], "reboot", 6) != 0) { write_err(ERR_CODE_UNSUPPORTED_CMD); break; }
		if (dirty_contacts_expiry) save_contacts();
		esp_restart();
		break;

	case CMD_GET_BATT_AND_STORAGE: {
		uint8_t reply[11];
		int i = 0;
		reply[i++] = RESP_CODE_BATT_AND_STORAGE;
		uint16_t battery_mv = 0;   /* no battery sensing on this board */
		uint32_t used = mc_store_used_kb(), total = mc_store_total_kb();
		memcpy(&reply[i], &battery_mv, 2); i += 2;
		put_u32(reply, &i, used);
		put_u32(reply, &i, total);
		write_frame(reply, i);
		break;
	}

	case CMD_EXPORT_PRIVATE_KEY:
#ifdef CONFIG_MESHCORE_ALLOW_KEY_EXPORT
		out_frame[0] = RESP_CODE_PRIVATE_KEY;
		memcpy(&out_frame[1], mc_self_id.prv_key, MC_PRV_KEY_SIZE);
		write_frame(out_frame, 1 + MC_PRV_KEY_SIZE);
#else
		write_disabled();
#endif
		break;

	case CMD_IMPORT_PRIVATE_KEY:
#ifdef CONFIG_MESHCORE_ALLOW_KEY_EXPORT
		if (len < 1 + MC_PRV_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		if (!mc_identity_validate_private_key(&cmd_frame[1])) {
			write_err(ERR_CODE_ILLEGAL_ARG);
		} else {
			mc_local_identity_t identity;
			mc_identity_from_private_key(&identity, &cmd_frame[1]);
			if (mc_store_save_identity(&identity)) {
				mc_self_id = identity;
				for (int i = 0; i < num_contacts; i++) contacts[i].shared_secret_valid = false;   /* ECDH secrets depend on our key */
				write_ok();
			} else {
				write_err(ERR_CODE_FILE_IO_ERROR);
			}
		}
#else
		write_disabled();
#endif
		break;

	case CMD_SEND_RAW_DATA: {
		if (len < 6) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		int i = 1;
		uint8_t path_len = cmd_frame[i++];
		if (!mc_path_len_valid(path_len)) { write_err(ERR_CODE_UNSUPPORTED_CMD); break; }   /* flood is not supported */
		size_t plen = (size_t)(path_len & 63) * ((path_len >> 6) + 1);
		if (i + plen + 4 > len) { write_err(ERR_CODE_ILLEGAL_ARG); break; }   /* minimum payload is 4 bytes */
		uint8_t path[MC_MAX_PATH_SIZE];
		i += mc_path_write(path, &cmd_frame[i], path_len);
		mc_packet_t *pkt = mc_mesh_create_raw_data(&cmd_frame[i], len - i);
		if (pkt) {
			mc_mesh_send_direct(pkt, path, path_len, 0);
			write_ok();
		} else {
			write_err(ERR_CODE_TABLE_FULL);
		}
		break;
	}

	case CMD_SEND_LOGIN: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		cmd_frame[len] = 0;   /* ensure the password is terminated */
		if (!c) { write_err(ERR_CODE_NOT_FOUND); break; }
		uint32_t est_timeout = 0;
		int result = chat_send_login(c, (char *)&cmd_frame[1 + MC_PUB_KEY_SIZE], &est_timeout);
		if (result != MC_MSG_SEND_FAILED) {
			clear_pending_reqs();
			memcpy(&pending_login, c->id.pub_key, 4);   /* matched in cc_on_contact_response() */
		}
		handle_send_request_result(result, pending_login, est_timeout);
		break;
	}

	case CMD_SEND_ANON_REQ: {
		if (len <= 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (!c) {   /* requests to non-contacts use a transient slot, zero-hop direct */
			mc_contact_t anon;
			memset(&anon, 0, sizeof(anon));
			memcpy(anon.id.pub_key, &cmd_frame[1], MC_PUB_KEY_SIZE);
			anon.out_path_len = 0;
			anon.type = ADV_TYPE_NONE;
			anon.lastmod = mc_rtc_get();
			if (chat_add_contact(&anon)) c = chat_lookup_contact(anon.id.pub_key, MC_PUB_KEY_SIZE);
		}
		if (!c) { write_err(ERR_CODE_TABLE_FULL); break; }   /* contacts full */
		uint32_t tag = 0, est_timeout = 0;
		int result = chat_send_anon_req(c, &cmd_frame[1 + MC_PUB_KEY_SIZE], len - (1 + MC_PUB_KEY_SIZE), &tag, &est_timeout);
		if (result != MC_MSG_SEND_FAILED) {
			clear_pending_reqs();
			pending_req = tag;
		}
		handle_send_request_result(result, tag, est_timeout);
		break;
	}

	case CMD_SEND_STATUS_REQ: {
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (!c) { write_err(ERR_CODE_NOT_FOUND); break; }
		uint32_t tag = 0, est_timeout = 0;
		int result = chat_send_request_type(c, REQ_TYPE_GET_STATUS, &tag, &est_timeout);
		if (result != MC_MSG_SEND_FAILED) {
			clear_pending_reqs();
			memcpy(&pending_status, c->id.pub_key, 4);   /* legacy matching scheme */
		}
		handle_send_request_result(result, tag, est_timeout);
		break;
	}

	case CMD_SEND_PATH_DISCOVERY_REQ: {
		if (len < 2 + MC_PUB_KEY_SIZE || cmd_frame[1] != 0) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[2], MC_PUB_KEY_SIZE);
		if (!c) { write_err(ERR_CODE_NOT_FOUND); break; }
		/* path discovery is a flooded telemetry request for just the base permissions */
		uint8_t req_data[9];
		req_data[0] = REQ_TYPE_GET_TELEMETRY_DATA;
		req_data[1] = (uint8_t)~TELEM_PERM_BASE;
		memset(&req_data[2], 0, 3);
		mc_random(&req_data[5], 4);
		uint8_t saved = c->out_path_len;
		c->out_path_len = MC_OUT_PATH_UNKNOWN;   /* force flood */
		uint32_t tag = 0, est_timeout = 0;
		int result = chat_send_request_data(c, req_data, sizeof(req_data), &tag, &est_timeout);
		c->out_path_len = saved;
		if (result != MC_MSG_SEND_FAILED) {
			clear_pending_reqs();
			pending_discovery = tag;
		}
		handle_send_request_result(result, tag, est_timeout);
		break;
	}

	case CMD_SEND_TELEMETRY_REQ: {
		if (len >= 4 + MC_PUB_KEY_SIZE) {
			mc_contact_t *c = chat_lookup_contact(&cmd_frame[4], MC_PUB_KEY_SIZE);
			if (!c) { write_err(ERR_CODE_NOT_FOUND); break; }
			uint32_t tag = 0, est_timeout = 0;
			int result = chat_send_request_type(c, REQ_TYPE_GET_TELEMETRY_DATA, &tag, &est_timeout);
			if (result != MC_MSG_SEND_FAILED) {
				clear_pending_reqs();
				pending_telemetry = tag;
			}
			handle_send_request_result(result, tag, est_timeout);
		} else if (len == 4) {   /* telemetry of this node: there are no sensors to report */
			int i = 0;
			out_frame[i++] = PUSH_CODE_TELEMETRY_RESPONSE;
			out_frame[i++] = 0;
			memcpy(&out_frame[i], mc_self_id.pub_key, 6); i += 6;
			write_frame(out_frame, i);
		} else {
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;
	}

	case CMD_SEND_BINARY_REQ: {
		if (len < 2 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_contact_t *c = chat_lookup_contact(&cmd_frame[1], MC_PUB_KEY_SIZE);
		if (!c) { write_err(ERR_CODE_NOT_FOUND); break; }
		uint32_t tag = 0, est_timeout = 0;
		int result = chat_send_request_data(c, &cmd_frame[1 + MC_PUB_KEY_SIZE], len - (1 + MC_PUB_KEY_SIZE), &tag, &est_timeout);
		if (result != MC_MSG_SEND_FAILED) {
			clear_pending_reqs();
			pending_req = tag;
		}
		handle_send_request_result(result, tag, est_timeout);
		break;
	}

	case CMD_HAS_CONNECTION:
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		if (chat_has_connection_to(&cmd_frame[1])) write_ok();
		else write_err(ERR_CODE_NOT_FOUND);
		break;

	case CMD_LOGOUT:
		if (len < 1 + MC_PUB_KEY_SIZE) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		chat_stop_connection(&cmd_frame[1]);
		write_ok();
		break;

	case CMD_GET_CHANNEL: {
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint8_t channel_idx = cmd_frame[1];
		mc_channel_t channel;
		if (chat_get_channel(channel_idx, &channel)) {
			int i = 0;
			out_frame[i++] = RESP_CODE_CHANNEL_INFO;
			out_frame[i++] = channel_idx;
			put_str(out_frame, &i, channel.name, 32);
			memcpy(&out_frame[i], channel.channel.secret, 16); i += 16;   /* only 128-bit keys are supported */
			write_frame(out_frame, i);
		} else {
			write_err(ERR_CODE_NOT_FOUND);
		}
		break;
	}

	case CMD_SET_CHANNEL: {
		if (len >= 2 + 32 + 32) { write_err(ERR_CODE_UNSUPPORTED_CMD); break; }   /* 256-bit keys */
		if (len < 2 + 32 + 16) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint8_t channel_idx = cmd_frame[1];
		mc_channel_t channel;
		memset(&channel, 0, sizeof(channel));
		memcpy(channel.name, &cmd_frame[2], 31);
		memcpy(channel.channel.secret, &cmd_frame[2 + 32], 16);   /* only 128-bit keys */
		if (chat_set_channel(channel_idx, &channel)) {
			save_channels();
			write_ok();
		} else {
			write_err(ERR_CODE_NOT_FOUND);   /* bad channel index */
		}
		break;
	}

	case CMD_SIGN_START: {
		out_frame[0] = RESP_CODE_SIGN_START;
		out_frame[1] = 0;
		uint32_t max_len = MAX_SIGN_DATA_LEN;
		memcpy(&out_frame[2], &max_len, 4);
		free(sign_data);
		sign_data = malloc(MAX_SIGN_DATA_LEN);
		sign_data_len = 0;
		if (sign_data) write_frame(out_frame, 6);
		else write_err(ERR_CODE_TABLE_FULL);
		break;
	}

	case CMD_SIGN_DATA:
		if (len <= 1) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		if (!sign_data || sign_data_len + (len - 1) > MAX_SIGN_DATA_LEN) {
			write_err(sign_data == NULL ? ERR_CODE_BAD_STATE : ERR_CODE_TABLE_FULL);
		} else {
			memcpy(&sign_data[sign_data_len], &cmd_frame[1], len - 1);
			sign_data_len += len - 1;
			write_ok();
		}
		break;

	case CMD_SIGN_FINISH:
		if (sign_data) {
			out_frame[0] = RESP_CODE_SIGNATURE;
			mc_identity_sign(&mc_self_id, &out_frame[1], sign_data, sign_data_len);
			free(sign_data);
			sign_data = NULL;
			write_frame(out_frame, 1 + MC_SIGNATURE_SIZE);
		} else {
			write_err(ERR_CODE_BAD_STATE);
		}
		break;

	case CMD_SEND_TRACE_PATH: {
		if (len <= 10 || len - 10 >= MC_MAX_PACKET_PAYLOAD - 5) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint8_t path_len = len - 10;
		uint8_t flags = cmd_frame[9];
		uint8_t path_sz = flags & 0x03;
		if ((path_len >> path_sz) > MC_MAX_PATH_SIZE || (path_len % (1 << path_sz)) != 0) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint32_t tag, auth;
		memcpy(&tag, &cmd_frame[1], 4);
		memcpy(&auth, &cmd_frame[5], 4);
		mc_packet_t *pkt = mc_mesh_create_trace(tag, auth, flags);
		if (!pkt) { write_err(ERR_CODE_TABLE_FULL); break; }
		uint32_t t = mc_radio_airtime_ms(pkt->payload_len + path_len + 2);
		mc_mesh_send_direct(pkt, &cmd_frame[10], path_len, 0);
		write_sent(MC_MSG_SEND_SENT_DIRECT, tag, cc_calc_direct_timeout_ms(t, path_len >> path_sz));
		break;
	}

	case CMD_SET_DEVICE_PIN: {
		if (len < 5) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		uint32_t pin;
		memcpy(&pin, &cmd_frame[1], 4);
		if (pin == 0 || (pin >= 100000 && pin <= 999999)) {   /* takes effect after a reboot */
			prefs.ble_pin = pin;
			save_prefs();
			write_ok();
		} else {
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;
	}

	case CMD_GET_CUSTOM_VARS:   /* there are no sensors, so no settings */
		out_frame[0] = RESP_CODE_CUSTOM_VARS;
		write_frame(out_frame, 1);
		break;

	case CMD_SET_CUSTOM_VAR:
		write_err(ERR_CODE_ILLEGAL_ARG);
		break;

	case CMD_GET_ADVERT_PATH: {
		if (len < MC_PUB_KEY_SIZE + 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		const uint8_t *pub_key = &cmd_frame[2];
		advert_path_t *found = NULL;
		for (int k = 0; k < ADVERT_PATH_TABLE_SIZE; k++) {
			if (advert_paths[k].recv_timestamp != 0 &&
			    memcmp(advert_paths[k].pubkey_prefix, pub_key, sizeof(advert_paths[k].pubkey_prefix)) == 0) {
				found = &advert_paths[k];
				break;
			}
		}
		if (found) {
			int i = 0;
			out_frame[i++] = RESP_CODE_ADVERT_PATH;
			put_u32(out_frame, &i, found->recv_timestamp);
			out_frame[i++] = found->path_len;
			i += mc_path_write(&out_frame[i], found->path, found->path_len);
			write_frame(out_frame, i);
		} else {
			write_err(ERR_CODE_NOT_FOUND);
		}
		break;
	}

	case CMD_GET_STATS:
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		handle_get_stats(len);
		break;

	case CMD_FACTORY_RESET:
		if (len < 6 || memcmp(&cmd_frame[1], "reset", 5) != 0) { write_err(ERR_CODE_UNSUPPORTED_CMD); break; }
		mc_ble_disable();   /* the app disconnects before an OK frame could be sent */
		if (mc_store_format()) {
			vTaskDelay(pdMS_TO_TICKS(1000));
			esp_restart();
		}
		write_err(ERR_CODE_FILE_IO_ERROR);
		break;

	case CMD_SET_FLOOD_SCOPE_KEY:
		if (len >= 2 && cmd_frame[1] == 0) {
			if (len >= 2 + 16) memcpy(send_scope_key, &cmd_frame[2], 16);   /* set the scope override */
			else memset(send_scope_key, 0, 16);                             /* reset it */
			send_unscoped = false;
			write_ok();
		} else if (len >= 2 && cmd_frame[1] == 1) {
			send_unscoped = true;
			write_ok();
		} else {
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;

	case CMD_SET_DEFAULT_FLOOD_SCOPE:
		if (len >= 1 + 31 + 16) {
			cmd_frame[1 + 30] = 0;
			int n = strlen((char *)&cmd_frame[1]);
			if (n > 0 && n < 31) {
				strcpy(prefs.default_scope_name, (char *)&cmd_frame[1]);
				memcpy(prefs.default_scope_key, &cmd_frame[1 + 31], 16);
				save_prefs();
				write_ok();
			} else {
				write_err(ERR_CODE_ILLEGAL_ARG);
			}
		} else {   /* no name/key means "no default scope" */
			memset(prefs.default_scope_name, 0, sizeof(prefs.default_scope_name));
			memset(prefs.default_scope_key, 0, sizeof(prefs.default_scope_key));
			save_prefs();
			write_ok();
		}
		break;

	case CMD_GET_DEFAULT_FLOOD_SCOPE:
		out_frame[0] = RESP_CODE_DEFAULT_FLOOD_SCOPE;
		if (strlen(prefs.default_scope_name) > 0) {
			memset(&out_frame[1], 0, 31);
			memcpy(&out_frame[1], prefs.default_scope_name, strlen(prefs.default_scope_name));
			memcpy(&out_frame[1 + 31], prefs.default_scope_key, 16);
			write_frame(out_frame, 1 + 31 + 16);
		} else {
			write_frame(out_frame, 1);
		}
		break;

	case CMD_SEND_CONTROL_DATA: {
		if (len < 2 || (cmd_frame[1] & 0x80) == 0) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_packet_t *pkt = mc_mesh_create_control_data(&cmd_frame[1], len - 1);
		if (pkt) {
			mc_mesh_send_zero_hop(pkt, 0);
			write_ok();
		} else {
			write_err(ERR_CODE_TABLE_FULL);
		}
		break;
	}

	case CMD_SET_AUTOADD_CONFIG:
		if (len < 2) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		prefs.autoadd_config = cmd_frame[1];
		if (len >= 3) prefs.autoadd_max_hops = cmd_frame[2] < 64 ? cmd_frame[2] : 64;
		save_prefs();
		write_ok();
		break;

	case CMD_GET_AUTOADD_CONFIG:
		out_frame[0] = RESP_CODE_AUTOADD_CONFIG;
		out_frame[1] = prefs.autoadd_config;
		out_frame[2] = prefs.autoadd_max_hops;
		write_frame(out_frame, 3);
		break;

	case CMD_GET_ALLOWED_REPEAT_FREQ: {
		int i = 0;
		out_frame[i++] = RESP_ALLOWED_REPEAT_FREQ;
		for (size_t k = 0; k < sizeof(repeat_freq_ranges) / sizeof(repeat_freq_ranges[0]) && i + 8 < (int)sizeof(out_frame); k++) {
			put_u32(out_frame, &i, repeat_freq_ranges[k].lower);
			put_u32(out_frame, &i, repeat_freq_ranges[k].upper);
		}
		write_frame(out_frame, i);
		break;
	}

	case CMD_SEND_RAW_PACKET: {
		if (len < 4) { write_err(ERR_CODE_ILLEGAL_ARG); break; }
		mc_packet_t *pkt = mc_mesh_new_packet();
		if (!pkt) { write_err(ERR_CODE_TABLE_FULL); break; }
		if (mc_mesh_parse_packet(pkt, &cmd_frame[2], len - 2)) {
			mc_mesh_send_packet(pkt, cmd_frame[1], 0);
			write_ok();
		} else {
			mc_mesh_release(pkt);
			write_err(ERR_CODE_ILLEGAL_ARG);
		}
		break;
	}

	default:
		write_err(ERR_CODE_UNSUPPORTED_CMD);
		ESP_LOGW(TAG, "Unknown command: %02X", cmd);
		break;
	}
}

static void check_serial_interface(void)
{
	size_t len = mc_ble_check_recv_frame(cmd_frame);
	if (len > 0) {
		handle_cmd_frame(len);
	} else if (iter_started && !mc_ble_is_write_busy()) {   /* stream the contact list, paced */
		if (iter_idx < num_contacts) {
			const mc_contact_t *c = &contacts[iter_idx++];
			if (c->lastmod > iter_filter_since) {
				write_contact_frame(RESP_CODE_CONTACT, c);
				if (c->lastmod > most_recent_lastmod) most_recent_lastmod = c->lastmod;
			}
		} else {   /* done: include the most recent lastmod so the app can update its 'since' */
			out_frame[0] = RESP_CODE_END_OF_CONTACTS;
			memcpy(&out_frame[1], &most_recent_lastmod, 4);
			write_frame(out_frame, 5);
			iter_started = false;
		}
	}
}

/* ---------------------------------------------------------------- startup */

#if CONFIG_MESHCORE_DISPLAY
static void update_ui_status(void)
{
	mc_ui_status_t s;
	memset(&s, 0, sizeof(s));
	strncpy(s.node_name, prefs.node_name, sizeof(s.node_name) - 1);
	s.ble_connected = app_connected();
	mc_ble_peer_name(s.ble_peer, sizeof(s.ble_peer));
	s.ble_pin = active_ble_pin;
	s.freq_khz = prefs.freq_khz;
	s.bw_hz = prefs.bw_hz;
	s.sf = prefs.sf;
	s.cr = prefs.cr;
	s.tx_power_dbm = prefs.tx_power_dbm;
	s.rssi = mc_radio_last_rssi();
	s.snr_x4 = mc_radio_last_snr_x4();
	s.noise_floor = mc_radio_noise_floor();
	s.uptime_secs = mc_millis() / 1000;
	s.num_contacts = chat_get_num_contacts();
	s.pkts_recv = mc_radio_packets_recv();
	s.pkts_sent = mc_radio_packets_sent();
	s.messages_waiting = offline_queue_len;
	s.repeating = prefs.repeat_enabled;
	mc_ui_update_status(&s);
}
#endif

static void load_or_create_identity(void)
{
	if (mc_store_load_identity(&mc_self_id)) return;

	ESP_LOGI(TAG, "Creating a new identity");
	mc_platform_entropy_begin();   /* BLE is not running yet, so feed the RNG explicitly */
	mc_identity_generate(&mc_self_id);
	mc_platform_entropy_end();
	if (!mc_store_save_identity(&mc_self_id)) ESP_LOGE(TAG, "Saving the identity failed");
}

static void companion_task(void *arg)
{
	if (!mc_store_init()) {
		ESP_LOGE(TAG, "Storage initialisation failed");
		vTaskDelete(NULL);
		return;
	}
	mc_crypto_init();
	load_or_create_identity();

	if (!mc_store_load_prefs(&prefs, sizeof(prefs)) || prefs.magic != PREFS_MAGIC) prefs_set_defaults(&prefs);
	prefs_sanitise();
	apply_prefs_to_mesh();

	chat_reset_contacts();
	int loaded = mc_store_load_contacts(&contacts[num_contacts], MC_MAX_CONTACTS);
	num_contacts += loaded;
	chat_bootstrap_rtc_from_contacts();
	chat_init_channels();
	for (int i = 0; i < MC_MAX_CHANNELS; i++) {
		mc_channel_t ch;
		if (mc_store_load_channel(i, ch.name, ch.channel.secret)) chat_set_channel(i, &ch);
	}
	ESP_LOGI(TAG, "%d contacts loaded", loaded);

	if (!mc_radio_init(prefs.freq_khz, prefs.bw_hz, prefs.sf, prefs.cr, prefs.tx_power_dbm)) {
		ESP_LOGE(TAG, "Radio initialisation failed");
		vTaskDelete(NULL);
		return;
	}
	mc_radio_set_rx_boosted_gain(prefs.rx_boosted_gain);
	mc_mesh_begin();

	char ble_name[48];
	snprintf(ble_name, sizeof(ble_name), BLE_NAME_PREFIX "%s", prefs.node_name);
	active_ble_pin = prefs.ble_pin;
	if (!mc_ble_start(ble_name, prefs.ble_pin)) {
		ESP_LOGE(TAG, "BLE start failed");
		vTaskDelete(NULL);
		return;
	}
	ESP_LOGI(TAG, "MeshCore companion ready: %s", ble_name);
	if (!mc_ui_start()) ESP_LOGW(TAG, "Display task not started");

	while (1) {
		mc_mesh_loop();
		check_serial_interface();
		if (dirty_contacts_expiry && (int32_t)(mc_millis() - dirty_contacts_expiry) > 0) {
			save_contacts();
			dirty_contacts_expiry = 0;
		}
#if CONFIG_MESHCORE_DISPLAY
		static uint32_t next_ui_update;
		if ((int32_t)(mc_millis() - next_ui_update) >= 0) {
			next_ui_update = mc_millis() + 1000;
			update_ui_status();
		}
#endif
		vTaskDelay(1);
	}
}

bool mc_companion_start(void)
{
	return xTaskCreate(companion_task, "MESHCORE", 12 * 1024, NULL, 5, NULL) == pdPASS;
}
