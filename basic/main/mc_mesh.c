#include <math.h>
#include <string.h>

#include "mc_crypto.h"
#include "mc_mesh.h"
#include "mc_packet.h"
#include "mc_radio.h"

#define POOL_SIZE                 16
#define MAX_PACKET_HASHES         (128 + 32)

#define MAX_RX_DELAY_MILLIS       32000
#define MIN_TX_BUDGET_RESERVE_MS  100
#define MIN_TX_BUDGET_AIRTIME_DIV 2
#define DUTY_CYCLE_WINDOW_MS      3600000u
#define CAD_FAIL_MAX_DURATION_MS  4000
#define NONRX_ERR_TIMEOUT_MS      8000

#define ERR_EVENT_FULL            (1 << 0)
#define ERR_EVENT_CAD_TIMEOUT     (1 << 1)
#define ERR_EVENT_STARTRX_TIMEOUT (1 << 2)

mc_mesh_cfg_t mc_mesh_cfg = {
	.airtime_factor = 1.0f,
	.rx_delay_base = 0.0f,
	.tx_delay_factor = 0.5f,
	.direct_tx_delay_factor = 0.2f,
	.multi_acks = 0,
	.repeat_enabled = false,
};
mc_local_identity_t mc_self_id;

/* ------------------------------------------------------------ packet pool & queues */

typedef enum { SLOT_FREE = 0, SLOT_HELD, SLOT_OUTBOUND, SLOT_INBOUND } slot_state_t;

typedef struct {
	mc_packet_t pkt;        /* must stay first: slots and packets are cast to each other */
	uint8_t  state;
	uint8_t  priority;
	uint32_t scheduled_for;
	uint32_t seq;
} slot_t;

static slot_t   pool[POOL_SIZE];
static uint32_t seq_counter;

static bool is_due(const slot_t *s, uint32_t now)
{
	return (int32_t)(s->scheduled_for - now) <= 0;
}

static mc_packet_t *pool_alloc(void)
{
	for (int i = 0; i < POOL_SIZE; i++) {
		if (pool[i].state == SLOT_FREE) {
			pool[i].state = SLOT_HELD;
			return &pool[i].pkt;
		}
	}
	return NULL;
}

static void pool_free(mc_packet_t *pkt)
{
	if (pkt) ((slot_t *)pkt)->state = SLOT_FREE;
}

static void queue_to(mc_packet_t *pkt, slot_state_t state, uint8_t priority, uint32_t scheduled_for)
{
	slot_t *s = (slot_t *)pkt;
	s->state = state;
	s->priority = priority;
	s->scheduled_for = scheduled_for;
	s->seq = seq_counter++;
}

/* Lowest priority value first, then oldest. */
static mc_packet_t *queue_take_next(slot_state_t state, uint32_t now)
{
	slot_t *best = NULL;
	for (int i = 0; i < POOL_SIZE; i++) {
		slot_t *s = &pool[i];
		if (s->state != state || !is_due(s, now)) continue;
		if (!best || s->priority < best->priority || (s->priority == best->priority && s->seq < best->seq)) best = s;
	}
	if (!best) return NULL;
	best->state = SLOT_HELD;
	return &best->pkt;
}

static int queue_count(slot_state_t state, uint32_t now, bool only_due)
{
	int n = 0;
	for (int i = 0; i < POOL_SIZE; i++) {
		if (pool[i].state == state && (!only_due || is_due(&pool[i], now))) n++;
	}
	return n;
}

/* ------------------------------------------------------------ duplicate suppression */

static uint8_t seen_hashes[MAX_PACKET_HASHES][MC_MAX_HASH_SIZE];
static int     seen_next;
static uint32_t direct_dups, flood_dups;

static bool was_seen(const mc_packet_t *pkt)
{
	uint8_t hash[MC_MAX_HASH_SIZE];
	mc_pkt_calc_hash(pkt, hash);
	for (int i = 0; i < MAX_PACKET_HASHES; i++) {
		if (memcmp(hash, seen_hashes[i], MC_MAX_HASH_SIZE) == 0) {
			if (mc_pkt_is_direct(pkt)) direct_dups++; else flood_dups++;
			return true;
		}
	}
	return false;
}

static void mark_seen(const mc_packet_t *pkt)
{
	mc_pkt_calc_hash(pkt, seen_hashes[seen_next]);
	seen_next = (seen_next + 1) % MAX_PACKET_HASHES;
}

void mc_mesh_forget(const mc_packet_t *pkt)
{
	uint8_t hash[MC_MAX_HASH_SIZE];
	mc_pkt_calc_hash(pkt, hash);
	for (int i = 0; i < MAX_PACKET_HASHES; i++) {
		if (memcmp(hash, seen_hashes[i], MC_MAX_HASH_SIZE) == 0) {
			memset(seen_hashes[i], 0, MC_MAX_HASH_SIZE);
			break;
		}
	}
}

/* ------------------------------------------------------------ dispatcher state */

typedef enum { ACT_RELEASE, ACT_HOLD, ACT_RETRANSMIT } action_kind_t;
typedef struct { action_kind_t kind; uint8_t priority; uint32_t delay; } action_t;

