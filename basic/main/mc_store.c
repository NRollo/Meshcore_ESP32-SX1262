#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "mc_crypto.h"
#include "mc_store.h"

static const char *TAG = "MC_STORE";

#define STORE_PARTITION  "mcstore"
#define STORE_NAMESPACE  "meshcore"
#define PREFS_KEY        "prefs"
#define IDENTITY_KEY     "id"

static const char *part_name = NULL;
static nvs_handle_t nvs;

/* Fixed on-flash layout of a contact (the runtime struct has extra cached state). */
typedef struct __attribute__((packed)) {
	uint8_t  pub_key[MC_PUB_KEY_SIZE];
	char     name[32];
	uint8_t  type, flags, out_path_len;
	uint8_t  out_path[MC_MAX_PATH_SIZE];
	uint32_t last_advert_timestamp, lastmod, sync_since;
	int32_t  gps_lat, gps_lon;
} stored_contact_t;

static void key_for(char key[16], char prefix, const uint8_t pub_key[MC_PUB_KEY_SIZE])
{
	key[0] = prefix;
	mc_to_hex(&key[1], pub_key, 6);   /* 6 byte prefix keeps the key within NVS's 15 character limit */
}

static bool open_store(void)
{
	esp_err_t err = nvs_open_from_partition(part_name, STORE_NAMESPACE, NVS_READWRITE, &nvs);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "nvs_open_from_partition(%s) failed: %s", part_name, esp_err_to_name(err));
		return false;
	}
	return true;
}

bool mc_store_init(void)
{
	const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, STORE_PARTITION);
	if (p) {
		part_name = STORE_PARTITION;
		esp_err_t err = nvs_flash_init_partition(part_name);
		if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
			ESP_ERROR_CHECK(nvs_flash_erase_partition(part_name));
			err = nvs_flash_init_partition(part_name);
		}
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "Cannot initialise partition %s: %s", part_name, esp_err_to_name(err));
			return false;
		}
	} else {
		part_name = NVS_DEFAULT_PART_NAME;   /* already initialised by app_main */
		ESP_LOGW(TAG, "No \"%s\" partition; using the default NVS partition (small, limits the contact count)", STORE_PARTITION);
	}
	return open_store();
}

void mc_store_commit(void)
{
	nvs_commit(nvs);
}

bool mc_store_format(void)
{
	/* Factory reset: wipes the whole partition (including BLE bonds when it is the shared default one). */
	nvs_close(nvs);
	esp_err_t err = nvs_flash_erase_partition(part_name);
	if (err == ESP_OK) err = nvs_flash_init_partition(part_name);
	return err == ESP_OK && open_store();
}

bool mc_store_load_identity(mc_local_identity_t *id)
{
	size_t len = sizeof(*id);
	if (nvs_get_blob(nvs, IDENTITY_KEY, id, &len) != ESP_OK || len != sizeof(*id)) return false;
	return true;
}

bool mc_store_save_identity(const mc_local_identity_t *id)
{
	if (nvs_set_blob(nvs, IDENTITY_KEY, id, sizeof(*id)) != ESP_OK) return false;
	return nvs_commit(nvs) == ESP_OK;
}

bool mc_store_load_prefs(void *buf, size_t len)
{
	size_t stored = 0;
	if (nvs_get_blob(nvs, PREFS_KEY, NULL, &stored) != ESP_OK || stored != len) return false;
	return nvs_get_blob(nvs, PREFS_KEY, buf, &len) == ESP_OK;
}

bool mc_store_save_prefs(const void *buf, size_t len)
{
	if (nvs_set_blob(nvs, PREFS_KEY, buf, len) != ESP_OK) return false;
	return nvs_commit(nvs) == ESP_OK;
}

