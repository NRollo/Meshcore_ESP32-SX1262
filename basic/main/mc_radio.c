#include <math.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "ra01s.h"
#include "mc_crypto.h"
#include "mc_radio.h"

static const char *TAG = "MC_RADIO";

#define RX_CONTINUOUS        0xFFFFFF
#define NUM_NOISE_SAMPLES    64
#define NOISE_SAMPLE_WINDOW  14      /* dB above the current floor still counted as noise */
#define NOISE_CALIB_INTERVAL_MS 2000

static uint8_t  cur_sf = 8;
static uint8_t  cur_cr = 5;
static uint32_t cur_bw_hz = 62500;
static uint16_t cur_preamble = 32;
static bool     rx_boosted = true;
static bool     tx_in_progress;

static int8_t   last_rssi, last_snr_x4;
static uint32_t n_recv, n_sent, n_recv_errors;

static int16_t  noise_floor;
static int      noise_samples;
static int32_t  noise_sum;

static uint32_t activity_at;          /* 0 when no channel activity is being tracked */
static bool     header_seen;

/* Longer preambles at low SF improve reliability, as in MeshCore. */
static uint16_t preamble_for_sf(uint8_t sf)
{
	return sf <= 8 ? 32 : 16;
}

static uint8_t bw_to_enum(uint32_t bw_hz)
{
	static const struct { uint32_t hz; uint8_t reg; } table[] = {
		{ 7800, SX126X_LORA_BW_7_8 },   { 10400, SX126X_LORA_BW_10_4 },  { 15600, SX126X_LORA_BW_15_6 },
		{ 20800, SX126X_LORA_BW_20_8 }, { 31250, SX126X_LORA_BW_31_25 }, { 41700, SX126X_LORA_BW_41_7 },
		{ 62500, SX126X_LORA_BW_62_5 }, { 125000, SX126X_LORA_BW_125_0 }, { 250000, SX126X_LORA_BW_250_0 },
		{ 500000, SX126X_LORA_BW_500_0 },
	};
	size_t best = 0;
	uint32_t best_diff = UINT32_MAX;
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		uint32_t diff = bw_hz > table[i].hz ? bw_hz - table[i].hz : table[i].hz - bw_hz;
		if (diff < best_diff) { best_diff = diff; best = i; }
	}
	cur_bw_hz = table[best].hz;
	return table[best].reg;
}

uint32_t mc_radio_airtime_ms(int len_bytes)
{
	/* Semtech LoRa time-on-air: explicit header, CRC on. */
	double tsym = (double)(1u << cur_sf) * 1000.0 / (double)cur_bw_hz;
	int de = (tsym >= 16.0) ? 1 : 0;
	int cr = cur_cr - 4;
	double preamble = (cur_preamble + (cur_sf < 7 ? 6.25 : 4.25)) * tsym;
	double num = 8.0 * len_bytes - 4.0 * cur_sf + 28.0 + 16.0;
	double den = 4.0 * (cur_sf - 2 * de);
	double n_payload = 8.0 + fmax(ceil(num / den) * (cr + 4), 0.0);
	return (uint32_t)ceil(preamble + n_payload * tsym);
}

static void apply_rx_gain(void)
{
	uint8_t gain = rx_boosted ? 0x96 : 0x94;
	WriteRegister(SX126X_REG_RX_GAIN, &gain, 1);
}

bool mc_radio_set_params(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr)
{
	if (sf < 5 || sf > 12 || cr < 5 || cr > 8) return false;

	/* let a transmission in flight finish: aborting it would leave the driver believing it is still sending */
	for (int i = 0; tx_in_progress && i < 5000 && !mc_radio_is_send_complete(); i++) vTaskDelay(1);
	tx_in_progress = false;

	uint8_t bw_reg = bw_to_enum(bw_hz);
	cur_sf = sf;
	cur_cr = cr;
	cur_preamble = preamble_for_sf(sf);

	/* ra01s always programs low data rate optimisation off, so redo the modulation params with it. */
	LoRaConfig(sf, bw_reg, cr - 4, cur_preamble, 0, true, false);
	uint8_t ldro = (((double)(1u << sf) * 1000.0 / (double)cur_bw_hz) >= 16.0) ? 1 : 0;
	SetStandby(SX126X_STANDBY_RC);
	SetSyncWord(SX126X_SYNC_WORD_PRIVATE);
	SetModulationParams(sf, bw_reg, cr - 4, ldro);
	SetRfFrequency(freq_khz * 1000);
	apply_rx_gain();
	SetRx(RX_CONTINUOUS);

	tx_in_progress = false;
	activity_at = 0;
	header_seen = false;
	noise_floor = 0;
	noise_samples = 0;
	noise_sum = 0;
	ESP_LOGI(TAG, "freq=%u kHz bw=%u Hz sf=%u cr=4/%u ldro=%u", (unsigned)freq_khz, (unsigned)cur_bw_hz, sf, cr, ldro);
	return true;
}

bool mc_radio_init(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, int8_t tx_power_dbm)
{
#if CONFIG_USE_TCXO
	float tcxo_voltage = 3.3f;
	bool use_ldo = true;
#else
	float tcxo_voltage = 0.0f;
	bool use_ldo = false;
#endif

	LoRaInit();
	if (LoRaBegin(freq_khz * 1000, tx_power_dbm, tcxo_voltage, use_ldo) != 0) {
		ESP_LOGE(TAG, "SX126x not detected");
		return false;
	}
	SetOvercurrentProtection(140.0);   /* the SX1262 PA needs 140 mA at +22 dBm */
	return mc_radio_set_params(freq_khz, bw_hz, sf, cr);
}

