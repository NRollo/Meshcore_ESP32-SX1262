#pragma once

#include "mc_defs.h"
#include "mc_mesh.h"

/* Chat layer: contact and channel tables, text messaging, adverts, ACK handling.
 * This is the C counterpart of MeshCore's BaseChatMesh. The companion layer
 * (mc_companion.c) supplies the cc_* hooks, mirroring the MyMesh overrides. */

#ifndef CONFIG_MESHCORE_MAX_CONTACTS
#define CONFIG_MESHCORE_MAX_CONTACTS 100
#endif
#ifndef CONFIG_MESHCORE_MAX_CHANNELS
#define CONFIG_MESHCORE_MAX_CHANNELS 8
#endif

#define MC_MAX_CONTACTS        CONFIG_MESHCORE_MAX_CONTACTS
#define MC_MAX_CHANNELS        CONFIG_MESHCORE_MAX_CHANNELS
#define MC_MAX_ANON_CONTACTS   8      /* transient slots at the start of the table, for anonymous requests */
#define MC_MAX_SEARCH_RESULTS  24

#define MC_MSG_SEND_FAILED       0
#define MC_MSG_SEND_SENT_FLOOD   1
#define MC_MSG_SEND_SENT_DIRECT  2

/* ---------------------------------------------------------------- tables */

extern mc_contact_t contacts[MC_MAX_ANON_CONTACTS + MC_MAX_CONTACTS];
extern int          num_contacts;       /* includes the anon slots */
extern mc_channel_t channels[MC_MAX_CHANNELS];

void chat_reset_contacts(void);
int  chat_get_num_contacts(void);       /* without the reserved slots */
mc_contact_t *chat_lookup_contact(const uint8_t *pub_key, int prefix_len);
bool chat_add_contact(const mc_contact_t *contact);
bool chat_remove_contact(mc_contact_t *contact);
const uint8_t *chat_contact_secret(mc_contact_t *contact);
void chat_bootstrap_rtc_from_contacts(void);

bool chat_get_channel(int idx, mc_channel_t *dest);
bool chat_set_channel(int idx, const mc_channel_t *src);
void chat_init_channels(void);        /* clears all slots and installs the built-in Public channel in slot 0 */
int  chat_find_channel_idx(const mc_group_channel_t *ch);

/* ---------------------------------------------------------------- adverts */

typedef struct {
	bool    valid, has_name, has_latlon;
	uint8_t type;
	char    name[MC_MAX_ADVERT_DATA_SIZE + 1];
	int32_t lat, lon;
} mc_advert_data_t;

void chat_parse_advert_data(mc_advert_data_t *out, const uint8_t *app_data, size_t len);
uint8_t chat_encode_advert_data(uint8_t out[MC_MAX_ADVERT_DATA_SIZE], uint8_t type, const char *name, bool has_loc, int32_t lat, int32_t lon);
mc_packet_t *chat_create_self_advert(const char *name, bool has_loc, int32_t lat, int32_t lon);
uint8_t chat_export_contact(const mc_contact_t *contact, uint8_t dest[]);   /* raw advert packet, 0 if unknown */
bool chat_share_contact_zero_hop(const mc_contact_t *contact);
bool chat_import_contact(const uint8_t *src, uint8_t len);

/* ---------------------------------------------------------------- messaging */

int  chat_send_message(mc_contact_t *to, uint32_t timestamp, uint8_t attempt, const char *text, uint32_t *expected_ack, uint32_t *est_timeout);
int  chat_send_command_data(mc_contact_t *to, uint32_t timestamp, uint8_t attempt, uint8_t txt_type, const char *text, uint32_t *est_timeout);
bool chat_send_group_message(uint32_t timestamp, const mc_group_channel_t *channel, const char *sender_name, const char *text, int text_len);
bool chat_send_group_data(const mc_group_channel_t *channel, const uint8_t *path, uint8_t path_len, uint16_t data_type, const uint8_t *data, int data_len);
int  chat_send_login(mc_contact_t *to, const char *password, uint32_t *est_timeout);
int  chat_send_anon_req(mc_contact_t *to, const uint8_t *data, uint8_t len, uint32_t *tag, uint32_t *est_timeout);
int  chat_send_request_data(mc_contact_t *to, const uint8_t *req_data, uint8_t data_len, uint32_t *tag, uint32_t *est_timeout);
int  chat_send_request_type(mc_contact_t *to, uint8_t req_type, uint32_t *tag, uint32_t *est_timeout);

/* Connections to servers (keep-alive bookkeeping used by login/logout commands) */
bool chat_start_connection(const mc_contact_t *contact, uint16_t keep_alive_secs);
void chat_stop_connection(const uint8_t *pub_key);
bool chat_has_connection_to(const uint8_t *pub_key);
void chat_mark_connection_active(const mc_contact_t *contact);

void chat_send_flood_to_contact(const mc_contact_t *to, mc_packet_t *pkt, uint32_t delay_ms);

/* Default handling of a returned path (stores it, processes a bundled ACK/response). */
bool chat_default_on_contact_path_recv(mc_contact_t *from, const uint8_t *in_path, uint8_t in_path_len, const uint8_t *out_path, uint8_t out_path_len,
                                       uint8_t extra_type, const uint8_t *extra, uint8_t extra_len);

/* ---------------------------------------------------------------- hooks from the companion layer */

mc_contact_t *cc_process_ack(const uint8_t *data);
void cc_on_message_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text);
void cc_on_command_data_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text);
void cc_on_cli_command_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const char *text, char *reply);
void cc_on_signed_message_recv(const mc_contact_t *from, mc_packet_t *pkt, uint32_t sender_timestamp, const uint8_t *sender_prefix, const char *text);
void cc_on_channel_message_recv(const mc_group_channel_t *channel, mc_packet_t *pkt, uint32_t timestamp, const char *text);
void cc_on_channel_data_recv(const mc_group_channel_t *channel, mc_packet_t *pkt, uint16_t data_type, const uint8_t *data, size_t len);
uint8_t cc_on_contact_request(const mc_contact_t *from, uint32_t sender_timestamp, const uint8_t *data, uint8_t len, uint8_t *reply);
void cc_on_contact_response(const mc_contact_t *from, const uint8_t *data, uint8_t len);
bool cc_on_contact_path_recv(mc_contact_t *from, const uint8_t *in_path, uint8_t in_path_len, const uint8_t *out_path, uint8_t out_path_len,
                             uint8_t extra_type, const uint8_t *extra, uint8_t extra_len);
void cc_on_contact_path_updated(const mc_contact_t *contact);
void cc_on_discovered_contact(const mc_contact_t *contact, bool is_new, uint8_t path_len, const uint8_t *path);
void cc_on_contact_overwrite(const uint8_t *pub_key);
void cc_on_contacts_full(void);
bool cc_should_auto_add_type(uint8_t type);
bool cc_should_overwrite_when_full(void);
uint8_t cc_auto_add_max_hops(void);
uint32_t cc_calc_flood_timeout_ms(uint32_t pkt_airtime_ms);
uint32_t cc_calc_direct_timeout_ms(uint32_t pkt_airtime_ms, uint8_t path_len);
void cc_send_flood_scoped(mc_packet_t *pkt, uint32_t delay_ms);
void cc_mark_contacts_dirty(void);
