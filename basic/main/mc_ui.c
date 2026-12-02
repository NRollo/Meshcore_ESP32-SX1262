/* Status display for the MeshCore companion: ILI9341 (esp_lcd) + LVGL.
 * Three screens rotate automatically: status, messages, recently heard nodes.
 * The display is output only; the phone app remains the way to read and send messages. */

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"

#include "mc_crypto.h"
#include "mc_text.h"
#include "mc_ui.h"

/* An sdkconfig generated before this option existed lacks it; use the Kconfig default then. */
#ifndef CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO
#define CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO 0
#endif

static const char *TAG = "MC_UI";

/* The radio owns one SPI host (ra01s); the display takes the other one. */
#if CONFIG_SPI3_HOST
#define DISPLAY_HOST SPI2_HOST
#else
#define DISPLAY_HOST SPI3_HOST
#endif

/* Boolean Kconfig options that are off are not defined at all, so give them values. */
#if CONFIG_MESHCORE_DISPLAY_SWAP_XY
#define DISP_SWAP_XY true
#else
#define DISP_SWAP_XY false
#endif
#if CONFIG_MESHCORE_DISPLAY_MIRROR_X
#define DISP_MIRROR_X true
#else
#define DISP_MIRROR_X false
#endif
#if CONFIG_MESHCORE_DISPLAY_MIRROR_Y
#define DISP_MIRROR_Y true
#else
#define DISP_MIRROR_Y false
#endif
#if CONFIG_MESHCORE_DISPLAY_INVERT
#define DISP_INVERT true
#else
#define DISP_INVERT false
#endif
#if CONFIG_MESHCORE_DISPLAY_BL_ACTIVE_HIGH
#define DISP_BL_ACTIVE_HIGH true
#else
#define DISP_BL_ACTIVE_HIGH false
#endif

#define HRES (DISP_SWAP_XY ? 320 : 240)
#define VRES (DISP_SWAP_XY ? 240 : 320)

#define BAR_HEIGHT     26
#define FOOTER_HEIGHT  22
#define NUM_PAGES      3
#define PAGE_STATUS    0
#define PAGE_MESSAGES  1
#define PAGE_HEARD     2

#define MAX_MESSAGES   6
#define MAX_HEARD      12
#define MESSAGE_HOLD_MS (3 * CONFIG_MESHCORE_DISPLAY_PAGE_SECS * 1000)   /* a new message keeps its screen longer */

typedef struct {
	char    who[32];
	char    text[MC_MAX_TEXT_LEN + 1];
	bool    channel;
	uint8_t hops;
	int8_t  snr_x4;
	uint32_t rx_ms;
} message_t;

typedef struct {
	char    name[32];
	uint8_t type;
	uint8_t hops;
	bool    is_new;
	uint32_t rx_ms;
} heard_t;

static QueueHandle_t message_queue, advert_queue, status_queue;
static message_t messages[MAX_MESSAGES];   /* newest first */
static int       num_messages;
static heard_t   heard[MAX_HEARD];         /* most recent first */
static int       num_heard;
static mc_ui_status_t status;
static bool      have_status;

static lv_obj_t *bar_name, *bar_ble;
static lv_obj_t *pages[NUM_PAGES];
static lv_obj_t *status_label, *heard_label;
static lv_obj_t *cards[MAX_MESSAGES], *card_head[MAX_MESSAGES], *card_body[MAX_MESSAGES];
static lv_obj_t *dots[NUM_PAGES];
static int       current_page = -1;

/* ---------------------------------------------------------------- text helpers */

/* LVGL's built-in fonts are ASCII only, so all text goes through mc_ascii_fold(). */
#define ascii_fold mc_ascii_fold

static void format_age(char *out, size_t size, uint32_t age_ms)
{
	uint32_t s = age_ms / 1000;
	if (s < 10) snprintf(out, size, "now");
	else if (s < 60) snprintf(out, size, "%us", (unsigned)s);
	else if (s < 3600) snprintf(out, size, "%um", (unsigned)(s / 60));
	else if (s < 86400) snprintf(out, size, "%uh", (unsigned)(s / 3600));
	else snprintf(out, size, "%ud", (unsigned)(s / 86400));
}

static void format_hops(char *out, size_t size, uint8_t hops)
{
	if (hops == 0xFF || (hops & 63) == 0) snprintf(out, size, "direct");
	else snprintf(out, size, "%u hop%s", hops & 63, (hops & 63) == 1 ? "" : "s");
}

