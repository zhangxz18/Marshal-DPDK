/* SPDX-License-Identifier: BSD-3-Clause */
#include "fpcc.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define FAP_FPCC_PRU_RTT_FACTOR 1.01
#ifndef FAP_FPCC_PRU_RTT_SLACK_US
#define FAP_FPCC_PRU_RTT_SLACK_US 0.0
#endif
#define FAP_FPCC_PRU_STREAK 5
#define FAP_FPCC_PROBE_SEND_INTERVALS 2
#define FAP_FPCC_PROBE_RATE_FLOOR_PPS 1.0

static uint64_t
us_to_tsc(double us, uint64_t hz)
{
	double cycles = us * (double)hz / 1000000.0;

	return cycles < 1.0 ? 1 : (uint64_t)llround(cycles);
}

static void
refill_probe_budget(const struct fap_fpcc *fpcc,
		    struct fap_fpcc_path_state *path,
		    uint64_t path_outstanding)
{
	double missing = fpcc->config.per_path_bdp_packets -
		(double)path_outstanding;
	uint64_t add;

	if (missing <= 0.0)
		return;
	add = (uint64_t)ceil(missing);
	if (path->probe_budget_packets < path->probe_sent_packets + add)
		path->probe_budget_packets = path->probe_sent_packets + add;
}

static void
start_probe_episode(struct fap_fpcc *fpcc, uint8_t path_id,
		    struct fap_fpcc_path_state *path,
		    enum fap_fpcc_probe_episode episode, uint64_t now_tsc,
		    uint64_t path_outstanding)
{
	uint64_t interval = us_to_tsc(
		fpcc->config.update_interval_us[path_id], fpcc->hz);

	path->probe_episode = episode;
	path->probe_start_tsc = now_tsc;
	path->probe_send_end_tsc = now_tsc +
		FAP_FPCC_PROBE_SEND_INTERVALS * interval;
	path->probe_end_tsc = episode == FAP_FPCC_PROBE_SSPROBE ?
		path->next_update_tsc : path->probe_send_end_tsc;
	path->probe_budget_packets = path->probe_sent_packets;
	path->probe_eject_rate_pps = 0.0;
	path->probe_rate_initialized = false;
	refill_probe_budget(fpcc, path, path_outstanding);
}

static void
finish_probe_episode(struct fap_fpcc_path_state *path)
{
	path->probe_episode = FAP_FPCC_PROBE_NONE;
	path->probe_start_tsc = 0;
	path->probe_send_end_tsc = 0;
	path->probe_end_tsc = 0;
	path->probe_budget_packets = path->probe_sent_packets;
	path->low_rtt_streak = 0;
}

static void
expire_probe_episode(struct fap_fpcc_path_state *path, uint64_t now_tsc)
{
	if (path->probe_episode == FAP_FPCC_PROBE_NONE ||
	    path->probe_end_tsc == 0 ||
	    (path->probe_episode == FAP_FPCC_PROBE_SSPROBE &&
	     !path->rate_initialized) ||
	    now_tsc <= path->probe_end_tsc)
		return;
	finish_probe_episode(path);
}

