#!/usr/bin/env bash
# One-click reproduction script for Marshal (NSDI '27) Hardware Testbed (Figure 9).
#
# First copy `testbed.env.example` to `testbed.env` and fill in your servers,
# NIC MACs/PCI address, and Tofino switch management address.
#
# Usage:
#   ./reproduce.sh dry-run   # Show planned build/switch/run/plot steps without executing
#   ./reproduce.sh build     # Build fap-transport on node1 and deploy identical binary to node2
#   ./reproduce.sh switch    # Upload switch scripts, start rps_4path_tna on Tofino1, and enable ports
#   ./reproduce.sh run       # Run homogeneous & heterogeneous 4-protocol comparisons (25/20/15/10 Gbps)
#   ./reproduce.sh all       # build + run + plot (assumes Tofino1 is already running rps_4path_tna)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENV_FILE="${TESTBED_ENV:-$ROOT/testbed.env}"
if [[ -f "$ENV_FILE" ]]; then
    set -a
    # shellcheck disable=SC1090
    source "$ENV_FILE"
    set +a
fi

MODE="${1:-all}"
REPETITIONS="${REPETITIONS:-1}"
NODE1_HOST="${NODE1_HOST:-local}"
NODE1_PORT="${NODE1_PORT:-22}"
NODE2_HOST="${NODE2_HOST:-}"
NODE2_PORT="${NODE2_PORT:-22}"
TOFINO_SCRIPT_DIR="${TOFINO_SCRIPT_DIR:-/root/fap_switch_scripts}"
APP_PATH="${APP_PATH:-/tmp/fap_nsdi27_20260916/fap-pru-bdp4}"
PROFILE="${PROFILE:-$ROOT/host/scripts/profile_pru70_25_20_15_10_once.json}"
PYTHON_BIN="${PYTHON_BIN:-python3}"
BUILD_DIR="${BUILD_DIR:-/tmp/fap_ae_build}"
OUT_DIR="${OUT_DIR:-$ROOT/figures/fig9_reproduced_$(date +%Y%m%dT%H%M%S)}"

export NODE1_HOST NODE1_PORT NODE2_HOST NODE2_PORT TOFINO_SCRIPT_DIR

usage() {
    sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
}

require_env() {
    local missing=0
    for var in "$@"; do
        if [[ -z "${!var:-}" ]]; then
            echo "ERROR: $var is not set. Copy testbed.env.example to testbed.env and configure it." >&2
            missing=1
        fi
    done
    [[ "$missing" -eq 0 ]] || exit 2
}

do_build() {
    require_env NODE2_HOST
    echo "==> Building fap-transport with PRU70 flags..."
    rm -rf "$BUILD_DIR"
    mkdir -p "$BUILD_DIR"
    cp -r "$ROOT/host/fap_transport/"* "$BUILD_DIR/"
    (
        cd "$BUILD_DIR"
        if [[ -z "${PKG_CONFIG_PATH:-}" && -d /tmp/fap_dpdk_25.11.2/build/meson-uninstalled ]]; then
            export PKG_CONFIG_PATH=/tmp/fap_dpdk_25.11.2/build/meson-uninstalled
        fi
        meson setup build \
            '-Dc_args=-DFAP_FPCC_PRU_RTT_SLACK_US=4.0 -DFAP_PROBE_LINE_BDP=1' \
            '-Dc_link_args=-Wl,--allow-multiple-definition'
        ninja -C build
    )
    mkdir -p "$(dirname "$APP_PATH")"
    cp "$BUILD_DIR/build/fap-transport" "$APP_PATH"
    echo "==> Deploying identical binary to $NODE2_HOST:$APP_PATH..."
    ssh -o BatchMode=yes -p "$NODE2_PORT" "$NODE2_HOST" "mkdir -p '$(dirname "$APP_PATH")'"
    scp -q -o BatchMode=yes -P "$NODE2_PORT" "$APP_PATH" "$NODE2_HOST:$APP_PATH"
    echo "==> Verifying SHA256 on both nodes..."
    sha256sum "$APP_PATH"
    ssh -o BatchMode=yes -p "$NODE2_PORT" "$NODE2_HOST" "sha256sum '$APP_PATH'"
}

