#include <stdio.h>
#include <string.h>

#include "mc_chat.h"
#include "mc_crypto.h"
#include "mc_packet.h"
#include "mc_radio.h"
#include "mc_store.h"

#define TXT_ACK_DELAY          200
#define SERVER_RESPONSE_DELAY  300
#define CLI_REPLY_DELAY_MILLIS 600
#define MAX_CONNECTIONS        16

/* Well-known key of the built-in Public channel (base64 izOH6cXN6mrJ5e26oRXNcg==) */
static const uint8_t PUBLIC_GROUP_PSK[16] = {
	0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72
};

mc_contact_t contacts[MC_MAX_ANON_CONTACTS + MC_MAX_CONTACTS];
int          num_contacts;
mc_channel_t channels[MC_MAX_CHANNELS];

static int matching_peer_indexes[MC_MAX_SEARCH_RESULTS];

typedef struct {
	mc_identity_t server_id;
	uint32_t next_ping;
	uint32_t last_activity;
	uint32_t keep_alive_millis;
	uint32_t expected_ack;
} connection_t;
static connection_t connections[MAX_CONNECTIONS];

/* ---------------------------------------------------------------- contacts */

void chat_reset_contacts(void)
{
	memset(contacts, 0, sizeof(contacts[0]) * MC_MAX_ANON_CONTACTS);   /* type = ADV_TYPE_NONE */
	num_contacts = MC_MAX_ANON_CONTACTS;
}

int chat_get_num_contacts(void)
{
	return num_contacts - MC_MAX_ANON_CONTACTS;
}

const uint8_t *chat_contact_secret(mc_contact_t *contact)
{
	if (!contact->shared_secret_valid) {
		mc_identity_shared_secret(contact->shared_secret, &mc_self_id, contact->id.pub_key);
		contact->shared_secret_valid = true;
	}
	return contact->shared_secret;
}

mc_contact_t *chat_lookup_contact(const uint8_t *pub_key, int prefix_len)
{
	for (int i = 0; i < num_contacts; i++) {
		if (memcmp(contacts[i].id.pub_key, pub_key, prefix_len) == 0) return &contacts[i];
	}
	return NULL;
}

static mc_contact_t *allocate_contact_slot(bool transient_only)
{
	int oldest_idx = -1;
	uint32_t oldest_lastmod = 0xFFFFFFFF;

	if (transient_only) {
		for (int i = 0; i < MC_MAX_ANON_CONTACTS; i++) {
			if (contacts[i].type == ADV_TYPE_NONE && contacts[i].lastmod < oldest_lastmod) {
				oldest_lastmod = contacts[i].lastmod;
				oldest_idx = i;
			}
		}
		return oldest_idx >= 0 ? &contacts[oldest_idx] : NULL;
	}

	if (num_contacts < MC_MAX_ANON_CONTACTS + MC_MAX_CONTACTS) return &contacts[num_contacts++];
	if (cc_should_overwrite_when_full()) {
		for (int i = MC_MAX_ANON_CONTACTS; i < num_contacts; i++) {   /* oldest non-favourite */
			if (!mc_contact_is_fav(&contacts[i]) && contacts[i].lastmod < oldest_lastmod) {
				oldest_lastmod = contacts[i].lastmod;
				oldest_idx = i;
			}
		}
		if (oldest_idx >= 0) {
			cc_on_contact_overwrite(contacts[oldest_idx].id.pub_key);
			return &contacts[oldest_idx];
		}
	}
	return NULL;
}

bool chat_add_contact(const mc_contact_t *contact)
{
	mc_contact_t *dest = allocate_contact_slot(contact->type == ADV_TYPE_NONE);
	if (!dest) return false;
	*dest = *contact;
	dest->shared_secret_valid = false;
	return true;
}

bool chat_remove_contact(mc_contact_t *contact)
{
	int idx = 0;
	while (idx < num_contacts && memcmp(contacts[idx].id.pub_key, contact->id.pub_key, MC_PUB_KEY_SIZE) != 0) idx++;
	if (idx >= num_contacts) return false;

	num_contacts--;
	for (; idx < num_contacts; idx++) contacts[idx] = contacts[idx + 1];
	return true;
}

void chat_bootstrap_rtc_from_contacts(void)
{
	uint32_t latest = 0;
	for (int i = 0; i < num_contacts; i++) {
		if (contacts[i].lastmod > latest) latest = contacts[i].lastmod;
	}
	if (latest != 0 && latest + 1 > mc_rtc_get()) mc_rtc_set(latest + 1);
}