int
fap_fpcc_init(struct fap_fpcc *fpcc, const struct fap_fpcc_config *config,
	      uint64_t hz)
{
	double initial_path_cwnd;
	uint8_t path_id;

	if (fpcc == NULL || config == NULL || hz == 0 ||
	    config->num_paths == 0 || config->num_paths > FAP_FPCC_MAX_PATHS ||
	    config->initial_total_cwnd_packets <= 0.0 ||
	    config->window_gain < 0.0 || config->window_gain > 1.0 ||
	    config->q0_max_packets <= 0.0 ||
	    config->target_queue_ratio < 0.0 ||
	    config->ack_ewma_alpha <= 0.0 || config->ack_ewma_alpha > 1.0 ||
	    config->per_path_bdp_packets <= 0.0)
		return -EINVAL;
	for (path_id = 0; path_id < config->num_paths; path_id++) {
		if (!isfinite(config->base_rtt_us[path_id]) ||
		    config->base_rtt_us[path_id] <= 0.0 ||
		    !isfinite(config->update_interval_us[path_id]) ||
		    config->update_interval_us[path_id] <= 0.0)
			return -EINVAL;
	}

	memset(fpcc, 0, sizeof(*fpcc));
	fpcc->config = *config;
	fpcc->hz = hz;
	fpcc->ssprobe_pending = config->ssprobe;
	initial_path_cwnd = config->ssprobe ? config->q0_max_packets :
		config->initial_total_cwnd_packets / config->num_paths;
	for (path_id = 0; path_id < config->num_paths; path_id++) {
		struct fap_fpcc_path_state *path = &fpcc->path[path_id];

		path->cwnd_packets = initial_path_cwnd;
		path->min_cwnd_packets = initial_path_cwnd;
		path->max_cwnd_packets = initial_path_cwnd;
		path->target_rate_pps = config->per_path_bdp_packets /
			(config->base_rtt_us[path_id] / 1000000.0);
		path->q0_packets = config->q0_max_packets;
		path->load_mode = FAP_FPCC_UNDERUTILIZED;
	}
	return 0;
}

bool
fap_fpcc_start_ssprobe(struct fap_fpcc *fpcc, uint64_t now_tsc,
		       const uint64_t *path_outstanding)
{
	uint8_t path_id;

	if (fpcc == NULL || path_outstanding == NULL ||
	    !fpcc->ssprobe_pending)
		return false;
	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++)
		start_probe_episode(fpcc, path_id, &fpcc->path[path_id],
				    FAP_FPCC_PROBE_SSPROBE, now_tsc,
				    path_outstanding[path_id]);
	fpcc->ssprobe_pending = false;
	fpcc->ssprobe_started = true;
	return true;
}

int
fap_fpcc_update_trace_enable(struct fap_fpcc *fpcc, uint64_t start_tsc)
{
	if (fpcc == NULL || fpcc->update_trace_samples != NULL)
		return -EINVAL;
	fpcc->update_trace_samples = calloc(FAP_FPCC_UPDATE_TRACE_MAX_SAMPLES,
					    sizeof(*fpcc->update_trace_samples));
	if (fpcc->update_trace_samples == NULL)
		return -ENOMEM;
	fpcc->update_trace_sender_start_tsc = start_tsc;
	fpcc->update_trace_enabled = true;
	return 0;
}

void
fap_fpcc_update_trace_fini(struct fap_fpcc *fpcc)
{
	if (fpcc == NULL)
		return;
	free(fpcc->update_trace_samples);
	fpcc->update_trace_samples = NULL;
	fpcc->update_trace_count = 0;
	fpcc->update_trace_dropped = 0;
	fpcc->update_trace_sender_start_tsc = 0;
	fpcc->update_trace_capture_start_tsc = 0;
	fpcc->update_trace_enabled = false;
}

void
fap_fpcc_on_data_ack(struct fap_fpcc *fpcc, uint8_t path_id,
		     uint64_t now_tsc, uint64_t rtt_tsc, bool valid_rtt_sample)
{
	struct fap_fpcc_path_state *path;
	uint64_t interval;

	if (fpcc == NULL || path_id >= fpcc->config.num_paths)
		return;
	path = &fpcc->path[path_id];
	path->acked_packets++;
	path->first_data_ack_arrived = true;
	if (valid_rtt_sample) {
		if (rtt_tsc != 0 && (path->min_data_rtt_tsc == 0 ||
		    rtt_tsc < path->min_data_rtt_tsc))
			path->min_data_rtt_tsc = rtt_tsc;
		path->interval_rtt_sum_tsc += rtt_tsc;
		path->interval_rtt_samples++;
	}
	if (fpcc->config.start_trigger == FAP_FPCC_START_FIRST_ACK &&
	    !path->startup_epoch_reached) {
		interval = us_to_tsc(
			fpcc->config.update_interval_us[path_id], fpcc->hz);
		path->first_ack_tsc = now_tsc;
		path->last_update_tsc = now_tsc;
		path->next_update_tsc = now_tsc + interval;
		path->startup_epoch_reached = true;
		if (path->probe_episode == FAP_FPCC_PROBE_SSPROBE &&
		    path->probe_end_tsc == 0)
			path->probe_end_tsc = path->next_update_tsc;
		if (fpcc->config.pru_trigger ==
		    FAP_FPCC_PRU_TRIGGER_CLEAR_ALL) {
			path->sent_1rtt_ago = path->sent_packets;
			path->sent_1rtt_snapshot_valid = true;
		}
	}
}

