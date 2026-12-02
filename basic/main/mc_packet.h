#pragma once

#include "mc_defs.h"

static inline uint8_t mc_pkt_route_type(const mc_packet_t *p)   { return p->header & PH_ROUTE_MASK; }
static inline uint8_t mc_pkt_payload_type(const mc_packet_t *p) { return (p->header >> PH_TYPE_SHIFT) & PH_TYPE_MASK; }
static inline uint8_t mc_pkt_payload_ver(const mc_packet_t *p)  { return (p->header >> PH_VER_SHIFT) & PH_VER_MASK; }

static inline bool mc_pkt_is_flood(const mc_packet_t *p)
{
	uint8_t r = mc_pkt_route_type(p);
	return r == ROUTE_TYPE_FLOOD || r == ROUTE_TYPE_TRANSPORT_FLOOD;
}
static inline bool mc_pkt_is_direct(const mc_packet_t *p)
{
	uint8_t r = mc_pkt_route_type(p);
	return r == ROUTE_TYPE_DIRECT || r == ROUTE_TYPE_TRANSPORT_DIRECT;
}
static inline bool mc_pkt_has_transport_codes(const mc_packet_t *p)
{
	uint8_t r = mc_pkt_route_type(p);
	return r == ROUTE_TYPE_TRANSPORT_FLOOD || r == ROUTE_TYPE_TRANSPORT_DIRECT;
}

static inline uint8_t mc_pkt_hash_size(const mc_packet_t *p)       { return (p->path_len >> 6) + 1; }
static inline uint8_t mc_pkt_hash_count(const mc_packet_t *p)      { return p->path_len & 63; }
static inline uint8_t mc_pkt_path_byte_len(const mc_packet_t *p)   { return mc_pkt_hash_count(p) * mc_pkt_hash_size(p); }
static inline void mc_pkt_set_hash_count(mc_packet_t *p, uint8_t n) { p->path_len = (p->path_len & ~63) | (n & 63); }
static inline void mc_pkt_set_hash_size_and_count(mc_packet_t *p, uint8_t sz, uint8_t n)
{
	p->path_len = ((sz - 1) << 6) | (n & 63);
}

static inline void mc_pkt_mark_do_not_retransmit(mc_packet_t *p) { p->header = 0xFF; }
static inline bool mc_pkt_is_marked_do_not_retransmit(const mc_packet_t *p) { return p->header == 0xFF; }

/* path_len encodes both the hash size and the hop count; it is not a byte length. */
bool   mc_path_len_valid(uint8_t path_len);
size_t mc_path_write(uint8_t *dest, const uint8_t *src, uint8_t path_len);   /* returns byte length */
uint8_t mc_path_copy(uint8_t *dest, const uint8_t *src, uint8_t path_len);   /* returns path_len */

int  mc_pkt_raw_length(const mc_packet_t *p);
void mc_pkt_calc_hash(const mc_packet_t *p, uint8_t hash[MC_MAX_HASH_SIZE]);
uint8_t mc_pkt_write_to(const mc_packet_t *p, uint8_t dest[]);
bool mc_pkt_parse(mc_packet_t *p, const uint8_t *raw, int len);   /* rejects unsupported versions/path modes */