static const char *type_name(uint8_t type)
{
	switch (type) {
	case ADV_TYPE_CHAT:     return "chat";
	case ADV_TYPE_REPEATER: return "rptr";
	case ADV_TYPE_ROOM:     return "room";
	case ADV_TYPE_SENSOR:   return "sens";
	default:                return "node";
	}
}

/* ---------------------------------------------------------------- public API (called from the mesh task) */

void mc_ui_update_status(const mc_ui_status_t *s)
{
	if (status_queue) xQueueOverwrite(status_queue, s);
}

void mc_ui_post_message(const char *who, const char *text, bool channel, uint8_t hops, int8_t snr_x4)
{
	if (!message_queue) return;
	message_t m;
	memset(&m, 0, sizeof(m));
#if CONFIG_MESHCORE_DISPLAY_HIDE_MESSAGES
	ascii_fold(m.text, sizeof(m.text), "(message hidden)");
#else
	ascii_fold(m.text, sizeof(m.text), text);
#endif
	ascii_fold(m.who, sizeof(m.who), who);
	m.channel = channel;
	m.hops = hops;
	m.snr_x4 = snr_x4;
	xQueueSend(message_queue, &m, 0);   /* the display may drop events when it falls behind */
}

void mc_ui_post_advert(const char *name, uint8_t type, uint8_t hops, bool is_new)
{
	if (!advert_queue) return;
	heard_t h;
	memset(&h, 0, sizeof(h));
	ascii_fold(h.name, sizeof(h.name), name);
	h.type = type;
	h.hops = hops;
	h.is_new = is_new;
	xQueueSend(advert_queue, &h, 0);
}

/* ---------------------------------------------------------------- hardware */

static void backlight_set(bool on)
{
#if CONFIG_MESHCORE_DISPLAY_BL_GPIO >= 0
	gpio_set_level(CONFIG_MESHCORE_DISPLAY_BL_GPIO, on == DISP_BL_ACTIVE_HIGH);
#else
	(void)on;
#endif
}

static lv_display_t *display_init(void)
{
#if CONFIG_MESHCORE_DISPLAY_BL_GPIO >= 0
	gpio_config_t bl = {
		.pin_bit_mask = 1ULL << CONFIG_MESHCORE_DISPLAY_BL_GPIO,
		.mode = GPIO_MODE_OUTPUT,
	};
	ESP_ERROR_CHECK(gpio_config(&bl));
	backlight_set(false);   /* stay dark until the first frame is drawn */
#endif

	const spi_bus_config_t bus = {
		.mosi_io_num = CONFIG_MESHCORE_DISPLAY_MOSI_GPIO,
		.miso_io_num = -1,
		.sclk_io_num = CONFIG_MESHCORE_DISPLAY_SCLK_GPIO,
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		.max_transfer_sz = HRES * 40 * sizeof(uint16_t),
	};
	esp_err_t err = spi_bus_initialize(DISPLAY_HOST, &bus, SPI_DMA_CH_AUTO);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
		return NULL;
	}

	esp_lcd_panel_io_handle_t io = NULL;
	const esp_lcd_panel_io_spi_config_t io_cfg = {
		.dc_gpio_num = CONFIG_MESHCORE_DISPLAY_DC_GPIO,
		.cs_gpio_num = CONFIG_MESHCORE_DISPLAY_CS_GPIO,
		.pclk_hz = CONFIG_MESHCORE_DISPLAY_SPI_MHZ * 1000 * 1000,
		.lcd_cmd_bits = 8,
		.lcd_param_bits = 8,
		.spi_mode = 0,
		.trans_queue_depth = 10,
	};
	err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)DISPLAY_HOST, &io_cfg, &io);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "Panel IO init failed: %s", esp_err_to_name(err));
		return NULL;
	}

	esp_lcd_panel_handle_t panel = NULL;
	const esp_lcd_panel_dev_config_t panel_cfg = {
		.reset_gpio_num = CONFIG_MESHCORE_DISPLAY_RST_GPIO,
#if CONFIG_MESHCORE_DISPLAY_BGR
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
#else
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
#endif
		.bits_per_pixel = 16,
	};
	err = esp_lcd_new_panel_ili9341(io, &panel_cfg, &panel);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "ILI9341 init failed: %s", esp_err_to_name(err));
		return NULL;
	}
	esp_lcd_panel_reset(panel);
	esp_lcd_panel_init(panel);
	esp_lcd_panel_invert_color(panel, DISP_INVERT);
	esp_lcd_panel_swap_xy(panel, DISP_SWAP_XY);
	esp_lcd_panel_mirror(panel, DISP_MIRROR_X, DISP_MIRROR_Y);
	esp_lcd_panel_disp_on_off(panel, true);

	lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
	lvgl_cfg.task_priority = 3;   /* below the mesh task, so drawing never delays radio polling */