void
fap_fpcc_on_data_sent(struct fap_fpcc *fpcc, uint8_t path_id,
		      uint64_t now_tsc)
{
	struct fap_fpcc_path_state *path;
	uint64_t base_rtt_tsc;
	uint64_t update_interval_tsc;

	if (fpcc == NULL || path_id >= fpcc->config.num_paths)
		return;
	path = &fpcc->path[path_id];
	path->sent_packets++;
	if (fpcc->config.start_trigger != FAP_FPCC_START_FIRST_TX_RTT ||
	    path->first_data_tx_tsc != 0)
		return;
	base_rtt_tsc = us_to_tsc(fpcc->config.base_rtt_us[path_id], fpcc->hz);
	update_interval_tsc = us_to_tsc(
		fpcc->config.update_interval_us[path_id], fpcc->hz);
	path->first_data_tx_tsc = now_tsc;
	path->first_ack_tsc = now_tsc + base_rtt_tsc;
	path->last_update_tsc = path->first_ack_tsc;
	path->next_update_tsc = path->first_ack_tsc + update_interval_tsc;
}

void
fap_fpcc_startup_due(struct fap_fpcc *fpcc, uint64_t now_tsc)
{
	uint8_t path_id;

	if (fpcc == NULL ||
	    fpcc->config.start_trigger != FAP_FPCC_START_FIRST_TX_RTT)
		return;
	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++) {
		struct fap_fpcc_path_state *path = &fpcc->path[path_id];

		if (path->startup_epoch_reached || path->first_ack_tsc == 0 ||
		    now_tsc < path->first_ack_tsc)
			continue;
		path->startup_epoch_reached = true;
		path->sampled_acked_packets = path->acked_packets;
		path->sampled_probe_acked_packets = path->probe_acked_packets;
		path->interval_rtt_sum_tsc = 0;
		path->interval_rtt_samples = 0;
		if (path->probe_episode == FAP_FPCC_PROBE_SSPROBE &&
		    path->probe_end_tsc == 0)
			path->probe_end_tsc = path->next_update_tsc;
		if (fpcc->config.pru_trigger ==
		    FAP_FPCC_PRU_TRIGGER_CLEAR_ALL) {
			path->sent_1rtt_ago = path->sent_packets;
			path->sent_1rtt_snapshot_valid = true;
		}
	}
}

void
fap_fpcc_on_probe_ack(struct fap_fpcc *fpcc, uint8_t path_id,
		      uint64_t now_tsc)
{
	struct fap_fpcc_path_state *path;

	if (fpcc == NULL || path_id >= fpcc->config.num_paths)
		return;
	path = &fpcc->path[path_id];
	path->probe_acked_packets++;
	if (path->probe_episode == FAP_FPCC_PROBE_SSPROBE &&
	    path->startup_epoch_reached && path->probe_end_tsc != 0 &&
	    now_tsc < path->probe_end_tsc && !path->rate_initialized) {
		path->cwnd_packets += 1.0;
		if (path->cwnd_packets > path->max_cwnd_packets)
			path->max_cwnd_packets = path->cwnd_packets;
	}
}

