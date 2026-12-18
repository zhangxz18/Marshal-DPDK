#!/usr/bin/env bash
set -euo pipefail

P4_NAME=${P4_NAME:-rps_4path_tna}
SDE=${SDE:-/root/SDE/9.0.0/bf-sde-9.0.0}
SDE_INSTALL=${SDE_INSTALL:-$SDE/install}
LOG=${LOG:-/tmp/fap_dpdk_rps_4path_switchd.log}

export SDE SDE_INSTALL
export PATH="$SDE_INSTALL/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
export LD_LIBRARY_PATH="$SDE_INSTALL/lib:${LD_LIBRARY_PATH:-}"

"$SDE_INSTALL/bin/bf_kdrv_mod_load" "$SDE_INSTALL" || true
pkill -INT -x bf_switchd || true
for _ in $(seq 1 10); do
    if ! pgrep -x bf_switchd >/dev/null; then
        break
    fi
    sleep 1
done
pkill -KILL -x bf_switchd || true

cd "$SDE"
nohup ./run_switchd.sh -p "$P4_NAME" >"$LOG" 2>&1 </dev/null &
for _ in $(seq 1 60); do
    if grep -q "initialized 1 devices" "$LOG"; then
        tail -80 "$LOG"
        exit 0
    fi
    sleep 1
done

tail -120 "$LOG"
exit 1