void mc_radio_set_tx_power(int8_t dbm)
{
	SetTxPower(dbm);
}

void mc_radio_set_rx_boosted_gain(bool enable)
{
	rx_boosted = enable;
	apply_rx_gain();
}

int mc_radio_recv(uint8_t *buf, int max_len, int8_t *snr_x4, int8_t *rssi_dbm)
{
	if (tx_in_progress) return 0;

	uint16_t irq = GetIrqStatus();
	if (!(irq & SX126X_IRQ_RX_DONE)) return 0;

	ClearIrqStatus(SX126X_IRQ_ALL);
	activity_at = 0;
	header_seen = false;
	if (irq & (SX126X_IRQ_CRC_ERR | SX126X_IRQ_HEADER_ERR)) {
		n_recv_errors++;
		return 0;
	}

	int len = ReadBuffer(buf, max_len);
	if (len <= 0) {
		n_recv_errors++;
		return 0;
	}

	uint8_t st[4];
	ReadCommand(SX126X_CMD_GET_PACKET_STATUS, st, 4);   /* status, RssiPkt, SnrPkt, SignalRssiPkt */
	last_snr_x4 = (int8_t)st[2];
	last_rssi = (int8_t)(-(int)(st[3] >> 1));
	if (snr_x4) *snr_x4 = last_snr_x4;
	if (rssi_dbm) *rssi_dbm = last_rssi;
	n_recv++;
	return len;
}

bool mc_radio_start_send(const uint8_t *buf, int len)
{
	if (tx_in_progress) return false;
	uint32_t timeout_ms = mc_radio_airtime_ms(len) * 3 / 2 + 100;
	if (!LoRaSendTimeout((uint8_t *)buf, len, SX126x_TXMODE_ASYNC, timeout_ms)) return false;
	tx_in_progress = true;
	return true;
}

bool mc_radio_is_send_complete(void)
{
	if (!tx_in_progress) return false;
	return ReceiveMode();   /* switches back to RX once TX_DONE or the timeout was signalled */
}

void mc_radio_on_send_finished(void)
{
	if (tx_in_progress) {
		tx_in_progress = false;
		n_sent++;
	}
	ClearIrqStatus(SX126X_IRQ_ALL);
	activity_at = 0;
	header_seen = false;
}

bool mc_radio_is_in_recv_mode(void)
{
	return !tx_in_progress;
}

/* Preamble/header IRQ flags can go stale; give up on them after a plausible packet duration. */
bool mc_radio_is_receiving(void)
{
	uint16_t irq = GetIrqStatus();
	uint32_t now = mc_millis();
	uint32_t tsym_ms = (uint32_t)((double)(1u << cur_sf) * 1000.0 / (double)cur_bw_hz) + 1;
	uint32_t preamble_ms = (cur_preamble + 12) * tsym_ms;
	uint32_t max_payload_ms = mc_radio_airtime_ms(MC_MAX_TRANS_UNIT);
	uint16_t activity_flags = SX126X_IRQ_PREAMBLE_DETECTED | SX126X_IRQ_HEADER_VALID |
	                          SX126X_IRQ_HEADER_ERR | SX126X_IRQ_SYNC_WORD_VALID;

	if (irq & SX126X_IRQ_HEADER_ERR) {
		ClearIrqStatus(activity_flags);
		activity_at = 0;
		header_seen = false;
		return false;
	}
	if (irq & SX126X_IRQ_HEADER_VALID) {
		if (!header_seen) { header_seen = true; activity_at = now; }
		if (now - activity_at > max_payload_ms) {
			ClearIrqStatus(activity_flags);
			activity_at = 0;
			header_seen = false;
			return false;
		}
		return true;
	}
	if (irq & SX126X_IRQ_PREAMBLE_DETECTED) {
		if (activity_at == 0) activity_at = now;
		if (now - activity_at > preamble_ms) {
			ClearIrqStatus(SX126X_IRQ_PREAMBLE_DETECTED);
			activity_at = 0;
			return false;
		}
		return true;
	}
	activity_at = 0;
	header_seen = false;
	return false;
}

void mc_radio_loop(void)
{
	static uint32_t next_calib;
	uint32_t now = mc_millis();

	if (noise_samples >= NUM_NOISE_SAMPLES) {
		if (noise_sum != 0) {
			noise_floor = (int16_t)(noise_sum / NUM_NOISE_SAMPLES);
			if (noise_floor < -120) noise_floor = -120;
			noise_sum = 0;
		}
		if ((int32_t)(now - next_calib) >= 0) {   /* resample periodically */
			noise_samples = 0;
			next_calib = now + NOISE_CALIB_INTERVAL_MS;
		}
		return;
	}
	if (tx_in_progress || mc_radio_is_receiving()) return;

	int rssi = -(int)(GetRssiInst() >> 1);
	if (rssi < noise_floor + NOISE_SAMPLE_WINDOW) {
		noise_samples++;
		noise_sum += rssi;
	}
}

int16_t  mc_radio_noise_floor(void)        { return noise_floor; }
int8_t   mc_radio_last_rssi(void)          { return last_rssi; }
int8_t   mc_radio_last_snr_x4(void)        { return last_snr_x4; }
uint32_t mc_radio_packets_recv(void)       { return n_recv; }
uint32_t mc_radio_packets_sent(void)       { return n_sent; }
uint32_t mc_radio_packets_recv_errors(void) { return n_recv_errors; }
