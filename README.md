# Marshal (NSDI '27) — Hardware Testbed Artifact (`Marshal-DPDK`)

This repository contains the DPDK host transport and Intel Tofino P4 switch artifact for reproducing **Figure 9** (*Testbed topology and results*) of the NSDI '27 paper **Marshal: Taming Disorder in Packet Spraying**.

> For the large-scale ns-3 simulation figures (Figures 3, 4, 10, 12–23, 25–27) and ASTRA-sim 7B MoE training figure (Figure 11), see [`Marshal`](https://github.com/zhangxz18/Marshal) (`main` and `artifact-eval-astrasim` branches) and [`Marshal-astrasim`](https://github.com/zhangxz18/Marshal-astrasim).

---

## 1. For NSDI '27 Artifact Evaluation Reviewers (Remote Testbed Access)

Because this experiment requires specialized hardware (**two servers with 100 Gbps Mellanox ConnectX-7 NICs + an Intel Tofino programmable switch**), we provide remote access to our pre-configured testbed for NSDI '27 AE reviewers:

- **Requesting access**: Please send your SSH public key to the authors via **HotCRP**; we will provision an account and reply with the SSH login details and path to the pre-configured `testbed.env`.
- **Two important notices before running**:
  1. **Shared testbed scheduling**: Our testbed servers and Tofino switch are shared with other lab members. Please notify us via HotCRP of your expected testing time window in advance so we can avoid conflicts with other running experiments.
  2. **`sudo` / root privileges**: Running DPDK (`hugepages`, `chrt` real-time scheduling, IRQ/CPU isolation, NIC MTU configuration) and loading Tofino switch rules requires `sudo` privileges, which your provisioned account has. Please restrict all file operations to your own working directory and avoid actions that could affect other users or system stability.

### Quick Reproduction on Our Testbed (~4.5 Minutes)

Once logged into the sender server (`node1`), DPDK `25.11.2`, Python plotting dependencies, and the Tofino switch (`rps_4path_tna`) are already set up:

```bash
git clone https://github.com/zhangxz18/Marshal-DPDK.git
cd Marshal-DPDK

# Copy the pre-configured local testbed.env provided in your home/shared directory
cp ~/testbed.env ./testbed.env

# 1. Preview commands without modifying anything
./reproduce.sh dry-run

# 2. Build fap-transport, deploy to node2, run both homogeneous & heterogeneous
#    comparisons (4 protocols each = 8 trials, ~4.5 minutes total), and plot Figure 9
./reproduce.sh all
```

Generated PDFs and PNGs are saved under `figures/fig9_reproduced_<timestamp>/paper_style/`:
- `good_by_path.pdf` (Figure 9b: per-path & aggregate throughput)
- `reorder_distance_avg_p99_max.pdf` (Figure 9c: average, p99, and max OOD)
- `queueing_time_distribution.pdf` (Figure 9d: queueing delay distribution)

---

## 2. Repository Layout

```text
.
├── reproduce.sh                       # One-click build, switch setup, run, and plot script
├── testbed.env.example                # Template for local hosts, NICs, and switch config
├── requirements.txt                   # Python dependencies for plotting
├── host/
│   ├── fap_transport/                 # DPDK C implementation (Marshal/FPCC, RRPS, Falcon, MP-RDMA)
│   ├── scripts/
│   │   ├── profile_pru70_25_20_15_10_once.json  # Frozen Fig 9 parameter profile
│   │   ├── run_dualswitch_comparison.py         # Orchestrates switch config + 4-protocol runs
│   │   ├── run_dualswitch.py                    # Per-trial runner with SHA256 & MTU restore
│   │   ├── run_rps_fixed_window.sh              # CPU isolation, hugepages, DPDK launch
│   │   ├── plot_dualswitch_compact.py           # Generates the 3 paper PDFs/PNGs
│   │   └── plot_nsdi_fpcc_summary.py            # Log parser & plotting helpers
│   └── tests/
│       └── test_pru_calibration.c     # Standalone C unit test for PRU calibration
└── switch/
    ├── src/rps_4path_tna.p4           # Intel Tofino TNA P4 program (4 paths, strict-priority probe queue)
    └── scripts/
        ├── dualswitch.py              # Switch management helper (SSH + bfshell)
        ├── start_rps_4path_tofino.sh  # Starts bf_switchd with rps_4path_tna
        ├── build_rps_4path_tofino.sh  # Compiles rps_4path_tna.p4 on Tofino SDE
        ├── enable_dualswitch_ports.txt# Enables 100G host/trunk & loopback ports
        ├── config_dualswitch.py       # Base BFRT forwarding & shaper setup
        ├── config_dualswitch_70g_25_20_15_10.py         # Homogeneous-delay (25/20/15/10 Gbps)
        ├── config_dualswitch_70g_25_20_15_10_14stage.py # Heterogeneous-delay (+14 stages / ~10.85 us on path 3)
        └── config_probe_queues.py     # Strict-priority Q0 (data) vs Q1 (probe, 4-pkt tail-drop)
```

---

## 3. Running on Your Own Testbed

### Hardware & Software Requirements
- **Two Linux servers** (`node1` sender, `node2` receiver) equipped with **Mellanox ConnectX-7** 100 Gbps NICs.
- **One Intel Tofino programmable switch** (`BF-SDE 9.0.0`) running `rps_4path_tna` (4 internal loopback paths shaped to **25 / 20 / 15 / 10 Gbps**; path 3 chains 14 loopback stages in the heterogeneous-delay test).
- **Build host (`node1`)**: `gcc`, `meson`, `ninja`, `pkg-config`, `libdpdk` (**DPDK `25.11.2` recommended**), `libnuma-dev`.
- **Both hosts**: Passwordless `sudo`, `chrt`, `hugepages` (1024 × 2 MB), and passwordless SSH from `node1` to `node2` over the management network (do **not** use the 100G data-plane IP for SSH because DPDK takes over the data NIC and `rps_4path_tna` forwards UDP only).
- **Python 3**: `pip install -r requirements.txt`

### Setup Steps
```bash
cp testbed.env.example testbed.env
$EDITOR testbed.env          # Fill in your server IPs, NIC MACs/PCI, and Tofino management address
./reproduce.sh switch        # Upload scripts, start rps_4path_tna, and enable 100G ports (after compiling P4)
./reproduce.sh all           # Build, deploy, run all 8 trials, and plot Figure 9
```

### Optional: Standalone Unit Test (No Hardware Required)
```bash
cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
  -DFAP_FPCC_PRU_RTT_SLACK_US=4.0 -I host/fap_transport \
  host/tests/test_pru_calibration.c host/fap_transport/fpcc.c \
  -lm -o /tmp/test-pru-calibration
/tmp/test-pru-calibration
```

---

## 4. Expected Results (Paper Figure 9)

Each scenario runs all 4 protocols (`Marshal`, `RRPS`, `Falcon`, `MP-RDMA`) for 2 seconds and measures the interior `0.5–1.0 s` steady window with zero retransmissions:

| Scenario | Protocol | Throughput (Gbps) | Avg OOD (pkts) | P99 OOD (pkts) | Max OOD (pkts) |
|---|---|---:|---:|---:|---:|
| Homogeneous (`25/20/15/10G`) | **Marshal** | **~68.2** | **~3.3–3.4** | **~10–11** | **~25–26** |
| Homogeneous (`25/20/15/10G`) | RRPS | ~39.0 | ~18.8 | ~38 | ~45–46 |
| Homogeneous (`25/20/15/10G`) | Falcon | ~68.1 | ~9.2–9.5 | ~34–35 | ~63 |
| Homogeneous (`25/20/15/10G`) | MP-RDMA | ~63.6–64.0 | ~12.2–12.3 | ~38–39 | ~65–66 |
| Heterogeneous (+10.85 µs path 3) | **Marshal** | **~68.0–68.1** | **~2.3–2.4** | **~7** | **~16–20** |
| Heterogeneous (+10.85 µs path 3) | RRPS | ~39.0 | ~30.3–30.4 | ~55–57 | ~65 |
| Heterogeneous (+10.85 µs path 3) | Falcon | ~68.1 | ~19.8 | ~47 | ~82–83 |
| Heterogeneous (+10.85 µs path 3) | MP-RDMA | ~62.0–63.1 | ~12.9–13.0 | ~33–34 | ~60–63 |

---

## 5. Notes

- **CPU isolation & cleanup**: During each 2-second trial, `host/scripts/run_rps_fixed_window.sh` applies runtime CPU isolation (pinning DPDK to one lcore with `SCHED_FIFO` priority 90, offlining its SMT sibling, moving IRQs off the lcore, and setting `kernel.sched_rt_runtime_us=-1`). On exit, the runner automatically restores `irqbalance`, IRQ affinities, sibling CPU online state, `sched_rt_runtime_us`, and data-interface MTU (`9000`).
- **Controller parameters**: Because our ns-3 simulations model hardware RDMA NICs whereas the DPDK prototype runs in a software stack with higher host-side jitter, the testbed uses more conservative controller parameters than the ns-3 defaults.
