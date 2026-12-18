/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_WINDOW_H
#define FAP_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

struct fap_tx_slot {
	uint64_t seq;
	uint64_t last_tx_tsc;
	uint32_t transmissions;
	uint16_t udp_source_port;
	uint8_t path_id;
	bool active;
	bool acked;
};

struct fap_tx_window {
	struct fap_tx_slot *slots;
	uint32_t inflight_limit;
	uint32_t tracking_size;
	uint32_t scan_cursor;
	uint64_t base_seq;
	uint64_t next_seq;
	uint64_t outstanding;
	uint64_t path_outstanding[UINT8_MAX + 1];
};

struct fap_rx_window {
	uint64_t *seen_seq;
	uint32_t size;
	uint64_t base_seq;
	uint64_t buffered;
	uint64_t max_reorder;
	uint64_t duplicates;
	uint64_t out_of_window;
};

int fap_tx_window_init(struct fap_tx_window *window, uint32_t inflight_limit,
		       uint32_t tracking_size);
void fap_tx_window_fini(struct fap_tx_window *window);
bool fap_tx_window_can_send(const struct fap_tx_window *window);
bool fap_tx_window_seq_available(const struct fap_tx_window *window,
				  uint64_t seq);
int fap_tx_window_on_send(struct fap_tx_window *window, uint64_t seq,
			  uint64_t now_tsc, uint16_t udp_source_port,
			  uint8_t path_id, bool retransmission);
bool fap_tx_window_on_ack(struct fap_tx_window *window, uint64_t seq);
struct fap_tx_slot *fap_tx_window_find_expired(struct fap_tx_window *window,
					       uint64_t now_tsc,
					       uint64_t rto_tsc);

int fap_rx_window_init(struct fap_rx_window *window, uint32_t size);
void fap_rx_window_fini(struct fap_rx_window *window);
int fap_rx_window_receive(struct fap_rx_window *window, uint64_t seq,
			  bool *is_new);

#endif
