/* Host harness: drives the real companion/mesh/chat code with fake radio, BLE and storage.
 * Script (stdin) lines:
 *   IDENT <prv128hex> <pub64hex>   identity of this node
 *   CMD <hex>                      companion protocol frame from the app
 *   RX <hex> <snr_x4>              radio packet arriving
 *   ADVANCE <ms>                   run the mesh loop for ms
 * Output (stdout): "FRAME <hex>" frames for the app, "TX <hex>" radio transmissions, "MARK <text>" echoes.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_companion.c"   /* pulls the static handlers into this translation unit */

/* ---- fake time / platform ---- */
static uint32_t fake_ms;
static uint32_t rtc_base = 1800000000;
static uint32_t rng_state = 12345;

void mc_random(uint8_t *d, size_t n) { for (size_t i = 0; i < n; i++) { rng_state = rng_state * 1103515245 + 12345; d[i] = rng_state >> 16; } }
uint32_t mc_millis(void) { return fake_ms; }
uint32_t mc_rtc_get(void) { return rtc_base + fake_ms / 1000; }
void mc_rtc_set(uint32_t e) { rtc_base = e - fake_ms / 1000; }
uint32_t mc_rtc_get_unique(void) { static uint32_t last; uint32_t t = mc_rtc_get(); if (t <= last) return ++last; return last = t; }
void mc_platform_entropy_begin(void) {}
void mc_platform_entropy_end(void) {}

/* ---- fake BLE ---- */
#define MAXQ 256
typedef struct { uint8_t len; uint8_t buf[MC_MAX_FRAME_SIZE]; } fr_t;
static fr_t app_to_dev[MAXQ]; static int a2d_head, a2d_tail;
static void print_hex(const char *label, const uint8_t *b, int n) { printf("%s ", label); for (int i = 0; i < n; i++) printf("%02x", b[i]); printf("\n"); }

bool mc_ble_start(const char *n, uint32_t p) { return true; }
bool mc_ble_is_connected(void) { return true; }
size_t mc_ble_write_frame(const uint8_t *s, size_t l) { print_hex("FRAME", s, (int)l); return l; }
bool mc_ble_is_write_busy(void) { return false; }
void mc_ble_disable(void) {}
size_t mc_ble_check_recv_frame(uint8_t *dest)
{
	if (a2d_head == a2d_tail) return 0;
	fr_t *f = &app_to_dev[a2d_head++ % MAXQ];
	memcpy(dest, f->buf, f->len);
	return f->len;
}

/* ---- fake radio ---- */
typedef struct { uint8_t len; uint8_t buf[256]; int8_t snr; } rxp_t;
static rxp_t rx_q[MAXQ]; static int rx_head, rx_tail;
static bool tx_pending;
static int8_t last_snr_x4_v;

bool mc_radio_init(uint32_t f, uint32_t b, uint8_t s, uint8_t c, int8_t p) { return true; }
bool mc_radio_set_params(uint32_t f, uint32_t b, uint8_t s, uint8_t c) { printf("NOTE radio %u %u %u %u\n", f, b, s, c); return true; }
void mc_radio_set_tx_power(int8_t d) { printf("NOTE txpower %d\n", d); }
void mc_radio_set_rx_boosted_gain(bool e) {}
int mc_radio_recv(uint8_t *buf, int max, int8_t *snr, int8_t *rssi)
{
	if (rx_head == rx_tail) return 0;
	rxp_t *p = &rx_q[rx_head++ % MAXQ];
	memcpy(buf, p->buf, p->len);
	*snr = last_snr_x4_v = p->snr;
	*rssi = -80;
	return p->len;
}
bool mc_radio_start_send(const uint8_t *b, int l) { print_hex("TX", b, l); tx_pending = true; return true; }
bool mc_radio_is_send_complete(void) { return tx_pending; }
void mc_radio_on_send_finished(void) { tx_pending = false; }
bool mc_radio_is_in_recv_mode(void) { return !tx_pending; }
bool mc_radio_is_receiving(void) { return false; }
void mc_radio_loop(void) {}
uint32_t mc_radio_airtime_ms(int l) { return 100; }
int16_t mc_radio_noise_floor(void) { return -110; }
int8_t mc_radio_last_rssi(void) { return -80; }
int8_t mc_radio_last_snr_x4(void) { return last_snr_x4_v; }
uint32_t mc_radio_packets_recv(void) { return 1; }
uint32_t mc_radio_packets_sent(void) { return 2; }
uint32_t mc_radio_packets_recv_errors(void) { return 0; }

