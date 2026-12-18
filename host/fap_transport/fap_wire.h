/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_WIRE_H
#define FAP_WIRE_H

#include <stdint.h>

#include <rte_byteorder.h>

#define FAP_WIRE_MAGIC 0x46415031u
#define FAP_WIRE_VERSION 1
#define FAP_FLAG_ECN_CE (1u << 0)
#define FAP_FLAG_BW_PROBE (1u << 1)

enum fap_packet_type {
	FAP_PACKET_DATA = 1,
	FAP_PACKET_ACK = 2,
	FAP_PACKET_BW_PROBE = 3,
};

struct __attribute__((__packed__)) fap_wire_header {
	rte_be32_t magic;
	uint8_t version;
	uint8_t type;
	uint8_t path_id;
	uint8_t flags;
	rte_be32_t flow_id;
	rte_be32_t payload_len;
	rte_be64_t seq;
	rte_be64_t tx_timestamp;
};

_Static_assert(sizeof(struct fap_wire_header) == 32,
	       "fap_wire_header must remain 32 bytes");

#endif