static void
update_probe_rate(const struct fap_fpcc_config *config,
		  struct fap_fpcc_path_state *path, double sample_rate_pps,
		  bool episode_active, uint64_t probe_acked_delta)
{
	if (!config->rateopt)
		return;
	if (probe_acked_delta != 0 ||
	    (path->probe_rate_initialized && episode_active)) {
		if (!path->probe_rate_initialized) {
			path->probe_eject_rate_pps = sample_rate_pps;
			path->probe_rate_initialized = true;
		} else {
			path->probe_eject_rate_pps =
				config->ack_ewma_alpha * sample_rate_pps +
				(1.0 - config->ack_ewma_alpha) *
				path->probe_eject_rate_pps;
		}
	} else if (path->probe_rate_initialized) {
		path->probe_eject_rate_pps *= 1.0 - config->ack_ewma_alpha;
		if (path->probe_eject_rate_pps < FAP_FPCC_PROBE_RATE_FLOOR_PPS) {
			path->probe_eject_rate_pps = 0.0;
			path->probe_rate_initialized = false;
		}
	}
}

static void
record_update_trace(struct fap_fpcc *fpcc, uint8_t path_id,
		    uint64_t now_tsc, uint64_t update_elapsed_tsc,
		    uint64_t data_delta, uint64_t probe_delta,
		    double data_sample_rate_pps, double probe_sample_rate_pps,
		    uint64_t path_outstanding, bool episode_active,
		    uint64_t pru_rtt_samples, double pru_avg_rtt_tsc)
{
	struct fap_fpcc_path_state *path;
	struct fap_fpcc_update_trace_sample *sample;
	uint64_t trace_duration_tsc;

	if (!fpcc->update_trace_enabled ||
	    now_tsc < fpcc->update_trace_sender_start_tsc)
		return;
	if (fpcc->update_trace_capture_start_tsc == 0)
		fpcc->update_trace_capture_start_tsc = now_tsc;
	trace_duration_tsc = us_to_tsc(FAP_FPCC_UPDATE_TRACE_DURATION_US,
					fpcc->hz);
	if (now_tsc - fpcc->update_trace_capture_start_tsc > trace_duration_tsc)
		return;
	if (fpcc->update_trace_count >= FAP_FPCC_UPDATE_TRACE_MAX_SAMPLES) {
		fpcc->update_trace_dropped++;
		return;
	}
	path = &fpcc->path[path_id];
	sample = &fpcc->update_trace_samples[fpcc->update_trace_count++];
	sample->elapsed_tsc = now_tsc - fpcc->update_trace_capture_start_tsc;
	sample->sender_elapsed_tsc = now_tsc - fpcc->update_trace_sender_start_tsc;
	sample->update_elapsed_tsc = update_elapsed_tsc;
	sample->data_acked_delta = data_delta;
	sample->probe_acked_delta = probe_delta;
	sample->outstanding = path_outstanding;
	sample->data_sent = path->sent_packets;
	sample->data_acked = path->acked_packets;
	sample->probe_sent = path->probe_sent_packets;
	sample->probe_acked = path->probe_acked_packets;
	sample->probe_budget = path->probe_budget_packets;
	sample->updates = path->updates;
	sample->pru_rtt_samples = pru_rtt_samples;
	sample->data_sample_rate_pps = data_sample_rate_pps;
	sample->probe_sample_rate_pps = probe_sample_rate_pps;
	sample->data_eject_rate_pps = path->eject_rate_pps;
	sample->probe_eject_rate_pps = path->probe_eject_rate_pps;
	sample->target_rate_pps = path->target_rate_pps;
	sample->cwnd_packets = path->cwnd_packets;
	sample->capacity_packets = path->capacity_packets;
	sample->queueing_packets = path->queueing_packets;
	sample->q0_packets = path->q0_packets;
	sample->pru_avg_rtt_tsc = pru_avg_rtt_tsc;
	sample->path_id = path_id;
	sample->low_rtt_streak = path->low_rtt_streak;
	sample->clear_all_streak = path->clear_all_streak;
	sample->load_mode = path->load_mode;
	sample->probe_episode = path->probe_episode;
	sample->episode_active = episode_active;
	sample->rate_initialized = path->rate_initialized;
	sample->probe_rate_initialized = path->probe_rate_initialized;
	sample->clear_all_past = path->clear_all_past;
}