/* ---------------------------------------------------------------- channels */

static void update_channel_hash(mc_channel_t *ch)
{
	static const uint8_t zeroes[16] = {0};
	/* 128-bit keys are zero padded to 32 bytes; the hash covers only the key itself */
	size_t key_len = memcmp(&ch->channel.secret[16], zeroes, 16) == 0 ? 16 : 32;
	mc_sha256(ch->channel.hash, MC_PATH_HASH_SIZE, ch->channel.secret, key_len);
}

bool chat_get_channel(int idx, mc_channel_t *dest)
{
	if (idx < 0 || idx >= MC_MAX_CHANNELS) return false;
	*dest = channels[idx];
	return true;
}

bool chat_set_channel(int idx, const mc_channel_t *src)
{
	if (idx < 0 || idx >= MC_MAX_CHANNELS) return false;
	channels[idx] = *src;
	update_channel_hash(&channels[idx]);
	return true;
}

void chat_init_channels(void)
{
	memset(channels, 0, sizeof(channels));
	mc_channel_t pub = {0};
	strcpy(pub.name, "Public");
	memcpy(pub.channel.secret, PUBLIC_GROUP_PSK, sizeof(PUBLIC_GROUP_PSK));
	chat_set_channel(0, &pub);
}

int chat_find_channel_idx(const mc_group_channel_t *ch)
{
	for (int i = 0; i < MC_MAX_CHANNELS; i++) {
		if (memcmp(ch->secret, channels[i].channel.secret, sizeof(ch->secret)) == 0) return i;
	}
	return -1;
}

int mc_app_search_channels_by_hash(const uint8_t *hash, mc_group_channel_t out[], int max_matches)
{
	int n = 0;
	for (int i = 0; i < MC_MAX_CHANNELS && n < max_matches; i++) {
		/* An unnamed slot has an all-zero key and would absorb traffic from nodes using a null key. */
		if (channels[i].name[0] == 0) continue;
		if (channels[i].channel.hash[0] == hash[0]) out[n++] = channels[i].channel;
	}
	return n;
}

/* ---------------------------------------------------------------- adverts */

static size_t valid_utf8_prefix_length(const char *s, size_t max)
{
	size_t n = strlen(s);
	if (n <= max) return n;
	n = max;
	while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) n--;   /* never cut a multi-byte character */
	return n;
}

uint8_t chat_encode_advert_data(uint8_t out[MC_MAX_ADVERT_DATA_SIZE], uint8_t type, const char *name, bool has_loc, int32_t lat, int32_t lon)
{
	int i = 1;
	out[0] = type;
	if (has_loc) {
		out[0] |= ADV_LATLON_MASK;
		memcpy(&out[i], &lat, 4); i += 4;
		memcpy(&out[i], &lon, 4); i += 4;
	}
	if (name && *name) {
		size_t name_len = valid_utf8_prefix_length(name, MC_MAX_ADVERT_DATA_SIZE - i);
		if (name_len > 0) {
			out[0] |= ADV_NAME_MASK;
			memcpy(&out[i], name, name_len);
			i += name_len;
		}
	}
	return (uint8_t)i;
}

void chat_parse_advert_data(mc_advert_data_t *out, const uint8_t *app_data, size_t len)
{
	memset(out, 0, sizeof(*out));
	if (len < 1) return;

	uint8_t flags = app_data[0];
	size_t i = 1;
	out->type = flags & 0x0F;
	if (flags & ADV_LATLON_MASK) {
		if (len < i + 8) return;
		memcpy(&out->lat, &app_data[i], 4); i += 4;
		memcpy(&out->lon, &app_data[i], 4); i += 4;
		out->has_latlon = true;
	}
	if (flags & ADV_FEAT1_MASK) { if (len < i + 2) return; i += 2; }
	if (flags & ADV_FEAT2_MASK) { if (len < i + 2) return; i += 2; }

	if ((flags & ADV_NAME_MASK) && len > i) {
		size_t nlen = len - i;
		if (nlen > sizeof(out->name) - 1) nlen = sizeof(out->name) - 1;
		memcpy(out->name, &app_data[i], nlen);
		out->name[nlen] = 0;
		out->has_name = true;
	}
	out->valid = true;
}

mc_packet_t *chat_create_self_advert(const char *name, bool has_loc, int32_t lat, int32_t lon)
{
	uint8_t app_data[MC_MAX_ADVERT_DATA_SIZE];
	uint8_t len = chat_encode_advert_data(app_data, ADV_TYPE_CHAT, name, has_loc, lat, lon);
	return mc_mesh_create_advert(app_data, len);
}