#if !CONFIG_FREERTOS_UNICORE
	lvgl_cfg.task_affinity = 1;   /* the BLE host lives on core 0 */
#endif
	if (lvgl_port_init(&lvgl_cfg) != ESP_OK) {
		ESP_LOGE(TAG, "LVGL port init failed");
		return NULL;
	}

	const lvgl_port_display_cfg_t disp_cfg = {
		.io_handle = io,
		.panel_handle = panel,
		.buffer_size = HRES * 40,
		.double_buffer = true,
		.hres = HRES,
		.vres = VRES,
		.monochrome = false,
		.rotation = {
			.swap_xy = DISP_SWAP_XY,
			.mirror_x = DISP_MIRROR_X,
			.mirror_y = DISP_MIRROR_Y,
		},
		.flags = {
			.buff_dma = true,
			.swap_bytes = true,   /* LVGL renders RGB565 in host byte order, the panel wants big endian */
		},
	};
	return lvgl_port_add_disp(&disp_cfg);
}

/* ---------------------------------------------------------------- widgets */

static lv_obj_t *new_page(lv_obj_t *parent)
{
	lv_obj_t *page = lv_obj_create(parent);
	lv_obj_set_size(page, HRES, VRES - BAR_HEIGHT - FOOTER_HEIGHT);
	lv_obj_set_pos(page, 0, BAR_HEIGHT);
	lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(page, 0, 0);
	lv_obj_set_style_radius(page, 0, 0);
	lv_obj_set_style_pad_all(page, 6, 0);
	lv_obj_set_scrollable(page, false);
	return page;
}

