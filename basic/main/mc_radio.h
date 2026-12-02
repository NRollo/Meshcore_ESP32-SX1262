#pragma once

#include "mc_defs.h"

/* Thin MeshCore-oriented layer over the ra01s SX126x driver (polling, no DIO1 interrupt). */

bool mc_radio_init(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, int8_t tx_power_dbm);
bool mc_radio_set_params(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr);
void mc_radio_set_tx_power(int8_t dbm);
void mc_radio_set_rx_boosted_gain(bool enable);

/* Non-blocking. Returns the length of a received packet (0 if none); CRC errors are dropped and counted. */
int  mc_radio_recv(uint8_t *buf, int max_len, int8_t *snr_x4, int8_t *rssi_dbm);
bool mc_radio_start_send(const uint8_t *buf, int len);
bool mc_radio_is_send_complete(void);
void mc_radio_on_send_finished(void);

bool mc_radio_is_in_recv_mode(void);
bool mc_radio_is_receiving(void);      /* a packet is on the air right now */
void mc_radio_loop(void);              /* noise floor sampling */

uint32_t mc_radio_airtime_ms(int len_bytes);
int16_t  mc_radio_noise_floor(void);
int8_t   mc_radio_last_rssi(void);
int8_t   mc_radio_last_snr_x4(void);
uint32_t mc_radio_packets_recv(void);
uint32_t mc_radio_packets_sent(void);
uint32_t mc_radio_packets_recv_errors(void);
