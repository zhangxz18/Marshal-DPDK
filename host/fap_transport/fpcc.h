/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_FPCC_H
#define FAP_FPCC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FAP_FPCC_MAX_PATHS 16
#define FAP_FPCC_UPDATE_TRACE_DURATION_US 10000.0
#define FAP_FPCC_UPDATE_TRACE_MAX_SAMPLES 4096

enum fap_fpcc_load_mode {
	FAP_FPCC_UNDERUTILIZED = 0,
	FAP_FPCC_NEAR_EFFICIENT,
	FAP_FPCC_CONGESTED,
};

enum fap_fpcc_probe_episode {
	FAP_FPCC_PROBE_NONE = 0,
	FAP_FPCC_PROBE_SSPROBE,
	FAP_FPCC_PROBE_PRU,
};

enum fap_fpcc_pru_trigger {
	FAP_FPCC_PRU_TRIGGER_RTT = 0,
	FAP_FPCC_PRU_TRIGGER_CLEAR_ALL,
};

enum fap_fpcc_start_trigger {
	FAP_FPCC_START_FIRST_ACK = 0,
	FAP_FPCC_START_FIRST_TX_RTT,
};

struct fap_fpcc_config {
	uint8_t num_paths;
	double initial_total_cwnd_packets;
	double base_rtt_us[FAP_FPCC_MAX_PATHS];
	double update_interval_us[FAP_FPCC_MAX_PATHS];
	double window_gain;
	double q0_max_packets;
	double target_queue_ratio;
	double ack_ewma_alpha;
	double per_path_bdp_packets;
	bool ssprobe;
	bool pru;
	bool rateopt;
	enum fap_fpcc_pru_trigger pru_trigger;
	enum fap_fpcc_start_trigger start_trigger;
};

struct fap_fpcc_path_state {
	double cwnd_packets;
	double min_cwnd_packets;
	double max_cwnd_packets;
	double eject_rate_pps;
	double probe_eject_rate_pps;
	double target_rate_pps;
	double capacity_packets;
	double queueing_packets;
	double q0_packets;
	uint64_t acked_packets;
	uint64_t sent_packets;
	uint64_t sent_1rtt_ago;
	uint64_t sampled_acked_packets;
	uint64_t probe_acked_packets;
	uint64_t sampled_probe_acked_packets;
	uint64_t probe_sent_packets;
	uint64_t probe_budget_packets;
	uint64_t probe_start_tsc;
	uint64_t probe_send_end_tsc;
	uint64_t probe_end_tsc;
	uint64_t pru_triggers;
	uint64_t interval_rtt_sum_tsc;
	uint64_t interval_rtt_samples;
	uint64_t min_data_rtt_tsc;
	uint64_t first_data_tx_tsc;
	uint64_t first_ack_tsc;
	uint64_t last_update_tsc;
	uint64_t next_update_tsc;
	uint64_t updates;
	uint8_t low_rtt_streak;
	uint8_t clear_all_streak;
	enum fap_fpcc_load_mode load_mode;
	enum fap_fpcc_probe_episode probe_episode;
	bool rate_initialized;
	bool probe_rate_initialized;
	bool first_data_ack_arrived;
	bool startup_epoch_reached;
	bool sent_1rtt_snapshot_valid;
	bool clear_all_past;
};

struct fap_fpcc_update_trace_sample {
	uint64_t elapsed_tsc;
	uint64_t sender_elapsed_tsc;
	uint64_t update_elapsed_tsc;
	uint64_t data_acked_delta;
	uint64_t probe_acked_delta;
	uint64_t outstanding;
	uint64_t data_sent;
	uint64_t data_acked;
	uint64_t probe_sent;
	uint64_t probe_acked;
	uint64_t probe_budget;
	uint64_t updates;
	uint64_t pru_rtt_samples;
	double data_sample_rate_pps;
	double probe_sample_rate_pps;
	double data_eject_rate_pps;
	double probe_eject_rate_pps;
	double target_rate_pps;
	double cwnd_packets;
	double capacity_packets;
	double queueing_packets;
	double q0_packets;
	double pru_avg_rtt_tsc;
	uint8_t path_id;
	uint8_t low_rtt_streak;
	uint8_t clear_all_streak;
	enum fap_fpcc_load_mode load_mode;
	enum fap_fpcc_probe_episode probe_episode;
	bool episode_active;
	bool rate_initialized;
	bool probe_rate_initialized;
	bool clear_all_past;
};

struct fap_fpcc {
	struct fap_fpcc_config config;
	struct fap_fpcc_path_state path[FAP_FPCC_MAX_PATHS];
	struct fap_fpcc_update_trace_sample *update_trace_samples;
	size_t update_trace_count;
	size_t update_trace_dropped;
	uint64_t update_trace_sender_start_tsc;
	uint64_t update_trace_capture_start_tsc;
	uint64_t hz;
	bool ssprobe_pending;
	bool ssprobe_started;
	bool update_trace_enabled;
};

int fap_fpcc_init(struct fap_fpcc *fpcc,
		  const struct fap_fpcc_config *config, uint64_t hz);
bool fap_fpcc_start_ssprobe(struct fap_fpcc *fpcc, uint64_t now_tsc,
			    const uint64_t *path_outstanding);
int fap_fpcc_update_trace_enable(struct fap_fpcc *fpcc,
				 uint64_t start_tsc);
void fap_fpcc_update_trace_fini(struct fap_fpcc *fpcc);
void fap_fpcc_on_data_ack(struct fap_fpcc *fpcc, uint8_t path_id,
			  uint64_t now_tsc, uint64_t rtt_tsc,
			  bool valid_rtt_sample);
void fap_fpcc_on_data_sent(struct fap_fpcc *fpcc, uint8_t path_id,
			   uint64_t now_tsc);
void fap_fpcc_startup_due(struct fap_fpcc *fpcc, uint64_t now_tsc);
void fap_fpcc_on_probe_ack(struct fap_fpcc *fpcc, uint8_t path_id,
			   uint64_t now_tsc);
void fap_fpcc_update_due(struct fap_fpcc *fpcc, uint64_t now_tsc,
			 const uint64_t *path_outstanding);
bool fap_fpcc_probe_pending(const struct fap_fpcc *fpcc, uint8_t path_id,
			    uint64_t now_tsc);
void fap_fpcc_on_probe_sent(struct fap_fpcc *fpcc, uint8_t path_id);
double fap_fpcc_total_cwnd(const struct fap_fpcc *fpcc);
double fap_fpcc_total_target_rate_pps(const struct fap_fpcc *fpcc);
const char *fap_fpcc_load_mode_name(enum fap_fpcc_load_mode mode);
const char *fap_fpcc_probe_episode_name(enum fap_fpcc_probe_episode episode);
const char *fap_fpcc_pru_trigger_name(enum fap_fpcc_pru_trigger trigger);
const char *fap_fpcc_start_trigger_name(enum fap_fpcc_start_trigger trigger);

#endif
