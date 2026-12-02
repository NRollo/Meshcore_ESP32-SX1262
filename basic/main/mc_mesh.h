#pragma once

#include "mc_defs.h"

/* MeshCore dispatcher + mesh layer: packet pool/queues, duty cycle budget, flood/direct routing,
 * duplicate suppression and packet construction. The application layer (mc_companion.c) supplies
 * the mc_app_* hooks below. Everything runs on the single mesh task. */

typedef struct {
	float   airtime_factor;          /* duty cycle = 1 / (1 + airtime_factor) */
	float   rx_delay_base;           /* 0 disables score based RX delay */
	float   tx_delay_factor;
	float   direct_tx_delay_factor;
	uint8_t multi_acks;
	bool    repeat_enabled;          /* forward other nodes' packets */
} mc_mesh_cfg_t;

extern mc_mesh_cfg_t mc_mesh_cfg;
extern mc_local_identity_t mc_self_id;

void mc_mesh_begin(void);
void mc_mesh_loop(void);

mc_packet_t *mc_mesh_new_packet(void);
void mc_mesh_release(mc_packet_t *pkt);
void mc_mesh_send_packet(mc_packet_t *pkt, uint8_t priority, uint32_t delay_ms);
void mc_mesh_loopback(mc_packet_t *pkt);              /* process as if received over the air */
void mc_mesh_forget(const mc_packet_t *pkt);          /* allow the packet to be processed again */

/* Packet construction. ROUTE_TYPE_* is set when sending. Return NULL on failure. */
mc_packet_t *mc_mesh_create_advert(const uint8_t *app_data, size_t app_data_len);
mc_packet_t *mc_mesh_create_path_return(const uint8_t *dest_hash, const uint8_t *secret, const uint8_t *path,
                                        uint8_t path_len, uint8_t extra_type, const uint8_t *extra, size_t extra_len);
mc_packet_t *mc_mesh_create_datagram(uint8_t type, const mc_identity_t *dest, const uint8_t *secret,
                                     const uint8_t *data, size_t data_len);
mc_packet_t *mc_mesh_create_anon_datagram(uint8_t type, const mc_identity_t *dest, const uint8_t *secret,
                                          const uint8_t *data, size_t data_len);
mc_packet_t *mc_mesh_create_group_datagram(uint8_t type, const mc_group_channel_t *channel,
                                           const uint8_t *data, size_t data_len);
mc_packet_t *mc_mesh_create_ack(const uint8_t *ack, uint8_t len);
mc_packet_t *mc_mesh_create_multi_ack(const uint8_t *ack, uint8_t len, uint8_t remaining);
mc_packet_t *mc_mesh_create_raw_data(const uint8_t *data, size_t len);
mc_packet_t *mc_mesh_create_trace(uint32_t tag, uint32_t auth_code, uint8_t flags);
mc_packet_t *mc_mesh_create_control_data(const uint8_t *data, size_t len);

void mc_mesh_send_flood(mc_packet_t *pkt, uint32_t delay_ms, uint8_t path_hash_size);
void mc_mesh_send_flood_scoped(mc_packet_t *pkt, const uint16_t transport_codes[2], uint32_t delay_ms, uint8_t path_hash_size);
void mc_mesh_send_direct(mc_packet_t *pkt, const uint8_t *path, uint8_t path_len, uint32_t delay_ms);
void mc_mesh_send_zero_hop(mc_packet_t *pkt, uint32_t delay_ms);
void mc_mesh_send_zero_hop_scoped(mc_packet_t *pkt, const uint16_t transport_codes[2], uint32_t delay_ms);

bool mc_mesh_parse_packet(mc_packet_t *pkt, const uint8_t *raw, int len);

/* Statistics */
uint32_t mc_mesh_n_sent_flood(void);
uint32_t mc_mesh_n_sent_direct(void);
uint32_t mc_mesh_n_recv_flood(void);
uint32_t mc_mesh_n_recv_direct(void);
uint32_t mc_mesh_n_direct_dups(void);
uint32_t mc_mesh_n_flood_dups(void);
uint32_t mc_mesh_total_air_time_ms(void);
uint32_t mc_mesh_rx_air_time_ms(void);
uint16_t mc_mesh_err_flags(void);
uint8_t  mc_mesh_outbound_total(void);
bool     mc_mesh_has_pending(void);

/* ------------------------------------------------------------ app hooks */

int  mc_app_search_peers_by_hash(const uint8_t *hash);
void mc_app_get_peer_secret(uint8_t *dest_secret, int peer_idx);
void mc_app_on_peer_data(mc_packet_t *pkt, uint8_t type, int peer_idx, const uint8_t *secret, uint8_t *data, size_t len);
bool mc_app_on_peer_path(mc_packet_t *pkt, int peer_idx, const uint8_t *secret, const uint8_t *path, uint8_t path_len,
                         uint8_t extra_type, const uint8_t *extra, uint8_t extra_len);
int  mc_app_search_channels_by_hash(const uint8_t *hash, mc_group_channel_t out[], int max_matches);
void mc_app_on_group_data(mc_packet_t *pkt, uint8_t type, const mc_group_channel_t *channel, uint8_t *data, size_t len);
void mc_app_on_advert(mc_packet_t *pkt, const mc_identity_t *id, uint32_t timestamp, const uint8_t *app_data, size_t app_data_len);
void mc_app_on_ack(mc_packet_t *pkt, uint32_t ack_crc);
void mc_app_on_trace(mc_packet_t *pkt, uint32_t tag, uint32_t auth_code, uint8_t flags,
                     const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len);
void mc_app_on_control(mc_packet_t *pkt);
void mc_app_on_raw(mc_packet_t *pkt);
void mc_app_log_rx_raw(int8_t snr_x4, int8_t rssi, const uint8_t *raw, int len);
