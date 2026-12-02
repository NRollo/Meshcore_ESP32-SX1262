#pragma once

#include "mc_defs.h"
#include "sdkconfig.h"

/* Optional status display (ILI9341 + LVGL). The mesh task only posts events and status snapshots;
 * all drawing happens in the UI task. Without CONFIG_MESHCORE_DISPLAY everything is a no-op. */

typedef struct {
	char     node_name[32];
	bool     ble_connected;
	char     ble_peer[32];       /* name of the connected phone; empty if unknown */
	uint32_t ble_pin;            /* PIN the phone has to enter; 0 = pairing without PIN */
	uint32_t freq_khz, bw_hz;
	uint8_t  sf, cr;
	int8_t   tx_power_dbm;
	int8_t   rssi, snr_x4;
	int16_t  noise_floor;
	uint32_t uptime_secs;
	uint32_t num_contacts;
	uint32_t pkts_recv, pkts_sent;
	uint8_t  messages_waiting;   /* queued for the phone */
	bool     repeating;
} mc_ui_status_t;

#if CONFIG_MESHCORE_DISPLAY

bool mc_ui_start(void);
void mc_ui_update_status(const mc_ui_status_t *status);
/* who: contact or channel name. hops = 0xFF for a direct (non flooded) packet. */
void mc_ui_post_message(const char *who, const char *text, bool channel, uint8_t hops, int8_t snr_x4);
/* hops: number of repeaters the advert passed; is_new: not stored as a contact. */
void mc_ui_post_advert(const char *name, uint8_t type, uint8_t hops, bool is_new);

#else

static inline bool mc_ui_start(void) { return true; }
static inline void mc_ui_update_status(const mc_ui_status_t *s) { (void)s; }
static inline void mc_ui_post_message(const char *w, const char *t, bool c, uint8_t h, int8_t s) { (void)w; (void)t; (void)c; (void)h; (void)s; }
static inline void mc_ui_post_advert(const char *n, uint8_t t, uint8_t h, bool is_new) { (void)n; (void)t; (void)h; (void)is_new; }

#endif