int mc_store_load_contacts(mc_contact_t *dest, int max)
{
	int n = 0;
	nvs_iterator_t it = NULL;
	esp_err_t res = nvs_entry_find_in_handle(nvs, NVS_TYPE_BLOB, &it);
	while (res == ESP_OK && n < max) {
		nvs_entry_info_t info;
		nvs_entry_info(it, &info);
		if (info.key[0] == 'c' && strlen(info.key) == 13) {
			stored_contact_t s;
			size_t len = sizeof(s);
			if (nvs_get_blob(nvs, info.key, &s, &len) == ESP_OK && len == sizeof(s)) {
				mc_contact_t *c = &dest[n++];
				memset(c, 0, sizeof(*c));
				memcpy(c->id.pub_key, s.pub_key, MC_PUB_KEY_SIZE);
				memcpy(c->name, s.name, sizeof(c->name));
				c->name[sizeof(c->name) - 1] = 0;
				c->type = s.type;
				c->flags = s.flags;
				c->out_path_len = s.out_path_len;
				memcpy(c->out_path, s.out_path, MC_MAX_PATH_SIZE);
				c->last_advert_timestamp = s.last_advert_timestamp;
				c->lastmod = s.lastmod;
				c->sync_since = s.sync_since;
				c->gps_lat = s.gps_lat;
				c->gps_lon = s.gps_lon;
			}
		}
		res = nvs_entry_next(&it);
	}
	nvs_release_iterator(it);
	return n;
}

bool mc_store_save_contact(const mc_contact_t *c)
{
	stored_contact_t s;
	char key[16];

	memset(&s, 0, sizeof(s));
	memcpy(s.pub_key, c->id.pub_key, MC_PUB_KEY_SIZE);
	memcpy(s.name, c->name, sizeof(s.name));
	s.type = c->type;
	s.flags = c->flags;
	s.out_path_len = c->out_path_len;
	memcpy(s.out_path, c->out_path, MC_MAX_PATH_SIZE);
	s.last_advert_timestamp = c->last_advert_timestamp;
	s.lastmod = c->lastmod;
	s.sync_since = c->sync_since;
	s.gps_lat = c->gps_lat;
	s.gps_lon = c->gps_lon;

	key_for(key, 'c', c->id.pub_key);
	return nvs_set_blob(nvs, key, &s, sizeof(s)) == ESP_OK;   /* unchanged data is not rewritten */
}

void mc_store_delete_contact(const uint8_t pub_key[MC_PUB_KEY_SIZE])
{
	char key[16];
	key_for(key, 'c', pub_key);
	nvs_erase_key(nvs, key);
	key_for(key, 'a', pub_key);
	nvs_erase_key(nvs, key);
	nvs_commit(nvs);
}

int mc_store_get_advert(const uint8_t pub_key[MC_PUB_KEY_SIZE], uint8_t *dest, size_t max)
{
	char key[16];
	size_t len = max;
	key_for(key, 'a', pub_key);
	if (nvs_get_blob(nvs, key, dest, &len) != ESP_OK) return 0;
	return (int)len;
}

bool mc_store_put_advert(const uint8_t pub_key[MC_PUB_KEY_SIZE], const uint8_t *data, size_t len)
{
	char key[16];
	key_for(key, 'a', pub_key);
	return nvs_set_blob(nvs, key, data, len) == ESP_OK;
}

bool mc_store_load_channel(int idx, char name[32], uint8_t secret[MC_PUB_KEY_SIZE])
{
	char key[16];
	uint8_t buf[32 + MC_PUB_KEY_SIZE];
	size_t len = sizeof(buf);
	snprintf(key, sizeof(key), "ch%d", idx);
	if (nvs_get_blob(nvs, key, buf, &len) != ESP_OK || len != sizeof(buf)) return false;
	memcpy(name, buf, 32);
	name[31] = 0;
	memcpy(secret, buf + 32, MC_PUB_KEY_SIZE);
	return true;
}

bool mc_store_save_channel(int idx, const char name[32], const uint8_t secret[MC_PUB_KEY_SIZE])
{
	char key[16];
	uint8_t buf[32 + MC_PUB_KEY_SIZE];
	snprintf(key, sizeof(key), "ch%d", idx);
	memcpy(buf, name, 32);
	memcpy(buf + 32, secret, MC_PUB_KEY_SIZE);
	if (nvs_set_blob(nvs, key, buf, sizeof(buf)) != ESP_OK) return false;
	return nvs_commit(nvs) == ESP_OK;
}

uint32_t mc_store_used_kb(void)
{
	nvs_stats_t st;
	if (nvs_get_stats(part_name, &st) != ESP_OK) return 0;
	return (uint32_t)(st.used_entries * 32 / 1024);
}

uint32_t mc_store_total_kb(void)
{
	nvs_stats_t st;
	if (nvs_get_stats(part_name, &st) != ESP_OK) return 0;
	return (uint32_t)(st.total_entries * 32 / 1024);
}
