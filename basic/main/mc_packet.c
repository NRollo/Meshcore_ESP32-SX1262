#include <string.h>

#include "mc_packet.h"
#include "mc_crypto.h"

bool mc_path_len_valid(uint8_t path_len)
{
	uint8_t hash_count = path_len & 63;
	uint8_t hash_size = (path_len >> 6) + 1;
	if (hash_size == 4) return false;   /* reserved */
	return hash_count * hash_size <= MC_MAX_PATH_SIZE;
}

size_t mc_path_write(uint8_t *dest, const uint8_t *src, uint8_t path_len)
{
	size_t len = (size_t)(path_len & 63) * ((path_len >> 6) + 1);
	if (len > MC_MAX_PATH_SIZE) return 0;
	memcpy(dest, src, len);
	return len;
}

uint8_t mc_path_copy(uint8_t *dest, const uint8_t *src, uint8_t path_len)
{
	mc_path_write(dest, src, path_len);
	return path_len;
}

int mc_pkt_raw_length(const mc_packet_t *p)
{
	return 2 + mc_pkt_path_byte_len(p) + p->payload_len + (mc_pkt_has_transport_codes(p) ? 4 : 0);
}

/* Identifies a packet for duplicate suppression: SHA-256(type [|| path_len for TRACE] || payload). */
void mc_pkt_calc_hash(const mc_packet_t *p, uint8_t hash[MC_MAX_HASH_SIZE])
{
	uint8_t head[2];
	size_t head_len = 0;
	uint8_t type = mc_pkt_payload_type(p);
	uint8_t buf[2 + MC_MAX_PACKET_PAYLOAD];

	head[head_len++] = type;
	if (type == PAYLOAD_TYPE_TRACE) {
		head[head_len++] = p->path_len;   /* TRACE packets can revisit the same node on the way back */
	}
	memcpy(buf, head, head_len);
	memcpy(buf + head_len, p->payload, p->payload_len);
	mc_sha256(hash, MC_MAX_HASH_SIZE, buf, head_len + p->payload_len);
}

uint8_t mc_pkt_write_to(const mc_packet_t *p, uint8_t dest[])
{
	uint8_t i = 0;
	dest[i++] = p->header;
	if (mc_pkt_has_transport_codes(p)) {
		memcpy(&dest[i], &p->transport_codes[0], 2); i += 2;
		memcpy(&dest[i], &p->transport_codes[1], 2); i += 2;
	}
	dest[i++] = p->path_len;
	i += (uint8_t)mc_path_write(&dest[i], p->path, p->path_len);
	memcpy(&dest[i], p->payload, p->payload_len);
	i += p->payload_len;
	return i;
}

bool mc_pkt_parse(mc_packet_t *p, const uint8_t *raw, int len)
{
	int i = 0;
	if (len < 2) return false;

	p->header = raw[i++];
	if (mc_pkt_payload_ver(p) > PAYLOAD_VER_1) return false;

	if (mc_pkt_has_transport_codes(p)) {
		if (len < 6) return false;
		memcpy(&p->transport_codes[0], &raw[i], 2); i += 2;
		memcpy(&p->transport_codes[1], &raw[i], 2); i += 2;
	} else {
		p->transport_codes[0] = p->transport_codes[1] = 0;
	}

	p->path_len = raw[i++];
	if ((p->path_len >> 6) == 3) return false;   /* reserved hash size */

	int path_byte_len = mc_pkt_path_byte_len(p);
	if (path_byte_len > MC_MAX_PATH_SIZE || i + path_byte_len > len) return false;
	memcpy(p->path, &raw[i], path_byte_len);
	i += path_byte_len;

	int payload_len = len - i;
	if (payload_len <= 0 || payload_len > MC_MAX_PACKET_PAYLOAD) return false;
	p->payload_len = payload_len;
	memcpy(p->payload, &raw[i], payload_len);
	return true;
}