static void
fpcc_update_path(struct fap_fpcc *fpcc, uint8_t path_id, uint64_t now_tsc,
		 const uint64_t *path_outstanding)
{
	const struct fap_fpcc_config *config = &fpcc->config;
	struct fap_fpcc_path_state *path = &fpcc->path[path_id];
	uint64_t elapsed_tsc = now_tsc - path->last_update_tsc;
	uint64_t data_delta = path->acked_packets - path->sampled_acked_packets;
	uint64_t probe_delta = path->probe_acked_packets -
		path->sampled_probe_acked_packets;
	double elapsed_s = (double)elapsed_tsc / fpcc->hz;
	double data_sample_rate_pps;
	double probe_sample_rate_pps;
	double combined_sample_rate_pps;
	double effective_eject_rate_pps;
	double queue_target_packets;
	double desired_cwnd;
	double pru_avg_rtt_tsc = 0.0;
	uint64_t pru_rtt_samples = path->interval_rtt_samples;
	bool first_ssprobe_update =
		path->probe_episode == FAP_FPCC_PROBE_SSPROBE &&
		!path->rate_initialized;
	bool episode_active;
	double base_rtt_us = config->base_rtt_us[path_id];

	if (elapsed_tsc == 0)
		return;
	expire_probe_episode(path, now_tsc);
	if (pru_rtt_samples != 0)
		pru_avg_rtt_tsc = (double)path->interval_rtt_sum_tsc /
			pru_rtt_samples;
	if (config->pru &&
	    config->pru_trigger == FAP_FPCC_PRU_TRIGGER_RTT &&
	    pru_rtt_samples != 0) {
		/* The software window reference may include polling slack. It
		 * must not make a queued path appear to have unused capacity.
		 * PRU uses the observed low-load RTT envelope instead. */
		double idle_rtt_tsc = (double)us_to_tsc(base_rtt_us, fpcc->hz);
		if (path->min_data_rtt_tsc != 0 && path->min_data_rtt_tsc < idle_rtt_tsc)
			idle_rtt_tsc = path->min_data_rtt_tsc;
		double threshold_tsc = idle_rtt_tsc * FAP_FPCC_PRU_RTT_FACTOR +
			FAP_FPCC_PRU_RTT_SLACK_US * (double)fpcc->hz / 1000000.0;

		if (path->probe_episode != FAP_FPCC_PROBE_NONE) {
			path->low_rtt_streak = 0;
		} else if (pru_avg_rtt_tsc <= threshold_tsc) {
			if (path->low_rtt_streak < UINT8_MAX)
				path->low_rtt_streak++;
		} else {
			path->low_rtt_streak = 0;
		}
		if (path->low_rtt_streak >= FAP_FPCC_PRU_STREAK &&
		    path->probe_episode == FAP_FPCC_PROBE_NONE) {
			path->low_rtt_streak = 0;
			path->pru_triggers++;
			start_probe_episode(fpcc, path_id, path,
					    FAP_FPCC_PROBE_PRU,
					    now_tsc,
					    path_outstanding[path_id]);
		}
	}
	path->interval_rtt_sum_tsc = 0;
	path->interval_rtt_samples = 0;
	if (config->pru_trigger == FAP_FPCC_PRU_TRIGGER_CLEAR_ALL) {
		path->clear_all_past = path->sent_1rtt_snapshot_valid &&
			path->sent_1rtt_ago <= path->acked_packets;
		if (path->clear_all_past) {
			if (path->clear_all_streak < UINT8_MAX)
				path->clear_all_streak++;
		} else {
			path->clear_all_streak = 0;
		}
		path->sent_1rtt_ago = path->sent_packets;
		path->sent_1rtt_snapshot_valid = true;
		if (config->pru &&
		    path->clear_all_streak >= FAP_FPCC_PRU_STREAK &&
		    path->probe_episode == FAP_FPCC_PROBE_NONE) {
			path->pru_triggers++;
			start_probe_episode(fpcc, path_id, path,
					    FAP_FPCC_PROBE_PRU,
					    now_tsc, path_outstanding[path_id]);
		}
	}
	episode_active = first_ssprobe_update ||
		(path->probe_episode != FAP_FPCC_PROBE_NONE &&
		 (path->probe_end_tsc == 0 || now_tsc <= path->probe_end_tsc));
	data_sample_rate_pps = data_delta / elapsed_s;
	probe_sample_rate_pps = probe_delta / elapsed_s;
	combined_sample_rate_pps = data_sample_rate_pps + probe_sample_rate_pps;
	if (!path->rate_initialized) {
		path->eject_rate_pps = config->rateopt ? data_sample_rate_pps :
			combined_sample_rate_pps;
		path->rate_initialized = true;
	} else {
		double sample = config->rateopt ? data_sample_rate_pps :
			combined_sample_rate_pps;

		path->eject_rate_pps = config->ack_ewma_alpha * sample +
			(1.0 - config->ack_ewma_alpha) * path->eject_rate_pps;
	}
	update_probe_rate(config, path, probe_sample_rate_pps, episode_active,
			  probe_delta);
	effective_eject_rate_pps = path->eject_rate_pps +
		(config->rateopt ? path->probe_eject_rate_pps : 0.0);

	path->capacity_packets = effective_eject_rate_pps *
		(base_rtt_us / 1000000.0);
	path->queueing_packets = (double)path_outstanding[path_id] -
		path->capacity_packets;
	queue_target_packets = config->target_queue_ratio *
		(base_rtt_us / 1000000.0) * path->eject_rate_pps;

	if (path->queueing_packets <= queue_target_packets) {
		path->q0_packets += 0.25 * config->q0_max_packets;
		if (path->q0_packets > config->q0_max_packets)
			path->q0_packets = config->q0_max_packets;
		path->load_mode = FAP_FPCC_UNDERUTILIZED;
	} else {
		if (path->queueing_packets > 0.0)
			path->q0_packets *= queue_target_packets /
				path->queueing_packets;
		path->load_mode = FAP_FPCC_NEAR_EFFICIENT;
	}

	if (episode_active ||
	    path->queueing_packets >= 3.0 * config->q0_max_packets) {
		desired_cwnd = path->capacity_packets + path->q0_packets;
		if (!episode_active)
			path->load_mode = FAP_FPCC_CONGESTED;
	} else {
		desired_cwnd = config->window_gain *
			(path->capacity_packets + path->q0_packets) +
			(1.0 - config->window_gain) *
			(double)path_outstanding[path_id];
	}

	if (!isfinite(desired_cwnd) || desired_cwnd < 0.0)
		desired_cwnd = 0.0;
	path->cwnd_packets = desired_cwnd;
	path->target_rate_pps = desired_cwnd /
		(base_rtt_us / 1000000.0);
	if (desired_cwnd < path->min_cwnd_packets)
		path->min_cwnd_packets = desired_cwnd;
	if (desired_cwnd > path->max_cwnd_packets)
		path->max_cwnd_packets = desired_cwnd;
	path->sampled_acked_packets = path->acked_packets;
	path->sampled_probe_acked_packets = path->probe_acked_packets;
	path->last_update_tsc = now_tsc;
	path->updates++;
	record_update_trace(fpcc, path_id, now_tsc, elapsed_tsc, data_delta,
			    probe_delta, data_sample_rate_pps,
			    probe_sample_rate_pps, path_outstanding[path_id],
			    episode_active, pru_rtt_samples, pru_avg_rtt_tsc);
	if (first_ssprobe_update)
		finish_probe_episode(path);
	else if (episode_active && now_tsc <= path->probe_send_end_tsc)
		refill_probe_budget(fpcc, path, path_outstanding[path_id]);
}

