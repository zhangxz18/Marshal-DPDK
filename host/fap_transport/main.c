/* SPDX-License-Identifier: BSD-3-Clause */
#include "fap_wire.h"
#include "baselines.h"
#include "fpcc.h"
#include "ooo_send.h"
#include "pacer.h"
#include "path_selector.h"
#include "window.h"

#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include <rte_branch_prediction.h>
#include <rte_byteorder.h>
#include <rte_cycles.h>
#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_errno.h>
#include <rte_ether.h>
#include <rte_ip.h>
#include <rte_lcore.h>
#include <rte_mbuf.h>
#include <rte_udp.h>

#define FAP_RX_DESC 2048
#define FAP_TX_DESC 2048
#define FAP_NUM_MBUFS 65535
#define FAP_MBUF_CACHE 256
#ifndef FAP_BURST
#define FAP_BURST 4
#endif
#ifndef FAP_PACING_GAIN
#define FAP_PACING_GAIN 1.0
#endif
#ifndef FAP_OOO_ACK_RATE
#define FAP_OOO_ACK_RATE 0
#endif
#ifndef FAP_PROBE_LINE_BDP
#define FAP_PROBE_LINE_BDP 0
#endif
#define FAP_DEFAULT_MTU 4096
#define FAP_DEFAULT_TX_WINDOW 4096
#define FAP_DEFAULT_RX_WINDOW 4096
#define FAP_DEFAULT_RTO_US 10000
#define FAP_DEFAULT_STATS_INTERVAL_US 10000
#define FAP_DEFAULT_DURATION 10
#define FAP_DEFAULT_HISTOGRAM_STEADY_START_US 500000
#define FAP_DEFAULT_HISTOGRAM_STEADY_END_US 1000000
#define FAP_QUEUEING_HISTOGRAM_BIN_WIDTH_US 0.5
#define FAP_QUEUEING_HISTOGRAM_NEGATIVE_BINS 128U
#define FAP_DEFAULT_SRC_BASE 10000
#define FAP_DEFAULT_SRC_COUNT 8
#define FAP_DEFAULT_PATHS 4
#define FAP_DEFAULT_DST_PORT 9000
#define FAP_DEFAULT_FLOW_ID 1
#define FAP_DEFAULT_FPCC_WINDOW 25
#define FAP_DEFAULT_FPCC_BASE_RTT_US 18.0
#define FAP_DEFAULT_FPCC_UPDATE_US 18.0
#define FAP_DEFAULT_FPCC_WINDOW_GAIN 0.5
#define FAP_DEFAULT_FPCC_Q0_MAX 2.0
#define FAP_DEFAULT_FPCC_TARGET_QUEUE_RATIO 0.04
#define FAP_DEFAULT_FPCC_ACK_EWMA_ALPHA 0.2
#define FAP_DEFAULT_FPCC_SSPROBE true
#define FAP_DEFAULT_FPCC_PRU true
#define FAP_DEFAULT_FPCC_RATEOPT true
#define FAP_DEFAULT_FPCC_PRU_TRIGGER FAP_FPCC_PRU_TRIGGER_RTT
#define FAP_DEFAULT_FPCC_START_TRIGGER FAP_FPCC_START_FIRST_ACK
#define FAP_DEFAULT_FPCC_UPDATE_TRACE false
#define FAP_DEFAULT_FPCC_GLOBAL_WINDOW false
#define FAP_DEFAULT_FPCC_OOO_SEND false
#define FAP_DEFAULT_FPCC_OOO_DELAY_MODE FAP_OOO_DELAY_RTT
#define FAP_DEFAULT_FPCC_OOO_THRESHOLD_US 1.0
#define FAP_DEFAULT_FPCC_OOO_STABLE_SAMPLES 10
#define FAP_DEFAULT_FPCC_OOO_STABLE_TOL_US 7.0
#define FAP_DEFAULT_FPCC_OOO_MAX_SKIP 100
#define FAP_DEFAULT_LINE_RATE_GBPS 40.0
#define FAP_MBUF_TAILROOM 64
#define FAP_IPV4_ECN_MASK 0x03
#define FAP_IPV4_ECN_ECT0 0x02
#define FAP_IPV4_ECN_CE 0x03
#define FAP_LOG_BUFFER_SIZE (8U * 1024U * 1024U)
#define FAP_RTT_HISTOGRAM_BIN_WIDTH_US 0.5

enum fap_role {
	FAP_ROLE_UNSET = 0,
	FAP_ROLE_SENDER,
	FAP_ROLE_RECEIVER,
};

enum fap_cc_mode {
	FAP_CC_FIXED = 0,
	FAP_CC_MPRDMA,
	FAP_CC_FPCC,
	FAP_CC_FALCON,
	FAP_CC_MPRDMA_FULL,
};

struct fap_config {
	enum fap_role role;
	uint16_t port_id;
	uint16_t mtu;
	uint16_t udp_source_base;
	uint16_t udp_destination_port;
	uint8_t udp_source_count;
	uint8_t physical_paths;
	uint32_t tx_window_packets;
	uint32_t rx_window_packets;
	uint32_t rto_us;
	uint32_t stats_interval_us;
	uint32_t duration_s;
	uint32_t histogram_steady_start_us;
	uint32_t histogram_steady_end_us;
	uint32_t flow_id;
	uint32_t mprdma_late_ack_packets;
	enum fap_cc_mode cc_mode;
	double fpcc_base_rtt_us;
	double fpcc_update_us;
	double fpcc_base_rtts_us[FAP_FPCC_MAX_PATHS];
	double fpcc_update_intervals_us[FAP_FPCC_MAX_PATHS];
	uint8_t fpcc_base_rtts_count;
	uint8_t fpcc_update_intervals_count;
	double fpcc_window_gain;
	double fpcc_q0_max_packets;
	double fpcc_target_queue_ratio;
	double fpcc_ack_ewma_alpha;
	double line_rate_gbps;
	bool fpcc_ssprobe;
	bool fpcc_pru;
	bool fpcc_rateopt;
	bool fpcc_update_trace;
	bool fpcc_global_window;
	bool fpcc_ooo_send;
	enum fap_ooo_delay_mode fpcc_ooo_delay_mode;
	double fpcc_ooo_threshold_us;
	double fpcc_ooo_stable_tolerance_us;
	uint32_t fpcc_ooo_stable_samples;
	uint32_t fpcc_ooo_max_skip_packets;
	enum fap_fpcc_pru_trigger fpcc_pru_trigger;
	enum fap_fpcc_start_trigger fpcc_start_trigger;
	struct rte_ether_addr peer_mac;
	struct in_addr source_ip;
	struct in_addr destination_ip;
	bool peer_mac_set;
	bool source_ip_set;
	bool destination_ip_set;
	bool tx_window_set;
	bool pacing;
};

struct fap_stats {
	uint64_t tx_data_packets;
	uint64_t tx_data_bytes;
	uint64_t rx_data_packets;
	uint64_t rx_data_bytes;
	uint64_t rx_unique_packets;
	uint64_t tx_ack_packets;
	uint64_t rx_ack_packets;
	uint64_t acked_packets;
	uint64_t retransmissions;
	uint64_t invalid_packets;
	uint64_t tx_failed_packets;
	uint64_t rx_ecn_packets;
	uint64_t ecn_acked_packets;
	uint64_t tx_probe_packets;
	uint64_t tx_probe_bytes;
	uint64_t rx_probe_packets;
	uint64_t rx_probe_bytes;
	uint64_t tx_probe_ack_packets;
	uint64_t rx_probe_ack_packets;
};

struct fap_rtt_stats {
	uint64_t samples;
	uint64_t sum_cycles;
	uint64_t min_cycles;
	uint64_t max_cycles;
};

struct fap_reorder_stats {
	uint64_t unique_packets;
	uint64_t ooo_packets;
	uint64_t sum_distance;
	uint64_t max_distance;
};

struct fap_histogram {
	uint64_t *bins;
	size_t bin_count;
	uint64_t samples;
	uint64_t underflow;
	uint64_t overflow;
};

struct fap_cc_state {
	double cwnd;
	double min_cwnd;
	double max_cwnd;
};

