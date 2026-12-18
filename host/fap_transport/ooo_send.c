/* SPDX-License-Identifier: BSD-3-Clause */
#include "ooo_send.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

static bool
prepared_contains(const uint64_t *prepared_sequences, size_t prepared_count,
		  uint64_t seq)
{
	size_t index;

	for (index = 0; index < prepared_count; index++) {
		if (prepared_sequences[index] == seq)
			return true;
	}
	return false;
}

static uint64_t
find_next_unsent(const struct fap_tx_window *window, uint64_t start_seq,
		 const uint64_t *prepared_sequences, size_t prepared_count,
		 uint64_t max_seq)
{
	uint64_t seq;

	for (seq = start_seq; seq <= max_seq; seq++) {
		if (fap_tx_window_seq_available(window, seq) &&
		    !prepared_contains(prepared_sequences, prepared_count, seq))
			return seq;
	}
	return UINT64_MAX;
}

static bool
delay_ready(const struct fap_ooo_send *ooo, uint8_t path_id,
	    double *delay_us)
{
	if (!fap_ooo_get_delay_us(ooo, path_id, delay_us))
		return false;
	if (ooo->config.delay_mode == FAP_OOO_DELAY_RTT &&
	    ooo->path[path_id].stable_rtt_samples < ooo->config.stable_samples)
		return false;
	return true;
}

int
fap_ooo_init(struct fap_ooo_send *ooo, const struct fap_ooo_config *config)
{
	if (ooo == NULL || config == NULL || config->num_paths == 0 ||
	    config->num_paths > FAP_OOO_MAX_PATHS ||
	    (config->delay_mode != FAP_OOO_DELAY_RTT &&
	     config->delay_mode != FAP_OOO_DELAY_STATIC) ||
	    config->rtt_ewma_alpha <= 0.0 || config->rtt_ewma_alpha > 1.0 ||
	    config->threshold_us < 0.0 || config->stable_tolerance_us < 0.0 ||
	    config->stable_samples == 0 || config->max_skip_packets == 0)
		return -EINVAL;
	memset(ooo, 0, sizeof(*ooo));
	ooo->config = *config;
	return 0;
}

void
fap_ooo_on_rtt_sample(struct fap_ooo_send *ooo, uint8_t path_id,
		      double rtt_us)
{
	struct fap_ooo_path_state *path;
	double previous;

	if (ooo == NULL || !ooo->config.enabled ||
	    ooo->config.delay_mode != FAP_OOO_DELAY_RTT ||
	    path_id >= ooo->config.num_paths || !isfinite(rtt_us) || rtt_us <= 0.0)
		return;
	path = &ooo->path[path_id];
	path->latest_rtt_us = rtt_us;
	if (!path->measured_rtt_valid) {
		path->measured_rtt_us = rtt_us;
		path->stable_rtt_samples = 1;
		path->measured_rtt_valid = true;
		return;
	}

	previous = path->measured_rtt_us;
	if (fabs(rtt_us - previous) <= ooo->config.stable_tolerance_us) {
		if (path->stable_rtt_samples != UINT32_MAX)
			path->stable_rtt_samples++;
	} else {
		path->stable_rtt_samples = 0;
	}
	path->measured_rtt_us =
		(1.0 - ooo->config.rtt_ewma_alpha) * previous +
		ooo->config.rtt_ewma_alpha * rtt_us;
}

int
fap_ooo_set_static_delay(struct fap_ooo_send *ooo, uint8_t path_id,
			 double delay_us)
{
	if (ooo == NULL || path_id >= ooo->config.num_paths ||
	    !isfinite(delay_us) || delay_us < 0.0)
		return -EINVAL;
	ooo->path[path_id].static_delay_us = delay_us;
	ooo->path[path_id].static_delay_valid = true;
	return 0;
}

bool
fap_ooo_get_delay_us(const struct fap_ooo_send *ooo, uint8_t path_id,
		     double *delay_us)
{
	const struct fap_ooo_path_state *path;

	if (ooo == NULL || delay_us == NULL || path_id >= ooo->config.num_paths)
		return false;
	path = &ooo->path[path_id];
	switch (ooo->config.delay_mode) {
	case FAP_OOO_DELAY_RTT:
		if (!path->measured_rtt_valid)
			return false;
		*delay_us = path->measured_rtt_us;
		return true;
	case FAP_OOO_DELAY_STATIC:
		if (!path->static_delay_valid)
			return false;
		*delay_us = path->static_delay_us;
		return true;
	default:
		return false;
	}
}