void
fap_fpcc_update_due(struct fap_fpcc *fpcc, uint64_t now_tsc,
		    const uint64_t *path_outstanding)
{
	uint8_t path_id;

	if (fpcc == NULL || path_outstanding == NULL)
		return;
	fap_fpcc_startup_due(fpcc, now_tsc);
	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++) {
		struct fap_fpcc_path_state *path = &fpcc->path[path_id];
		uint64_t update_interval_tsc = us_to_tsc(
			fpcc->config.update_interval_us[path_id], fpcc->hz);

		expire_probe_episode(path, now_tsc);
		if (path->next_update_tsc == 0 || now_tsc < path->next_update_tsc)
			continue;
		fpcc_update_path(fpcc, path_id, now_tsc, path_outstanding);
		path->next_update_tsc = now_tsc + update_interval_tsc;
	}
}

bool
fap_fpcc_probe_pending(const struct fap_fpcc *fpcc, uint8_t path_id,
		       uint64_t now_tsc)
{
	const struct fap_fpcc_path_state *path;

	if (fpcc == NULL || path_id >= fpcc->config.num_paths)
		return false;
	path = &fpcc->path[path_id];
	return path->probe_episode != FAP_FPCC_PROBE_NONE &&
	       now_tsc <= path->probe_send_end_tsc &&
	       path->probe_sent_packets < path->probe_budget_packets;
}