/* ---- fake store ---- */
static mc_local_identity_t stored_id; static bool have_id;
static uint8_t stored_prefs[sizeof(mc_prefs_t)]; static bool have_prefs;
static struct { uint8_t pub[32]; uint8_t data[96]; int len; } adverts[64]; static int n_adverts;
bool mc_store_init(void) { return true; }
void mc_store_commit(void) {}
bool mc_store_format(void) { return true; }
bool mc_store_load_identity(mc_local_identity_t *id) { if (!have_id) return false; *id = stored_id; return true; }
bool mc_store_save_identity(const mc_local_identity_t *id) { stored_id = *id; have_id = true; return true; }
bool mc_store_load_prefs(void *b, size_t l) { if (!have_prefs || l != sizeof(stored_prefs)) return false; memcpy(b, stored_prefs, l); return true; }
bool mc_store_save_prefs(const void *b, size_t l) { memcpy(stored_prefs, b, l); have_prefs = true; return true; }
int mc_store_load_contacts(mc_contact_t *d, int m) { return 0; }
bool mc_store_save_contact(const mc_contact_t *c) { return true; }
void mc_store_delete_contact(const uint8_t *k) {}
int mc_store_get_advert(const uint8_t *k, uint8_t *d, size_t m)
{
	for (int i = 0; i < n_adverts; i++) if (!memcmp(adverts[i].pub, k, 32)) { memcpy(d, adverts[i].data, adverts[i].len); return adverts[i].len; }
	return 0;
}
bool mc_store_put_advert(const uint8_t *k, const uint8_t *d, size_t l)
{
	int i; for (i = 0; i < n_adverts; i++) if (!memcmp(adverts[i].pub, k, 32)) break;
	if (i == n_adverts) n_adverts++;
	memcpy(adverts[i].pub, k, 32); memcpy(adverts[i].data, d, l); adverts[i].len = (int)l; return true;
}
bool mc_store_load_channel(int i, char *n, uint8_t *s) { return false; }
bool mc_store_save_channel(int i, const char *n, const uint8_t *s) { return true; }
uint32_t mc_store_used_kb(void) { return 3; }
uint32_t mc_store_total_kb(void) { return 384; }

/* ---- driver ---- */
static int unhex(const char *s, uint8_t *out)
{
	int n = 0;
	while (isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
		char t[3] = { s[0], s[1], 0 };
		out[n++] = (uint8_t)strtoul(t, NULL, 16);
		s += 2;
	}
	return n;
}

static void run_ms(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		fake_ms += 5;
		mc_mesh_loop();
		check_serial_interface();
		if (dirty_contacts_expiry && (int32_t)(mc_millis() - dirty_contacts_expiry) > 0) { save_contacts(); dirty_contacts_expiry = 0; }
	}
}

int main(void)
{
	char line[1024];
	uint8_t buf[512];
	bool started = false;

	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "IDENT ", 6)) {
			char *sp = strchr(line + 6, ' ');
			uint8_t prv[64], pub[32];
			unhex(line + 6, prv); unhex(sp + 1, pub);
			memcpy(stored_id.prv_key, prv, 64); memcpy(stored_id.pub_key, pub, 32); have_id = true;
		} else {
			if (!started) {   /* same startup order as companion_task() */
				started = true;
				mc_crypto_init();
				mc_store_load_identity(&mc_self_id);
				prefs_set_defaults(&prefs);
				prefs_sanitise();
				apply_prefs_to_mesh();
				chat_reset_contacts();
				chat_init_channels();
				mc_mesh_begin();
			}
			if (!strncmp(line, "CMD ", 4)) {
				int n = unhex(line + 4, buf);
				fr_t *f = &app_to_dev[a2d_tail++ % MAXQ];
				f->len = n; memcpy(f->buf, buf, n);
				run_ms(100);
			} else if (!strncmp(line, "RX ", 3)) {
				char *sp = strchr(line + 3, ' ');
				int n = unhex(line + 3, buf);
				rxp_t *p = &rx_q[rx_tail++ % MAXQ];
				p->len = n; memcpy(p->buf, buf, n); p->snr = sp ? (int8_t)atoi(sp + 1) : 20;
				run_ms(50);
			} else if (!strncmp(line, "ADVANCE ", 8)) {
				run_ms(atoi(line + 8));
			} else if (!strncmp(line, "MARK", 4)) {
				printf("%s\n", line);
			}
		}
	}
	return 0;
}
