/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_PATH_SELECTOR_H
#define FAP_PATH_SELECTOR_H

#include <stdbool.h>
#include <stdint.h>

#define FAP_MAX_UDP_SOURCE_PORTS 16
#define FAP_MAX_PHYSICAL_PATHS 16

enum fap_path_strategy {
	FAP_PATH_RPS = 0,
	FAP_PATH_FAP = 1,
};

struct fap_path_choice {
	uint16_t udp_source_port;
	uint8_t entropy_id;
	uint8_t physical_path;
	bool valid;
};

struct fap_path_selector {
	enum fap_path_strategy strategy;
	uint16_t udp_source_ports[FAP_MAX_UDP_SOURCE_PORTS];
	uint8_t num_udp_source_ports;
	uint8_t num_physical_paths;
	double deficit[FAP_MAX_PHYSICAL_PATHS];
	uint8_t entropy_cursor[FAP_MAX_PHYSICAL_PATHS];
	bool path_has_entropy[FAP_MAX_PHYSICAL_PATHS];
};

int fap_path_selector_init_rps(struct fap_path_selector *selector,
			       uint16_t udp_source_base,
			       uint8_t num_udp_source_ports,
			       uint8_t num_physical_paths);
int fap_path_selector_init_fap(struct fap_path_selector *selector,
			       uint16_t udp_source_base,
			       uint8_t num_udp_source_ports,
			       uint8_t num_physical_paths);

struct fap_path_choice
fap_path_select(const struct fap_path_selector *selector, uint64_t seq,
		bool retransmission);
struct fap_path_choice
fap_path_select_deficit(struct fap_path_selector *selector,
			const double *path_cwnd,
			const uint64_t *path_outstanding,
			const uint16_t *path_prepared);
struct fap_path_choice
fap_path_select_explicit(struct fap_path_selector *selector, uint8_t path_id);

#endif