void
fap_fpcc_on_probe_sent(struct fap_fpcc *fpcc, uint8_t path_id)
{
	if (fpcc == NULL || path_id >= fpcc->config.num_paths)
		return;
	fpcc->path[path_id].probe_sent_packets++;
}

double
fap_fpcc_total_cwnd(const struct fap_fpcc *fpcc)
{
	double total = 0.0;
	uint8_t path_id;

	if (fpcc == NULL)
		return 0.0;
	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++)
		total += fpcc->path[path_id].cwnd_packets;
	return total;
}

double
fap_fpcc_total_target_rate_pps(const struct fap_fpcc *fpcc)
{
	double total = 0.0;
	uint8_t path_id;

	if (fpcc == NULL)
		return 0.0;
	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++)
		total += fpcc->path[path_id].target_rate_pps;
	return total;
}

const char *
fap_fpcc_load_mode_name(enum fap_fpcc_load_mode mode)
{
	switch (mode) {
	case FAP_FPCC_UNDERUTILIZED:
		return "underutilized";
	case FAP_FPCC_NEAR_EFFICIENT:
		return "near_efficient";
	case FAP_FPCC_CONGESTED:
		return "congested";
	default:
		return "unknown";
	}
}

const char *
fap_fpcc_probe_episode_name(enum fap_fpcc_probe_episode episode)
{
	switch (episode) {
	case FAP_FPCC_PROBE_NONE:
		return "none";
	case FAP_FPCC_PROBE_SSPROBE:
		return "ssprobe";
	case FAP_FPCC_PROBE_PRU:
		return "pru";
	default:
		return "unknown";
	}
}

const char *
fap_fpcc_pru_trigger_name(enum fap_fpcc_pru_trigger trigger)
{
	switch (trigger) {
	case FAP_FPCC_PRU_TRIGGER_RTT:
		return "rtt";
	case FAP_FPCC_PRU_TRIGGER_CLEAR_ALL:
		return "clear-all";
	default:
		return "unknown";
	}
}

const char *
fap_fpcc_start_trigger_name(enum fap_fpcc_start_trigger trigger)
{
	switch (trigger) {
	case FAP_FPCC_START_FIRST_ACK:
		return "first-ack";
	case FAP_FPCC_START_FIRST_TX_RTT:
		return "first-tx-rtt";
	default:
		return "unknown";
	}
}
