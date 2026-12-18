/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_OOO_SEND_H
#define FAP_OOO_SEND_H

#include "window.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FAP_OOO_MAX_PATHS 16

enum fap_ooo_delay_mode {
	FAP_OOO_DELAY_RTT = 0,
	FAP_OOO_DELAY_STATIC,
};

struct fap_ooo_config {
	uint8_t num_paths;
	enum fap_ooo_delay_mode delay_mode;
	double rtt_ewma_alpha;
	double threshold_us;
	double stable_tolerance_us;
	uint32_t stable_samples;
	uint32_t max_skip_packets;
	bool enabled;
};

struct fap_ooo_path_state {
	double measured_rtt_us;
	double latest_rtt_us;
	double static_delay_us;
	uint32_t stable_rtt_samples;
	bool measured_rtt_valid;
	bool static_delay_valid;
};

struct fap_ooo_stats {
	uint64_t decisions;
	uint64_t skip_decisions;
	uint64_t skipped_packets;
	uint64_t monotonic_adjustments;
	uint64_t monotonic_waits;
	uint32_t max_skip_packets;
};

struct fap_ooo_send {
	struct fap_ooo_config config;
	struct fap_ooo_path_state path[FAP_OOO_MAX_PATHS];
	struct fap_ooo_stats stats;
	uint64_t next_path_seq[FAP_OOO_MAX_PATHS];
};

int fap_ooo_init(struct fap_ooo_send *ooo,
		 const struct fap_ooo_config *config);
void fap_ooo_on_rtt_sample(struct fap_ooo_send *ooo, uint8_t path_id,
			   double rtt_us);
int fap_ooo_set_static_delay(struct fap_ooo_send *ooo, uint8_t path_id,
			     double delay_us);
bool fap_ooo_get_delay_us(const struct fap_ooo_send *ooo, uint8_t path_id,
			  double *delay_us);
void fap_ooo_on_data_sent(struct fap_ooo_send *ooo, uint8_t path_id, uint64_t seq);
uint64_t fap_ooo_select_seq(struct fap_ooo_send *ooo, uint8_t path_id,
			    const struct fap_tx_window *window,
			    const double *path_cwnd_packets,
			    const uint64_t *prepared_sequences,
			    size_t prepared_count);
const char *fap_ooo_delay_mode_name(enum fap_ooo_delay_mode mode);

#endif
