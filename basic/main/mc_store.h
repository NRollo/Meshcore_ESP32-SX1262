#pragma once

#include "mc_defs.h"

/* Persistent storage (NVS) for the identity, preferences, contacts and channels.
 * Uses the dedicated "mcstore" NVS partition when the partition table has one,
 * otherwise the default "nvs" partition. */

bool mc_store_init(void);
void mc_store_commit(void);
bool mc_store_format(void);

bool mc_store_load_identity(mc_local_identity_t *id);
bool mc_store_save_identity(const mc_local_identity_t *id);

bool mc_store_load_prefs(void *buf, size_t len);   /* fails unless the stored size matches */
bool mc_store_save_prefs(const void *buf, size_t len);

/* Contacts are keyed by public key. load returns the number read (at most max). */
int  mc_store_load_contacts(mc_contact_t *dest, int max);
bool mc_store_save_contact(const mc_contact_t *c);   /* call mc_store_commit() when done */
void mc_store_delete_contact(const uint8_t pub_key[MC_PUB_KEY_SIZE]);

/* Last raw advert of a contact (signature + appdata), used to share/export it. */
int  mc_store_get_advert(const uint8_t pub_key[MC_PUB_KEY_SIZE], uint8_t *dest, size_t max);
bool mc_store_put_advert(const uint8_t pub_key[MC_PUB_KEY_SIZE], const uint8_t *data, size_t len);

bool mc_store_load_channel(int idx, char name[32], uint8_t secret[MC_PUB_KEY_SIZE]);
bool mc_store_save_channel(int idx, const char name[32], const uint8_t secret[MC_PUB_KEY_SIZE]);

uint32_t mc_store_used_kb(void);
uint32_t mc_store_total_kb(void);