void
fap_ooo_on_data_sent(struct fap_ooo_send *ooo, uint8_t path_id, uint64_t seq)
{
	if (ooo != NULL && path_id < ooo->config.num_paths &&
	    seq >= ooo->next_path_seq[path_id])
		ooo->next_path_seq[path_id] = seq + 1;
}

uint64_t
fap_ooo_select_seq(struct fap_ooo_send *ooo, uint8_t path_id,
		   const struct fap_tx_window *window,
		   const double *path_cwnd_packets,
		   const uint64_t *prepared_sequences, size_t prepared_count)
{
	double path_delay_us;
	double min_delay_us;
	uint64_t window_max_seq;
	uint64_t search_max_seq;
	uint64_t base_seq;
	uint64_t candidate;
	uint64_t selected;
	uint64_t skip_packets = 0;
	double skip_estimate = 0.0;
	uint8_t candidate_path;

	if (ooo == NULL || window == NULL || path_cwnd_packets == NULL ||
	    window->tracking_size == 0)
		return UINT64_MAX;
	window_max_seq = window->base_seq + window->tracking_size - 1;
	base_seq = find_next_unsent(window, window->next_seq,
				    prepared_sequences, prepared_count,
				    window_max_seq);
	if (base_seq == UINT64_MAX || !ooo->config.enabled ||
	    path_id >= ooo->config.num_paths)
		return base_seq;

	ooo->stats.decisions++;
	if (!delay_ready(ooo, path_id, &path_delay_us))
		return base_seq;
	min_delay_us = path_delay_us;
	for (candidate_path = 0; candidate_path < ooo->config.num_paths;
	     candidate_path++) {
		double candidate_delay_us;

		if (!delay_ready(ooo, candidate_path, &candidate_delay_us))
			continue;
		if (candidate_delay_us < min_delay_us)
			min_delay_us = candidate_delay_us;
	}
	if (path_delay_us - min_delay_us <= ooo->config.threshold_us)
		return base_seq;

	for (candidate_path = 0; candidate_path < ooo->config.num_paths;
	     candidate_path++) {
		double candidate_delay_us;
		double delay_gap_us;
		double contribution;

		if (candidate_path == path_id ||
		    !delay_ready(ooo, candidate_path, &candidate_delay_us) ||
		    candidate_delay_us <= 0.0)
			continue;
		delay_gap_us = path_delay_us - candidate_delay_us;
		if (delay_gap_us <= 0.0)
			continue;
		contribution = path_cwnd_packets[candidate_path] /
			candidate_delay_us * delay_gap_us;
		if (contribution > 0.0)
			skip_estimate += contribution;
	}
	skip_packets = (uint64_t)skip_estimate;
	if (skip_packets > ooo->config.max_skip_packets)
		skip_packets = ooo->config.max_skip_packets;

	/* Skip unsent ranks, not sequence-number distance: already-sent and
	 * prepared higher PSNs must not consume an overtaking opportunity. */
	search_max_seq = base_seq + ooo->config.max_skip_packets;
	if (search_max_seq > window_max_seq)
		search_max_seq = window_max_seq;
	selected = base_seq;
	for (candidate = base_seq; candidate <= search_max_seq; candidate++) {
		if (!fap_tx_window_seq_available(window, candidate) ||
		    prepared_contains(prepared_sequences, prepared_count, candidate))
			continue;
		selected = candidate;
		if (skip_packets == 0)
			break;
		skip_packets--;
	}
	/* A changing rate estimate must not send a smaller PSN behind a
	 * larger PSN already queued on the same FIFO path. Leave these holes
	 * for faster paths, or wait for their next transmission opportunity. */
	if (selected < ooo->next_path_seq[path_id]) {
		ooo->stats.monotonic_adjustments++;
		selected = find_next_unsent(window, ooo->next_path_seq[path_id],
				prepared_sequences, prepared_count, search_max_seq);
	}
	if (selected == UINT64_MAX) {
		ooo->stats.monotonic_waits++;
		return UINT64_MAX;
	}
	if (selected == base_seq)
		return base_seq;

	ooo->stats.skip_decisions++;
	ooo->stats.skipped_packets += selected - base_seq;
	if (selected - base_seq > ooo->stats.max_skip_packets)
		ooo->stats.max_skip_packets = selected - base_seq;
	return selected;
}

const char *
fap_ooo_delay_mode_name(enum fap_ooo_delay_mode mode)
{
	switch (mode) {
	case FAP_OOO_DELAY_RTT:
		return "rtt";
	case FAP_OOO_DELAY_STATIC:
		return "static";
	default:
		return "unknown";
	}
}