do_switch() {
    require_env TOFINO1_ADDR
    echo "==> Uploading switch scripts to Tofino1:$TOFINO_SCRIPT_DIR..."
    "$PYTHON_BIN" "$ROOT/switch/scripts/dualswitch.py" 1 command "mkdir -p '$TOFINO_SCRIPT_DIR'"
    for f in start_rps_4path_tofino.sh enable_dualswitch_ports.txt \
             config_dualswitch.py config_probe_queues.py \
             config_dualswitch_70g_25_20_15_10.py \
             config_dualswitch_70g_25_20_15_10_14stage.py; do
        "$PYTHON_BIN" "$ROOT/switch/scripts/dualswitch.py" 1 put \
            "$ROOT/switch/scripts/$f" "$TOFINO_SCRIPT_DIR/$f"
    done
    echo "==> Starting rps_4path_tna and enabling ports on Tofino1..."
    "$PYTHON_BIN" "$ROOT/switch/scripts/dualswitch.py" 1 command \
        "bash '$TOFINO_SCRIPT_DIR/start_rps_4path_tofino.sh'"
    "$PYTHON_BIN" "$ROOT/switch/scripts/dualswitch.py" 1 ucli \
        "$TOFINO_SCRIPT_DIR/enable_dualswitch_ports.txt"
}

do_run_and_plot() {
    require_env NODE2_HOST NODE1_MAC NODE2_MAC TOFINO1_ADDR
    echo "==> Running homogeneous-delay test (25/20/15/10 Gbps, 4 protocols)..."
    HOM_OUT="$("$PYTHON_BIN" "$ROOT/host/scripts/run_dualswitch_comparison.py" \
        homogeneous --repetitions "$REPETITIONS" --profile "$PROFILE" | tee /dev/stderr | awk '/^COMPLETE / {print $2}')"

    echo "==> Running heterogeneous-delay test (25/20/15/10 Gbps + 14-stage ~10.85 us on path 3)..."
    HET_OUT="$("$PYTHON_BIN" "$ROOT/host/scripts/run_dualswitch_comparison.py" \
        heterogeneous --repetitions "$REPETITIONS" --profile "$PROFILE" | tee /dev/stderr | awk '/^COMPLETE / {print $2}')"

    COMBINED_JSON="$OUT_DIR/all_trials.json"
    mkdir -p "$OUT_DIR"
    "$PYTHON_BIN" - "$HOM_OUT/results.json" "$HET_OUT/results.json" "$COMBINED_JSON" <<'PY'
import json, sys
from pathlib import Path
hom = json.loads(Path(sys.argv[1]).read_text())
het = json.loads(Path(sys.argv[2]).read_text())
Path(sys.argv[3]).write_text(json.dumps(hom + het, indent=2) + "\n")
PY

    echo "==> Plotting Figure 9 (good_by_path.pdf, reorder_distance_avg_p99_max.pdf, queueing_time_distribution.pdf)..."
    MPLCONFIGDIR=/tmp/fap_matplotlib "$PYTHON_BIN" "$ROOT/host/scripts/plot_dualswitch_compact.py" \
        "$COMBINED_JSON" --repetitions "$REPETITIONS" --output "$OUT_DIR/paper_style"
    echo "==> Done! Figures saved under: $OUT_DIR/paper_style/"
}

case "$MODE" in
    -h|--help|help)
        usage
        ;;
    dry-run)
        echo "[dry-run] ROOT=$ROOT ENV_FILE=$ENV_FILE (exists=$( [[ -f "$ENV_FILE" ]] && echo yes || echo no ))"
        echo "[dry-run] NODE1_HOST=$NODE1_HOST NODE2_HOST=${NODE2_HOST:-<unset>} TOFINO1_ADDR=${TOFINO1_ADDR:-<unset>}"
        echo "[dry-run] APP_PATH=$APP_PATH PROFILE=$PROFILE REPETITIONS=$REPETITIONS"
        echo "[dry-run] Steps: build -> deploy -> homogeneous (4 methods) -> heterogeneous (4 methods) -> plot_dualswitch_compact.py"
        ;;
    build)
        do_build
        ;;
    switch)
        do_switch
        ;;
    run)
        do_run_and_plot
        ;;
    all)
        do_build
        do_run_and_plot
        ;;
    *)
        echo "Unknown mode: $MODE" >&2
        usage >&2
        exit 2
        ;;
esac
