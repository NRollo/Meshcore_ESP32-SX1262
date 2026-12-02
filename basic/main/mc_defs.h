#pragma once

/* Shared constants and types for the MeshCore companion firmware.
 * Wire formats follow the MeshCore documentation (docs/packet_format.md,
 * docs/payloads.md and docs/companion_protocol.md). All multi-byte integers
 * are little endian, which is also the native byte order of the ESP32 family.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define MC_PUB_KEY_SIZE         32
#define MC_PRV_KEY_SIZE         64
#define MC_SEED_SIZE            32
#define MC_SIGNATURE_SIZE       64
#define MC_MAX_ADVERT_DATA_SIZE 32
#define MC_CIPHER_KEY_SIZE      16
#define MC_CIPHER_BLOCK_SIZE    16
#define MC_CIPHER_MAC_SIZE      2
#define MC_PATH_HASH_SIZE       1
#define MC_MAX_HASH_SIZE        8

#define MC_MAX_PACKET_PAYLOAD   184
#define MC_MAX_PATH_SIZE        64
#define MC_MAX_TRANS_UNIT       255
#define MC_MAX_GROUP_DATA_LEN   (MC_MAX_PACKET_PAYLOAD - MC_CIPHER_BLOCK_SIZE - 3)
#define MC_MAX_TEXT_LEN         (10 * MC_CIPHER_BLOCK_SIZE)

#define MC_MAX_FRAME_SIZE       176
#define MC_OUT_PATH_UNKNOWN     0xFF

/* Packet header: [version:2][payload type:4][route type:2] */
#define PH_ROUTE_MASK  0x03
#define PH_TYPE_SHIFT  2
#define PH_TYPE_MASK   0x0F
#define PH_VER_SHIFT   6
#define PH_VER_MASK    0x03

#define ROUTE_TYPE_TRANSPORT_FLOOD   0x00
#define ROUTE_TYPE_FLOOD             0x01
#define ROUTE_TYPE_DIRECT            0x02
#define ROUTE_TYPE_TRANSPORT_DIRECT  0x03

#define PAYLOAD_TYPE_REQ         0x00
#define PAYLOAD_TYPE_RESPONSE    0x01
#define PAYLOAD_TYPE_TXT_MSG     0x02
#define PAYLOAD_TYPE_ACK         0x03
#define PAYLOAD_TYPE_ADVERT      0x04
#define PAYLOAD_TYPE_GRP_TXT     0x05
#define PAYLOAD_TYPE_GRP_DATA    0x06
#define PAYLOAD_TYPE_ANON_REQ    0x07
#define PAYLOAD_TYPE_PATH        0x08
#define PAYLOAD_TYPE_TRACE       0x09
#define PAYLOAD_TYPE_MULTIPART   0x0A
#define PAYLOAD_TYPE_CONTROL     0x0B
#define PAYLOAD_TYPE_RAW_CUSTOM  0x0F

#define PAYLOAD_VER_1            0x00

/* Advert appdata flags */
#define ADV_TYPE_NONE      0
#define ADV_TYPE_CHAT      1
#define ADV_TYPE_REPEATER  2
#define ADV_TYPE_ROOM      3
#define ADV_TYPE_SENSOR    4
#define ADV_LATLON_MASK    0x10
#define ADV_FEAT1_MASK     0x20
#define ADV_FEAT2_MASK     0x40
#define ADV_NAME_MASK      0x80

/* Text message types (upper six bits of the txt_type/attempt byte) */
#define TXT_TYPE_PLAIN         0
#define TXT_TYPE_CLI_DATA      1
#define TXT_TYPE_SIGNED_PLAIN  2
#define TXT_TYPE_CLI_COMMAND   3

#define REQ_TYPE_GET_STATUS          0x01
#define REQ_TYPE_KEEP_ALIVE          0x02
#define REQ_TYPE_GET_TELEMETRY_DATA  0x03

#define RESP_SERVER_LOGIN_OK  0

#define CTL_TYPE_NODE_DISCOVER_REQ   0x80
#define CTL_TYPE_NODE_DISCOVER_RESP  0x90

typedef struct {
	uint8_t  header;
	uint8_t  path_len;          /* bits 0-5: hash count, bits 6-7: hash size - 1 */
	uint16_t payload_len;
	uint16_t transport_codes[2];
	uint8_t  path[MC_MAX_PATH_SIZE];
	uint8_t  payload[MC_MAX_PACKET_PAYLOAD];
	int8_t   snr;               /* SNR * 4 of the received packet */
} mc_packet_t;

typedef struct {
	uint8_t pub_key[MC_PUB_KEY_SIZE];
} mc_identity_t;

typedef struct {
	uint8_t pub_key[MC_PUB_KEY_SIZE];
	uint8_t prv_key[MC_PRV_KEY_SIZE];
} mc_local_identity_t;

typedef struct {
	uint8_t hash[MC_PATH_HASH_SIZE];
	uint8_t secret[MC_PUB_KEY_SIZE];  /* 16 byte keys are zero padded */
} mc_group_channel_t;

typedef struct {
	mc_group_channel_t channel;
	char name[32];
} mc_channel_t;

typedef struct {
	mc_identity_t id;
	char     name[32];
	uint8_t  type;
	uint8_t  flags;
	uint8_t  out_path_len;
	bool     shared_secret_valid;
	uint8_t  out_path[MC_MAX_PATH_SIZE];
	uint32_t last_advert_timestamp;  /* by their clock */
	uint32_t lastmod;                /* by our clock */
	int32_t  gps_lat, gps_lon;       /* degrees * 1e6 */
	uint32_t sync_since;
	uint8_t  shared_secret[MC_PUB_KEY_SIZE];
} mc_contact_t;

static inline bool mc_contact_is_fav(const mc_contact_t *c)            { return c->flags & 0x01; }
static inline bool mc_contact_remote_cli_allowed(const mc_contact_t *c) { return c->flags & 0x10; }