struct fap_interval_sample {
	uint64_t tsc;
	struct fap_stats stats;
	uint64_t path_acked_packets[FAP_FPCC_MAX_PATHS];
	uint64_t tx_outstanding;
	uint64_t tx_base;
	uint64_t tx_next;
	uint64_t rx_base;
	uint64_t rx_buffered;
	uint64_t rx_max_reorder;
	double cwnd;
	double fpcc_path_cwnd[FAP_FPCC_MAX_PATHS];
	double fpcc_path_eject_rate_pps[FAP_FPCC_MAX_PATHS];
	double fpcc_path_probe_eject_rate_pps[FAP_FPCC_MAX_PATHS];
	double fpcc_path_target_rate_pps[FAP_FPCC_MAX_PATHS];
	double fpcc_path_capacity[FAP_FPCC_MAX_PATHS];
	double fpcc_path_queueing[FAP_FPCC_MAX_PATHS];
	double fpcc_path_q0[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_outstanding[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_updates[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_probe_sent[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_probe_acked[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_probe_budget[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_pru_triggers[FAP_FPCC_MAX_PATHS];
	uint8_t fpcc_path_low_rtt_streak[FAP_FPCC_MAX_PATHS];
	uint8_t fpcc_path_clear_all_streak[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_sent[FAP_FPCC_MAX_PATHS];
	uint64_t fpcc_path_sent_1rtt_ago[FAP_FPCC_MAX_PATHS];
	bool fpcc_path_clear_all_past[FAP_FPCC_MAX_PATHS];
	enum fap_fpcc_load_mode fpcc_path_mode[FAP_FPCC_MAX_PATHS];
	enum fap_fpcc_probe_episode fpcc_path_probe_episode[FAP_FPCC_MAX_PATHS];
	struct fap_rtt_stats rtt;
	struct fap_reorder_stats reorder;
};

struct fap_packet_view {
	struct rte_ether_hdr *ether;
	struct rte_ipv4_hdr *ipv4;
	struct rte_udp_hdr *udp;
	struct fap_wire_header *fap;
};

struct fap_payload_init_context {
	uint32_t offset;
	uint32_t length;
};

static volatile sig_atomic_t force_quit;
static char log_buffer[FAP_LOG_BUFFER_SIZE];

static void
initialize_mbuf_payload(struct rte_mempool *pool, void *opaque, void *object,
			unsigned int object_index)
{
	const struct fap_payload_init_context *context = opaque;
	struct rte_mbuf *mbuf = object;

	(void)pool;
	(void)object_index;
	if (context->offset + context->length <= mbuf->buf_len)
		memset((uint8_t *)mbuf->buf_addr + context->offset, 0,
		       context->length);
}

static void
preinitialize_sender_payloads(struct rte_mempool *pool,
			      const struct fap_config *cfg)
{
	struct fap_payload_init_context context = {
		.offset = RTE_PKTMBUF_HEADROOM + sizeof(struct rte_ether_hdr) +
			sizeof(struct rte_ipv4_hdr) + sizeof(struct rte_udp_hdr) +
			sizeof(struct fap_wire_header),
		.length = cfg->mtu - sizeof(struct rte_ipv4_hdr) -
			sizeof(struct rte_udp_hdr) - sizeof(struct fap_wire_header),
	};

	rte_mempool_obj_iter(pool, initialize_mbuf_payload, &context);
}

static void
prewarm_sender_mbuf_cache(struct rte_mempool *pool)
{
	struct rte_mbuf *mbufs[FAP_MBUF_CACHE];
	uint16_t i;

	if (rte_pktmbuf_alloc_bulk(pool, mbufs, FAP_MBUF_CACHE) != 0)
		return;
	for (i = 0; i < FAP_MBUF_CACHE; i++)
		rte_pktmbuf_free(mbufs[i]);
}

static void
signal_handler(int signum)
{
	if (signum == SIGINT || signum == SIGTERM)
		force_quit = 1;
}

static void
usage(const char *program)
{
	printf("Usage: %s [EAL options] -- --role sender|receiver OPTIONS\n"
	       "  --peer-mac MAC          peer Ethernet address\n"
	       "  --src-ip IPv4           local data-plane IPv4 address\n"
	       "  --dst-ip IPv4           peer data-plane IPv4 address\n"
	       "  --port-id N             DPDK port (default 0)\n"
	       "  --mtu N                 IPv4 MTU (default 4096)\n"
	       "  --window N              TX limit / FPCC initial total cwnd (default 4096)\n"
	       "  --cc fixed|rrps|mprdma|fpcc|falcon|mprdma-full (mprdma is legacy RRPS CC)\n"
	       "  --rx-window N           RX/reorder window in packets (default 4096)\n"
	       "  --rto-us N              selective-repeat timeout (default 10000)\n"
	       "  --stats-interval-us N   statistics period (default 10000)\n"
	       "  --duration N            run duration in seconds (default 10)\n"
	       "  --histogram-steady-start-us N histogram window start (default 500000)\n"
	       "  --histogram-steady-end-us N histogram window end (default 1000000)\n"
	       "  --udp-src-base N        first RPS UDP source port (default 10000)\n"
	       "  --udp-src-count N       RPS entropy values (default 8)\n"
	       "  --physical-paths N      switch paths (default 4)\n"
	       "  --udp-dst-port N        data UDP destination port (default 9000)\n"
	       "  --flow-id N             wire flow identifier (default 1)\n"
	       "  --fpcc-base-rtt-us N    FPCC base RTT (default 18)\n"
	       "  --fpcc-update-us N      FPCC update period (default 18)\n"
	       "  --fpcc-base-rtts-us CSV per-path base RTTs; e.g. 18,18,18,48\n"
	       "  --fpcc-update-intervals-us CSV per-path update periods\n"
	       "  --fpcc-window-gain N    low-load cwnd gain (default 0.5)\n"
	       "  --fpcc-q0-max N         max q0 in packets (default 2)\n"
	       "  --fpcc-target-q-ratio N target queue/baseRTT ratio (default 0.04)\n"
	       "  --fpcc-ewma-alpha N     ACK-rate EWMA alpha (default 0.2)\n"
	       "  --fpcc-ssprobe on|off   startup slow-start probe (default on)\n"
	       "  --fpcc-pru on|off       probe ramp-up (default on)\n"
	       "  --fpcc-pru-trigger MODE rtt|clear-all (default rtt)\n"
	       "  --fpcc-start-trigger MODE first-ack|first-tx-rtt (default first-ack)\n"
	       "  --fpcc-rateopt on|off   split DATA/probe ACK rates (default on)\n"
	       "  --fpcc-update-trace on|off trace first 10ms updates (default off)\n"
	       "  --fpcc-global-window on|off enforce aggregate cwnd (default off)\n"
	       "  --fpcc-ooo-send on|off delay-aware OOO sending (default off)\n"
	       "  --fpcc-ooo-delay-mode MODE rtt|static (default rtt)\n"
	       "  --fpcc-ooo-threshold-us N minimum delay gap (default 1)\n"
	       "  --fpcc-ooo-stable-samples N stable RTT samples (default 10)\n"
	       "  --fpcc-ooo-stable-tol-us N RTT stability tolerance (default 7)\n"
	       "  --fpcc-ooo-max-skip N maximum skipped packets (default 100)\n"
	       "  --pacing on|off         optional aggregate pacing (default off)\n"
	       "  --line-rate-gbps N      pacing ceiling (default 40)\n",
	       program);
}

static int
parse_u32(const char *text, uint32_t min, uint32_t max, uint32_t *value)
{
	char *end = NULL;
	unsigned long parsed;

	errno = 0;
	parsed = strtoul(text, &end, 0);
	if (errno != 0 || end == text || *end != '\0' || parsed < min ||
	    parsed > max)
		return -EINVAL;
	*value = (uint32_t)parsed;
	return 0;
}

static int
parse_double(const char *text, double min, double max, double *value)
{
	char *end = NULL;
	double parsed;

	errno = 0;
	parsed = strtod(text, &end);
	if (errno != 0 || end == text || *end != '\0' || !isfinite(parsed) ||
	    parsed < min ||
	    parsed > max)
		return -EINVAL;
	*value = parsed;
	return 0;
}

static int
parse_double_list(const char *text, double min, double max, double *values,
		  uint8_t max_values, uint8_t *count)
{
	const char *cursor = text;
	uint8_t parsed_count = 0;

	if (text == NULL || *text == '\0' || values == NULL || count == NULL ||
	    max_values == 0)
		return -EINVAL;
	while (*cursor != '\0') {
		char *end = NULL;
		double parsed;

		if (parsed_count >= max_values)
			return -EINVAL;
		errno = 0;
		parsed = strtod(cursor, &end);
		if (errno != 0 || end == cursor || !isfinite(parsed) ||
		    parsed < min || parsed > max)
			return -EINVAL;
		values[parsed_count++] = parsed;
		if (*end == '\0')
			break;
		if (*end != ',' || end[1] == '\0')
			return -EINVAL;
		cursor = end + 1;
	}
	*count = parsed_count;
	return 0;
}

static int
parse_on_off(const char *text, bool *value)
{
	if (strcmp(text, "on") == 0)
		*value = true;
	else if (strcmp(text, "off") == 0)
		*value = false;
	else
		return -EINVAL;
	return 0;
}

static int
parse_pru_trigger(const char *text, enum fap_fpcc_pru_trigger *trigger)
{
	if (strcmp(text, "rtt") == 0)
		*trigger = FAP_FPCC_PRU_TRIGGER_RTT;
	else if (strcmp(text, "clear-all") == 0 ||
		 strcmp(text, "clear-all-pkts") == 0 ||
		 strcmp(text, "clear_all_pkts") == 0)
		*trigger = FAP_FPCC_PRU_TRIGGER_CLEAR_ALL;
	else
		return -EINVAL;
	return 0;
}

static int
parse_start_trigger(const char *text, enum fap_fpcc_start_trigger *trigger)
{
	if (strcmp(text, "first-ack") == 0)
		*trigger = FAP_FPCC_START_FIRST_ACK;
	else if (strcmp(text, "first-tx-rtt") == 0)
		*trigger = FAP_FPCC_START_FIRST_TX_RTT;
	else
		return -EINVAL;
	return 0;
}

static int
parse_ooo_delay_mode(const char *text, enum fap_ooo_delay_mode *mode)
{
	if (strcmp(text, "rtt") == 0 || strcmp(text, "measured-rtt") == 0)
		*mode = FAP_OOO_DELAY_RTT;
	else if (strcmp(text, "static") == 0)
		*mode = FAP_OOO_DELAY_STATIC;
	else
		return -EINVAL;
	return 0;
}

static int
parse_args(int argc, char **argv, struct fap_config *cfg)
{
	enum {
		OPT_ROLE = 256,
		OPT_PEER_MAC,
		OPT_SRC_IP,
		OPT_DST_IP,
		OPT_PORT_ID,
		OPT_MTU,
		OPT_WINDOW,
		OPT_CC,
		OPT_MPRDMA_LATE_ACK_PACKETS,
		OPT_RX_WINDOW,
		OPT_RTO_US,
		OPT_STATS_INTERVAL_US,
		OPT_DURATION,
		OPT_HISTOGRAM_STEADY_START_US,
		OPT_HISTOGRAM_STEADY_END_US,
		OPT_UDP_SRC_BASE,
		OPT_UDP_SRC_COUNT,
		OPT_PHYSICAL_PATHS,
		OPT_UDP_DST_PORT,
		OPT_FLOW_ID,
		OPT_FPCC_BASE_RTT_US,
		OPT_FPCC_UPDATE_US,
		OPT_FPCC_BASE_RTTS_US,
		OPT_FPCC_UPDATE_INTERVALS_US,
		OPT_FPCC_WINDOW_GAIN,
		OPT_FPCC_Q0_MAX,
		OPT_FPCC_TARGET_Q_RATIO,
		OPT_FPCC_EWMA_ALPHA,
		OPT_FPCC_SSPROBE,
		OPT_FPCC_PRU,
		OPT_FPCC_PRU_TRIGGER,
		OPT_FPCC_START_TRIGGER,
		OPT_FPCC_RATEOPT,
		OPT_FPCC_UPDATE_TRACE,
		OPT_FPCC_GLOBAL_WINDOW,
		OPT_FPCC_OOO_SEND,
		OPT_FPCC_OOO_DELAY_MODE,
		OPT_FPCC_OOO_THRESHOLD_US,
		OPT_FPCC_OOO_STABLE_SAMPLES,
		OPT_FPCC_OOO_STABLE_TOL_US,
		OPT_FPCC_OOO_MAX_SKIP,
		OPT_PACING,
		OPT_LINE_RATE_GBPS,
	};
	static const struct option options[] = {
		{"role", required_argument, NULL, OPT_ROLE},
		{"peer-mac", required_argument, NULL, OPT_PEER_MAC},
		{"src-ip", required_argument, NULL, OPT_SRC_IP},
		{"dst-ip", required_argument, NULL, OPT_DST_IP},
		{"port-id", required_argument, NULL, OPT_PORT_ID},
		{"mtu", required_argument, NULL, OPT_MTU},
		{"window", required_argument, NULL, OPT_WINDOW},
		{"cc", required_argument, NULL, OPT_CC},
		{"rx-window", required_argument, NULL, OPT_RX_WINDOW},
		{"rto-us", required_argument, NULL, OPT_RTO_US},
		{"stats-interval-us", required_argument, NULL, OPT_STATS_INTERVAL_US},
		{"duration", required_argument, NULL, OPT_DURATION},
		{"histogram-steady-start-us", required_argument, NULL,
		 OPT_HISTOGRAM_STEADY_START_US},
		{"histogram-steady-end-us", required_argument, NULL,
		 OPT_HISTOGRAM_STEADY_END_US},
		{"udp-src-base", required_argument, NULL, OPT_UDP_SRC_BASE},
		{"udp-src-count", required_argument, NULL, OPT_UDP_SRC_COUNT},
		{"physical-paths", required_argument, NULL, OPT_PHYSICAL_PATHS},
		{"udp-dst-port", required_argument, NULL, OPT_UDP_DST_PORT},
		{"flow-id", required_argument, NULL, OPT_FLOW_ID},
		{"fpcc-base-rtt-us", required_argument, NULL, OPT_FPCC_BASE_RTT_US},
		{"fpcc-update-us", required_argument, NULL, OPT_FPCC_UPDATE_US},
		{"fpcc-base-rtts-us", required_argument, NULL,
		 OPT_FPCC_BASE_RTTS_US},
		{"fpcc-update-intervals-us", required_argument, NULL,
		 OPT_FPCC_UPDATE_INTERVALS_US},
		{"fpcc-window-gain", required_argument, NULL, OPT_FPCC_WINDOW_GAIN},
		{"fpcc-q0-max", required_argument, NULL, OPT_FPCC_Q0_MAX},
		{"fpcc-target-q-ratio", required_argument, NULL,
		 OPT_FPCC_TARGET_Q_RATIO},
		{"fpcc-ewma-alpha", required_argument, NULL, OPT_FPCC_EWMA_ALPHA},
		{"fpcc-ssprobe", required_argument, NULL, OPT_FPCC_SSPROBE},
		{"fpcc-pru", required_argument, NULL, OPT_FPCC_PRU},
		{"fpcc-pru-trigger", required_argument, NULL,
		 OPT_FPCC_PRU_TRIGGER},
		{"fpcc-start-trigger", required_argument, NULL,
		 OPT_FPCC_START_TRIGGER},
		{"fpcc-rateopt", required_argument, NULL, OPT_FPCC_RATEOPT},
		{"fpcc-update-trace", required_argument, NULL,
		 OPT_FPCC_UPDATE_TRACE},
		{"fpcc-global-window", required_argument, NULL,
		 OPT_FPCC_GLOBAL_WINDOW},
		{"fpcc-ooo-send", required_argument, NULL, OPT_FPCC_OOO_SEND},
		{"fpcc-ooo-delay-mode", required_argument, NULL,
		 OPT_FPCC_OOO_DELAY_MODE},
		{"fpcc-ooo-threshold-us", required_argument, NULL,
		 OPT_FPCC_OOO_THRESHOLD_US},
		{"fpcc-ooo-stable-samples", required_argument, NULL,
		 OPT_FPCC_OOO_STABLE_SAMPLES},
		{"fpcc-ooo-stable-tol-us", required_argument, NULL,
		 OPT_FPCC_OOO_STABLE_TOL_US},
		{"fpcc-ooo-max-skip", required_argument, NULL,
		 OPT_FPCC_OOO_MAX_SKIP},
		{"pacing", required_argument, NULL, OPT_PACING},
		{"line-rate-gbps", required_argument, NULL, OPT_LINE_RATE_GBPS},
		{"mprdma-late-ack-packets", required_argument, NULL, OPT_MPRDMA_LATE_ACK_PACKETS},
		{"help", no_argument, NULL, 'h'},
		{NULL, 0, NULL, 0},
	};
	uint32_t value;
	int opt;

	while ((opt = getopt_long(argc, argv, "h", options, NULL)) != -1) {
		switch (opt) {
		case OPT_ROLE:
			if (strcmp(optarg, "sender") == 0)
				cfg->role = FAP_ROLE_SENDER;
			else if (strcmp(optarg, "receiver") == 0)
				cfg->role = FAP_ROLE_RECEIVER;
			else
				return -EINVAL;
			break;
		case OPT_PEER_MAC:
			if (rte_ether_unformat_addr(optarg, &cfg->peer_mac) != 0)
				return -EINVAL;
			cfg->peer_mac_set = true;
			break;
		case OPT_SRC_IP:
			if (inet_pton(AF_INET, optarg, &cfg->source_ip) != 1)
				return -EINVAL;
			cfg->source_ip_set = true;
			break;
		case OPT_DST_IP:
			if (inet_pton(AF_INET, optarg, &cfg->destination_ip) != 1)
				return -EINVAL;
			cfg->destination_ip_set = true;
			break;
		case OPT_PORT_ID:
			if (parse_u32(optarg, 0, UINT16_MAX, &value) != 0)
				return -EINVAL;
			cfg->port_id = value;
			break;
		case OPT_MTU:
			if (parse_u32(optarg, 128, UINT16_MAX, &value) != 0)
				return -EINVAL;
			cfg->mtu = value;
			break;
		case OPT_WINDOW:
			if (parse_u32(optarg, 1, 1U << 24,
				      &cfg->tx_window_packets) != 0)
				return -EINVAL;
			cfg->tx_window_set = true;
			break;
		case OPT_MPRDMA_LATE_ACK_PACKETS:
			if (parse_u32(optarg, 0, UINT32_MAX, &cfg->mprdma_late_ack_packets) != 0)
				return -EINVAL;
			break;
		case OPT_CC:
			if (strcmp(optarg, "fixed") == 0)
				cfg->cc_mode = FAP_CC_FIXED;
			else if (strcmp(optarg, "mprdma") == 0 || strcmp(optarg, "rrps") == 0)
				cfg->cc_mode = FAP_CC_MPRDMA;
			else if (strcmp(optarg, "falcon") == 0)
				cfg->cc_mode = FAP_CC_FALCON;
			else if (strcmp(optarg, "mprdma-full") == 0)
				cfg->cc_mode = FAP_CC_MPRDMA_FULL;
			else if (strcmp(optarg, "fpcc") == 0)
				cfg->cc_mode = FAP_CC_FPCC;
			else
				return -EINVAL;
			break;
		case OPT_RX_WINDOW:
			if (parse_u32(optarg, 1, 1U << 24,
				      &cfg->rx_window_packets) != 0)
				return -EINVAL;
			break;
		case OPT_RTO_US:
			if (parse_u32(optarg, 1, UINT32_MAX, &cfg->rto_us) != 0)
				return -EINVAL;
			break;
		case OPT_STATS_INTERVAL_US:
			if (parse_u32(optarg, 100, 10000000,
				      &cfg->stats_interval_us) != 0)
				return -EINVAL;
			break;
		case OPT_DURATION:
			if (parse_u32(optarg, 1, 86400, &cfg->duration_s) != 0)
				return -EINVAL;
			break;
		case OPT_HISTOGRAM_STEADY_START_US:
			if (parse_u32(optarg, 0, UINT32_MAX,
				      &cfg->histogram_steady_start_us) != 0)
				return -EINVAL;
			break;
		case OPT_HISTOGRAM_STEADY_END_US:
			if (parse_u32(optarg, 1, UINT32_MAX,
				      &cfg->histogram_steady_end_us) != 0)
				return -EINVAL;
			break;
		case OPT_UDP_SRC_BASE:
			if (parse_u32(optarg, 1, UINT16_MAX, &value) != 0)
				return -EINVAL;
			cfg->udp_source_base = value;
			break;
		case OPT_UDP_SRC_COUNT:
			if (parse_u32(optarg, 1, FAP_MAX_UDP_SOURCE_PORTS, &value) != 0)
				return -EINVAL;
			cfg->udp_source_count = value;
			break;
		case OPT_PHYSICAL_PATHS:
			if (parse_u32(optarg, 1, UINT8_MAX, &value) != 0)
				return -EINVAL;
			cfg->physical_paths = value;
			break;
		case OPT_UDP_DST_PORT:
			if (parse_u32(optarg, 1, UINT16_MAX, &value) != 0)
				return -EINVAL;
			cfg->udp_destination_port = value;
			break;
		case OPT_FLOW_ID:
			if (parse_u32(optarg, 1, UINT32_MAX, &cfg->flow_id) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_BASE_RTT_US:
			if (parse_double(optarg, 0.001, 1000000.0,
					 &cfg->fpcc_base_rtt_us) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_UPDATE_US:
			if (parse_double(optarg, 0.001, 1000000.0,
					 &cfg->fpcc_update_us) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_BASE_RTTS_US:
			if (parse_double_list(optarg, 0.001, 1000000.0,
					      cfg->fpcc_base_rtts_us,
					      FAP_FPCC_MAX_PATHS,
					      &cfg->fpcc_base_rtts_count) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_UPDATE_INTERVALS_US:
			if (parse_double_list(optarg, 0.001, 1000000.0,
					      cfg->fpcc_update_intervals_us,
					      FAP_FPCC_MAX_PATHS,
					      &cfg->fpcc_update_intervals_count) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_WINDOW_GAIN:
			if (parse_double(optarg, 0.0, 1.0,
					 &cfg->fpcc_window_gain) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_Q0_MAX:
			if (parse_double(optarg, 0.001, 1000000.0,
					 &cfg->fpcc_q0_max_packets) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_TARGET_Q_RATIO:
			if (parse_double(optarg, 0.0, 1000.0,
					 &cfg->fpcc_target_queue_ratio) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_EWMA_ALPHA:
			if (parse_double(optarg, 0.001, 1.0,
					 &cfg->fpcc_ack_ewma_alpha) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_SSPROBE:
			if (parse_on_off(optarg, &cfg->fpcc_ssprobe) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_PRU:
			if (parse_on_off(optarg, &cfg->fpcc_pru) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_PRU_TRIGGER:
			if (parse_pru_trigger(optarg, &cfg->fpcc_pru_trigger) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_START_TRIGGER:
			if (parse_start_trigger(optarg,
						&cfg->fpcc_start_trigger) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_RATEOPT:
			if (parse_on_off(optarg, &cfg->fpcc_rateopt) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_UPDATE_TRACE:
			if (parse_on_off(optarg, &cfg->fpcc_update_trace) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_GLOBAL_WINDOW:
			if (parse_on_off(optarg, &cfg->fpcc_global_window) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_SEND:
			if (parse_on_off(optarg, &cfg->fpcc_ooo_send) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_DELAY_MODE:
			if (parse_ooo_delay_mode(optarg,
						 &cfg->fpcc_ooo_delay_mode) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_THRESHOLD_US:
			if (parse_double(optarg, 0.0, 1000000.0,
					 &cfg->fpcc_ooo_threshold_us) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_STABLE_SAMPLES:
			if (parse_u32(optarg, 1, UINT32_MAX,
				      &cfg->fpcc_ooo_stable_samples) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_STABLE_TOL_US:
			if (parse_double(optarg, 0.0, 1000000.0,
					 &cfg->fpcc_ooo_stable_tolerance_us) != 0)
				return -EINVAL;
			break;
		case OPT_FPCC_OOO_MAX_SKIP:
			if (parse_u32(optarg, 1, UINT32_MAX,
				      &cfg->fpcc_ooo_max_skip_packets) != 0)
				return -EINVAL;
			break;
		case OPT_PACING:
			if (parse_on_off(optarg, &cfg->pacing) != 0)
				return -EINVAL;
			break;
		case OPT_LINE_RATE_GBPS:
			if (parse_double(optarg, 0.001, 100000.0,
					 &cfg->line_rate_gbps) != 0)
				return -EINVAL;
			break;
		case 'h':
			usage(argv[0]);
			exit(EXIT_SUCCESS);
		default:
			return -EINVAL;
		}
	}

	if (cfg->role == FAP_ROLE_UNSET || !cfg->peer_mac_set ||
	    !cfg->source_ip_set || !cfg->destination_ip_set)
		return -EINVAL;
	if ((uint32_t)cfg->udp_source_base + cfg->udp_source_count - 1 >
	    UINT16_MAX)
		return -EINVAL;
	if (cfg->cc_mode == FAP_CC_FPCC && !cfg->tx_window_set)
		cfg->tx_window_packets = FAP_DEFAULT_FPCC_WINDOW;
	if (cfg->tx_window_packets > cfg->rx_window_packets)
		return -EINVAL;
	if (cfg->histogram_steady_start_us >= cfg->histogram_steady_end_us ||
	    cfg->histogram_steady_end_us >
		(uint64_t)cfg->duration_s * 1000000U)
		return -EINVAL;
	if (cfg->physical_paths > FAP_FPCC_MAX_PATHS)
		return -EINVAL;
	if (cfg->fpcc_base_rtts_count != 0 &&
	    cfg->fpcc_base_rtts_count != cfg->physical_paths)
		return -EINVAL;
	for (uint8_t path_id = 0; path_id < cfg->physical_paths; path_id++) {
		if (cfg->fpcc_base_rtts_count == 0)
			cfg->fpcc_base_rtts_us[path_id] = cfg->fpcc_base_rtt_us;
	}
	if (cfg->cc_mode == FAP_CC_FPCC) {
		if ((cfg->fpcc_update_intervals_count != 0 &&
		     cfg->fpcc_update_intervals_count != cfg->physical_paths))
			return -EINVAL;
		for (uint8_t path_id = 0; path_id < cfg->physical_paths;
		     path_id++) {
			if (cfg->fpcc_update_intervals_count == 0) {
				cfg->fpcc_update_intervals_us[path_id] =
					cfg->fpcc_base_rtts_count != 0 ?
					cfg->fpcc_base_rtts_us[path_id] :
					cfg->fpcc_update_us;
			}
		}
	}
	if (cfg->fpcc_ooo_send && cfg->cc_mode != FAP_CC_FPCC)
		return -EINVAL;
	if (cfg->fpcc_ooo_send &&
	    cfg->fpcc_ooo_max_skip_packets >= cfg->rx_window_packets)
		return -EINVAL;
	if (cfg->mtu <= sizeof(struct rte_ipv4_hdr) +
			     sizeof(struct rte_udp_hdr) +
			     sizeof(struct fap_wire_header))
		return -EINVAL;
	return 0;
}

/* calloc can leave private pages backed by the shared zero page. Fault
 * them in before the dataplane loop, not while recording periodic samples. */
#ifndef FAP_PREFAULT
#define FAP_PREFAULT 1
#endif
static void
prefault_pages(void *ptr, size_t bytes)
{
#if FAP_PREFAULT
	volatile unsigned char *p = ptr;
	const size_t page_size = (size_t)sysconf(_SC_PAGESIZE);
	for (size_t offset = 0; offset < bytes; offset += page_size)
		p[offset] = p[offset];
#else
	(void)ptr;
	(void)bytes;
#endif
}

static int
port_init(uint16_t port_id, uint16_t mtu, struct rte_mempool *pool,
	  struct rte_ether_addr *local_mac)
{
	struct rte_eth_conf port_conf = {0};
	struct rte_eth_dev_info dev_info;
	struct rte_eth_txconf tx_conf;
	uint16_t rx_desc = FAP_RX_DESC;
	uint16_t tx_desc = FAP_TX_DESC;
	int ret;

	if (!rte_eth_dev_is_valid_port(port_id))
		return -ENODEV;
	ret = rte_eth_dev_info_get(port_id, &dev_info);
	if (ret != 0)
		return ret;
	port_conf.rxmode.mtu = mtu;
	if (dev_info.tx_offload_capa & RTE_ETH_TX_OFFLOAD_MBUF_FAST_FREE)
		port_conf.txmode.offloads |= RTE_ETH_TX_OFFLOAD_MBUF_FAST_FREE;

	ret = rte_eth_dev_configure(port_id, 1, 1, &port_conf);
	if (ret != 0)
		return ret;
	ret = rte_eth_dev_set_mtu(port_id, mtu);
	if (ret != 0)
		return ret;
	ret = rte_eth_dev_adjust_nb_rx_tx_desc(port_id, &rx_desc, &tx_desc);
	if (ret != 0)
		return ret;
	ret = rte_eth_rx_queue_setup(port_id, 0, rx_desc,
				     rte_eth_dev_socket_id(port_id), NULL, pool);
	if (ret != 0)
		return ret;
	tx_conf = dev_info.default_txconf;
	tx_conf.offloads = port_conf.txmode.offloads;
	ret = rte_eth_tx_queue_setup(port_id, 0, tx_desc,
				     rte_eth_dev_socket_id(port_id), &tx_conf);
	if (ret != 0)
		return ret;
	ret = rte_eth_dev_start(port_id);
	if (ret != 0)
		return ret;
	ret = rte_eth_promiscuous_enable(port_id);
	if (ret != 0)
		return ret;
	return rte_eth_macaddr_get(port_id, local_mac);
}

static void
wait_for_link(uint16_t port_id)
{
	struct rte_eth_link link;
	unsigned int tries;

	for (tries = 0; tries < 50 && !force_quit; tries++) {
		memset(&link, 0, sizeof(link));
		if (rte_eth_link_get_nowait(port_id, &link) == 0 && link.link_status) {
			printf("LINK speed=%uMbps full_duplex=%u\n", link.link_speed,
			       link.link_duplex == RTE_ETH_LINK_FULL_DUPLEX);
			return;
		}
		rte_delay_ms(100);
	}
	rte_exit(EXIT_FAILURE, "port %u link did not become ready\n", port_id);
}

static struct rte_mbuf *
build_packet(struct rte_mempool *pool, const struct fap_config *cfg,
	     const struct rte_ether_addr *local_mac, uint8_t type, uint64_t seq,
	     uint8_t path_id, uint16_t udp_source, uint16_t udp_destination,
	     uint8_t flags, uint64_t tx_timestamp)
{
	const bool full_size = type == FAP_PACKET_DATA ||
		type == FAP_PACKET_BW_PROBE;
	const uint16_t ip_length = full_size ?
		cfg->mtu : sizeof(struct rte_ipv4_hdr) +
			    sizeof(struct rte_udp_hdr) +
			    sizeof(struct fap_wire_header);
	const uint16_t frame_length = sizeof(struct rte_ether_hdr) + ip_length;
	const uint16_t udp_length = ip_length - sizeof(struct rte_ipv4_hdr);
	const uint16_t payload_length = udp_length - sizeof(struct rte_udp_hdr) -
					 sizeof(struct fap_wire_header);
	struct fap_wire_header *fap;
	struct rte_ether_hdr *ether;
	struct rte_ipv4_hdr *ipv4;
	struct rte_udp_hdr *udp;
	struct rte_mbuf *mbuf;
	void *data;

	mbuf = rte_pktmbuf_alloc(pool);
	if (unlikely(mbuf == NULL))
		return NULL;
	data = rte_pktmbuf_append(mbuf, frame_length);
	if (unlikely(data == NULL)) {
		rte_pktmbuf_free(mbuf);
		return NULL;
	}

	ether = data;
	rte_ether_addr_copy(&cfg->peer_mac, &ether->dst_addr);
	rte_ether_addr_copy(local_mac, &ether->src_addr);
	ether->ether_type = rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV4);

	ipv4 = (struct rte_ipv4_hdr *)(ether + 1);
	memset(ipv4, 0, sizeof(*ipv4));
	ipv4->version_ihl = RTE_IPV4_VHL_DEF;
	ipv4->type_of_service = type == FAP_PACKET_DATA ? FAP_IPV4_ECN_ECT0 : 0;
	ipv4->total_length = rte_cpu_to_be_16(ip_length);
	ipv4->packet_id = rte_cpu_to_be_16((uint16_t)seq);
	ipv4->fragment_offset = rte_cpu_to_be_16(RTE_IPV4_HDR_DF_FLAG);
	ipv4->time_to_live = 64;
	ipv4->next_proto_id = IPPROTO_UDP;
	ipv4->src_addr = cfg->source_ip.s_addr;
	ipv4->dst_addr = cfg->destination_ip.s_addr;

	udp = (struct rte_udp_hdr *)(ipv4 + 1);
	udp->src_port = rte_cpu_to_be_16(udp_source);
	udp->dst_port = rte_cpu_to_be_16(udp_destination);
	udp->dgram_len = rte_cpu_to_be_16(udp_length);
	udp->dgram_cksum = 0;

	fap = (struct fap_wire_header *)(udp + 1);
	fap->magic = rte_cpu_to_be_32(FAP_WIRE_MAGIC);
	fap->version = FAP_WIRE_VERSION;
	fap->type = type;
	fap->path_id = path_id;
	fap->flags = flags;
	fap->flow_id = rte_cpu_to_be_32(cfg->flow_id);
	fap->payload_len = rte_cpu_to_be_32(payload_length);
	fap->seq = rte_cpu_to_be_64(seq);
	fap->tx_timestamp = rte_cpu_to_be_64(tx_timestamp);
	ipv4->hdr_checksum = rte_ipv4_cksum(ipv4);
	return mbuf;
}

static void
stamp_packet_tx_time(struct rte_mbuf *mbuf, uint64_t tx_timestamp)
{
	struct rte_ether_hdr *ether = rte_pktmbuf_mtod(mbuf,
		struct rte_ether_hdr *);
	struct rte_ipv4_hdr *ipv4 = (struct rte_ipv4_hdr *)(ether + 1);
	struct rte_udp_hdr *udp = (struct rte_udp_hdr *)(ipv4 + 1);
	struct fap_wire_header *fap = (struct fap_wire_header *)(udp + 1);

	fap->tx_timestamp = rte_cpu_to_be_64(tx_timestamp);
}

static int
parse_packet(struct rte_mbuf *mbuf, const struct fap_config *cfg,
	     struct fap_packet_view *view)
{
	uint16_t min_length = sizeof(struct rte_ether_hdr) +
			      sizeof(struct rte_ipv4_hdr) +
			      sizeof(struct rte_udp_hdr) +
			      sizeof(struct fap_wire_header);

	if (mbuf->nb_segs != 1 || rte_pktmbuf_pkt_len(mbuf) < min_length)
		return -EINVAL;
	view->ether = rte_pktmbuf_mtod(mbuf, struct rte_ether_hdr *);
	if (view->ether->ether_type != rte_cpu_to_be_16(RTE_ETHER_TYPE_IPV4))
		return -EPROTO;
	view->ipv4 = (struct rte_ipv4_hdr *)(view->ether + 1);
	if (view->ipv4->version_ihl != RTE_IPV4_VHL_DEF ||
	    view->ipv4->next_proto_id != IPPROTO_UDP ||
	    view->ipv4->dst_addr != cfg->source_ip.s_addr)
		return -EPROTO;
	view->udp = (struct rte_udp_hdr *)(view->ipv4 + 1);
	view->fap = (struct fap_wire_header *)(view->udp + 1);
	if (view->fap->magic != rte_cpu_to_be_32(FAP_WIRE_MAGIC) ||
	    view->fap->version != FAP_WIRE_VERSION ||
	    view->fap->flow_id != rte_cpu_to_be_32(cfg->flow_id))
		return -EPROTO;
	return 0;
}

static void
free_unsent(struct rte_mbuf **packets, uint16_t first, uint16_t count)
{
	uint16_t i;

	for (i = first; i < count; i++)
		rte_pktmbuf_free(packets[i]);
}

static void
update_rtt(struct fap_rtt_stats *stats, uint64_t cycles)
{
	if (stats->samples == 0 || cycles < stats->min_cycles)
		stats->min_cycles = cycles;
	if (cycles > stats->max_cycles)
		stats->max_cycles = cycles;
	stats->samples++;
	stats->sum_cycles += cycles;
}

static int
histogram_init(struct fap_histogram *histogram, size_t bin_count)
{
	if (histogram == NULL || bin_count == 0 ||
	    bin_count > SIZE_MAX / sizeof(*histogram->bins))
		return -EINVAL;
	memset(histogram, 0, sizeof(*histogram));
	histogram->bins = calloc(bin_count, sizeof(*histogram->bins));
	if (histogram->bins == NULL)
		return -ENOMEM;
	histogram->bin_count = bin_count;
	return 0;
}

static void
histogram_fini(struct fap_histogram *histogram)
{
	if (histogram == NULL)
		return;
	free(histogram->bins);
	memset(histogram, 0, sizeof(*histogram));
}

static inline void
histogram_update(struct fap_histogram *histogram, uint64_t bin)
{
	histogram->samples++;
	if (likely(bin < histogram->bin_count))
		histogram->bins[bin]++;
	else
		histogram->overflow++;
}

static inline void
histogram_update_signed(struct fap_histogram *histogram, int64_t bin)
{
	histogram->samples++;
	if (unlikely(bin < 0))
		histogram->underflow++;
	else if (likely((uint64_t)bin < histogram->bin_count))
		histogram->bins[bin]++;
	else
		histogram->overflow++;
}

static void
print_rtt_histogram(const char *scope,
		    const struct fap_histogram *histogram)
{
	size_t bin;

	printf("RTT_HISTOGRAM_BEGIN scope=%s bin_width_us=%.3f "
	       "bins=%zu samples=%" PRIu64 " overflow=%" PRIu64 "\n",
	       scope, FAP_RTT_HISTOGRAM_BIN_WIDTH_US, histogram->bin_count,
	       histogram->samples, histogram->overflow);
	for (bin = 0; bin < histogram->bin_count; bin++) {
		if (histogram->bins[bin] == 0)
			continue;
		printf("RTT_HISTOGRAM_BIN scope=%s index=%zu "
		       "lower_us=%.3f count=%" PRIu64 "\n",
		       scope, bin, bin * FAP_RTT_HISTOGRAM_BIN_WIDTH_US,
		       histogram->bins[bin]);
	}
	printf("RTT_HISTOGRAM_END scope=%s samples=%" PRIu64
	       " overflow=%" PRIu64 "\n", scope, histogram->samples,
	       histogram->overflow);
}

static void
print_queueing_histogram(const char *scope,
			 const struct fap_histogram *histogram)
{
	size_t bin;
	const double minimum_us =
		-(double)FAP_QUEUEING_HISTOGRAM_NEGATIVE_BINS *
		FAP_QUEUEING_HISTOGRAM_BIN_WIDTH_US;

	printf("QUEUEING_HISTOGRAM_BEGIN scope=%s bin_width_us=%.3f "
	       "min_us=%.3f bins=%zu samples=%" PRIu64
	       " underflow=%" PRIu64 " overflow=%" PRIu64 "\n",
	       scope, FAP_QUEUEING_HISTOGRAM_BIN_WIDTH_US, minimum_us,
	       histogram->bin_count, histogram->samples, histogram->underflow,
	       histogram->overflow);
	for (bin = 0; bin < histogram->bin_count; bin++) {
		double lower_us;

		if (histogram->bins[bin] == 0)
			continue;
		lower_us = minimum_us +
			bin * FAP_QUEUEING_HISTOGRAM_BIN_WIDTH_US;
		printf("QUEUEING_HISTOGRAM_BIN scope=%s index=%zu "
		       "lower_us=%.3f count=%" PRIu64 "\n",
		       scope, bin, lower_us, histogram->bins[bin]);
	}
	printf("QUEUEING_HISTOGRAM_END scope=%s samples=%" PRIu64
	       " underflow=%" PRIu64 " overflow=%" PRIu64 "\n",
	       scope, histogram->samples, histogram->underflow,
	       histogram->overflow);
}

static void
print_reorder_histogram(const char *scope,
			const struct fap_histogram *histogram)
{
	size_t bin;

	printf("REORDER_HISTOGRAM_BEGIN scope=%s bin_width_packets=1 "
	       "bins=%zu samples=%" PRIu64 " overflow=%" PRIu64 "\n",
	       scope, histogram->bin_count, histogram->samples,
	       histogram->overflow);
	for (bin = 0; bin < histogram->bin_count; bin++) {
		if (histogram->bins[bin] == 0)
			continue;
		printf("REORDER_HISTOGRAM_BIN scope=%s distance=%zu count=%" PRIu64
		       "\n", scope, bin, histogram->bins[bin]);
	}
	printf("REORDER_HISTOGRAM_END scope=%s samples=%" PRIu64
	       " overflow=%" PRIu64 "\n", scope, histogram->samples,
	       histogram->overflow);
}

static double
rtt_cycles_to_us(uint64_t cycles)
{
	return (double)cycles * 1000000.0 / rte_get_tsc_hz();
}

static void
print_rtt(const char *scope, const struct fap_rtt_stats *stats,
	  double elapsed_s)
{
	if (stats->samples == 0)
		return;
	printf("time=%.6fs RTT scope=%s samples=%" PRIu64
	       " min=%.3fus avg=%.3fus max=%.3fus\n",
	       elapsed_s, scope, stats->samples,
	       rtt_cycles_to_us(stats->min_cycles),
	       rtt_cycles_to_us(stats->sum_cycles / stats->samples),
	       rtt_cycles_to_us(stats->max_cycles));
}

static void
print_reorder(const struct fap_reorder_stats *stats, double elapsed_s)
{
	double ooo_ratio = stats->unique_packets == 0 ? 0.0 :
		(double)stats->ooo_packets / stats->unique_packets;
	double average_distance = stats->ooo_packets == 0 ? 0.0 :
		(double)stats->sum_distance / stats->ooo_packets;

	printf("time=%.6fs REORDER scope=interval unique=%" PRIu64
	       " ooo=%" PRIu64 " ooo_ratio=%.6f"
	       " avg_distance=%.3f max_distance=%" PRIu64 "\n",
	       elapsed_s, stats->unique_packets, stats->ooo_packets, ooo_ratio,
	       average_distance, stats->max_distance);
}

static void
cc_on_ack(const struct fap_config *cfg, struct fap_cc_state *cc,
	  bool ecn_marked)
{
	if (cfg->cc_mode != FAP_CC_MPRDMA && cfg->cc_mode != FAP_CC_MPRDMA_FULL)
		return;
	if (ecn_marked) {
		cc->cwnd -= 0.5;
		if (cc->cwnd < 1.0)
			cc->cwnd = 1.0;
	} else {
		cc->cwnd += 1.0 / (cc->cwnd < 1.0 ? 1.0 : cc->cwnd);
		if (cc->cwnd > cfg->rx_window_packets)
			cc->cwnd = cfg->rx_window_packets;
	}
	if (cc->cwnd < cc->min_cwnd)
		cc->min_cwnd = cc->cwnd;
	if (cc->cwnd > cc->max_cwnd)
		cc->max_cwnd = cc->cwnd;
}

static void
print_interval_sample(const struct fap_config *cfg,
		      const struct fap_interval_sample *sample,
		      struct fap_stats *previous,
		      uint64_t *previous_path_acked_packets,
		      uint64_t *previous_tsc,
		      uint64_t start_tsc)
{
	const struct fap_stats *stats = &sample->stats;
	uint64_t now = sample->tsc;
	double seconds = (double)(now - *previous_tsc) / rte_get_tsc_hz();
	double elapsed_s = (double)(now - start_tsc) / rte_get_tsc_hz();
	double tx_gbps = (stats->tx_data_bytes - previous->tx_data_bytes) * 8.0 /
			 seconds / 1e9;
	double rx_gbps = (stats->rx_data_bytes - previous->rx_data_bytes) * 8.0 /
			 seconds / 1e9;
	double goodput_gbps =
		(stats->acked_packets - previous->acked_packets) *
		(cfg->mtu - sizeof(struct rte_ipv4_hdr) -
		 sizeof(struct rte_udp_hdr) - sizeof(struct fap_wire_header)) *
		8.0 / seconds / 1e9;

	if (cfg->role == FAP_ROLE_SENDER) {
		uint64_t interval_acked = stats->acked_packets - previous->acked_packets;
		uint64_t interval_ecn = stats->ecn_acked_packets -
			previous->ecn_acked_packets;
		double ecn_ratio = interval_acked == 0 ? 0.0 :
			(double)interval_ecn / interval_acked;

		uint64_t interval_probes = stats->tx_probe_packets -
			previous->tx_probe_packets;

		printf("time=%.6fs RATE role=sender tx=%.3fGbps goodput=%.3fGbps "
		       "outstanding=%" PRIu64 " base=%" PRIu64
		       " next=%" PRIu64 " retx=%" PRIu64
		       " cwnd=%.3f ecn_acks=%" PRIu64 " ecn_ratio=%.6f"
		       " probes=%" PRIu64 " probe_acks=%" PRIu64 "\n",
		       elapsed_s, tx_gbps, goodput_gbps, sample->tx_outstanding,
		       sample->tx_base, sample->tx_next, stats->retransmissions,
		       sample->cwnd, interval_ecn, ecn_ratio, interval_probes,
		       stats->rx_probe_ack_packets - previous->rx_probe_ack_packets);
		printf("time=%.6fs GOODPUT role=sender total=%.3fGbps",
		       elapsed_s, goodput_gbps);
		for (uint8_t path_id = 0; path_id < cfg->physical_paths; path_id++) {
			double path_goodput_gbps =
				(sample->path_acked_packets[path_id] -
				 previous_path_acked_packets[path_id]) *
				(cfg->mtu - sizeof(struct rte_ipv4_hdr) -
				 sizeof(struct rte_udp_hdr) -
				 sizeof(struct fap_wire_header)) *
				8.0 / seconds / 1e9;

			printf(" path%u=%.3fGbps", path_id, path_goodput_gbps);
			previous_path_acked_packets[path_id] =
				sample->path_acked_packets[path_id];
		}
		printf("\n");
		if (cfg->cc_mode == FAP_CC_FPCC) {
			double frame_bits =
				(sizeof(struct rte_ether_hdr) + cfg->mtu) * 8.0;
			uint8_t path_id;

			for (path_id = 0; path_id < cfg->physical_paths; path_id++) {
				printf("time=%.6fs FPCC scope=path%u cwnd=%.3f "
				       "outstanding=%" PRIu64 " data_ack_rate=%.3fGbps "
				       "probe_ack_rate=%.3fGbps "
				       "target_rate=%.3fGbps capacity=%.3f "
				       "queueing=%.3f q0=%.3f mode=%s updates=%" PRIu64
				       " probe_episode=%s probe_sent=%" PRIu64
				       " probe_acked=%" PRIu64 " probe_budget=%" PRIu64
			       " low_rtt_streak=%u clear_all_streak=%u"
			       " sent=%" PRIu64 " sent_1rtt_ago=%" PRIu64
			       " clear_all_past=%s pru_triggers=%" PRIu64 "\n",
				       elapsed_s, path_id,
				       sample->fpcc_path_cwnd[path_id],
				       sample->fpcc_path_outstanding[path_id],
				       sample->fpcc_path_eject_rate_pps[path_id] *
					       frame_bits / 1e9,
				       sample->fpcc_path_probe_eject_rate_pps[path_id] *
					       frame_bits / 1e9,
				       sample->fpcc_path_target_rate_pps[path_id] *
					       frame_bits / 1e9,
				       sample->fpcc_path_capacity[path_id],
				       sample->fpcc_path_queueing[path_id],
				       sample->fpcc_path_q0[path_id],
				       fap_fpcc_load_mode_name(
					       sample->fpcc_path_mode[path_id]),
				       sample->fpcc_path_updates[path_id],
				       fap_fpcc_probe_episode_name(
					       sample->fpcc_path_probe_episode[path_id]),
				       sample->fpcc_path_probe_sent[path_id],
				       sample->fpcc_path_probe_acked[path_id],
				       sample->fpcc_path_probe_budget[path_id],
				       sample->fpcc_path_low_rtt_streak[path_id],
				       sample->fpcc_path_clear_all_streak[path_id],
				       sample->fpcc_path_sent[path_id],
				       sample->fpcc_path_sent_1rtt_ago[path_id],
				       sample->fpcc_path_clear_all_past[path_id] ?
					       "yes" : "no",
				       sample->fpcc_path_pru_triggers[path_id]);
			}
		}
		print_rtt("interval", &sample->rtt, elapsed_s);
	} else {
		uint64_t interval_rx = stats->rx_data_packets - previous->rx_data_packets;
		uint64_t interval_ecn = stats->rx_ecn_packets -
			previous->rx_ecn_packets;
		double ecn_ratio = interval_rx == 0 ? 0.0 :
			(double)interval_ecn / interval_rx;

		printf("time=%.6fs RATE role=receiver rx=%.3fGbps unique=%" PRIu64
		       " base=%" PRIu64 " buffered=%" PRIu64
		       " max_reorder=%" PRIu64 " ecn=%" PRIu64
		       " ecn_ratio=%.6f probes=%" PRIu64 "\n",
		       elapsed_s, rx_gbps, stats->rx_unique_packets,
		       sample->rx_base, sample->rx_buffered,
		       sample->rx_max_reorder,
		       interval_ecn, ecn_ratio,
		       stats->rx_probe_packets - previous->rx_probe_packets);
		print_reorder(&sample->reorder, elapsed_s);
	}
	*previous = *stats;
	*previous_tsc = now;
}

static void
print_interval_samples(const struct fap_config *cfg,
		       const struct fap_interval_sample *samples,
		       size_t sample_count, uint64_t start_tsc)
{
	struct fap_stats previous = {0};
	uint64_t previous_path_acked_packets[FAP_FPCC_MAX_PATHS] = {0};
	uint64_t previous_tsc = start_tsc;

	for (size_t i = 0; i < sample_count; i++)
		print_interval_sample(cfg, &samples[i], &previous,
				      previous_path_acked_packets,
				      &previous_tsc, start_tsc);
}

static void
sample_fpcc_state(struct fap_interval_sample *sample,
		  const struct fap_fpcc *fpcc,
		  const struct fap_tx_window *window)
{
	uint8_t path_id;

	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++) {
		const struct fap_fpcc_path_state *path = &fpcc->path[path_id];

		sample->fpcc_path_cwnd[path_id] = path->cwnd_packets;
		sample->fpcc_path_eject_rate_pps[path_id] = path->eject_rate_pps;
		sample->fpcc_path_probe_eject_rate_pps[path_id] =
			path->probe_eject_rate_pps;
		sample->fpcc_path_target_rate_pps[path_id] = path->target_rate_pps;
		sample->fpcc_path_capacity[path_id] = path->capacity_packets;
		sample->fpcc_path_queueing[path_id] = path->queueing_packets;
		sample->fpcc_path_q0[path_id] = path->q0_packets;
		sample->fpcc_path_outstanding[path_id] =
			window->path_outstanding[path_id];
		sample->fpcc_path_updates[path_id] = path->updates;
		sample->fpcc_path_probe_sent[path_id] = path->probe_sent_packets;
		sample->fpcc_path_probe_acked[path_id] = path->probe_acked_packets;
		sample->fpcc_path_probe_budget[path_id] = path->probe_budget_packets;
		sample->fpcc_path_pru_triggers[path_id] = path->pru_triggers;
		sample->fpcc_path_low_rtt_streak[path_id] = path->low_rtt_streak;
		sample->fpcc_path_clear_all_streak[path_id] =
			path->clear_all_streak;
		sample->fpcc_path_sent[path_id] = path->sent_packets;
		sample->fpcc_path_sent_1rtt_ago[path_id] = path->sent_1rtt_ago;
		sample->fpcc_path_clear_all_past[path_id] = path->clear_all_past;
		sample->fpcc_path_mode[path_id] = path->load_mode;
		sample->fpcc_path_probe_episode[path_id] = path->probe_episode;
	}
}

static void
print_fpcc_update_trace(const struct fap_fpcc *fpcc)
{
	size_t index;

	if (!fpcc->update_trace_enabled)
		return;
	printf("FPCC_UPDATE_TRACE_BEGIN anchor=first_fpcc_update"
	       " duration_us=%.0f samples=%zu dropped=%zu\n",
	       FAP_FPCC_UPDATE_TRACE_DURATION_US, fpcc->update_trace_count,
	       fpcc->update_trace_dropped);
	for (index = 0; index < fpcc->update_trace_count; index++) {
		const struct fap_fpcc_update_trace_sample *sample =
			&fpcc->update_trace_samples[index];
		double time_us = (double)sample->elapsed_tsc * 1000000.0 /
			fpcc->hz;
		double sender_time_us =
			(double)sample->sender_elapsed_tsc * 1000000.0 / fpcc->hz;
		double update_elapsed_us =
			(double)sample->update_elapsed_tsc * 1000000.0 / fpcc->hz;

		printf("FPCC_UPDATE_TRACE time_us=%.3f sender_time_us=%.3f"
		       " path=%u update=%" PRIu64
		       " update_elapsed_us=%.3f data_delta=%" PRIu64
		       " probe_delta=%" PRIu64
		       " data_sample_pps=%.3f probe_sample_pps=%.3f"
		       " cwnd=%.3f outstanding=%" PRIu64
		       " data_ack_rate_pps=%.3f probe_ack_rate_pps=%.3f"
		       " target_rate_pps=%.3f capacity=%.3f queueing=%.3f"
		       " q0=%.3f mode=%s episode=%s episode_active=%s"
		       " data_sent=%" PRIu64 " data_acked=%" PRIu64
		       " probe_sent=%" PRIu64 " probe_acked=%" PRIu64
		       " probe_budget=%" PRIu64
		       " rate_initialized=%s probe_rate_initialized=%s"
		       " pru_rtt_samples=%" PRIu64 " pru_avg_rtt_us=%.3f"
		       " low_rtt_streak=%u clear_all_streak=%u"
		       " clear_all_past=%s\n",
		       time_us, sender_time_us, sample->path_id, sample->updates,
		       update_elapsed_us, sample->data_acked_delta,
		       sample->probe_acked_delta, sample->data_sample_rate_pps,
		       sample->probe_sample_rate_pps, sample->cwnd_packets,
		       sample->outstanding, sample->data_eject_rate_pps,
		       sample->probe_eject_rate_pps, sample->target_rate_pps,
		       sample->capacity_packets, sample->queueing_packets,
		       sample->q0_packets,
		       fap_fpcc_load_mode_name(sample->load_mode),
		       fap_fpcc_probe_episode_name(sample->probe_episode),
		       sample->episode_active ? "yes" : "no",
		       sample->data_sent, sample->data_acked,
		       sample->probe_sent, sample->probe_acked,
		       sample->probe_budget,
		       sample->rate_initialized ? "yes" : "no",
		       sample->probe_rate_initialized ? "yes" : "no",
		       sample->pru_rtt_samples,
		       sample->pru_avg_rtt_tsc * 1000000.0 / fpcc->hz,
		       sample->low_rtt_streak, sample->clear_all_streak,
		       sample->clear_all_past ? "yes" : "no");
	}
	printf("FPCC_UPDATE_TRACE_END samples=%zu dropped=%zu\n",
	       fpcc->update_trace_count, fpcc->update_trace_dropped);
}

static bool
fpcc_path_window_open(const struct fap_fpcc *fpcc,
		      const uint64_t *path_outstanding)
{
	uint8_t path_id;

	for (path_id = 0; path_id < fpcc->config.num_paths; path_id++) {
		if (fpcc->path[path_id].cwnd_packets >
		    (double)path_outstanding[path_id])
			return true;
	}
	return false;
}

static void
run_sender(const struct fap_config *cfg, struct rte_mempool *pool,
	   const struct rte_ether_addr *local_mac)
{
	struct fap_path_selector selector;
	struct fap_swift swift;
	struct fap_mprdma_lb mprdma;
	struct fap_tx_window window;
	struct fap_fpcc fpcc;
	struct fap_ooo_send ooo;
	struct fap_fpcc_config fpcc_config = {
		.num_paths = cfg->physical_paths,
		.initial_total_cwnd_packets = cfg->tx_window_packets,
		.window_gain = cfg->fpcc_window_gain,
		.q0_max_packets = cfg->fpcc_q0_max_packets,
		.target_queue_ratio = cfg->fpcc_target_queue_ratio,
		.ack_ewma_alpha = cfg->fpcc_ack_ewma_alpha,
		.per_path_bdp_packets = (double)cfg->tx_window_packets /
			cfg->physical_paths,
		.ssprobe = cfg->fpcc_ssprobe,
		.pru = cfg->fpcc_pru,
		.rateopt = cfg->fpcc_rateopt,
		.pru_trigger = cfg->fpcc_pru_trigger,
		.start_trigger = cfg->fpcc_start_trigger,
	};
	struct fap_ooo_config ooo_config = {
		.num_paths = cfg->physical_paths,
		.delay_mode = cfg->fpcc_ooo_delay_mode,
		.rtt_ewma_alpha = 0.2,
		.threshold_us = cfg->fpcc_ooo_threshold_us,
		.stable_tolerance_us = cfg->fpcc_ooo_stable_tolerance_us,
		.stable_samples = cfg->fpcc_ooo_stable_samples,
		.max_skip_packets = cfg->fpcc_ooo_max_skip_packets,
		.enabled = cfg->fpcc_ooo_send,
	};
	struct fap_cc_state cc = {
		.cwnd = cfg->tx_window_packets,
		.min_cwnd = cfg->tx_window_packets,
		.max_cwnd = cfg->tx_window_packets,
	};
	struct fap_rtt_stats aggregate_rtt = {0};
	struct fap_rtt_stats interval_rtt = {0};
	struct fap_rtt_stats path_rtt[UINT8_MAX + 1] = {{0}};
	struct fap_histogram rtt_histogram = {0};
	struct fap_histogram rtt_steady_histogram = {0};
	struct fap_histogram queueing_histogram = {0};
	struct fap_histogram queueing_steady_histogram = {0};
	struct fap_stats stats = {0};
	struct fap_interval_sample *samples;
	size_t sample_count = 0;
	size_t sample_capacity;
	uint64_t path_acks[UINT8_MAX + 1] = {0};
	uint64_t path_ecn_acks[UINT8_MAX + 1] = {0};
	const uint16_t data_frame_length = sizeof(struct rte_ether_hdr) + cfg->mtu;
	const uint64_t hz = rte_get_tsc_hz();
	const double rtt_histogram_bins_per_cycle =
		1.0 / (FAP_RTT_HISTOGRAM_BIN_WIDTH_US * 1e-6 * hz);
	const uint64_t start = rte_get_tsc_cycles();
	const uint64_t end = start + cfg->duration_s * hz;
	const uint64_t drain_end = end + 3 * hz;
	const uint64_t rto_tsc = (uint64_t)cfg->rto_us * hz / 1000000;
	const uint64_t histogram_steady_start_tsc =
		(uint64_t)cfg->histogram_steady_start_us * hz / 1000000;
	const uint64_t histogram_steady_end_tsc =
		(uint64_t)cfg->histogram_steady_end_us * hz / 1000000;
	const uint64_t stats_interval_tsc =
		(uint64_t)cfg->stats_interval_us * hz / 1000000;
	uint64_t previous_tsc = start;
	uint64_t pacing_next_tsc = start;
	uint64_t pacing_interval_tsc = 0;
	uint64_t ooo_send_limit_seq = 0;
	double pacing_rate_pps = 0.0;
	bool fpcc_enabled = cfg->cc_mode == FAP_CC_FPCC;
	bool falcon_enabled = cfg->cc_mode == FAP_CC_FALCON;
	bool mprdma_enabled = cfg->cc_mode == FAP_CC_MPRDMA_FULL;
	bool enforce_global_window = (!fpcc_enabled && !falcon_enabled) || cfg->fpcc_global_window;
	bool pacing_started = false;
	bool pacing_data_ready = true;
	uint8_t probe_rr_path = 0;
	uint64_t probe_sequence = 0;
	uint64_t startup_rx_polls = 0;
	uint64_t startup_last_rx_poll_tsc = start;
	uint64_t startup_max_rx_poll_gap_tsc = 0;
	uint64_t startup_current_rx_poll_gap_tsc = 0;
	uint64_t startup_first_data_tx_return_tsc = 0;
	uint64_t startup_first_probe_tx_return_tsc = 0;
	uint64_t startup_first_data_ack_tsc = 0;
	bool startup_first_data_tx_logged = false;
	bool startup_first_probe_tx_logged = false;
	bool startup_first_data_ack_logged = false;
	bool startup_first_probe_ack_logged = false;
	bool startup_first_post_ack_data_tx_logged = false;

	sample_capacity = (size_t)((uint64_t)cfg->duration_s * 1000000 /
				   cfg->stats_interval_us) + 16;
	samples = calloc(sample_capacity, sizeof(*samples));
	if (samples == NULL)
		rte_exit(EXIT_FAILURE, "cannot allocate statistics samples\n");
	prefault_pages(samples, sample_capacity * sizeof(*samples));
	if (histogram_init(&rtt_histogram,
			   (size_t)cfg->rto_us * 2U) != 0)
		rte_exit(EXIT_FAILURE, "cannot allocate RTT histogram\n");
	if (histogram_init(&rtt_steady_histogram,
			   (size_t)cfg->rto_us * 2U) != 0)
		rte_exit(EXIT_FAILURE, "cannot allocate steady RTT histogram\n");
	if (histogram_init(&queueing_histogram,
			   (size_t)cfg->rto_us * 2U +
			   FAP_QUEUEING_HISTOGRAM_NEGATIVE_BINS) != 0)
		rte_exit(EXIT_FAILURE, "cannot allocate queueing histogram\n");
	if (histogram_init(&queueing_steady_histogram,
			   (size_t)cfg->rto_us * 2U +
			   FAP_QUEUEING_HISTOGRAM_NEGATIVE_BINS) != 0)
		rte_exit(EXIT_FAILURE,
			 "cannot allocate steady queueing histogram\n");
	for (uint8_t path_id = 0; path_id < cfg->physical_paths; path_id++) {
		fpcc_config.base_rtt_us[path_id] =
			cfg->fpcc_base_rtts_us[path_id];
		fpcc_config.update_interval_us[path_id] =
			cfg->fpcc_update_intervals_us[path_id];
	}
	if (FAP_PROBE_LINE_BDP) {
		double min_base_us = cfg->fpcc_base_rtts_us[0];
		for (uint8_t p = 1; p < cfg->physical_paths; p++)
			min_base_us = fmin(min_base_us, cfg->fpcc_base_rtts_us[p]);
		fpcc_config.per_path_bdp_packets = cfg->line_rate_gbps * 1e3 * min_base_us /
			(cfg->physical_paths * (sizeof(struct rte_ether_hdr) + cfg->mtu) * 8.0);
	}

	if (((fpcc_enabled || falcon_enabled || mprdma_enabled) ?
	     fap_path_selector_init_fap(&selector, cfg->udp_source_base,
					cfg->udp_source_count,
					cfg->physical_paths) :
	     fap_path_selector_init_rps(&selector, cfg->udp_source_base,
					cfg->udp_source_count,
					cfg->physical_paths)) != 0 ||
	    fap_tx_window_init(&window, cfg->tx_window_packets,
			       cfg->rx_window_packets) != 0)
		rte_exit(EXIT_FAILURE, "cannot initialize sender state\n");
	if (falcon_enabled)
		fap_swift_init(&swift, cfg->physical_paths, cfg->tx_window_packets,
			cfg->fpcc_base_rtts_us, cfg->line_rate_gbps, cfg->mtu);
	if (mprdma_enabled && fap_mprdma_init(&mprdma, cfg->rx_window_packets + FAP_BURST) != 0)
		rte_exit(EXIT_FAILURE, "cannot initialize MP-RDMA ACK clock\n");
	if (mprdma_enabled) {
		mprdma.late_threshold = cfg->mprdma_late_ack_packets;
		printf("MPRDMA_CONFIG late_ack_packets=%u probe_probability=0.01 seed=1\n", mprdma.late_threshold);
	}
	if (fpcc_enabled) {
		if (fap_fpcc_init(&fpcc, &fpcc_config, hz) != 0)
			rte_exit(EXIT_FAILURE, "cannot initialize FPCC state\n");
		if (fap_ooo_init(&ooo, &ooo_config) != 0)
			rte_exit(EXIT_FAILURE, "cannot initialize OOO sender state\n");
		if (ooo_config.delay_mode == FAP_OOO_DELAY_STATIC) {
			for (uint8_t path_id = 0; path_id < cfg->physical_paths;
			     path_id++) {
				if (fap_ooo_set_static_delay(
					    &ooo, path_id,
					    cfg->fpcc_base_rtts_us[path_id]) != 0)
					rte_exit(EXIT_FAILURE,
						 "cannot set static OOO delay\n");
			}
		}
		if (cfg->fpcc_update_trace &&
		    fap_fpcc_update_trace_enable(&fpcc, start) != 0)
			rte_exit(EXIT_FAILURE,
				 "cannot allocate FPCC update trace\n");
	}

	struct rusage loop_usage_start, loop_usage_end;
	getrusage(RUSAGE_SELF, &loop_usage_start);
	while (!force_quit) {
		struct rte_mbuf *rx_packets[FAP_BURST];
		uint64_t rx_poll_tsc = cfg->fpcc_update_trace ?
			rte_get_tsc_cycles() : 0;
		uint16_t received = rte_eth_rx_burst(cfg->port_id, 0, rx_packets,
						     FAP_BURST);
		uint64_t now = rte_get_tsc_cycles();
		uint16_t i;
		bool flush_ooo_holes = now >= end &&
			window.next_seq < ooo_send_limit_seq;

		if (fpcc_enabled)
			fap_fpcc_startup_due(&fpcc, now);

		if (cfg->fpcc_update_trace) {
			uint64_t gap = rx_poll_tsc - startup_last_rx_poll_tsc;

			startup_current_rx_poll_gap_tsc = gap;
			startup_rx_polls++;
			startup_last_rx_poll_tsc = rx_poll_tsc;
			if (gap > startup_max_rx_poll_gap_tsc)
				startup_max_rx_poll_gap_tsc = gap;
		}

		for (i = 0; i < received; i++) {
			struct fap_packet_view view;
			if (parse_packet(rx_packets[i], cfg, &view) == 0 &&
			    view.fap->type == FAP_PACKET_ACK) {
				uint64_t seq = rte_be_to_cpu_64(view.fap->seq);
				bool probe_ack =
					(view.fap->flags & FAP_FLAG_BW_PROBE) != 0;
				bool ecn_marked =
					(view.fap->flags & FAP_FLAG_ECN_CE) != 0;
				uint64_t timestamp =
					rte_be_to_cpu_64(view.fap->tx_timestamp);
				struct fap_tx_slot *slot;
				bool valid_slot;
				bool sample_rtt;
				uint8_t path;

				valid_slot = seq >= window.base_seq &&
					seq - window.base_seq < window.tracking_size;
				stats.rx_ack_packets++;
				if (probe_ack) {
					path = view.fap->path_id;
					stats.rx_probe_ack_packets++;
					if (cfg->fpcc_update_trace &&
					    !startup_first_probe_ack_logged) {
						printf("time=%.6fs HOST_STARTUP_TRACE role=sender "
						       "event=first_probe_ack path=%u rx_polls=%" PRIu64
						       " max_rx_poll_gap_us=%.3f data_acks=%" PRIu64
						       " probe_acks=%" PRIu64 "\n",
						       (double)(now - start) / hz, path,
						       startup_rx_polls,
						       (double)startup_max_rx_poll_gap_tsc * 1e6 / hz,
						       stats.acked_packets,
						       stats.rx_probe_ack_packets);
						startup_first_probe_ack_logged = true;
					}
					if (fpcc_enabled && path < cfg->physical_paths)
						fap_fpcc_on_probe_ack(&fpcc, path, now);
					rte_pktmbuf_free(rx_packets[i]);
					continue;
				}
				slot = &window.slots[seq % window.tracking_size];
				valid_slot = valid_slot && slot->active && slot->seq == seq;
				sample_rtt = valid_slot && slot->transmissions == 1;
				path = valid_slot ? slot->path_id : 0;
				if (fap_tx_window_on_ack(&window, seq)) {
					uint64_t rtt_cycles = now - timestamp;

					stats.acked_packets++;
					if (cfg->fpcc_update_trace &&
					    !startup_first_data_ack_logged) {
						printf("time=%.6fs HOST_STARTUP_TRACE role=sender "
						       "event=first_data_ack seq=%" PRIu64
						       " path=%u rx_polls=%" PRIu64
						       " poll_gap_us=%.3f rx_burst_us=%.3f"
						       " max_rx_poll_gap_us=%.3f rtt_us=%.3f"
						       " data_tx_return_to_poll_us=%.3f"
						       " probe_tx_return_to_poll_us=%.3f"
						       " data_acks=%" PRIu64
						       " probe_acks=%" PRIu64 "\n",
						       (double)(now - start) / hz, seq, path,
						       startup_rx_polls,
						       (double)startup_current_rx_poll_gap_tsc *
							1e6 / hz,
						       (double)(now - rx_poll_tsc) * 1e6 / hz,
						       (double)startup_max_rx_poll_gap_tsc *
							1e6 / hz,
						       (double)rtt_cycles * 1e6 / hz,
						       startup_first_data_tx_return_tsc == 0 ?
							0.0 :
						       (double)(rx_poll_tsc -
							startup_first_data_tx_return_tsc) *
							1e6 / hz,
						       startup_first_probe_tx_return_tsc == 0 ?
							0.0 :
						       (double)(rx_poll_tsc -
							startup_first_probe_tx_return_tsc) *
							1e6 / hz,
						       stats.acked_packets,
						       stats.rx_probe_ack_packets);
						startup_first_data_ack_tsc = now;
						startup_first_data_ack_logged = true;
					}
					path_acks[path]++;
					if (ecn_marked) {
						stats.ecn_acked_packets++;
						path_ecn_acks[path]++;
					}
					cc_on_ack(cfg, &cc, ecn_marked);
					if (falcon_enabled && sample_rtt)
						fap_swift_ack(&swift, path, (double)(now - start) * 1e6 / hz,
							(double)rtt_cycles * 1e6 / hz);
					if (mprdma_enabled)
						fap_mprdma_ack(&mprdma, seq, path);
					if (fpcc_enabled)
						fap_fpcc_on_data_ack(
							&fpcc, path, now, rtt_cycles,
							sample_rtt);
					if (sample_rtt) {
						double queueing_us;
						int64_t queueing_histogram_bin;
						bool steady_histogram_sample;

						if (fpcc_enabled)
							fap_ooo_on_rtt_sample(
								&ooo, path,
								(double)rtt_cycles * 1000000.0 /
									hz);
						update_rtt(&aggregate_rtt, rtt_cycles);
						update_rtt(&interval_rtt, rtt_cycles);
						update_rtt(&path_rtt[path],
							   rtt_cycles);
						uint64_t rtt_histogram_bin =
							(uint64_t)((double)rtt_cycles *
								rtt_histogram_bins_per_cycle);
						queueing_us =
							(double)rtt_cycles * 1000000.0 / hz -
							cfg->fpcc_base_rtts_us[path];
						queueing_histogram_bin =
							(int64_t)floor(
								queueing_us /
								FAP_QUEUEING_HISTOGRAM_BIN_WIDTH_US) +
							(int64_t)
								FAP_QUEUEING_HISTOGRAM_NEGATIVE_BINS;
						steady_histogram_sample =
							now - start >= histogram_steady_start_tsc &&
							now - start < histogram_steady_end_tsc;

						histogram_update(
							&rtt_histogram, rtt_histogram_bin);
						histogram_update_signed(
							&queueing_histogram,
							queueing_histogram_bin);
						if (steady_histogram_sample) {
							histogram_update(
								&rtt_steady_histogram,
								rtt_histogram_bin);
							histogram_update_signed(
								&queueing_steady_histogram,
								queueing_histogram_bin);
						}
					}
				}
			} else {
				stats.invalid_packets++;
			}
			rte_pktmbuf_free(rx_packets[i]);
		}
		if (fpcc_enabled) {
			fap_fpcc_update_due(&fpcc, now, window.path_outstanding);
			cc.cwnd = fap_fpcc_total_cwnd(&fpcc);
			if (cc.cwnd < cc.min_cwnd)
				cc.min_cwnd = cc.cwnd;
			if (cc.cwnd > cc.max_cwnd)
				cc.max_cwnd = cc.cwnd;
		}
		if (falcon_enabled) {
			cc.cwnd = 0;
			for (i = 0; i < cfg->physical_paths; i++) cc.cwnd += swift.cwnd[i];
			cc.min_cwnd = fmin(cc.min_cwnd, cc.cwnd);
			cc.max_cwnd = fmax(cc.max_cwnd, cc.cwnd);
		}
		if (fpcc_enabled && cfg->pacing) {
			double frame_bits = data_frame_length * 8.0;
			double line_rate_pps = cfg->line_rate_gbps * 1e9 / frame_bits;
			bool update_started = false;

			for (i = 0; i < cfg->physical_paths; i++) {
				if (fpcc.path[i].updates != 0) {
					update_started = true;
					break;
				}
			}
			pacing_rate_pps = FAP_PACING_GAIN * fap_fpcc_total_target_rate_pps(&fpcc);
			if (pacing_rate_pps > line_rate_pps)
				pacing_rate_pps = line_rate_pps;
			if (pacing_rate_pps > 0.0) {
				double interval = ceil((double)hz / pacing_rate_pps);

				pacing_interval_tsc = interval < 1.0 ? 1 :
					(uint64_t)interval;
			} else {
				pacing_interval_tsc = 0;
			}
			if (!pacing_started && update_started) {
				pacing_started = true;
				pacing_next_tsc = now;
				printf("time=%.6fs FPCC_EVENT event=pacing_start "
				       "global_cwnd=%.3f per_path_rtt=on "
				       "rate=%.3fGbps\n",
				       (double)(now - start) / hz, cc.cwnd,
				       pacing_rate_pps * frame_bits * 1e-9);
			}
			pacing_data_ready = !pacing_started || fap_pacer_credit(
				now, &pacing_next_tsc, pacing_interval_tsc, FAP_BURST) != 0;
		} else {
			pacing_data_ready = true;
		}

		if ((now < end || flush_ooo_holes) &&
		    (!enforce_global_window ||
		     (double)window.outstanding < cc.cwnd) &&
		    (!fpcc_enabled ||
		     fpcc_path_window_open(&fpcc, window.path_outstanding)) &&
		    pacing_data_ready &&
		    window.next_seq - window.base_seq < window.tracking_size) {
			struct rte_mbuf *tx_packets[FAP_BURST];
			struct fap_path_choice choices[FAP_BURST];
			uint64_t sequences[FAP_BURST];
			uint16_t path_prepared[FAP_FPCC_MAX_PATHS] = {0};
			double path_cwnd[FAP_FPCC_MAX_PATHS] = {0};
			double ooo_rate_window[FAP_FPCC_MAX_PATHS] = {0};
			uint16_t prepared = 0;
			uint16_t sent;
			uint16_t pacing_limit = FAP_BURST;
			uint64_t prepare_start_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : 0;
			uint64_t prepare_done_tsc;
			uint64_t tx_timestamp;
			uint64_t tx_call_tsc;
			uint64_t tx_done_tsc;

			if (fpcc_enabled) {
				for (i = 0; i < cfg->physical_paths; i++)
					path_cwnd[i] = fpcc.path[i].cwnd_packets;
				for (i = 0; i < cfg->physical_paths; i++)
					ooo_rate_window[i] = FAP_OOO_ACK_RATE && fpcc.path[i].rate_initialized ?
						fpcc.path[i].eject_rate_pps * cfg->fpcc_base_rtts_us[i] / 1e6 : path_cwnd[i];
				if (cfg->pacing && pacing_started)
					pacing_limit = fap_pacer_credit(now, &pacing_next_tsc,
						pacing_interval_tsc, FAP_BURST);
				if (flush_ooo_holes)
					pacing_limit = 1;
			}

			if (falcon_enabled)
				for (i = 0; i < cfg->physical_paths; i++) path_cwnd[i] = swift.cwnd[i];

			while (prepared < FAP_BURST && prepared < pacing_limit &&
			       (!enforce_global_window ||
				(double)(window.outstanding + prepared) < cc.cwnd) &&
			       window.next_seq + prepared - window.base_seq <
				       window.tracking_size) {
				uint64_t seq = window.next_seq + prepared;
				choices[prepared] = fpcc_enabled ?
					fap_path_select_deficit(
						&selector, path_cwnd,
						window.path_outstanding, path_prepared) :
					falcon_enabled ? fap_select_max_window(&selector, path_cwnd,
						window.path_outstanding, path_prepared) :
					mprdma_enabled ? fap_mprdma_select(&mprdma, &selector, seq,
						prepared, window.outstanding) :
					fap_path_select(&selector, seq, false);
				if (!choices[prepared].valid)
					break;
				if (fpcc_enabled && !flush_ooo_holes)
					seq = fap_ooo_select_seq(
						&ooo, choices[prepared].physical_path,
						&window, ooo_rate_window, sequences, prepared);
				if (seq == UINT64_MAX)
					break;
				sequences[prepared] = seq;
				tx_packets[prepared] = build_packet(
					pool, cfg, local_mac, FAP_PACKET_DATA, seq,
					choices[prepared].physical_path,
					choices[prepared].udp_source_port,
					cfg->udp_destination_port, 0, 0);
				if (tx_packets[prepared] == NULL)
					break;
				if (fpcc_enabled || falcon_enabled)
					path_prepared[choices[prepared].physical_path]++;
				prepared++;
			}
			prepare_done_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : 0;
			tx_timestamp = rte_get_tsc_cycles();
			for (i = 0; i < prepared; i++)
				stamp_packet_tx_time(tx_packets[i], tx_timestamp);
			tx_call_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : 0;
			sent = rte_eth_tx_burst(cfg->port_id, 0, tx_packets,
						prepared);
			tx_done_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : tx_timestamp;
			for (i = 0; i < sent; i++) {
				if (fap_tx_window_on_send(
					    &window, sequences[i], tx_timestamp,
					    choices[i].udp_source_port,
					    choices[i].physical_path, false) != 0)
					rte_exit(EXIT_FAILURE,
						 "sender window state error\n");
				if (fpcc_enabled)
					fap_ooo_on_data_sent(&ooo, choices[i].physical_path, sequences[i]);
				if (fpcc_enabled)
					fap_fpcc_on_data_sent(
						&fpcc, choices[i].physical_path,
						tx_timestamp);
				if (sequences[i] >= ooo_send_limit_seq)
					ooo_send_limit_seq = sequences[i] + 1;
			}
			if (mprdma_enabled) fap_mprdma_sent(&mprdma, sent);
			free_unsent(tx_packets, sent, prepared);
			stats.tx_data_packets += sent;
			stats.tx_data_bytes += (uint64_t)sent * data_frame_length;
			stats.tx_failed_packets += prepared - sent;
			if (cfg->fpcc_update_trace && sent != 0 &&
			    !startup_first_data_tx_logged) {
				printf("time=%.6fs HOST_STARTUP_TRACE role=sender "
				       "event=first_data_tx prepared=%u sent=%u "
				       "first_seq=%" PRIu64 " prepare_us=%.3f"
				       " stamp_us=%.3f tx_burst_us=%.3f"
				       " stamp_to_tx_return_us=%.3f\n",
				       (double)(tx_timestamp - start) / hz, prepared, sent,
				       sequences[0],
				       (double)(prepare_done_tsc - prepare_start_tsc) * 1e6 / hz,
				       (double)(tx_call_tsc - tx_timestamp) * 1e6 / hz,
				       (double)(tx_done_tsc - tx_call_tsc) * 1e6 / hz,
				       (double)(tx_done_tsc - tx_timestamp) * 1e6 / hz);
				startup_first_data_tx_return_tsc = tx_done_tsc;
				startup_first_data_tx_logged = true;
			}
			if (cfg->fpcc_update_trace && sent != 0 &&
			    startup_first_data_ack_tsc != 0 &&
			    !startup_first_post_ack_data_tx_logged) {
				printf("time=%.6fs HOST_STARTUP_TRACE role=sender "
				       "event=first_post_ack_data_tx prepared=%u sent=%u"
				       " ack_to_prepare_us=%.3f prepare_us=%.3f"
				       " stamp_us=%.3f tx_burst_us=%.3f"
				       " ack_to_tx_return_us=%.3f\n",
				       (double)(tx_done_tsc - start) / hz, prepared, sent,
				       (double)(prepare_start_tsc - startup_first_data_ack_tsc) *
					1e6 / hz,
				       (double)(prepare_done_tsc - prepare_start_tsc) * 1e6 / hz,
				       (double)(tx_call_tsc - tx_timestamp) * 1e6 / hz,
				       (double)(tx_done_tsc - tx_call_tsc) * 1e6 / hz,
				       (double)(tx_done_tsc - startup_first_data_ack_tsc) * 1e6 / hz);
				startup_first_post_ack_data_tx_logged = true;
			}
			if (fpcc_enabled && cfg->pacing && pacing_started && sent != 0) {
				fap_pacer_commit(&pacing_next_tsc, pacing_interval_tsc, sent);
				pacing_data_ready = false;
			}
		}

		if (fpcc_enabled && fpcc.ssprobe_pending &&
		    (enforce_global_window ?
		     (double)window.outstanding >= cc.cwnd :
		     !fpcc_path_window_open(&fpcc, window.path_outstanding))) {
			uint64_t ssprobe_start = rte_get_tsc_cycles();

			if (fap_fpcc_start_ssprobe(&fpcc, ssprobe_start,
						     window.path_outstanding)) {
				double elapsed_s =
					(double)(ssprobe_start - start) / hz;

				printf("time=%.6fs FPCC_EVENT event=ssprobe_start "
				       "data_outstanding=%" PRIu64 " cwnd=%.3f",
				       elapsed_s, window.outstanding, cc.cwnd);
				for (i = 0; i < cfg->physical_paths; i++)
					printf(" path%u_outstanding=%" PRIu64
					       " path%u_probe_budget=%" PRIu64,
					       i, window.path_outstanding[i], i,
					       fpcc.path[i].probe_budget_packets);
				printf("\n");
				now = ssprobe_start;
			}
		}

		if (fpcc_enabled && now < end) {
			bool normal_data_ready =
				(!enforce_global_window ||
				 (double)window.outstanding < cc.cwnd) &&
				window.next_seq - window.base_seq < window.tracking_size &&
				pacing_data_ready;

			if (normal_data_ready)
				normal_data_ready = fpcc_path_window_open(
					&fpcc, window.path_outstanding);
			if (!normal_data_ready) {
				struct rte_mbuf *probe_packets[FAP_BURST];
				uint8_t probe_paths[FAP_BURST];
				uint16_t path_prepared[FAP_FPCC_MAX_PATHS] = {0};
				uint16_t prepared = 0;
				uint16_t misses = 0;
				uint64_t prepare_start_tsc = cfg->fpcc_update_trace ?
					rte_get_tsc_cycles() : 0;

				while (prepared < FAP_BURST &&
				       misses < cfg->physical_paths) {
					uint8_t path = probe_rr_path;
					struct fap_fpcc_path_state *state = &fpcc.path[path];
					struct fap_path_choice choice;

					probe_rr_path = (probe_rr_path + 1) %
						cfg->physical_paths;
					if (!fap_fpcc_probe_pending(&fpcc, path, now) ||
					    state->probe_sent_packets + path_prepared[path] >=
						    state->probe_budget_packets) {
						misses++;
						continue;
					}
					choice = fap_path_select_explicit(&selector, path);
					if (!choice.valid) {
						misses++;
						continue;
					}
					probe_packets[prepared] = build_packet(
						pool, cfg, local_mac, FAP_PACKET_BW_PROBE,
						probe_sequence++, path,
						choice.udp_source_port,
						cfg->udp_destination_port,
						FAP_FLAG_BW_PROBE, 0);
					if (probe_packets[prepared] == NULL)
						break;
					probe_paths[prepared] = path;
					path_prepared[path]++;
					prepared++;
					misses = 0;
				}
				if (prepared != 0) {
					uint64_t prepare_done_tsc = cfg->fpcc_update_trace ?
						rte_get_tsc_cycles() : 0;
					uint64_t tx_timestamp = rte_get_tsc_cycles();
					uint64_t tx_call_tsc;
					uint64_t tx_done_tsc;
					uint16_t sent;

					for (i = 0; i < prepared; i++)
						stamp_packet_tx_time(probe_packets[i], tx_timestamp);
					tx_call_tsc = cfg->fpcc_update_trace ?
						rte_get_tsc_cycles() : 0;
					sent = rte_eth_tx_burst(
						cfg->port_id, 0, probe_packets, prepared);
					tx_done_tsc = cfg->fpcc_update_trace ?
						rte_get_tsc_cycles() : tx_timestamp;

					for (i = 0; i < sent; i++)
						fap_fpcc_on_probe_sent(&fpcc, probe_paths[i]);
					free_unsent(probe_packets, sent, prepared);
					stats.tx_probe_packets += sent;
					stats.tx_probe_bytes +=
						(uint64_t)sent * data_frame_length;
					stats.tx_failed_packets += prepared - sent;
					if (cfg->fpcc_update_trace && sent != 0 &&
					    !startup_first_probe_tx_logged) {
						printf("time=%.6fs HOST_STARTUP_TRACE role=sender "
						       "event=first_probe_tx prepared=%u sent=%u "
						       "data_tx=%" PRIu64 " prepare_us=%.3f"
						       " stamp_us=%.3f tx_burst_us=%.3f"
						       " stamp_to_tx_return_us=%.3f"
						       " data_tx_return_to_probe_return_us=%.3f\n",
						       (double)(tx_timestamp - start) / hz, prepared, sent,
						       stats.tx_data_packets,
						       (double)(prepare_done_tsc - prepare_start_tsc) *
							1e6 / hz,
						       (double)(tx_call_tsc - tx_timestamp) * 1e6 / hz,
						       (double)(tx_done_tsc - tx_call_tsc) * 1e6 / hz,
						       (double)(tx_done_tsc - tx_timestamp) * 1e6 / hz,
						       startup_first_data_tx_return_tsc == 0 ? 0.0 :
						       (double)(tx_done_tsc -
							startup_first_data_tx_return_tsc) * 1e6 / hz);
						startup_first_probe_tx_return_tsc = tx_done_tsc;
						startup_first_probe_tx_logged = true;
					}
				}
			}
		}

		now = rte_get_tsc_cycles();
		if (pacing_data_ready) {
			struct fap_tx_slot *expired =
				fap_tx_window_find_expired(&window, now, rto_tsc);
			if (expired != NULL) {
				struct fap_path_choice choice = {
					.udp_source_port = expired->udp_source_port,
					.physical_path = expired->path_id,
					.valid = true,
				};
					struct rte_mbuf *packet = build_packet(
						pool, cfg, local_mac, FAP_PACKET_DATA,
						expired->seq, choice.physical_path,
						choice.udp_source_port,
						cfg->udp_destination_port, 0, 0);
					if (packet != NULL) {
						uint64_t tx_timestamp = rte_get_tsc_cycles();
						uint16_t sent;

						stamp_packet_tx_time(packet, tx_timestamp);
						sent = rte_eth_tx_burst(
						cfg->port_id, 0, &packet, 1);
					if (sent == 1) {
							fap_tx_window_on_send(
								&window, expired->seq, tx_timestamp,
							choice.udp_source_port,
							choice.physical_path, true);
						stats.tx_data_packets++;
						stats.tx_data_bytes += data_frame_length;
						stats.retransmissions++;
						if (fpcc_enabled && cfg->pacing &&
						    pacing_started) {
								pacing_next_tsc = tx_timestamp +
								pacing_interval_tsc;
							pacing_data_ready = false;
						}
					} else {
						rte_pktmbuf_free(packet);
						stats.tx_failed_packets++;
					}
				}
			}
		}

		if (now - previous_tsc >= stats_interval_tsc) {
			if (sample_count < sample_capacity) {
				struct fap_interval_sample *sample =
					&samples[sample_count++];

				sample->tsc = now;
				sample->stats = stats;
				for (i = 0; i < cfg->physical_paths; i++)
					sample->path_acked_packets[i] = path_acks[i];
				sample->tx_outstanding = window.outstanding;
				sample->tx_base = window.base_seq;
				sample->tx_next = window.next_seq;
				sample->cwnd = cc.cwnd;
				sample->rtt = interval_rtt;
				if (fpcc_enabled)
					sample_fpcc_state(sample, &fpcc, &window);
			}
			previous_tsc = now;
			memset(&interval_rtt, 0, sizeof(interval_rtt));
		}
		if (now >= end && window.outstanding == 0 &&
		    window.base_seq >= ooo_send_limit_seq)
			break;
		if (now >= drain_end)
			break;
	}

	getrusage(RUSAGE_SELF, &loop_usage_end);
	printf("HOST_PAGE_FAULTS role=sender prefault=%d minor=%ld major=%ld\n",
	       FAP_PREFAULT, loop_usage_end.ru_minflt - loop_usage_start.ru_minflt,
	       loop_usage_end.ru_majflt - loop_usage_start.ru_majflt);
	if (mprdma_enabled) {
		printf("MPRDMA_LB late_acks=%" PRIu64 " probe_choices=%" PRIu64 " pending_ack_paths=%u\n",
			mprdma.late_acks, mprdma.probes, mprdma.count);
		fap_mprdma_fini(&mprdma);
	}
	if (falcon_enabled)
		for (uint8_t i = 0; i < cfg->physical_paths; i++)
			printf("FALCON_PATH path=%u cwnd=%.6f base_us=%.3f max_cwnd=%.3f\n",
				i, swift.cwnd[i], swift.base_us[i], swift.max_cwnd);
	print_interval_samples(cfg, samples, sample_count, start);
	if (fpcc_enabled)
		print_fpcc_update_trace(&fpcc);
	double elapsed_s = (double)(rte_get_tsc_cycles() - start) / hz;
	printf("time=%.6fs SUMMARY role=sender tx_packets=%" PRIu64
	       " acked_packets=%" PRIu64 " outstanding=%" PRIu64
	       " retransmissions=%" PRIu64 " tx_failed=%" PRIu64
	       " invalid=%" PRIu64 " ecn_acks=%" PRIu64
	       " tx_probes=%" PRIu64 " probe_acks=%" PRIu64
	       " final_cwnd=%.3f min_cwnd=%.3f max_cwnd=%.3f\n",
	       elapsed_s, stats.tx_data_packets, stats.acked_packets,
	       window.outstanding,
	       stats.retransmissions, stats.tx_failed_packets,
	       stats.invalid_packets, stats.ecn_acked_packets,
	       stats.tx_probe_packets, stats.rx_probe_ack_packets, cc.cwnd,
	       cc.min_cwnd, cc.max_cwnd);
	print_rtt("all", &aggregate_rtt, elapsed_s);
	for (uint16_t path = 0; path < cfg->physical_paths; path++) {
		char scope[16];

		snprintf(scope, sizeof(scope), "path%u", path);
		print_rtt(scope, &path_rtt[path], elapsed_s);
		printf("time=%.6fs CC scope=path%u acks=%" PRIu64
		       " ecn_acks=%" PRIu64
		       " ecn_ratio=%.6f\n", elapsed_s, path, path_acks[path],
		       path_ecn_acks[path],
		       path_acks[path] == 0 ? 0.0 :
		       (double)path_ecn_acks[path] / path_acks[path]);
		if (fpcc_enabled) {
			const struct fap_fpcc_path_state *state = &fpcc.path[path];

			printf("time=%.6fs FPCC_SUMMARY scope=path%u cwnd=%.3f "
			       "min_cwnd=%.3f max_cwnd=%.3f outstanding=%" PRIu64
			       " acked=%" PRIu64 " updates=%" PRIu64 " mode=%s"
			       " probe_episode=%s probe_sent=%" PRIu64
			       " probe_acked=%" PRIu64 " clear_all_streak=%u"
			       " clear_all_past=%s pru_triggers=%" PRIu64 "\n",
			       elapsed_s, path, state->cwnd_packets,
			       state->min_cwnd_packets, state->max_cwnd_packets,
			       window.path_outstanding[path], state->acked_packets,
			       state->updates,
			       fap_fpcc_load_mode_name(state->load_mode),
			       fap_fpcc_probe_episode_name(state->probe_episode),
			       state->probe_sent_packets, state->probe_acked_packets,
			       state->clear_all_streak,
			       state->clear_all_past ? "yes" : "no",
			       state->pru_triggers);
		}
	}
	if (fpcc_enabled)
		fap_fpcc_update_trace_fini(&fpcc);
	if (fpcc_enabled) {
		for (uint8_t p = 0; p < cfg->physical_paths; p++)
			printf("PRU_RTT_REFERENCE path=%u control_us=%.3f observed_min_us=%.3f\n",
			       p, cfg->fpcc_base_rtts_us[p], fpcc.path[p].min_data_rtt_tsc * 1e6 / hz);
		printf("time=%.6fs OOO_SEND_SUMMARY enabled=%s mode=%s "
		       "decisions=%" PRIu64 " skip_decisions=%" PRIu64
		       " skipped_packets=%" PRIu64 " max_skip=%u",
		       elapsed_s, ooo.config.enabled ? "on" : "off",
		       fap_ooo_delay_mode_name(ooo.config.delay_mode),
		       ooo.stats.decisions, ooo.stats.skip_decisions,
		       ooo.stats.skipped_packets, ooo.stats.max_skip_packets);
		printf(" monotonic_adjustments=%" PRIu64 " monotonic_waits=%" PRIu64,
		       ooo.stats.monotonic_adjustments, ooo.stats.monotonic_waits);
		for (uint16_t path = 0; path < cfg->physical_paths; path++) {
			double delay_us = 0.0;

			(void)fap_ooo_get_delay_us(&ooo, path, &delay_us);
			printf(" path%u_delay_us=%.3f path%u_stable=%u", path,
			       delay_us, path, ooo.path[path].stable_rtt_samples);
		}
		printf("\n");
	}
	if (cfg->fpcc_update_trace)
		printf("HOST_STARTUP_TRACE role=sender event=summary rx_polls=%" PRIu64
		       " max_rx_poll_gap_us=%.3f first_data_ack=%s "
		       "first_probe_ack=%s\n",
		       startup_rx_polls,
		       (double)startup_max_rx_poll_gap_tsc * 1e6 / hz,
		       startup_first_data_ack_logged ? "yes" : "no",
		       startup_first_probe_ack_logged ? "yes" : "no");
	print_rtt_histogram("valid_data_ack", &rtt_histogram);
	print_rtt_histogram("valid_data_ack_steady", &rtt_steady_histogram);
	print_queueing_histogram("valid_data_ack", &queueing_histogram);
	print_queueing_histogram("valid_data_ack_steady",
				 &queueing_steady_histogram);
	histogram_fini(&rtt_histogram);
	histogram_fini(&rtt_steady_histogram);
	histogram_fini(&queueing_histogram);
	histogram_fini(&queueing_steady_histogram);
	free(samples);
	fap_tx_window_fini(&window);
}

static void
run_receiver(const struct fap_config *cfg, struct rte_mempool *pool,
	     const struct rte_ether_addr *local_mac)
{
	struct fap_rx_window window;
	struct fap_reorder_stats interval_reorder = {0};
	uint64_t steady_path_max[FAP_MAX_PHYSICAL_PATHS] = {0};
	struct fap_histogram reorder_all_histogram = {0};
	struct fap_histogram reorder_ooo_histogram = {0};
	struct fap_histogram reorder_all_steady_histogram = {0};
	struct fap_histogram reorder_ooo_steady_histogram = {0};
	struct fap_stats stats = {0};
	struct fap_interval_sample *samples;
	size_t sample_count = 0;
	size_t sample_capacity;
	const uint64_t hz = rte_get_tsc_hz();
	const uint64_t start = rte_get_tsc_cycles();
	const uint64_t end = start + cfg->duration_s * hz;
	const uint64_t stats_interval_tsc =
		(uint64_t)cfg->stats_interval_us * hz / 1000000;
	const uint64_t histogram_steady_start_tsc =
		(uint64_t)cfg->histogram_steady_start_us * hz / 1000000;
	const uint64_t histogram_steady_end_tsc =
		(uint64_t)cfg->histogram_steady_end_us * hz / 1000000;
	uint64_t previous_tsc = start;
	uint64_t histogram_origin_tsc = 0;
	uint64_t startup_rx_polls = 0;
	uint64_t startup_last_rx_poll_tsc = start;
	uint64_t startup_max_rx_poll_gap_tsc = 0;
	uint64_t startup_current_rx_poll_gap_tsc = 0;
	uint64_t startup_first_data_rx_tsc = 0;
	uint64_t startup_first_ack_build_start_tsc = 0;
	uint64_t startup_first_ack_build_done_tsc = 0;
	uint16_t startup_first_ack_index = 0;
	bool startup_first_data_logged = false;
	bool startup_first_probe_logged = false;
	bool startup_first_ack_pending = false;
	bool startup_first_ack_tx_logged = false;

	sample_capacity = (size_t)((uint64_t)cfg->duration_s * 1000000 /
				   cfg->stats_interval_us) + 16;
	samples = calloc(sample_capacity, sizeof(*samples));
	if (samples == NULL)
		rte_exit(EXIT_FAILURE, "cannot allocate statistics samples\n");
	prefault_pages(samples, sample_capacity * sizeof(*samples));
	if (histogram_init(&reorder_all_histogram,
			   cfg->rx_window_packets) != 0 ||
	    histogram_init(&reorder_ooo_histogram,
			   cfg->rx_window_packets) != 0 ||
	    histogram_init(&reorder_all_steady_histogram,
			   cfg->rx_window_packets) != 0 ||
	    histogram_init(&reorder_ooo_steady_histogram,
			   cfg->rx_window_packets) != 0)
		rte_exit(EXIT_FAILURE, "cannot allocate reorder histograms\n");

	if (fap_rx_window_init(&window, cfg->rx_window_packets) != 0)
		rte_exit(EXIT_FAILURE, "cannot initialize receiver window\n");

	struct rusage loop_usage_start, loop_usage_end;
	getrusage(RUSAGE_SELF, &loop_usage_start);
	while (!force_quit && rte_get_tsc_cycles() < end) {
		struct rte_mbuf *rx_packets[FAP_BURST];
		struct rte_mbuf *ack_packets[FAP_BURST];
		bool ack_is_probe[FAP_BURST];
		uint64_t rx_poll_tsc = cfg->fpcc_update_trace ?
			rte_get_tsc_cycles() : 0;
		uint16_t received = rte_eth_rx_burst(cfg->port_id, 0, rx_packets,
						     FAP_BURST);
		uint16_t ack_count = 0;
		uint64_t now = rte_get_tsc_cycles();
		uint16_t i;

		if (cfg->fpcc_update_trace) {
			uint64_t gap = rx_poll_tsc - startup_last_rx_poll_tsc;

			startup_current_rx_poll_gap_tsc = gap;
			startup_rx_polls++;
			startup_last_rx_poll_tsc = rx_poll_tsc;
			if (gap > startup_max_rx_poll_gap_tsc)
				startup_max_rx_poll_gap_tsc = gap;
		}

		for (i = 0; i < received; i++) {
			struct fap_packet_view view;
			if (parse_packet(rx_packets[i], cfg, &view) == 0 &&
			    view.fap->type == FAP_PACKET_DATA) {
				uint64_t seq = rte_be_to_cpu_64(view.fap->seq);
				uint64_t timestamp =
					rte_be_to_cpu_64(view.fap->tx_timestamp);
				uint16_t source_port =
					rte_be_to_cpu_16(view.udp->src_port);
				bool ecn_marked =
					(view.ipv4->type_of_service & FAP_IPV4_ECN_MASK) ==
					FAP_IPV4_ECN_CE;
				bool is_new;
				uint64_t base_before = window.base_seq;
				int ret;
				bool trace_first_data = cfg->fpcc_update_trace &&
					!startup_first_data_logged;

				if (trace_first_data) {
					printf("time=%.6fs HOST_STARTUP_TRACE role=receiver "
					       "event=first_data_rx seq=%" PRIu64
					       " path=%u burst_index=%u burst_size=%u "
					       "probes_before=%" PRIu64
					       " rx_polls=%" PRIu64
					       " poll_gap_us=%.3f rx_burst_us=%.3f"
					       " max_rx_poll_gap_us=%.3f\n",
					       (double)(now - start) / hz, seq,
					       view.fap->path_id, i, received,
					       stats.rx_probe_packets, startup_rx_polls,
					       (double)startup_current_rx_poll_gap_tsc *
						1e6 / hz,
					       (double)(now - rx_poll_tsc) * 1e6 / hz,
					       (double)startup_max_rx_poll_gap_tsc * 1e6 / hz);
					startup_first_data_rx_tsc = now;
					startup_first_data_logged = true;
				}
				stats.rx_data_packets++;
				stats.rx_data_bytes += rte_pktmbuf_pkt_len(rx_packets[i]);
				if (ecn_marked)
					stats.rx_ecn_packets++;
				ret = fap_rx_window_receive(&window, seq, &is_new);
				if (is_new) {
					uint64_t distance = seq - base_before;
					bool steady_sample;

					if (histogram_origin_tsc == 0)
						histogram_origin_tsc = now;
					steady_sample =
						now - histogram_origin_tsc >=
							histogram_steady_start_tsc &&
						now - histogram_origin_tsc <
							histogram_steady_end_tsc;
					if (steady_sample && view.fap->path_id < FAP_MAX_PHYSICAL_PATHS &&
					    distance > steady_path_max[view.fap->path_id])
						steady_path_max[view.fap->path_id] = distance;
					stats.rx_unique_packets++;
					interval_reorder.unique_packets++;
					histogram_update(&reorder_all_histogram,
							 distance);
					if (steady_sample)
						histogram_update(
							&reorder_all_steady_histogram,
							distance);
					if (distance != 0) {
						interval_reorder.ooo_packets++;
						interval_reorder.sum_distance += distance;
						histogram_update(
							&reorder_ooo_histogram, distance);
						if (steady_sample)
							histogram_update(
								&reorder_ooo_steady_histogram,
								distance);
						if (distance > interval_reorder.max_distance)
							interval_reorder.max_distance = distance;
					}
				}
				if (ret == 0) {
					if (trace_first_data)
						startup_first_ack_build_start_tsc =
							rte_get_tsc_cycles();
					ack_packets[ack_count] = build_packet(
						pool, cfg, local_mac, FAP_PACKET_ACK,
						seq, view.fap->path_id,
						cfg->udp_destination_port,
						source_port,
						ecn_marked ? FAP_FLAG_ECN_CE : 0,
						timestamp);
					if (ack_packets[ack_count] != NULL) {
						if (trace_first_data) {
							startup_first_ack_build_done_tsc =
								rte_get_tsc_cycles();
							startup_first_ack_index = ack_count;
							startup_first_ack_pending = true;
						}
						ack_is_probe[ack_count] = false;
						ack_count++;
					}
				}
			} else if (parse_packet(rx_packets[i], cfg, &view) == 0 &&
				   view.fap->type == FAP_PACKET_BW_PROBE) {
				uint64_t seq = rte_be_to_cpu_64(view.fap->seq);
				uint64_t timestamp =
					rte_be_to_cpu_64(view.fap->tx_timestamp);
				uint16_t source_port =
					rte_be_to_cpu_16(view.udp->src_port);

				if (cfg->fpcc_update_trace && !startup_first_probe_logged) {
					printf("time=%.6fs HOST_STARTUP_TRACE role=receiver "
					       "event=first_probe_rx seq=%" PRIu64
					       " path=%u burst_index=%u burst_size=%u "
					       "data_before=%" PRIu64 " rx_polls=%" PRIu64
					       " max_rx_poll_gap_us=%.3f\n",
					       (double)(now - start) / hz, seq,
					       view.fap->path_id, i, received,
					       stats.rx_data_packets, startup_rx_polls,
					       (double)startup_max_rx_poll_gap_tsc * 1e6 / hz);
					startup_first_probe_logged = true;
				}
				stats.rx_probe_packets++;
				stats.rx_probe_bytes += rte_pktmbuf_pkt_len(rx_packets[i]);
				ack_packets[ack_count] = build_packet(
					pool, cfg, local_mac, FAP_PACKET_ACK, seq,
					view.fap->path_id, cfg->udp_destination_port,
					source_port, FAP_FLAG_BW_PROBE, timestamp);
				if (ack_packets[ack_count] != NULL) {
					ack_is_probe[ack_count] = true;
					ack_count++;
				}
			} else {
				stats.invalid_packets++;
			}
			rte_pktmbuf_free(rx_packets[i]);
		}

		if (ack_count != 0) {
			uint64_t ack_tx_call_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : 0;
			uint16_t sent = rte_eth_tx_burst(cfg->port_id, 0,
						      ack_packets, ack_count);
			uint64_t ack_tx_done_tsc = cfg->fpcc_update_trace ?
				rte_get_tsc_cycles() : 0;

			for (i = 0; i < sent; i++) {
				if (ack_is_probe[i])
					stats.tx_probe_ack_packets++;
			}
			free_unsent(ack_packets, sent, ack_count);
			stats.tx_ack_packets += sent;
			stats.tx_failed_packets += ack_count - sent;
			if (startup_first_ack_pending && !startup_first_ack_tx_logged &&
			    sent > startup_first_ack_index) {
				printf("time=%.6fs HOST_STARTUP_TRACE role=receiver "
				       "event=first_data_ack_tx ack_count=%u sent=%u"
				       " rx_to_build_start_us=%.3f ack_build_us=%.3f"
				       " build_done_to_tx_call_us=%.3f tx_burst_us=%.3f"
				       " rx_to_tx_return_us=%.3f\n",
				       (double)(ack_tx_done_tsc - start) / hz, ack_count, sent,
				       (double)(startup_first_ack_build_start_tsc -
					startup_first_data_rx_tsc) * 1e6 / hz,
				       (double)(startup_first_ack_build_done_tsc -
					startup_first_ack_build_start_tsc) * 1e6 / hz,
				       (double)(ack_tx_call_tsc -
					startup_first_ack_build_done_tsc) * 1e6 / hz,
				       (double)(ack_tx_done_tsc - ack_tx_call_tsc) * 1e6 / hz,
				       (double)(ack_tx_done_tsc - startup_first_data_rx_tsc) *
					1e6 / hz);
				startup_first_ack_tx_logged = true;
			}
		}
		if (now - previous_tsc >= stats_interval_tsc) {
			if (sample_count < sample_capacity) {
				struct fap_interval_sample *sample =
					&samples[sample_count++];

				sample->tsc = now;
				sample->stats = stats;
				sample->rx_base = window.base_seq;
				sample->rx_buffered = window.buffered;
				sample->rx_max_reorder = window.max_reorder;
				sample->reorder = interval_reorder;
			}
			previous_tsc = now;
			memset(&interval_reorder, 0, sizeof(interval_reorder));
		}
	}

	getrusage(RUSAGE_SELF, &loop_usage_end);
	printf("HOST_PAGE_FAULTS role=receiver prefault=%d minor=%ld major=%ld\n",
	       FAP_PREFAULT, loop_usage_end.ru_minflt - loop_usage_start.ru_minflt,
	       loop_usage_end.ru_majflt - loop_usage_start.ru_majflt);
	print_interval_samples(cfg, samples, sample_count, start);
	if (cfg->fpcc_update_trace)
		printf("HOST_STARTUP_TRACE role=receiver event=summary rx_polls=%" PRIu64
		       " max_rx_poll_gap_us=%.3f first_data=%s first_probe=%s\n",
		       startup_rx_polls,
		       (double)startup_max_rx_poll_gap_tsc * 1e6 / hz,
		       startup_first_data_logged ? "yes" : "no",
		       startup_first_probe_logged ? "yes" : "no");
	double elapsed_s = (double)(rte_get_tsc_cycles() - start) / hz;
	printf("time=%.6fs SUMMARY role=receiver rx_packets=%" PRIu64
	       " unique_packets=%" PRIu64 " base=%" PRIu64
	       " ack_packets=%" PRIu64 " duplicates=%" PRIu64
	       " out_of_window=%" PRIu64 " max_reorder=%" PRIu64
	       " tx_failed=%" PRIu64 " invalid=%" PRIu64
	       " ecn_packets=%" PRIu64 " rx_probes=%" PRIu64
	       " probe_acks=%" PRIu64 "\n",
	       elapsed_s, stats.rx_data_packets, stats.rx_unique_packets,
	       window.base_seq,
	       stats.tx_ack_packets, window.duplicates, window.out_of_window,
	       window.max_reorder, stats.tx_failed_packets,
	       stats.invalid_packets, stats.rx_ecn_packets,
	       stats.rx_probe_packets, stats.tx_probe_ack_packets);
	for (uint8_t p = 0; p < cfg->physical_paths; p++)
		printf("OOD_PATH_SUMMARY scope=steady path=%u maximum=%" PRIu64 "\n",
		       p, steady_path_max[p]);
	print_reorder_histogram("all", &reorder_all_histogram);
	print_reorder_histogram("ooo", &reorder_ooo_histogram);
	print_reorder_histogram("all_steady", &reorder_all_steady_histogram);
	print_reorder_histogram("ooo_steady", &reorder_ooo_steady_histogram);
	histogram_fini(&reorder_all_histogram);
	histogram_fini(&reorder_ooo_histogram);
	histogram_fini(&reorder_all_steady_histogram);
	histogram_fini(&reorder_ooo_steady_histogram);
	free(samples);
	fap_rx_window_fini(&window);
}

int
main(int argc, char **argv)
{
	printf("HOST_SCHEDULER burst=%u pacing=bounded-virtual-deadline ooo=unsent-rank\n", FAP_BURST);
	struct fap_config cfg = {
		.port_id = 0,
		.mtu = FAP_DEFAULT_MTU,
		.udp_source_base = FAP_DEFAULT_SRC_BASE,
		.udp_destination_port = FAP_DEFAULT_DST_PORT,
		.udp_source_count = FAP_DEFAULT_SRC_COUNT,
		.physical_paths = FAP_DEFAULT_PATHS,
		.tx_window_packets = FAP_DEFAULT_TX_WINDOW,
		.rx_window_packets = FAP_DEFAULT_RX_WINDOW,
		.rto_us = FAP_DEFAULT_RTO_US,
		.stats_interval_us = FAP_DEFAULT_STATS_INTERVAL_US,
		.duration_s = FAP_DEFAULT_DURATION,
		.histogram_steady_start_us =
			FAP_DEFAULT_HISTOGRAM_STEADY_START_US,
		.histogram_steady_end_us = FAP_DEFAULT_HISTOGRAM_STEADY_END_US,
		.flow_id = FAP_DEFAULT_FLOW_ID,
		.mprdma_late_ack_packets = 32,
		.fpcc_base_rtt_us = FAP_DEFAULT_FPCC_BASE_RTT_US,
		.fpcc_update_us = FAP_DEFAULT_FPCC_UPDATE_US,
		.fpcc_window_gain = FAP_DEFAULT_FPCC_WINDOW_GAIN,
		.fpcc_q0_max_packets = FAP_DEFAULT_FPCC_Q0_MAX,
		.fpcc_target_queue_ratio = FAP_DEFAULT_FPCC_TARGET_QUEUE_RATIO,
		.fpcc_ack_ewma_alpha = FAP_DEFAULT_FPCC_ACK_EWMA_ALPHA,
		.fpcc_ssprobe = FAP_DEFAULT_FPCC_SSPROBE,
		.fpcc_pru = FAP_DEFAULT_FPCC_PRU,
		.fpcc_rateopt = FAP_DEFAULT_FPCC_RATEOPT,
		.fpcc_pru_trigger = FAP_DEFAULT_FPCC_PRU_TRIGGER,
		.fpcc_start_trigger = FAP_DEFAULT_FPCC_START_TRIGGER,
		.fpcc_update_trace = FAP_DEFAULT_FPCC_UPDATE_TRACE,
		.fpcc_global_window = FAP_DEFAULT_FPCC_GLOBAL_WINDOW,
		.fpcc_ooo_send = FAP_DEFAULT_FPCC_OOO_SEND,
		.fpcc_ooo_delay_mode = FAP_DEFAULT_FPCC_OOO_DELAY_MODE,
		.fpcc_ooo_threshold_us = FAP_DEFAULT_FPCC_OOO_THRESHOLD_US,
		.fpcc_ooo_stable_tolerance_us =
			FAP_DEFAULT_FPCC_OOO_STABLE_TOL_US,
		.fpcc_ooo_stable_samples = FAP_DEFAULT_FPCC_OOO_STABLE_SAMPLES,
		.fpcc_ooo_max_skip_packets = FAP_DEFAULT_FPCC_OOO_MAX_SKIP,
		.line_rate_gbps = FAP_DEFAULT_LINE_RATE_GBPS,
	};
	struct rte_ether_addr local_mac;
	struct rte_mempool *pool;
	char source_ip[INET_ADDRSTRLEN];
	char destination_ip[INET_ADDRSTRLEN];
	uint32_t data_room;
	int eal_args;

	if (setvbuf(stdout, log_buffer, _IOFBF, sizeof(log_buffer)) != 0)
		fprintf(stderr, "warning: cannot enable buffered logging\n");
	eal_args = rte_eal_init(argc, argv);
	if (eal_args < 0)
		rte_exit(EXIT_FAILURE, "EAL initialization failed\n");
	argc -= eal_args;
	argv += eal_args;
	optind = 1;
	if (parse_args(argc, argv, &cfg) != 0) {
		usage(argv[0]);
		rte_exit(EXIT_FAILURE, "invalid application arguments\n");
	}
	if (rte_eth_dev_count_avail() == 0)
		rte_exit(EXIT_FAILURE, "no Ethernet device available\n");

	signal(SIGINT, signal_handler);
	signal(SIGTERM, signal_handler);
	data_room = RTE_PKTMBUF_HEADROOM + sizeof(struct rte_ether_hdr) + cfg.mtu +
		    RTE_ETHER_CRC_LEN + FAP_MBUF_TAILROOM;
	pool = rte_pktmbuf_pool_create("FAP_MBUF_POOL", FAP_NUM_MBUFS,
				       FAP_MBUF_CACHE, 0, data_room,
				       rte_socket_id());
	if (pool == NULL)
		rte_exit(EXIT_FAILURE, "mbuf pool creation failed: %s\n",
			 rte_strerror(rte_errno));
	if (cfg.role == FAP_ROLE_SENDER)
		preinitialize_sender_payloads(pool, &cfg);
	if (port_init(cfg.port_id, cfg.mtu, pool, &local_mac) != 0)
		rte_exit(EXIT_FAILURE, "port %u initialization failed\n",
			 cfg.port_id);
	wait_for_link(cfg.port_id);
	if (cfg.role == FAP_ROLE_SENDER)
		prewarm_sender_mbuf_cache(pool);

	inet_ntop(AF_INET, &cfg.source_ip, source_ip, sizeof(source_ip));
	inet_ntop(AF_INET, &cfg.destination_ip, destination_ip,
		  sizeof(destination_ip));
	const char *cc_name = cfg.cc_mode == FAP_CC_FPCC ? "fpcc" :
		(cfg.cc_mode == FAP_CC_MPRDMA ? "rrps" :
		 cfg.cc_mode == FAP_CC_MPRDMA_FULL ? "mprdma-full" :
		 cfg.cc_mode == FAP_CC_FALCON ? "falcon" : "fixed");
	printf("time=0.000000s CONFIG role=%s port=%u mtu=%u tx_window=%u "
	       "rx_window=%u cc=%s rto_us=%u stats_interval_us=%u "
	       "histogram_steady_start_us=%u histogram_steady_end_us=%u "
	       "src_ip=%s dst_ip=%s udp_src=%u..%u udp_dst=%u "
	       "physical_paths=%u local_mac=" RTE_ETHER_ADDR_PRT_FMT
	       " peer_mac=" RTE_ETHER_ADDR_PRT_FMT
	       " fpcc_base_rtt_us=%.3f fpcc_update_us=%.3f "
	       "fpcc_window_gain=%.3f fpcc_q0_max=%.3f "
	       "fpcc_target_q_ratio=%.3f fpcc_ewma_alpha=%.3f "
	       "fpcc_ssprobe=%s fpcc_pru=%s fpcc_pru_trigger=%s "
	       "fpcc_start_trigger=%s fpcc_rateopt=%s "
	       "fpcc_update_trace=%s fpcc_global_window=%s "
	       "fpcc_ooo_send=%s fpcc_ooo_delay_mode=%s "
	       "fpcc_ooo_threshold_us=%.3f fpcc_ooo_stable_samples=%u "
	       "fpcc_ooo_stable_tol_us=%.3f fpcc_ooo_max_skip=%u "
	       "pacing=%s line_rate_gbps=%.3f\n",
	       cfg.role == FAP_ROLE_SENDER ? "sender" : "receiver",
	       cfg.port_id, cfg.mtu, cfg.tx_window_packets,
	       cfg.rx_window_packets,
	       cc_name,
	       cfg.rto_us, cfg.stats_interval_us,
	       cfg.histogram_steady_start_us, cfg.histogram_steady_end_us,
	       source_ip, destination_ip,
	       cfg.udp_source_base,
	       cfg.udp_source_base + cfg.udp_source_count - 1,
	       cfg.udp_destination_port, cfg.physical_paths,
	       RTE_ETHER_ADDR_BYTES(&local_mac),
	       RTE_ETHER_ADDR_BYTES(&cfg.peer_mac), cfg.fpcc_base_rtt_us,
	       cfg.fpcc_update_us, cfg.fpcc_window_gain,
	       cfg.fpcc_q0_max_packets, cfg.fpcc_target_queue_ratio,
	       cfg.fpcc_ack_ewma_alpha,
	       cfg.fpcc_ssprobe ? "on" : "off",
	       cfg.fpcc_pru ? "on" : "off",
	       fap_fpcc_pru_trigger_name(cfg.fpcc_pru_trigger),
	       fap_fpcc_start_trigger_name(cfg.fpcc_start_trigger),
	       cfg.fpcc_rateopt ? "on" : "off",
	       cfg.fpcc_update_trace ? "on" : "off",
	       cfg.fpcc_global_window ? "on" : "off",
	       cfg.fpcc_ooo_send ? "on" : "off",
	       fap_ooo_delay_mode_name(cfg.fpcc_ooo_delay_mode),
	       cfg.fpcc_ooo_threshold_us, cfg.fpcc_ooo_stable_samples,
	       cfg.fpcc_ooo_stable_tolerance_us,
	       cfg.fpcc_ooo_max_skip_packets,
	       cfg.pacing ? "on" : "off",
	       cfg.line_rate_gbps);
	for (uint8_t path_id = 0; path_id < cfg.physical_paths; path_id++) {
		printf("time=0.000000s QUEUEING_PATH_CONFIG path=%u "
		       "base_rtt_us=%.3f\n",
		       path_id, cfg.fpcc_base_rtts_us[path_id]);
	}
	if (cfg.cc_mode == FAP_CC_FPCC) {
		for (uint8_t path_id = 0; path_id < cfg.physical_paths;
		     path_id++) {
			printf("time=0.000000s FPCC_PATH_CONFIG path=%u "
			       "base_rtt_us=%.3f update_interval_us=%.3f\n",
			       path_id, cfg.fpcc_base_rtts_us[path_id],
			       cfg.fpcc_update_intervals_us[path_id]);
		}
	}
	/* Let external diagnostics observe the exact start of the data path. */
	fflush(stdout);

	if (cfg.role == FAP_ROLE_SENDER)
		run_sender(&cfg, pool, &local_mac);
	else
		run_receiver(&cfg, pool, &local_mac);

	rte_eth_dev_stop(cfg.port_id);
	rte_eth_dev_close(cfg.port_id);
	rte_eal_cleanup();
	fflush(stdout);
	return 0;
}