static mc_packet_t *outbound;
static uint32_t outbound_start, outbound_expiry;
static uint32_t next_tx_time, cad_busy_start;
static uint32_t tx_budget_ms, last_budget_update;
static uint32_t total_air_time, rx_air_time;
static uint32_t n_sent_flood, n_sent_direct, n_recv_flood, n_recv_direct;
static uint16_t err_flags;
static uint32_t radio_nonrx_start;
static bool prev_isrecv_mode;
static mc_packet_t *pending_loopback;

static bool has_passed(uint32_t t)
{
	return (int32_t)(mc_millis() - t) > 0;
}

static uint32_t future_ms(uint32_t from_now)
{
	return mc_millis() + from_now;
}

static float duty_cycle(void)
{
	return 1.0f / (1.0f + mc_mesh_cfg.airtime_factor);
}

static uint32_t rng_next_int(uint32_t min, uint32_t max)
{
	uint32_t num;
	if (max <= min) return min;
	mc_random((uint8_t *)&num, sizeof(num));
	return (num % (max - min)) + min;
}

static void update_tx_budget(void)
{
	uint32_t now = mc_millis();
	uint32_t elapsed = now - last_budget_update;
	uint32_t max_budget = (uint32_t)(DUTY_CYCLE_WINDOW_MS * duty_cycle());
	uint32_t refill = (uint32_t)(elapsed * duty_cycle());
	if (refill > 0) {
		tx_budget_ms += refill;
		if (tx_budget_ms > max_budget) tx_budget_ms = max_budget;
		last_budget_update = now;
	}
}

/* ------------------------------------------------------------ packet creation */

mc_packet_t *mc_mesh_new_packet(void)
{
	mc_packet_t *pkt = pool_alloc();
	if (!pkt) {
		err_flags |= ERR_EVENT_FULL;
		return NULL;
	}
	pkt->payload_len = 0;
	pkt->path_len = 0;
	pkt->snr = 0;
	pkt->transport_codes[0] = pkt->transport_codes[1] = 0;
	return pkt;
}

void mc_mesh_release(mc_packet_t *pkt)
{
	pool_free(pkt);
}

void mc_mesh_send_packet(mc_packet_t *pkt, uint8_t priority, uint32_t delay_ms)
{
	if (!mc_path_len_valid(pkt->path_len) || pkt->payload_len > MC_MAX_PACKET_PAYLOAD) {
		pool_free(pkt);
		return;
	}
	queue_to(pkt, SLOT_OUTBOUND, priority, future_ms(delay_ms));
}

void mc_mesh_loopback(mc_packet_t *pkt)
{
	pending_loopback = pkt;
}

bool mc_mesh_parse_packet(mc_packet_t *pkt, const uint8_t *raw, int len)
{
	return mc_pkt_parse(pkt, raw, len);
}

static void self_hash_copy(uint8_t *dest, uint8_t len)
{
	memcpy(dest, mc_self_id.pub_key, len);
}

static bool self_hash_match(const uint8_t *hash, uint8_t len)
{
	return memcmp(hash, mc_self_id.pub_key, len) == 0;
}

mc_packet_t *mc_mesh_create_advert(const uint8_t *app_data, size_t app_data_len)
{
	if (app_data_len > MC_MAX_ADVERT_DATA_SIZE) return NULL;
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;

	pkt->header = PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT;
	int len = 0;
	memcpy(&pkt->payload[len], mc_self_id.pub_key, MC_PUB_KEY_SIZE); len += MC_PUB_KEY_SIZE;
	uint32_t timestamp = mc_rtc_get();
	memcpy(&pkt->payload[len], &timestamp, 4); len += 4;
	uint8_t *signature = &pkt->payload[len]; len += MC_SIGNATURE_SIZE;
	memcpy(&pkt->payload[len], app_data, app_data_len); len += app_data_len;
	pkt->payload_len = len;

	uint8_t message[MC_PUB_KEY_SIZE + 4 + MC_MAX_ADVERT_DATA_SIZE];
	int msg_len = 0;
	memcpy(&message[msg_len], mc_self_id.pub_key, MC_PUB_KEY_SIZE); msg_len += MC_PUB_KEY_SIZE;
	memcpy(&message[msg_len], &timestamp, 4); msg_len += 4;
	memcpy(&message[msg_len], app_data, app_data_len); msg_len += app_data_len;
	mc_identity_sign(&mc_self_id, signature, message, msg_len);
	return pkt;
}

#define MAX_COMBINED_PATH (MC_MAX_PACKET_PAYLOAD - 2 - MC_CIPHER_BLOCK_SIZE)

