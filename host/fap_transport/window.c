/* SPDX-License-Identifier: BSD-3-Clause */
#include "window.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int
fap_tx_window_init(struct fap_tx_window *window, uint32_t inflight_limit,
		   uint32_t tracking_size)
{
	if (window == NULL || inflight_limit == 0 || tracking_size == 0 ||
	    inflight_limit > tracking_size)
		return -EINVAL;
	memset(window, 0, sizeof(*window));
	window->slots = calloc(tracking_size, sizeof(*window->slots));
	if (window->slots == NULL)
		return -ENOMEM;
	window->inflight_limit = inflight_limit;
	window->tracking_size = tracking_size;
	return 0;
}

void
fap_tx_window_fini(struct fap_tx_window *window)
{
	free(window->slots);
	memset(window, 0, sizeof(*window));
}

bool
fap_tx_window_can_send(const struct fap_tx_window *window)
{
	return window->outstanding < window->inflight_limit &&
	       window->next_seq - window->base_seq < window->tracking_size;
}

bool
fap_tx_window_seq_available(const struct fap_tx_window *window, uint64_t seq)
{
	const struct fap_tx_slot *slot;

	if (window == NULL || window->tracking_size == 0 ||
	    seq < window->base_seq ||
	    seq - window->base_seq >= window->tracking_size)
		return false;
	slot = &window->slots[seq % window->tracking_size];
	return !slot->active;
}

int
fap_tx_window_on_send(struct fap_tx_window *window, uint64_t seq,
		      uint64_t now_tsc, uint16_t udp_source_port,
		      uint8_t path_id, bool retransmission)
{
	struct fap_tx_slot *slot;

	if (window == NULL || window->tracking_size == 0)
		return -EINVAL;
	slot = &window->slots[seq % window->tracking_size];
	if (!retransmission) {
		if (!fap_tx_window_seq_available(window, seq))
			return -ERANGE;
		memset(slot, 0, sizeof(*slot));
		slot->seq = seq;
		slot->active = true;
		window->outstanding++;
		window->path_outstanding[path_id]++;
		if (seq == window->next_seq) {
			while (window->next_seq - window->base_seq <
			       window->tracking_size) {
				struct fap_tx_slot *next_slot =
					&window->slots[window->next_seq %
						window->tracking_size];

				if (!next_slot->active ||
				    next_slot->seq != window->next_seq)
					break;
				window->next_seq++;
			}
		}
	} else if (!slot->active || slot->seq != seq || slot->acked) {
		return -ENOENT;
	}
	slot->last_tx_tsc = now_tsc;
	slot->udp_source_port = udp_source_port;
	slot->path_id = path_id;
	slot->transmissions++;
	return 0;
}

bool
fap_tx_window_on_ack(struct fap_tx_window *window, uint64_t seq)
{
	struct fap_tx_slot *slot;
	bool newly_acked = false;

	if (seq < window->base_seq ||
	    seq - window->base_seq >= window->tracking_size)
		return false;
	slot = &window->slots[seq % window->tracking_size];
	if (!slot->active || slot->seq != seq)
		return false;
	if (!slot->acked) {
		slot->acked = true;
		window->outstanding--;
		window->path_outstanding[slot->path_id]--;
		newly_acked = true;
	}

	while (window->base_seq < window->next_seq) {
		slot = &window->slots[window->base_seq % window->tracking_size];
		if (!slot->active || slot->seq != window->base_seq || !slot->acked)
			break;
		memset(slot, 0, sizeof(*slot));
		window->base_seq++;
	}
	return newly_acked;
}

struct fap_tx_slot *
fap_tx_window_find_expired(struct fap_tx_window *window, uint64_t now_tsc,
			   uint64_t rto_tsc)
{
	uint32_t checked;

	for (checked = 0;
	     checked < 32 && checked < window->tracking_size; checked++) {
		struct fap_tx_slot *slot =
			&window->slots[window->scan_cursor++ %
				       window->tracking_size];
		if (slot->active && !slot->acked &&
		    now_tsc >= slot->last_tx_tsc &&
		    now_tsc - slot->last_tx_tsc >= rto_tsc)
			return slot;
	}
	return NULL;
}

int
fap_rx_window_init(struct fap_rx_window *window, uint32_t size)
{
	uint32_t i;

	if (window == NULL || size == 0)
		return -EINVAL;
	memset(window, 0, sizeof(*window));
	window->seen_seq = malloc(size * sizeof(*window->seen_seq));
	if (window->seen_seq == NULL)
		return -ENOMEM;
	for (i = 0; i < size; i++)
		window->seen_seq[i] = UINT64_MAX;
	window->size = size;
	return 0;
}

void
fap_rx_window_fini(struct fap_rx_window *window)
{
	free(window->seen_seq);
	memset(window, 0, sizeof(*window));
}

int
fap_rx_window_receive(struct fap_rx_window *window, uint64_t seq, bool *is_new)
{
	uint64_t *entry;
	uint64_t reorder;

	*is_new = false;
	if (seq < window->base_seq) {
		window->duplicates++;
		return 0;
	}
	if (seq - window->base_seq >= window->size) {
		window->out_of_window++;
		return -ERANGE;
	}

	entry = &window->seen_seq[seq % window->size];
	if (*entry == seq) {
		window->duplicates++;
		return 0;
	}
	*entry = seq;
	window->buffered++;
	*is_new = true;
	reorder = seq - window->base_seq;
	if (reorder > window->max_reorder)
		window->max_reorder = reorder;

	while (window->seen_seq[window->base_seq % window->size] ==
	       window->base_seq) {
		window->seen_seq[window->base_seq % window->size] = UINT64_MAX;
		window->base_seq++;
		window->buffered--;
	}
	return 0;
}