static void build_ui(lv_display_t *disp)
{
	lv_theme_t *theme = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_ORANGE),
	                                          true, &lv_font_montserrat_14);
	lv_display_set_theme(disp, theme);

	lv_obj_t *scr = lv_screen_active();
	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_scrollable(scr, false);

	/* title bar */
	lv_obj_t *bar = lv_obj_create(scr);
	lv_obj_set_size(bar, HRES, BAR_HEIGHT);
	lv_obj_set_pos(bar, 0, 0);
	lv_obj_set_style_bg_color(bar, lv_palette_darken(LV_PALETTE_BLUE, 3), 0);
	lv_obj_set_style_radius(bar, 0, 0);
	lv_obj_set_style_border_width(bar, 0, 0);
	lv_obj_set_style_pad_all(bar, 0, 0);
	lv_obj_set_scrollable(bar, false);
	bar_name = lv_label_create(bar);
	lv_obj_set_style_text_font(bar_name, &lv_font_montserrat_16, 0);
	lv_obj_align(bar_name, LV_ALIGN_LEFT_MID, 8, 0);
	lv_label_set_text(bar_name, "MeshCore");
	bar_ble = lv_label_create(bar);
	lv_obj_set_style_text_font(bar_ble, &lv_font_montserrat_16, 0);
	lv_obj_align(bar_ble, LV_ALIGN_RIGHT_MID, -8, 0);
	lv_label_set_text(bar_ble, LV_SYMBOL_BLUETOOTH);

	/* status page */
	pages[PAGE_STATUS] = new_page(scr);
	status_label = lv_label_create(pages[PAGE_STATUS]);
	lv_obj_set_width(status_label, lv_pct(100));
	lv_obj_set_style_text_line_space(status_label, 4, 0);
	lv_label_set_text(status_label, "Starting...");

	/* message page: one card per message */
	pages[PAGE_MESSAGES] = new_page(scr);
	lv_obj_set_flex_flow(pages[PAGE_MESSAGES], LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(pages[PAGE_MESSAGES], 4, 0);
	for (int i = 0; i < MAX_MESSAGES; i++) {
		cards[i] = lv_obj_create(pages[PAGE_MESSAGES]);
		lv_obj_set_width(cards[i], lv_pct(100));
		lv_obj_set_height(cards[i], LV_SIZE_CONTENT);
		lv_obj_set_style_pad_all(cards[i], 4, 0);
		lv_obj_set_style_pad_row(cards[i], 2, 0);
		lv_obj_set_style_bg_color(cards[i], lv_palette_darken(LV_PALETTE_GREY, 4), 0);
		lv_obj_set_style_border_width(cards[i], 0, 0);
		lv_obj_set_style_radius(cards[i], 4, 0);
		lv_obj_set_scrollable(cards[i], false);
		lv_obj_set_flex_flow(cards[i], LV_FLEX_FLOW_COLUMN);
		card_head[i] = lv_label_create(cards[i]);
		lv_obj_set_width(card_head[i], lv_pct(100));
		lv_obj_set_style_text_color(card_head[i], lv_palette_lighten(LV_PALETTE_LIGHT_BLUE, 1), 0);
		card_body[i] = lv_label_create(cards[i]);
		lv_obj_set_width(card_body[i], lv_pct(100));
		/* two lines at most: the phone app has the full text, the screen has to show several messages */
		lv_obj_set_height(card_body[i], 2 * lv_font_get_line_height(&lv_font_montserrat_14));
		lv_label_set_long_mode(card_body[i], LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_hidden(cards[i], true);
	}

	/* heard page */
	pages[PAGE_HEARD] = new_page(scr);
	heard_label = lv_label_create(pages[PAGE_HEARD]);
	lv_obj_set_width(heard_label, lv_pct(100));
	lv_obj_set_style_text_line_space(heard_label, 4, 0);
	lv_label_set_text(heard_label, "");

	/* page dots */
	lv_obj_t *footer = lv_obj_create(scr);
	lv_obj_set_size(footer, HRES, FOOTER_HEIGHT);
	lv_obj_set_pos(footer, 0, VRES - FOOTER_HEIGHT);
	lv_obj_set_style_bg_opa(footer, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(footer, 0, 0);
	lv_obj_set_style_pad_all(footer, 0, 0);
	lv_obj_set_scrollable(footer, false);
	lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(footer, 10, 0);
	for (int i = 0; i < NUM_PAGES; i++) {
		dots[i] = lv_obj_create(footer);
		lv_obj_set_size(dots[i], 8, 8);
		lv_obj_set_style_radius(dots[i], LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_border_width(dots[i], 0, 0);
		lv_obj_set_scrollable(dots[i], false);
	}
}

static void show_page(int page)
{
	for (int i = 0; i < NUM_PAGES; i++) {
		lv_obj_set_hidden(pages[i], i != page);
		lv_obj_set_style_bg_color(dots[i], i == page ? lv_palette_main(LV_PALETTE_LIGHT_BLUE) : lv_palette_darken(LV_PALETTE_GREY, 2), 0);
	}
	current_page = page;
}

/* ---------------------------------------------------------------- rendering */

static void render_bar(void)
{
	char name[48];
	ascii_fold(name, sizeof(name), have_status && status.node_name[0] ? status.node_name : "MeshCore");
	lv_label_set_text(bar_name, name);
	lv_obj_set_style_text_color(bar_ble, have_status && status.ble_connected ? lv_palette_main(LV_PALETTE_LIGHT_GREEN)
	                                                                          : lv_palette_darken(LV_PALETTE_GREY, 1), 0);
}

static void render_status(void)
{
	if (!have_status) return;
	char text[460], node[48], phone[40];
	uint32_t up = status.uptime_secs;
	ascii_fold(node, sizeof(node), status.node_name);
	if (status.ble_connected) {
		char peer[40];
		ascii_fold(peer, sizeof(peer), status.ble_peer);
		if (peer[0]) snprintf(phone, sizeof(phone), "Connected to '%.22s'", peer);
		else snprintf(phone, sizeof(phone), "Connected");
	}
	else if (status.ble_pin) snprintf(phone, sizeof(phone), "pair with PIN %06u", (unsigned)status.ble_pin);
	else snprintf(phone, sizeof(phone), "waiting (no PIN)");   /* only shown while no phone is connected */
	snprintf(text, sizeof(text),
	         "Node: %s\n"
	         "Phone: %s\n"
	         "%u.%03u MHz   BW %u.%u kHz\n"
	         "SF%u   CR 4/%u   TX %d dBm\n"
	         "RSSI %d   SNR %.1f   noise %d\n"
	         "Contacts %u%s\n"
	         "rx %u   tx %u   waiting %u\n"
	         "Uptime %ud %uh %um",
	         node,
	         phone,
	         (unsigned)(status.freq_khz / 1000), (unsigned)(status.freq_khz % 1000),
	         (unsigned)(status.bw_hz / 1000), (unsigned)((status.bw_hz % 1000) / 100),
	         status.sf, status.cr, status.tx_power_dbm,
	         status.rssi, status.snr_x4 / 4.0f, status.noise_floor,
	         (unsigned)status.num_contacts, status.repeating ? "  (repeating)" : "",
	         (unsigned)status.pkts_recv, (unsigned)status.pkts_sent, status.messages_waiting,
	         (unsigned)(up / 86400), (unsigned)((up % 86400) / 3600), (unsigned)((up % 3600) / 60));
	lv_label_set_text(status_label, text);
}

static void render_messages(void)
{
	uint32_t now = mc_millis();
	for (int i = 0; i < MAX_MESSAGES; i++) {
		if (i >= num_messages) {
			if (i == 0) {   /* placeholder card */
				lv_label_set_text(card_head[0], "No messages yet");
				lv_label_set_text(card_body[0], "Messages sent to this node or heard on your channels appear here.");
				lv_obj_set_hidden(cards[0], false);
			} else {
				lv_obj_set_hidden(cards[i], true);
			}
			continue;
		}
		const message_t *m = &messages[i];
		char age[12], hops[16], head[96];
		format_age(age, sizeof(age), now - m->rx_ms);
		format_hops(hops, sizeof(hops), m->hops);
		snprintf(head, sizeof(head), "%s%s   %s, %s", m->channel ? "# " : "", m->who, hops, age);
		lv_label_set_text(card_head[i], head);
		lv_label_set_text(card_body[i], m->text);
		lv_obj_set_hidden(cards[i], false);
	}
}

static void render_heard(void)
{
	char text[MAX_HEARD * 64];
	size_t n = 0;
	uint32_t now = mc_millis();
	text[0] = 0;
	if (num_heard == 0) {
		snprintf(text, sizeof(text), "No adverts heard yet.");
	}
	for (int i = 0; i < num_heard && n + 64 < sizeof(text); i++) {
		char age[12], hops[16];
		format_age(age, sizeof(age), now - heard[i].rx_ms);
		format_hops(hops, sizeof(hops), heard[i].hops);
		n += snprintf(text + n, sizeof(text) - n, "%s%.18s (%s, %s, %s)\n", heard[i].is_new ? "+ " : "", heard[i].name,
		              type_name(heard[i].type), hops, age);
	}
	lv_label_set_text(heard_label, text);
}

static void render_current(void)
{
	render_bar();
	switch (current_page) {
	case PAGE_STATUS:   render_status(); break;
	case PAGE_MESSAGES: render_messages(); break;
	case PAGE_HEARD:    render_heard(); break;
	}
}

/* ---------------------------------------------------------------- task */

static void push_message(const message_t *m)
{
	memmove(&messages[1], &messages[0], (MAX_MESSAGES - 1) * sizeof(messages[0]));
	messages[0] = *m;
	messages[0].rx_ms = mc_millis();
	if (num_messages < MAX_MESSAGES) num_messages++;
}

static void push_heard(const heard_t *h)
{
	int idx = num_heard < MAX_HEARD ? num_heard : MAX_HEARD - 1;
	for (int i = 0; i < num_heard; i++) {   /* a node already in the list moves to the top */
		if (strcmp(heard[i].name, h->name) == 0) { idx = i; break; }
	}
	memmove(&heard[1], &heard[0], idx * sizeof(heard[0]));
	heard[0] = *h;
	heard[0].rx_ms = mc_millis();
	if (idx == num_heard && num_heard < MAX_HEARD) num_heard++;
}

static void ui_task(void *arg)
{
	lv_display_t *disp = display_init();
	if (!disp) {
		ESP_LOGE(TAG, "Display initialisation failed; continuing without it");
		vTaskDelete(NULL);
		return;
	}

	lvgl_port_lock(0);
	build_ui(disp);
	show_page(PAGE_STATUS);
	render_current();
	lvgl_port_unlock();
	backlight_set(true);
	ESP_LOGI(TAG, "Display ready (%dx%d)", HRES, VRES);

	uint32_t page_since = mc_millis(), page_hold = CONFIG_MESHCORE_DISPLAY_PAGE_SECS * 1000;
	uint32_t last_render = 0, last_activity = mc_millis();
	bool backlight_on = true;
	bool last_ble = false;
	bool manual = false;   /* set by the first button press: automatic page changes stop for good */
	bool button_was_down = false;
	uint32_t button_locked_until = 0;
	(void)last_activity;   /* only used with a backlight timeout */
	(void)button_was_down;
	(void)button_locked_until;

#if CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO >= 0
	const gpio_config_t button = {
		.pin_bit_mask = 1ULL << CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO,
		.mode = GPIO_MODE_INPUT,
		.pull_up_en = GPIO_PULLUP_ENABLE,   /* the button pulls the pin to ground */
	};
	gpio_config(&button);
#endif

	while (1) {
		bool dirty = false;
		bool wake = false;
		int want_page = -1;   /* LVGL objects are only touched with the port lock held, below */
		message_t m;
		heard_t h;
		mc_ui_status_t s;
		uint32_t now = mc_millis();

		while (xQueueReceive(message_queue, &m, 0) == pdTRUE) {
			push_message(&m);
			wake = dirty = true;
			if (!manual) {   /* jump to a new message unless the user is in control */
				want_page = PAGE_MESSAGES;
				page_since = now;
				page_hold = MESSAGE_HOLD_MS;
			}
		}
		while (xQueueReceive(advert_queue, &h, 0) == pdTRUE) {
			push_heard(&h);
			dirty = true;
		}
		if (xQueueReceive(status_queue, &s, 0) == pdTRUE) {
			if (have_status && s.ble_connected != last_ble) {
				wake = true;
				if (!s.ble_connected && !manual) {   /* the phone left: show the status page, which has the pairing PIN */
					want_page = PAGE_STATUS;
					page_since = now;
					page_hold = MESSAGE_HOLD_MS;
				}
			}
			last_ble = s.ble_connected;
			status = s;
			have_status = true;
			dirty = true;
		}

#if CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO >= 0
		bool down = gpio_get_level(CONFIG_MESHCORE_DISPLAY_BUTTON_GPIO) == 0;
		if (down && !button_was_down && (int32_t)(now - button_locked_until) >= 0) {   /* a new press, debounced */
			button_locked_until = now + 250;
			wake = true;
			if (backlight_on) {   /* a press on a dark screen only wakes it */
				manual = true;
				want_page = (current_page + 1) % NUM_PAGES;
				dirty = true;
			}
		}
		button_was_down = down;
#endif

		if (!manual && now - page_since >= page_hold) {   /* rotate */
			want_page = (current_page + 1) % NUM_PAGES;
			page_since = now;
			page_hold = CONFIG_MESHCORE_DISPLAY_PAGE_SECS * 1000;
			dirty = true;
		}

		if (wake) {
			last_activity = now;
			if (!backlight_on) { backlight_set(true); backlight_on = true; }
		}
#if CONFIG_MESHCORE_DISPLAY_BL_TIMEOUT_SECS > 0 && CONFIG_MESHCORE_DISPLAY_BL_GPIO >= 0
		if (backlight_on && now - last_activity > CONFIG_MESHCORE_DISPLAY_BL_TIMEOUT_SECS * 1000) {
			backlight_set(false);
			backlight_on = false;
		}
#endif

		if (dirty || now - last_render >= 1000) {   /* the age labels change every second */
			if (lvgl_port_lock(100)) {
				if (want_page >= 0) show_page(want_page);
				render_current();
				lvgl_port_unlock();
				last_render = now;
			}
		}
		vTaskDelay(pdMS_TO_TICKS(50));   /* also the button polling interval */
	}
}

bool mc_ui_start(void)
{
	message_queue = xQueueCreate(8, sizeof(message_t));
	advert_queue = xQueueCreate(8, sizeof(heard_t));
	status_queue = xQueueCreate(1, sizeof(mc_ui_status_t));
	if (!message_queue || !advert_queue || !status_queue) return false;
	return xTaskCreate(ui_task, "MC_UI", 6144, NULL, 3, NULL) == pdPASS;
}
