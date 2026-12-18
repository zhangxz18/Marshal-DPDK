/* SPDX-License-Identifier: BSD-3-Clause */
#include "path_selector.h"

#include <errno.h>
#include <float.h>
#include <string.h>

int
fap_path_selector_init_rps(struct fap_path_selector *selector,
			   uint16_t udp_source_base,
			   uint8_t num_udp_source_ports,
			   uint8_t num_physical_paths)
{
	uint8_t i;

	if (selector == NULL || num_udp_source_ports == 0 ||
	    num_udp_source_ports > FAP_MAX_UDP_SOURCE_PORTS ||
	    num_physical_paths == 0 ||
	    num_physical_paths > FAP_MAX_PHYSICAL_PATHS)
		return -EINVAL;

	memset(selector, 0, sizeof(*selector));
	selector->strategy = FAP_PATH_RPS;
	selector->num_udp_source_ports = num_udp_source_ports;
	selector->num_physical_paths = num_physical_paths;
	for (i = 0; i < num_udp_source_ports; i++)
		selector->udp_source_ports[i] = udp_source_base + i;
	for (i = 0; i < num_udp_source_ports; i++)
		selector->path_has_entropy[selector->udp_source_ports[i] %
			num_physical_paths] = true;

	return 0;
}

int
fap_path_selector_init_fap(struct fap_path_selector *selector,
			   uint16_t udp_source_base,
			   uint8_t num_udp_source_ports,
			   uint8_t num_physical_paths)
{
	uint8_t path_id;
	int ret = fap_path_selector_init_rps(selector, udp_source_base,
					     num_udp_source_ports,
					     num_physical_paths);

	if (ret != 0 || num_physical_paths > FAP_MAX_PHYSICAL_PATHS)
		return ret != 0 ? ret : -EINVAL;
	for (path_id = 0; path_id < num_physical_paths; path_id++) {
		if (!selector->path_has_entropy[path_id])
			return -EINVAL;
	}
	selector->strategy = FAP_PATH_FAP;
	return 0;
}

struct fap_path_choice
fap_path_select(const struct fap_path_selector *selector, uint64_t seq,
		bool retransmission)
{
	struct fap_path_choice choice = {0};
	uint8_t entropy_id;

	(void)retransmission;
	if (selector == NULL || selector->num_udp_source_ports == 0 ||
	    selector->num_physical_paths == 0)
		return choice;

	/* RPS uses deterministic per-packet round robin over all entropy values. */
	entropy_id = seq % selector->num_udp_source_ports;
	choice.entropy_id = entropy_id;
	choice.udp_source_port = selector->udp_source_ports[entropy_id];
	choice.physical_path =
		choice.udp_source_port % selector->num_physical_paths;
	choice.valid = true;
	return choice;
}

static struct fap_path_choice
choice_for_path(struct fap_path_selector *selector, uint8_t path_id)
{
	struct fap_path_choice choice = {0};
	uint8_t offset;

	for (offset = 0; offset < selector->num_udp_source_ports; offset++) {
		uint8_t entropy_id = (selector->entropy_cursor[path_id] + offset) %
			selector->num_udp_source_ports;
		uint16_t port = selector->udp_source_ports[entropy_id];

		if (port % selector->num_physical_paths != path_id)
			continue;
		selector->entropy_cursor[path_id] =
			(entropy_id + 1) % selector->num_udp_source_ports;
		choice.udp_source_port = port;
		choice.entropy_id = entropy_id;
		choice.physical_path = path_id;
		choice.valid = true;
		break;
	}
	return choice;
}

struct fap_path_choice
fap_path_select_explicit(struct fap_path_selector *selector, uint8_t path_id)
{
	struct fap_path_choice invalid = {0};

	if (selector == NULL || path_id >= selector->num_physical_paths ||
	    !selector->path_has_entropy[path_id])
		return invalid;
	return choice_for_path(selector, path_id);
}

struct fap_path_choice
fap_path_select_deficit(struct fap_path_selector *selector,
			const double *path_cwnd,
			const uint64_t *path_outstanding,
			const uint16_t *path_prepared)
{
	struct fap_path_choice invalid = {0};
	double open_window[FAP_MAX_PHYSICAL_PATHS] = {0};
	double total_open = 0.0;
	double best_deficit = -DBL_MAX;
	uint8_t best_path = 0;
	uint8_t path_id;
	bool found = false;

	if (selector == NULL || selector->strategy != FAP_PATH_FAP ||
	    path_cwnd == NULL || path_outstanding == NULL ||
	    path_prepared == NULL)
		return invalid;

	for (path_id = 0; path_id < selector->num_physical_paths; path_id++) {
		double used;

		if (!selector->path_has_entropy[path_id])
			continue;
		used = (double)path_outstanding[path_id] + path_prepared[path_id];
		if (path_cwnd[path_id] > used) {
			open_window[path_id] = path_cwnd[path_id] - used;
			total_open += open_window[path_id];
		}
	}
	if (total_open <= 0.0)
		return invalid;

	for (path_id = 0; path_id < selector->num_physical_paths; path_id++) {
		if (open_window[path_id] <= 0.0)
			continue;
		selector->deficit[path_id] += open_window[path_id] / total_open;
		if (!found || selector->deficit[path_id] > best_deficit) {
			best_deficit = selector->deficit[path_id];
			best_path = path_id;
			found = true;
		}
	}
	if (!found)
		return invalid;
	selector->deficit[best_path] -= 1.0;
	return choice_for_path(selector, best_path);
}