mc_packet_t *mc_mesh_create_path_return(const uint8_t *dest_hash, const uint8_t *secret, const uint8_t *path,
                                        uint8_t path_len, uint8_t extra_type, const uint8_t *extra, size_t extra_len)
{
	uint8_t path_hash_size = (path_len >> 6) + 1;
	uint8_t path_hash_count = path_len & 63;
	if (path_hash_count * path_hash_size + extra_len + 5 > MAX_COMBINED_PATH) return NULL;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_PATH << PH_TYPE_SHIFT;

	int len = 0;
	memcpy(&pkt->payload[len], dest_hash, MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;
	self_hash_copy(&pkt->payload[len], MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;

	uint8_t data[MC_MAX_PACKET_PAYLOAD];
	int data_len = 0;
	data[data_len++] = path_len;
	memcpy(&data[data_len], path, path_hash_count * path_hash_size);
	data_len += path_hash_count * path_hash_size;
	if (extra_len > 0) {
		data[data_len++] = extra_type;
		memcpy(&data[data_len], extra, extra_len);
		data_len += extra_len;
	} else {
		data[data_len++] = 0xFF;                  /* dummy payload type */
		mc_random(&data[data_len], 4);            /* random blob keeps the packet hash unique */
		data_len += 4;
	}
	len += mc_encrypt_then_mac(secret, &pkt->payload[len], data, data_len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_datagram(uint8_t type, const mc_identity_t *dest, const uint8_t *secret,
                                     const uint8_t *data, size_t data_len)
{
	if (type != PAYLOAD_TYPE_TXT_MSG && type != PAYLOAD_TYPE_REQ && type != PAYLOAD_TYPE_RESPONSE) return NULL;
	if (data_len + MC_CIPHER_MAC_SIZE + MC_CIPHER_BLOCK_SIZE - 1 > MC_MAX_PACKET_PAYLOAD) return NULL;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = type << PH_TYPE_SHIFT;

	int len = 0;
	memcpy(&pkt->payload[len], dest->pub_key, MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;
	self_hash_copy(&pkt->payload[len], MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;
	len += mc_encrypt_then_mac(secret, &pkt->payload[len], data, data_len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_anon_datagram(uint8_t type, const mc_identity_t *dest, const uint8_t *secret,
                                          const uint8_t *data, size_t data_len)
{
	if (type != PAYLOAD_TYPE_ANON_REQ) return NULL;
	if (data_len + 1 + MC_PUB_KEY_SIZE + MC_CIPHER_BLOCK_SIZE - 1 > MC_MAX_PACKET_PAYLOAD) return NULL;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = type << PH_TYPE_SHIFT;

	int len = 0;
	memcpy(&pkt->payload[len], dest->pub_key, MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;
	memcpy(&pkt->payload[len], mc_self_id.pub_key, MC_PUB_KEY_SIZE); len += MC_PUB_KEY_SIZE;
	len += mc_encrypt_then_mac(secret, &pkt->payload[len], data, data_len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_group_datagram(uint8_t type, const mc_group_channel_t *channel,
                                           const uint8_t *data, size_t data_len)
{
	if (type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_GRP_DATA) return NULL;
	if (data_len + 1 + MC_CIPHER_BLOCK_SIZE - 1 > MC_MAX_PACKET_PAYLOAD) return NULL;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = type << PH_TYPE_SHIFT;

	int len = 0;
	memcpy(&pkt->payload[len], channel->hash, MC_PATH_HASH_SIZE); len += MC_PATH_HASH_SIZE;
	len += mc_encrypt_then_mac(channel->secret, &pkt->payload[len], data, data_len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_ack(const uint8_t *ack, uint8_t len)
{
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT;
	memcpy(pkt->payload, ack, len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_multi_ack(const uint8_t *ack, uint8_t len, uint8_t remaining)
{
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_MULTIPART << PH_TYPE_SHIFT;
	pkt->payload[0] = (remaining << 4) | PAYLOAD_TYPE_ACK;
	memcpy(&pkt->payload[1], ack, len);
	pkt->payload_len = 1 + len;
	return pkt;
}

mc_packet_t *mc_mesh_create_raw_data(const uint8_t *data, size_t len)
{
	if (len > MC_MAX_PACKET_PAYLOAD) return NULL;
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_RAW_CUSTOM << PH_TYPE_SHIFT;
	memcpy(pkt->payload, data, len);
	pkt->payload_len = len;
	return pkt;
}

mc_packet_t *mc_mesh_create_trace(uint32_t tag, uint32_t auth_code, uint8_t flags)
{
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT;
	memcpy(pkt->payload, &tag, 4);
	memcpy(&pkt->payload[4], &auth_code, 4);
	pkt->payload[8] = flags;
	pkt->payload_len = 9;   /* the path is appended to the payload when sending */
	return pkt;
}

mc_packet_t *mc_mesh_create_control_data(const uint8_t *data, size_t len)
{
	if (len > MC_MAX_PACKET_PAYLOAD) return NULL;
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return NULL;
	pkt->header = PAYLOAD_TYPE_CONTROL << PH_TYPE_SHIFT;
	memcpy(pkt->payload, data, len);
	pkt->payload_len = len;
	return pkt;
}

/* ------------------------------------------------------------ sending */

static uint8_t flood_priority(const mc_packet_t *pkt)
{
	switch (mc_pkt_payload_type(pkt)) {
	case PAYLOAD_TYPE_PATH:   return 2;
	case PAYLOAD_TYPE_ADVERT: return 3;   /* de-prioritise */
	default:                  return 1;
	}
}

static bool flood_args_ok(const mc_packet_t *pkt, uint8_t path_hash_size)
{
	if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_TRACE) return false;   /* TRACE is never flooded */
	return path_hash_size >= 1 && path_hash_size <= 3;
}

void mc_mesh_send_flood(mc_packet_t *pkt, uint32_t delay_ms, uint8_t path_hash_size)
{
	if (!flood_args_ok(pkt, path_hash_size)) { pool_free(pkt); return; }
	pkt->header &= ~PH_ROUTE_MASK;
	pkt->header |= ROUTE_TYPE_FLOOD;
	mc_pkt_set_hash_size_and_count(pkt, path_hash_size, 0);
	mark_seen(pkt);   /* in case it is rebroadcast back to us */
	mc_mesh_send_packet(pkt, flood_priority(pkt), delay_ms);
}

void mc_mesh_send_flood_scoped(mc_packet_t *pkt, const uint16_t transport_codes[2], uint32_t delay_ms, uint8_t path_hash_size)
{
	if (!flood_args_ok(pkt, path_hash_size)) { pool_free(pkt); return; }
	pkt->header &= ~PH_ROUTE_MASK;
	pkt->header |= ROUTE_TYPE_TRANSPORT_FLOOD;
	pkt->transport_codes[0] = transport_codes[0];
	pkt->transport_codes[1] = transport_codes[1];
	mc_pkt_set_hash_size_and_count(pkt, path_hash_size, 0);
	mark_seen(pkt);
	mc_mesh_send_packet(pkt, flood_priority(pkt), delay_ms);
}

void mc_mesh_send_direct(mc_packet_t *pkt, const uint8_t *path, uint8_t path_len, uint32_t delay_ms)
{
	uint8_t priority;
	pkt->header &= ~PH_ROUTE_MASK;
	pkt->header |= ROUTE_TYPE_DIRECT;

	if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_TRACE) {
		/* TRACE carries its path at the end of the payload; the path field collects SNRs instead. */
		if (pkt->payload_len + path_len > MC_MAX_PACKET_PAYLOAD) { pool_free(pkt); return; }
		memcpy(&pkt->payload[pkt->payload_len], path, path_len);
		pkt->payload_len += path_len;
		pkt->path_len = 0;
		priority = 5;
	} else {
		pkt->path_len = mc_path_copy(pkt->path, path, path_len);
		priority = (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_PATH) ? 1 : 0;
	}
	mark_seen(pkt);
	mc_mesh_send_packet(pkt, priority, delay_ms);
}

void mc_mesh_send_zero_hop(mc_packet_t *pkt, uint32_t delay_ms)
{
	pkt->header &= ~PH_ROUTE_MASK;
	pkt->header |= ROUTE_TYPE_DIRECT;
	pkt->path_len = 0;
	mark_seen(pkt);
	mc_mesh_send_packet(pkt, 0, delay_ms);
}

void mc_mesh_send_zero_hop_scoped(mc_packet_t *pkt, const uint16_t transport_codes[2], uint32_t delay_ms)
{
	pkt->header &= ~PH_ROUTE_MASK;
	pkt->header |= ROUTE_TYPE_TRANSPORT_DIRECT;
	pkt->transport_codes[0] = transport_codes[0];
	pkt->transport_codes[1] = transport_codes[1];
	pkt->path_len = 0;
	mark_seen(pkt);
	mc_mesh_send_packet(pkt, 0, delay_ms);
}

/* ------------------------------------------------------------ receive handling */

static action_t act_release(void)
{
	return (action_t){ ACT_RELEASE, 0, 0 };
}

static action_t act_retransmit(uint8_t priority, uint32_t delay)
{
	return (action_t){ ACT_RETRANSMIT, priority, delay };
}

static uint32_t retransmit_delay(const mc_packet_t *pkt)
{
	uint32_t t = (uint32_t)(mc_radio_airtime_ms(mc_pkt_path_byte_len(pkt) + pkt->payload_len + 2) * mc_mesh_cfg.tx_delay_factor);
	return rng_next_int(0, 5 * t + 1);
}

static uint32_t direct_retransmit_delay(const mc_packet_t *pkt)
{
	uint32_t t = (uint32_t)(mc_radio_airtime_ms(mc_pkt_path_byte_len(pkt) + pkt->payload_len + 2) * mc_mesh_cfg.direct_tx_delay_factor);
	return rng_next_int(0, 5 * t + 1);
}

static void remove_self_from_path(mc_packet_t *pkt)
{
	mc_pkt_set_hash_count(pkt, mc_pkt_hash_count(pkt) - 1);
	uint8_t sz = mc_pkt_hash_size(pkt);
	for (int k = 0; k < mc_pkt_hash_count(pkt) * sz; k += sz) {   /* shuffle the path down by one entry */
		memcpy(&pkt->path[k], &pkt->path[k + sz], sz);
	}
}

static action_t route_recv_packet(mc_packet_t *pkt)
{
	uint8_t n = mc_pkt_hash_count(pkt);
	if (mc_pkt_is_flood(pkt) && !mc_pkt_is_marked_do_not_retransmit(pkt) &&
	    (n + 1) * mc_pkt_hash_size(pkt) <= MC_MAX_PATH_SIZE && mc_mesh_cfg.repeat_enabled) {
		self_hash_copy(&pkt->path[n * mc_pkt_hash_size(pkt)], mc_pkt_hash_size(pkt));
		mc_pkt_set_hash_count(pkt, n + 1);
		/* the further a packet has travelled, the lower its priority */
		return act_retransmit(mc_pkt_hash_count(pkt), retransmit_delay(pkt));
	}
	return act_release();
}

static void route_direct_recv_acks(mc_packet_t *pkt, uint32_t delay_ms)
{
	if (mc_pkt_is_marked_do_not_retransmit(pkt)) return;

	uint8_t extra = mc_mesh_cfg.multi_acks;
	while (extra > 0) {
		mc_packet_t *a1 = mc_mesh_create_multi_ack(pkt->payload, pkt->payload_len, extra);
		if (a1) {
			a1->path_len = mc_path_copy(a1->path, pkt->path, pkt->path_len);
			a1->header &= ~PH_ROUTE_MASK;
			a1->header |= ROUTE_TYPE_DIRECT;
			mc_mesh_send_packet(a1, 0, delay_ms);
			delay_ms += 300;
		}
		extra--;
	}
	mc_packet_t *a2 = mc_mesh_create_ack(pkt->payload, pkt->payload_len);
	if (a2) {
		a2->path_len = mc_path_copy(a2->path, pkt->path, pkt->path_len);
		a2->header &= ~PH_ROUTE_MASK;
		a2->header |= ROUTE_TYPE_DIRECT;
		mc_mesh_send_packet(a2, 0, delay_ms);
	}
}

static action_t forward_multipart_direct(mc_packet_t *pkt, uint32_t delay_ms)
{
	uint8_t remaining = pkt->payload[0] >> 4;
	uint8_t type = pkt->payload[0] & 0x0F;

	if (type == PAYLOAD_TYPE_ACK && pkt->payload_len >= 5) {
		mc_packet_t tmp;
		tmp.header = pkt->header;
		tmp.path_len = mc_path_copy(tmp.path, pkt->path, pkt->path_len);
		tmp.payload_len = pkt->payload_len - 1;
		memcpy(tmp.payload, &pkt->payload[1], tmp.payload_len);

		if (!was_seen(&tmp)) {
			mark_seen(&tmp);
			remove_self_from_path(&tmp);
			route_direct_recv_acks(&tmp, delay_ms + ((uint32_t)remaining + 1) * 300);
		}
	}
	return act_release();
}

static action_t on_recv_packet(mc_packet_t *pkt)
{
	if (pkt->payload_len == 0) return act_release();

	if (mc_pkt_is_direct(pkt) && mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_TRACE) {
		if (pkt->path_len < MC_MAX_PATH_SIZE && pkt->payload_len >= 9) {
			uint32_t trace_tag, auth_code;
			int i = 0;
			memcpy(&trace_tag, &pkt->payload[i], 4); i += 4;
			memcpy(&auth_code, &pkt->payload[i], 4); i += 4;
			uint8_t flags = pkt->payload[i++];
			uint8_t path_sz = flags & 0x03;

			uint8_t len = pkt->payload_len - i;
			uint16_t offset = (uint16_t)pkt->path_len << path_sz;
			if (offset >= len) {   /* the TRACE has reached the end of its path */
				mc_app_on_trace(pkt, trace_tag, auth_code, flags, pkt->path, &pkt->payload[i], len);
			} else if (offset + (1u << path_sz) <= len &&
			           self_hash_match(&pkt->payload[i + offset], 1 << path_sz) &&
			           mc_mesh_cfg.repeat_enabled && !was_seen(pkt)) {
				mark_seen(pkt);
				pkt->path[pkt->path_len++] = (uint8_t)pkt->snr;   /* append SNR, not a hash */
				return act_retransmit(5, direct_retransmit_delay(pkt));
			}
		}
		return act_release();
	}

	if (mc_pkt_is_direct(pkt) && mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_CONTROL && (pkt->payload[0] & 0x80) != 0) {
		if (mc_pkt_hash_count(pkt) == 0) mc_app_on_control(pkt);   /* only zero-hop control packets */
		return act_release();
	}

	if (mc_pkt_is_direct(pkt) && mc_pkt_hash_count(pkt) > 0) {
		if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_ACK && pkt->payload_len >= 4) {   /* early received ACK */
			uint32_t ack_crc;
			memcpy(&ack_crc, pkt->payload, 4);
			mc_app_on_ack(pkt, ack_crc);
		}

		if (self_hash_match(pkt->path, mc_pkt_hash_size(pkt)) && mc_mesh_cfg.repeat_enabled) {
			uint32_t d = direct_retransmit_delay(pkt);
			if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_MULTIPART) {
				return forward_multipart_direct(pkt, d);
			} else if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_ACK) {
				if (!was_seen(pkt)) {   /* ACKs are re-created, not retransmitted */
					mark_seen(pkt);
					remove_self_from_path(pkt);
					route_direct_recv_acks(pkt, d);
				}
				return act_release();
			}
			if (!was_seen(pkt)) {
				mark_seen(pkt);
				remove_self_from_path(pkt);
				return act_retransmit(0, d);   /* routed traffic has the highest priority */
			}
		}
		return act_release();   /* not the next hop, or already forwarded */
	}

	action_t action = act_release();

	switch (mc_pkt_payload_type(pkt)) {
	case PAYLOAD_TYPE_ACK: {
		if (pkt->payload_len < 4) break;
		if (!was_seen(pkt)) {
			uint32_t ack_crc;
			mark_seen(pkt);
			memcpy(&ack_crc, pkt->payload, 4);
			mc_app_on_ack(pkt, ack_crc);
			action = route_recv_packet(pkt);
		}
		break;
	}
	case PAYLOAD_TYPE_PATH:
	case PAYLOAD_TYPE_REQ:
	case PAYLOAD_TYPE_RESPONSE:
	case PAYLOAD_TYPE_TXT_MSG: {
		int i = 0;
		if (pkt->payload_len < 2 + MC_CIPHER_MAC_SIZE + 1) break;
		uint8_t dest_hash = pkt->payload[i++];
		uint8_t src_hash = pkt->payload[i++];
		uint8_t *mac_and_data = &pkt->payload[i];

		if (was_seen(pkt)) break;
		mark_seen(pkt);   /* first packet wins when several paths deliver the same packet */

		if (self_hash_match(&dest_hash, 1)) {
			int num = mc_app_search_peers_by_hash(&src_hash);
			bool found = false;
			for (int j = 0; j < num; j++) {
				uint8_t secret[MC_PUB_KEY_SIZE];
				mc_app_get_peer_secret(secret, j);

				uint8_t data[MC_MAX_PACKET_PAYLOAD];
				int len = mc_mac_then_decrypt(secret, data, mac_and_data, pkt->payload_len - i);
				if (len <= 0) continue;

				if (mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_PATH) {
					int k = 0;
					uint8_t path_len = data[k++];
					if (!mc_path_len_valid(path_len)) break;   /* bad encoding */
					uint8_t hash_size = (path_len >> 6) + 1;
					uint8_t hash_count = path_len & 63;
					uint8_t *path = &data[k]; k += hash_size * hash_count;
					if (k >= len) break;
					uint8_t extra_type = data[k++] & 0x0F;
					uint8_t *extra = &data[k];
					uint8_t extra_len = len - k;   /* may be zero padded */
					if (mc_app_on_peer_path(pkt, j, secret, path, path_len, extra_type, extra, extra_len)) {
						if (mc_pkt_is_flood(pkt)) {
							/* send a reciprocal path back, but DIRECTLY */
							mc_packet_t *rpath = mc_mesh_create_path_return(&src_hash, secret, pkt->path, pkt->path_len, 0, NULL, 0);
							if (rpath) mc_mesh_send_direct(rpath, path, path_len, 500);
						}
					}
				} else {
					mc_app_on_peer_data(pkt, mc_pkt_payload_type(pkt), j, secret, data, len);
				}
				found = true;
				break;
			}
			if (found) mc_pkt_mark_do_not_retransmit(pkt);   /* it was for us */
		}
		action = route_recv_packet(pkt);
		break;
	}
	case PAYLOAD_TYPE_ANON_REQ: {
		int i = 0;
		if (pkt->payload_len < 1 + MC_PUB_KEY_SIZE + MC_CIPHER_MAC_SIZE + 1) break;
		uint8_t dest_hash = pkt->payload[i++];
		uint8_t *sender_pub_key = &pkt->payload[i]; i += MC_PUB_KEY_SIZE;
		uint8_t *mac_and_data = &pkt->payload[i];

		if (was_seen(pkt)) break;
		mark_seen(pkt);
		if (self_hash_match(&dest_hash, 1)) {
			uint8_t secret[MC_PUB_KEY_SIZE];
			uint8_t data[MC_MAX_PACKET_PAYLOAD];
			mc_identity_shared_secret(secret, &mc_self_id, sender_pub_key);
			if (mc_mac_then_decrypt(secret, data, mac_and_data, pkt->payload_len - i) > 0) {
				mc_pkt_mark_do_not_retransmit(pkt);   /* a companion does not serve anonymous requests */
			}
		}
		action = route_recv_packet(pkt);
		break;
	}
	case PAYLOAD_TYPE_GRP_DATA:
	case PAYLOAD_TYPE_GRP_TXT: {
		int i = 0;
		if (pkt->payload_len < 1 + MC_CIPHER_MAC_SIZE + 1) break;
		uint8_t channel_hash = pkt->payload[i++];
		uint8_t *mac_and_data = &pkt->payload[i];

		if (was_seen(pkt)) break;
		mark_seen(pkt);
		mc_group_channel_t channels[4];
		int num = mc_app_search_channels_by_hash(&channel_hash, channels, 4);
		for (int j = 0; j < num; j++) {
			uint8_t data[MC_MAX_PACKET_PAYLOAD];
			int len = mc_mac_then_decrypt(channels[j].secret, data, mac_and_data, pkt->payload_len - i);
			if (len > 0) {
				mc_app_on_group_data(pkt, mc_pkt_payload_type(pkt), &channels[j], data, len);
				break;
			}
		}
		action = route_recv_packet(pkt);
		break;
	}
	case PAYLOAD_TYPE_ADVERT: {
		int i = 0;
		mc_identity_t id;
		if (pkt->payload_len < MC_PUB_KEY_SIZE + 4 + MC_SIGNATURE_SIZE) break;
		memcpy(id.pub_key, &pkt->payload[i], MC_PUB_KEY_SIZE); i += MC_PUB_KEY_SIZE;
		uint32_t timestamp;
		memcpy(&timestamp, &pkt->payload[i], 4); i += 4;
		const uint8_t *signature = &pkt->payload[i]; i += MC_SIGNATURE_SIZE;

		if (memcmp(id.pub_key, mc_self_id.pub_key, MC_PUB_KEY_SIZE) == 0) break;   /* our own advert */
		if (was_seen(pkt)) break;
		mark_seen(pkt);

		uint8_t *app_data = &pkt->payload[i];
		int app_data_len = pkt->payload_len - i;
		if (app_data_len > MC_MAX_ADVERT_DATA_SIZE) app_data_len = MC_MAX_ADVERT_DATA_SIZE;

		uint8_t message[MC_PUB_KEY_SIZE + 4 + MC_MAX_ADVERT_DATA_SIZE];
		int msg_len = 0;
		memcpy(&message[msg_len], id.pub_key, MC_PUB_KEY_SIZE); msg_len += MC_PUB_KEY_SIZE;
		memcpy(&message[msg_len], &timestamp, 4); msg_len += 4;
		memcpy(&message[msg_len], app_data, app_data_len); msg_len += app_data_len;

		if (mc_identity_verify(id.pub_key, signature, message, msg_len)) {
			mc_app_on_advert(pkt, &id, timestamp, app_data, app_data_len);
			action = route_recv_packet(pkt);
		}
		break;
	}
	case PAYLOAD_TYPE_RAW_CUSTOM:
		if (mc_pkt_is_direct(pkt) && !was_seen(pkt)) {
			mark_seen(pkt);
			mc_app_on_raw(pkt);   /* custom packets are not flooded */
		}
		break;
	case PAYLOAD_TYPE_MULTIPART:
		if (pkt->payload_len > 2) {
			uint8_t type = pkt->payload[0] & 0x0F;
			if (type == PAYLOAD_TYPE_ACK && pkt->payload_len >= 5) {   /* a multipart ACK */
				mc_packet_t tmp;
				tmp.header = pkt->header;
				tmp.path_len = mc_path_copy(tmp.path, pkt->path, pkt->path_len);
				tmp.payload_len = pkt->payload_len - 1;
				memcpy(tmp.payload, &pkt->payload[1], tmp.payload_len);
				if (!was_seen(&tmp)) {
					uint32_t ack_crc;
					mark_seen(&tmp);
					memcpy(&ack_crc, tmp.payload, 4);
					mc_app_on_ack(&tmp, ack_crc);
				}
			}
		}
		break;
	default:
		break;   /* unknown payload types are not flooded */
	}
	return action;
}

/* ------------------------------------------------------------ dispatcher */

static void process_recv_packet(mc_packet_t *pkt)
{
	action_t action = on_recv_packet(pkt);
	if (action.kind == ACT_RELEASE) {
		pool_free(pkt);
	} else if (action.kind == ACT_RETRANSMIT) {
		queue_to(pkt, SLOT_OUTBOUND, action.priority, future_ms(action.delay));
	}
}

static float packet_score(float snr, int packet_len)
{
	static const float snr_threshold[] = { -7.5f, -10.0f, -12.5f, -15.0f, -17.5f, -20.0f };   /* SF7..SF12 */
	const int sf = 10;   /* assumed */
	if (snr < snr_threshold[sf - 7]) return 0.0f;
	float success = (snr - snr_threshold[sf - 7]) / 10.0f;
	float collision_penalty = 1.0f - (packet_len / 256.0f);
	float score = success * collision_penalty;
	return score < 0.0f ? 0.0f : (score > 1.0f ? 1.0f : score);
}

static int calc_rx_delay(float score, uint32_t air_time)
{
	if (mc_mesh_cfg.rx_delay_base <= 0.0f) return 0;
	return (int)((powf(mc_mesh_cfg.rx_delay_base, 0.85f - score) - 1.0f) * air_time);
}

static void check_recv(void)
{
	uint8_t raw[MC_MAX_TRANS_UNIT + 1];
	int8_t snr_x4 = 0, rssi = 0;
	int len = mc_radio_recv(raw, MC_MAX_TRANS_UNIT, &snr_x4, &rssi);
	if (len <= 0) return;

	mc_app_log_rx_raw(snr_x4, rssi, raw, len);

	mc_packet_t *pkt = pool_alloc();
	if (!pkt) {
		err_flags |= ERR_EVENT_FULL;
		return;
	}
	if (!mc_pkt_parse(pkt, raw, len)) {
		pool_free(pkt);
		return;
	}
	pkt->snr = snr_x4;
	float snr = snr_x4 / 4.0f;
	float score = packet_score(snr, len);
	uint32_t air_time = mc_radio_airtime_ms(len);
	rx_air_time += air_time;

	if (mc_pkt_is_flood(pkt)) {
		n_recv_flood++;
		int delay = calc_rx_delay(score, air_time);
		if (delay < 50) {
			process_recv_packet(pkt);
		} else {
			if (delay > MAX_RX_DELAY_MILLIS) delay = MAX_RX_DELAY_MILLIS;
			queue_to(pkt, SLOT_INBOUND, 0, future_ms(delay));   /* give better-placed repeaters a chance first */
		}
	} else {
		n_recv_direct++;
		process_recv_packet(pkt);
	}
}

static void check_send(void)
{
	uint32_t now = mc_millis();
	if (queue_count(SLOT_OUTBOUND, now, true) == 0) return;

	update_tx_budget();

	uint32_t est_airtime = mc_radio_airtime_ms(MC_MAX_TRANS_UNIT);
	if (tx_budget_ms < est_airtime / MIN_TX_BUDGET_AIRTIME_DIV) {
		uint32_t needed = est_airtime / MIN_TX_BUDGET_AIRTIME_DIV - tx_budget_ms;
		next_tx_time = future_ms((uint32_t)(needed / duty_cycle()));
		return;
	}

	if (!has_passed(next_tx_time)) return;
	if (mc_radio_is_receiving()) {   /* listen before talk */
		if (cad_busy_start == 0) cad_busy_start = mc_millis();
		if (mc_millis() - cad_busy_start > CAD_FAIL_MAX_DURATION_MS) {
			err_flags |= ERR_EVENT_CAD_TIMEOUT;   /* channel looks busy for too long: transmit anyway */
		} else {
			next_tx_time = future_ms(rng_next_int(1, 4) * 120);
			return;
		}
	}
	cad_busy_start = 0;

	outbound = queue_take_next(SLOT_OUTBOUND, now);
	if (!outbound) return;

	uint8_t raw[MC_MAX_TRANS_UNIT];
	int len = 0;
	raw[len++] = outbound->header;
	if (mc_pkt_has_transport_codes(outbound)) {
		memcpy(&raw[len], &outbound->transport_codes[0], 2); len += 2;
		memcpy(&raw[len], &outbound->transport_codes[1], 2); len += 2;
	}
	raw[len++] = outbound->path_len;
	len += mc_path_write(&raw[len], outbound->path, outbound->path_len);

	if (len + outbound->payload_len > MC_MAX_TRANS_UNIT) {
		pool_free(outbound);
		outbound = NULL;
		return;
	}
	memcpy(&raw[len], outbound->payload, outbound->payload_len);
	len += outbound->payload_len;

	uint32_t max_airtime = mc_radio_airtime_ms(len) * 3 / 2;
	outbound_start = mc_millis();
	if (!mc_radio_start_send(raw, len)) {
		pool_free(outbound);
		outbound = NULL;
		return;
	}
	outbound_expiry = future_ms(max_airtime + 100);
}

void mc_mesh_begin(void)
{
	mc_crypto_init();
	n_sent_flood = n_sent_direct = n_recv_flood = n_recv_direct = 0;
	err_flags = 0;
	radio_nonrx_start = mc_millis();
	tx_budget_ms = (uint32_t)(DUTY_CYCLE_WINDOW_MS * duty_cycle());
	last_budget_update = mc_millis();
	prev_isrecv_mode = mc_radio_is_in_recv_mode();
}

void mc_mesh_loop(void)
{
	if (pending_loopback) {
		mc_packet_t *pkt = pending_loopback;
		pending_loopback = NULL;
		on_recv_packet(pkt);   /* the result is irrelevant: the packet was imported, not received */
		pool_free(pkt);
	}

	mc_radio_loop();

	bool is_recv = mc_radio_is_in_recv_mode();
	if (is_recv != prev_isrecv_mode) {
		prev_isrecv_mode = is_recv;
		if (!is_recv) radio_nonrx_start = mc_millis();
	}
	if (!is_recv && mc_millis() - radio_nonrx_start > NONRX_ERR_TIMEOUT_MS) {
		err_flags |= ERR_EVENT_STARTRX_TIMEOUT;
	}

	if (outbound) {   /* waiting for the send to complete */
		if (mc_radio_is_send_complete()) {
			uint32_t t = mc_millis() - outbound_start;
			total_air_time += t;
			update_tx_budget();
			tx_budget_ms = (t > tx_budget_ms) ? 0 : tx_budget_ms - t;

			if (tx_budget_ms < MIN_TX_BUDGET_RESERVE_MS) {
				uint32_t needed = MIN_TX_BUDGET_RESERVE_MS - tx_budget_ms;
				next_tx_time = future_ms((uint32_t)(needed / duty_cycle()));
			} else {
				next_tx_time = mc_millis();
			}
			mc_radio_on_send_finished();
			if (mc_pkt_is_flood(outbound)) n_sent_flood++; else n_sent_direct++;
			pool_free(outbound);
			outbound = NULL;
		} else if (has_passed(outbound_expiry)) {
			mc_radio_on_send_finished();   /* send timed out */
			pool_free(outbound);
			outbound = NULL;
		} else {
			return;   /* no other radio activity until the send is done */
		}
	}

	mc_packet_t *delayed = queue_take_next(SLOT_INBOUND, mc_millis());
	if (delayed) process_recv_packet(delayed);

	check_recv();
	check_send();
}

uint32_t mc_mesh_n_sent_flood(void)      { return n_sent_flood; }
uint32_t mc_mesh_n_sent_direct(void)     { return n_sent_direct; }
uint32_t mc_mesh_n_recv_flood(void)      { return n_recv_flood; }
uint32_t mc_mesh_n_recv_direct(void)     { return n_recv_direct; }
uint32_t mc_mesh_n_direct_dups(void)     { return direct_dups; }
uint32_t mc_mesh_n_flood_dups(void)      { return flood_dups; }
uint32_t mc_mesh_total_air_time_ms(void) { return total_air_time; }
uint32_t mc_mesh_rx_air_time_ms(void)    { return rx_air_time; }
uint16_t mc_mesh_err_flags(void)         { return err_flags; }
uint8_t  mc_mesh_outbound_total(void)    { return (uint8_t)queue_count(SLOT_OUTBOUND, 0, false); }
bool     mc_mesh_has_pending(void)       { return outbound != NULL || queue_count(SLOT_OUTBOUND, 0, false) > 0; }