static void populate_contact_from_advert(mc_contact_t *ci, const mc_identity_t *id, const mc_advert_data_t *adv, uint32_t timestamp)
{
	memset(ci, 0, sizeof(*ci));
	ci->id = *id;
	ci->out_path_len = MC_OUT_PATH_UNKNOWN;
	strncpy(ci->name, adv->name, sizeof(ci->name) - 1);
	ci->type = adv->type;
	if (adv->has_latlon) {
		ci->gps_lat = adv->lat;
		ci->gps_lon = adv->lon;
	}
	ci->last_advert_timestamp = timestamp;
	ci->lastmod = mc_rtc_get();
}

/* The signature and appdata of the latest advert are kept so the contact can be shared or exported. */
static void save_raw_advert(const mc_packet_t *packet)
{
	size_t offset = MC_PUB_KEY_SIZE + 4;
	if (packet->payload_len < offset + MC_SIGNATURE_SIZE) return;
	mc_store_put_advert(packet->payload, &packet->payload[offset], packet->payload_len - offset);
}

void mc_app_on_advert(mc_packet_t *packet, const mc_identity_t *id, uint32_t timestamp, const uint8_t *app_data, size_t app_data_len)
{
	mc_advert_data_t adv;
	chat_parse_advert_data(&adv, app_data, app_data_len);
	if (!(adv.valid && adv.has_name)) return;

	mc_contact_t *from = NULL;
	for (int i = 0; i < num_contacts; i++) {
		if (memcmp(id->pub_key, contacts[i].id.pub_key, MC_PUB_KEY_SIZE) == 0) {
			from = &contacts[i];
			if (timestamp <= from->last_advert_timestamp) return;   /* replay protection */
			break;
		}
	}

	if (from && from->type == ADV_TYPE_NONE) {   /* only known from a transient anonymous request */
		memset(from, 0, sizeof(*from));
		from = NULL;
	}

	bool is_new = false;   /* true = not stored in contacts[] (needs a manual add) */
	if (from == NULL) {
		mc_contact_t ci;
		if (!cc_should_auto_add_type(adv.type)) {
			populate_contact_from_advert(&ci, id, &adv, timestamp);
			cc_on_discovered_contact(&ci, true, packet->path_len, packet->path);
			return;
		}
		uint8_t max_hops = cc_auto_add_max_hops();   /* 0 = no limit, 1 = direct only, N = up to N-1 hops */
		if (max_hops > 0 && mc_pkt_hash_count(packet) >= max_hops) {
			populate_contact_from_advert(&ci, id, &adv, timestamp);
			cc_on_discovered_contact(&ci, true, packet->path_len, packet->path);
			return;
		}
		from = allocate_contact_slot(false);
		if (from == NULL) {
			populate_contact_from_advert(&ci, id, &adv, timestamp);
			cc_on_discovered_contact(&ci, true, packet->path_len, packet->path);
			cc_on_contacts_full();
			return;
		}
		populate_contact_from_advert(from, id, &adv, timestamp);
		from->sync_since = 0;
		from->shared_secret_valid = false;
	}

	save_raw_advert(packet);
	strncpy(from->name, adv.name, sizeof(from->name) - 1);
	from->name[sizeof(from->name) - 1] = 0;
	from->type = adv.type;
	if (adv.has_latlon) {
		from->gps_lat = adv.lat;
		from->gps_lon = adv.lon;
	}
	from->last_advert_timestamp = timestamp;
	from->lastmod = mc_rtc_get();

	cc_on_discovered_contact(from, is_new, packet->path_len, packet->path);
}

uint8_t chat_export_contact(const mc_contact_t *contact, uint8_t dest[])
{
	uint8_t blob[MC_SIGNATURE_SIZE + MC_MAX_ADVERT_DATA_SIZE];
	int blob_len = mc_store_get_advert(contact->id.pub_key, blob, sizeof(blob));
	if (blob_len < MC_SIGNATURE_SIZE) return 0;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return 0;
	pkt->header = (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
	int len = 0;
	memcpy(&pkt->payload[len], contact->id.pub_key, MC_PUB_KEY_SIZE); len += MC_PUB_KEY_SIZE;
	memcpy(&pkt->payload[len], &contact->last_advert_timestamp, 4); len += 4;
	memcpy(&pkt->payload[len], blob, blob_len); len += blob_len;
	pkt->payload_len = len;
	uint8_t out_len = mc_pkt_write_to(pkt, dest);
	mc_mesh_release(pkt);
	return out_len;
}

bool chat_share_contact_zero_hop(const mc_contact_t *contact)
{
	uint8_t raw[MC_MAX_TRANS_UNIT];
	uint8_t len = chat_export_contact(contact, raw);
	if (len == 0) return false;

	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return false;
	if (!mc_pkt_parse(pkt, raw, len)) {
		mc_mesh_release(pkt);
		return false;
	}
	uint16_t codes[2] = { 0, 0 };   /* { 0, 0 } means "send this nowhere" scope-wise */
	mc_mesh_send_zero_hop_scoped(pkt, codes, 0);
	return true;
}

bool chat_import_contact(const uint8_t *src, uint8_t len)
{
	mc_packet_t *pkt = mc_mesh_new_packet();
	if (!pkt) return false;
	if (mc_pkt_parse(pkt, src, len) && mc_pkt_payload_type(pkt) == PAYLOAD_TYPE_ADVERT) {
		pkt->header &= ~PH_ROUTE_MASK;
		pkt->header |= ROUTE_TYPE_FLOOD;   /* process as if received flooded */
		mc_mesh_forget(pkt);               /* so it is not discarded as a duplicate */
		mc_mesh_loopback(pkt);
		return true;
	}
	mc_mesh_release(pkt);
	return false;
}

/* ---------------------------------------------------------------- peers */

int mc_app_search_peers_by_hash(const uint8_t *hash)
{
	int n = 0;
	for (int i = 0; i < num_contacts && n < MC_MAX_SEARCH_RESULTS; i++) {
		if (contacts[i].id.pub_key[0] == hash[0]) matching_peer_indexes[n++] = i;
	}
	return n;
}

void mc_app_get_peer_secret(uint8_t *dest_secret, int peer_idx)
{
	int i = matching_peer_indexes[peer_idx];
	if (i >= 0 && i < num_contacts) memcpy(dest_secret, chat_contact_secret(&contacts[i]), MC_PUB_KEY_SIZE);
}

void chat_send_flood_to_contact(const mc_contact_t *to, mc_packet_t *pkt, uint32_t delay_ms)
{
	(void)to;
	cc_send_flood_scoped(pkt, delay_ms);
}

static void send_ack_to(const mc_contact_t *dest, const uint8_t *ack_hash, uint8_t ack_len)
{
	if (dest->out_path_len == MC_OUT_PATH_UNKNOWN) {
		mc_packet_t *ack = mc_mesh_create_ack(ack_hash, ack_len);
		if (ack) chat_send_flood_to_contact(dest, ack, TXT_ACK_DELAY);
		return;
	}
	uint32_t d = TXT_ACK_DELAY;
	if (mc_mesh_cfg.multi_acks > 0) {
		mc_packet_t *a1 = mc_mesh_create_multi_ack(ack_hash, ack_len, 1);
		if (a1) mc_mesh_send_direct(a1, dest->out_path, dest->out_path_len, d);
		d += 300;
	}
	mc_packet_t *a2 = mc_mesh_create_ack(ack_hash, ack_len);
	if (a2) mc_mesh_send_direct(a2, dest->out_path, dest->out_path_len, d);
}

static void handle_return_path_retry(mc_contact_t *contact, const uint8_t *path, uint8_t path_len)
{
	/* simplest strategy: send our reciprocal return path to the sender again, directly */
	mc_packet_t *rpath = mc_mesh_create_path_return(contact->id.pub_key, chat_contact_secret(contact), path, path_len, 0, NULL, 0);
	if (rpath) mc_mesh_send_direct(rpath, contact->out_path, contact->out_path_len, 3000);
}

void mc_app_on_peer_data(mc_packet_t *packet, uint8_t type, int sender_idx, const uint8_t *secret, uint8_t *data, size_t len)
{
	int i = matching_peer_indexes[sender_idx];
	if (i < 0 || i >= num_contacts) return;
	mc_contact_t *from = &contacts[i];

	if (type == PAYLOAD_TYPE_TXT_MSG && len > 5) {
		uint32_t sender_timestamp;
		memcpy(&sender_timestamp, data, 4);   /* by the sender's clock, which may be wrong */
		uint8_t flags = data[4] >> 2;         /* text type; the low two bits are the attempt number */

		data[len] = 0;                        /* text is zero padded: make sure it is a C string */
		data[len + 1] = 0;

		if (flags == TXT_TYPE_PLAIN) {
			from->lastmod = mc_rtc_get();
			cc_on_message_recv(from, packet, sender_timestamp, (const char *)&data[5]);

			int text_len = strlen((char *)&data[5]);
			uint8_t ack_hash[6];   /* proves to the sender that we got it: hash of timestamp + text + sender key */
			mc_sha256_2(ack_hash, 4, data, 5 + text_len, from->id.pub_key, MC_PUB_KEY_SIZE);
			ack_hash[4] = data[5 + text_len + 1];   /* extended attempt byte keeps the packet hash unique */
			mc_random(&ack_hash[5], 1);

			if (mc_pkt_is_flood(packet)) {
				/* tell the sender the path to us (so they can go direct) and bundle the ACK */
				mc_packet_t *path = mc_mesh_create_path_return(from->id.pub_key, secret, packet->path, packet->path_len,
				                                               PAYLOAD_TYPE_ACK, ack_hash, 6);
				if (path) chat_send_flood_to_contact(from, path, TXT_ACK_DELAY);
			} else {
				send_ack_to(from, ack_hash, 6);
			}
		} else if (flags == TXT_TYPE_CLI_DATA) {
			cc_on_command_data_recv(from, packet, sender_timestamp, (const char *)&data[5]);   /* no ACK expected */
		} else if (flags == TXT_TYPE_CLI_COMMAND) {
			uint8_t temp[166];
			char *reply = (char *)&temp[5];
			*reply = 0;
			cc_on_cli_command_recv(from, packet, sender_timestamp, (const char *)&data[5], reply);

			int text_len = strlen(reply);
			if (text_len > 0) {
				uint32_t timestamp = mc_rtc_get_unique();
				if (timestamp == sender_timestamp) timestamp++;   /* the two must differ in the CLI view */
				memcpy(temp, &timestamp, 4);
				temp[4] = TXT_TYPE_CLI_DATA << 2;

				mc_packet_t *reply_pkt = mc_mesh_create_datagram(PAYLOAD_TYPE_TXT_MSG, &from->id, secret, temp, 5 + text_len);
				if (reply_pkt) {
					if (from->out_path_len == MC_OUT_PATH_UNKNOWN) {
						chat_send_flood_to_contact(from, reply_pkt, CLI_REPLY_DELAY_MILLIS);
					} else {
						mc_mesh_send_direct(reply_pkt, from->out_path, from->out_path_len, CLI_REPLY_DELAY_MILLIS);
					}
				}
			}
		} else if (flags == TXT_TYPE_SIGNED_PLAIN) {
			if (len < 10) return;
			if (sender_timestamp > from->sync_since) from->sync_since = sender_timestamp;
			from->lastmod = mc_rtc_get();
			cc_on_signed_message_recv(from, packet, sender_timestamp, &data[5], (const char *)&data[9]);

			uint32_t ack_hash;   /* hash of timestamp + text + OUR public key */
			mc_sha256_2((uint8_t *)&ack_hash, 4, data, 9 + strlen((char *)&data[9]), mc_self_id.pub_key, MC_PUB_KEY_SIZE);
			if (mc_pkt_is_flood(packet)) {
				mc_packet_t *path = mc_mesh_create_path_return(from->id.pub_key, secret, packet->path, packet->path_len,
				                                               PAYLOAD_TYPE_ACK, (uint8_t *)&ack_hash, 4);
				if (path) chat_send_flood_to_contact(from, path, TXT_ACK_DELAY);
			} else {
				send_ack_to(from, (uint8_t *)&ack_hash, 4);
			}
		}
	} else if (type == PAYLOAD_TYPE_REQ && len > 4) {
		uint32_t sender_timestamp;
		uint8_t reply_buf[MC_MAX_TRANS_UNIT];
		memcpy(&sender_timestamp, data, 4);
		uint8_t reply_len = cc_on_contact_request(from, sender_timestamp, &data[4], len - 4, reply_buf);
		if (reply_len > 0) {
			if (mc_pkt_is_flood(packet)) {
				mc_packet_t *path = mc_mesh_create_path_return(from->id.pub_key, secret, packet->path, packet->path_len,
				                                               PAYLOAD_TYPE_RESPONSE, reply_buf, reply_len);
				if (path) chat_send_flood_to_contact(from, path, SERVER_RESPONSE_DELAY);
			} else {
				mc_packet_t *reply = mc_mesh_create_datagram(PAYLOAD_TYPE_RESPONSE, &from->id, secret, reply_buf, reply_len);
				if (reply) {
					if (from->out_path_len != MC_OUT_PATH_UNKNOWN) {
						mc_mesh_send_direct(reply, from->out_path, from->out_path_len, SERVER_RESPONSE_DELAY);
					} else {
						chat_send_flood_to_contact(from, reply, SERVER_RESPONSE_DELAY);
					}
				}
			}
		}
	} else if (type == PAYLOAD_TYPE_RESPONSE && len > 0) {
		cc_on_contact_response(from, data, len);
		if (mc_pkt_is_flood(packet) && from->out_path_len != MC_OUT_PATH_UNKNOWN) {
			/* we have a direct path, yet they still answer by flood: maybe they missed our reciprocal path */
			handle_return_path_retry(from, packet->path, packet->path_len);
		}
	}
}

bool chat_default_on_contact_path_recv(mc_contact_t *from, const uint8_t *in_path, uint8_t in_path_len, const uint8_t *out_path, uint8_t out_path_len,
                                       uint8_t extra_type, const uint8_t *extra, uint8_t extra_len)
{
	(void)in_path; (void)in_path_len;
	/* the sender's latest path simply replaces the current one */
	from->out_path_len = mc_path_copy(from->out_path, out_path, out_path_len);
	from->lastmod = mc_rtc_get();
	cc_on_contact_path_updated(from);

	if (extra_type == PAYLOAD_TYPE_ACK && extra_len >= 4) {
		cc_process_ack(extra);
	} else if (extra_type == PAYLOAD_TYPE_RESPONSE && extra_len > 0) {
		cc_on_contact_response(from, extra, extra_len);
	}
	return true;   /* send our reciprocal path */
}

bool mc_app_on_peer_path(mc_packet_t *packet, int sender_idx, const uint8_t *secret, const uint8_t *path, uint8_t path_len,
                         uint8_t extra_type, const uint8_t *extra, uint8_t extra_len)
{
	(void)secret;
	int i = matching_peer_indexes[sender_idx];
	if (i < 0 || i >= num_contacts) return false;
	return cc_on_contact_path_recv(&contacts[i], packet->path, packet->path_len, path, path_len, extra_type, extra, extra_len);
}

void mc_app_on_ack(mc_packet_t *packet, uint32_t ack_crc)
{
	mc_contact_t *from = cc_process_ack((uint8_t *)&ack_crc);
	if (from) {
		mc_pkt_mark_do_not_retransmit(packet);   /* the ACK was for us */
		if (mc_pkt_is_flood(packet) && from->out_path_len != MC_OUT_PATH_UNKNOWN) {
			handle_return_path_retry(from, packet->path, packet->path_len);
		}
	}
}

void mc_app_on_group_data(mc_packet_t *packet, uint8_t type, const mc_group_channel_t *channel, uint8_t *data, size_t len)
{
	if (type == PAYLOAD_TYPE_GRP_TXT) {
		if (len < 5) return;
		if ((data[4] >> 2) != 0) return;   /* only plain text */

		uint32_t timestamp;
		memcpy(&timestamp, data, 4);
		data[len] = 0;
		cc_on_channel_message_recv(channel, packet, timestamp, (const char *)&data[5]);
	} else if (type == PAYLOAD_TYPE_GRP_DATA) {
		if (len < 3) return;
		uint16_t data_type = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
		uint8_t data_len = data[2];
		if (data_len > len - 3) return;   /* malformed */
		cc_on_channel_data_recv(channel, packet, data_type, &data[3], data_len);
	}
}

/* ---------------------------------------------------------------- sending */

static int send_to_contact(mc_contact_t *to, mc_packet_t *pkt, uint32_t *est_timeout)
{
	uint32_t t = mc_radio_airtime_ms(mc_pkt_raw_length(pkt));
	if (to->out_path_len == MC_OUT_PATH_UNKNOWN) {
		*est_timeout = cc_calc_flood_timeout_ms(t);
		chat_send_flood_to_contact(to, pkt, 0);
		return MC_MSG_SEND_SENT_FLOOD;
	}
	*est_timeout = cc_calc_direct_timeout_ms(t, to->out_path_len);
	mc_mesh_send_direct(pkt, to->out_path, to->out_path_len, 0);
	return MC_MSG_SEND_SENT_DIRECT;
}

int chat_send_message(mc_contact_t *to, uint32_t timestamp, uint8_t attempt, const char *text, uint32_t *expected_ack, uint32_t *est_timeout)
{
	int text_len = strlen(text);
	if (text_len > MC_MAX_TEXT_LEN) return MC_MSG_SEND_FAILED;
	if (attempt > 3 && text_len > MC_MAX_TEXT_LEN - 2) return MC_MSG_SEND_FAILED;

	uint8_t temp[5 + MC_MAX_TEXT_LEN + 3];
	memcpy(temp, &timestamp, 4);   /* mostly an extra blob to make the packet hash unique */
	temp[4] = attempt & 3;
	memcpy(&temp[5], text, text_len + 1);

	mc_sha256_2((uint8_t *)expected_ack, 4, temp, 5 + text_len, mc_self_id.pub_key, MC_PUB_KEY_SIZE);

	int len = 5 + text_len;
	if (attempt > 3) {
		temp[len++] = 0;         /* null terminator */
		temp[len++] = attempt;   /* hide the attempt number at the tail of the payload */
	}
	mc_packet_t *pkt = mc_mesh_create_datagram(PAYLOAD_TYPE_TXT_MSG, &to->id, chat_contact_secret(to), temp, len);
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

int chat_send_command_data(mc_contact_t *to, uint32_t timestamp, uint8_t attempt, uint8_t txt_type, const char *text, uint32_t *est_timeout)
{
	int text_len = strlen(text);
	if (text_len > MC_MAX_TEXT_LEN) return MC_MSG_SEND_FAILED;

	uint8_t temp[5 + MC_MAX_TEXT_LEN + 1];
	memcpy(temp, &timestamp, 4);
	temp[4] = (attempt & 3) | (txt_type << 2);
	memcpy(&temp[5], text, text_len + 1);

	mc_packet_t *pkt = mc_mesh_create_datagram(PAYLOAD_TYPE_TXT_MSG, &to->id, chat_contact_secret(to), temp, 5 + text_len);
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

bool chat_send_group_message(uint32_t timestamp, const mc_group_channel_t *channel, const char *sender_name, const char *text, int text_len)
{
	uint8_t temp[5 + MC_MAX_TEXT_LEN + 32 + 1];
	memcpy(temp, &timestamp, 4);
	temp[4] = TXT_TYPE_PLAIN;

	int prefix_len = snprintf((char *)&temp[5], 32 + 3, "%s: ", sender_name);   /* "<sender>: <message>" */
	if (prefix_len > 32 + 2) prefix_len = 32 + 2;
	char *ep = (char *)&temp[5 + prefix_len];
	if (text_len + prefix_len > MC_MAX_TEXT_LEN) text_len = MC_MAX_TEXT_LEN - prefix_len;
	if (text_len < 0) text_len = 0;
	memcpy(ep, text, text_len);
	ep[text_len] = 0;

	mc_packet_t *pkt = mc_mesh_create_group_datagram(PAYLOAD_TYPE_GRP_TXT, channel, temp, 5 + prefix_len + text_len);
	if (!pkt) return false;
	cc_send_flood_scoped(pkt, 0);
	return true;
}

bool chat_send_group_data(const mc_group_channel_t *channel, const uint8_t *path, uint8_t path_len, uint16_t data_type, const uint8_t *data, int data_len)
{
	if (data_len < 0 || data_len > MC_MAX_GROUP_DATA_LEN) return false;

	uint8_t temp[3 + MC_MAX_GROUP_DATA_LEN];
	temp[0] = (uint8_t)(data_type & 0xFF);
	temp[1] = (uint8_t)(data_type >> 8);
	temp[2] = (uint8_t)data_len;
	if (data_len > 0) memcpy(&temp[3], data, data_len);

	mc_packet_t *pkt = mc_mesh_create_group_datagram(PAYLOAD_TYPE_GRP_DATA, channel, temp, 3 + data_len);
	if (!pkt) return false;
	if (path_len == MC_OUT_PATH_UNKNOWN) {
		cc_send_flood_scoped(pkt, 0);
	} else {
		mc_mesh_send_direct(pkt, path, path_len, 0);
	}
	return true;
}

int chat_send_login(mc_contact_t *to, const char *password, uint32_t *est_timeout)
{
	uint8_t temp[24];
	int tlen;
	uint32_t now = mc_rtc_get_unique();
	memcpy(temp, &now, 4);
	int len = strlen(password);
	if (len > 15) len = 15;   /* max 15 characters */
	if (to->type == ADV_TYPE_ROOM) {
		memcpy(&temp[4], &to->sync_since, 4);
		memcpy(&temp[8], password, len);
		tlen = 8 + len;
	} else {
		memcpy(&temp[4], password, len);
		tlen = 4 + len;
	}
	mc_packet_t *pkt = mc_mesh_create_anon_datagram(PAYLOAD_TYPE_ANON_REQ, &to->id, chat_contact_secret(to), temp, tlen);
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

int chat_send_anon_req(mc_contact_t *to, const uint8_t *data, uint8_t len, uint32_t *tag, uint32_t *est_timeout)
{
	uint8_t temp[MC_MAX_PACKET_PAYLOAD];
	if (4 + len > (int)sizeof(temp)) return MC_MSG_SEND_FAILED;
	*tag = mc_rtc_get_unique();
	memcpy(temp, tag, 4);
	memcpy(&temp[4], data, len);

	mc_packet_t *pkt = mc_mesh_create_anon_datagram(PAYLOAD_TYPE_ANON_REQ, &to->id, chat_contact_secret(to), temp, 4 + len);
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

int chat_send_request_data(mc_contact_t *to, const uint8_t *req_data, uint8_t data_len, uint32_t *tag, uint32_t *est_timeout)
{
	if (data_len > MC_MAX_PACKET_PAYLOAD - 16) return MC_MSG_SEND_FAILED;
	uint8_t temp[MC_MAX_PACKET_PAYLOAD];
	*tag = mc_rtc_get_unique();
	memcpy(temp, tag, 4);
	memcpy(&temp[4], req_data, data_len);

	mc_packet_t *pkt = mc_mesh_create_datagram(PAYLOAD_TYPE_REQ, &to->id, chat_contact_secret(to), temp, 4 + data_len);
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

int chat_send_request_type(mc_contact_t *to, uint8_t req_type, uint32_t *tag, uint32_t *est_timeout)
{
	uint8_t temp[13];
	*tag = mc_rtc_get_unique();
	memcpy(temp, tag, 4);
	temp[4] = req_type;
	memset(&temp[5], 0, 4);       /* reserved */
	mc_random(&temp[9], 4);       /* random blob keeps the packet hash unique */

	mc_packet_t *pkt = mc_mesh_create_datagram(PAYLOAD_TYPE_REQ, &to->id, chat_contact_secret(to), temp, sizeof(temp));
	if (!pkt) return MC_MSG_SEND_FAILED;
	return send_to_contact(to, pkt, est_timeout);
}

/* ---------------------------------------------------------------- server connections */

bool chat_start_connection(const mc_contact_t *contact, uint16_t keep_alive_secs)
{
	int use_idx = -1;
	for (int i = 0; i < MAX_CONNECTIONS; i++) {
		if (connections[i].keep_alive_millis == 0) {
			use_idx = i;
		} else if (memcmp(connections[i].server_id.pub_key, contact->id.pub_key, MC_PUB_KEY_SIZE) == 0) {
			use_idx = i;
			break;
		}
	}
	if (use_idx < 0) return false;

	connections[use_idx].server_id = contact->id;
	uint32_t interval = connections[use_idx].keep_alive_millis = (uint32_t)keep_alive_secs * 1000;
	connections[use_idx].next_ping = mc_millis() + interval;
	connections[use_idx].expected_ack = 0;
	connections[use_idx].last_activity = mc_rtc_get();
	return true;
}

void chat_stop_connection(const uint8_t *pub_key)
{
	for (int i = 0; i < MAX_CONNECTIONS; i++) {
		if (memcmp(connections[i].server_id.pub_key, pub_key, MC_PUB_KEY_SIZE) == 0) {
			memset(&connections[i], 0, sizeof(connections[i]));
			break;
		}
	}
}

bool chat_has_connection_to(const uint8_t *pub_key)
{
	for (int i = 0; i < MAX_CONNECTIONS; i++) {
		if (connections[i].keep_alive_millis > 0 && memcmp(connections[i].server_id.pub_key, pub_key, MC_PUB_KEY_SIZE) == 0) return true;
	}
	return false;
}

void chat_mark_connection_active(const mc_contact_t *contact)
{
	for (int i = 0; i < MAX_CONNECTIONS; i++) {
		if (connections[i].keep_alive_millis > 0 && memcmp(connections[i].server_id.pub_key, contact->id.pub_key, MC_PUB_KEY_SIZE) == 0) {
			connections[i].last_activity = mc_rtc_get();
			connections[i].next_ping = mc_millis() + connections[i].keep_alive_millis;
			break;
		}
	}
}
