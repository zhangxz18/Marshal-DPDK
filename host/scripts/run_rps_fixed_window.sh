#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
REMOTE_HOST="${REMOTE_HOST:-}"
NODE1_HOST="${NODE1_HOST:-local}"
NODE2_HOST="${NODE2_HOST:?Set NODE2_HOST (e.g. via testbed.env)}"
NODE1_PORT="${NODE1_PORT:-22}"
NODE2_PORT="${NODE2_PORT:-22}"
NODE1_IP="${NODE1_IP:-10.10.0.1}"
NODE2_IP="${NODE2_IP:-10.10.0.2}"
NODE1_MAC="${NODE1_MAC:?Set NODE1_MAC (e.g. via testbed.env)}"
NODE2_MAC="${NODE2_MAC:?Set NODE2_MAC (e.g. via testbed.env)}"
NETDEV="${NETDEV:-enp23s0f0np0}"
PCI_ADDR="${PCI_ADDR:-0000:17:00.0}"
APP="${APP:-/tmp/fap_transport/build/fap-transport}"
DURATION="${DURATION:-10}"
HUGEPAGES="${HUGEPAGES:-1024}"
MTU="${MTU:-4096}"
RX_WINDOW="${RX_WINDOW:-4096}"
CC_MODE="${CC_MODE:-fixed}"
if [[ -z "${WINDOW+x}" ]]; then
    if [[ "$CC_MODE" == "fpcc" ]]; then
        WINDOW=25
    else
        WINDOW=4096
    fi
fi
FPCC_BASE_RTT_US="${FPCC_BASE_RTT_US:-18}"
FPCC_UPDATE_US="${FPCC_UPDATE_US:-18}"
FPCC_BASE_RTTS_US="${FPCC_BASE_RTTS_US:-}"
FPCC_UPDATE_INTERVALS_US="${FPCC_UPDATE_INTERVALS_US:-}"
FPCC_WINDOW_GAIN="${FPCC_WINDOW_GAIN:-0.5}"
FPCC_Q0_MAX="${FPCC_Q0_MAX:-2}"
FPCC_TARGET_Q_RATIO="${FPCC_TARGET_Q_RATIO:-0.04}"
FPCC_EWMA_ALPHA="${FPCC_EWMA_ALPHA:-0.2}"
FPCC_SSPROBE="${FPCC_SSPROBE:-on}"
FPCC_PRU="${FPCC_PRU:-on}"
FPCC_PRU_TRIGGER="${FPCC_PRU_TRIGGER:-rtt}"
FPCC_START_TRIGGER="${FPCC_START_TRIGGER:-first-ack}"
FPCC_RATEOPT="${FPCC_RATEOPT:-on}"
FPCC_UPDATE_TRACE="${FPCC_UPDATE_TRACE:-off}"
FPCC_GLOBAL_WINDOW="${FPCC_GLOBAL_WINDOW:-off}"
FPCC_OOO_SEND="${FPCC_OOO_SEND:-off}"
FPCC_OOO_DELAY_MODE="${FPCC_OOO_DELAY_MODE:-rtt}"
FPCC_OOO_THRESHOLD_US="${FPCC_OOO_THRESHOLD_US:-1}"
FPCC_OOO_STABLE_SAMPLES="${FPCC_OOO_STABLE_SAMPLES:-10}"
FPCC_OOO_STABLE_TOL_US="${FPCC_OOO_STABLE_TOL_US:-7}"
FPCC_OOO_MAX_SKIP="${FPCC_OOO_MAX_SKIP:-100}"
PACING="${PACING:-off}"
LINE_RATE_GBPS="${LINE_RATE_GBPS:-40}"
RTO_US="${RTO_US:-10000}"
STATS_INTERVAL_US="${STATS_INTERVAL_US:-10000}"
CPU_STATS_INTERVAL_MS="${CPU_STATS_INTERVAL_MS:-0}"
CPU_SAMPLER_LCORE="${CPU_SAMPLER_LCORE:-22}"
CPU_SAMPLER="${CPU_SAMPLER:-/tmp/fap_transport/cpu_sampler.py}"
HISTOGRAM_STEADY_START_US="${HISTOGRAM_STEADY_START_US:-500000}"
HISTOGRAM_STEADY_END_US="${HISTOGRAM_STEADY_END_US:-1000000}"
LCORE="${LCORE:-23}"
LCORE_SIBLING="${LCORE_SIBLING:-47}"
IRQ_ALLOWED_CPUS="${IRQ_ALLOWED_CPUS:-0-22,24-46}"
CPU_STRICT_ISOLATION="${CPU_STRICT_ISOLATION:-0}"
IRQ_MATCH='mlx5'
if [[ "$CPU_STRICT_ISOLATION" == 1 ]]; then
    IRQ_MATCH='^[[:space:]]*[0-9]+:'
fi
RT_PRIORITY="${RT_PRIORITY:-90}"
UDP_SRC_BASE="${UDP_SRC_BASE:-10000}"
UDP_SRC_COUNT="${UDP_SRC_COUNT:-8}"
PHYSICAL_PATHS="${PHYSICAL_PATHS:-4}"
BASELINE_ARGS=""
if [[ -n "${MPRDMA_LATE_ACK_PACKETS:-}" ]]; then
    [[ "$MPRDMA_LATE_ACK_PACKETS" =~ ^[0-9]+$ ]] || exit 2
    BASELINE_ARGS="--mprdma-late-ack-packets $MPRDMA_LATE_ACK_PACKETS"
fi
FPCC_PATH_ARRAY_ARGS=""
if [[ -n "$FPCC_BASE_RTTS_US" && -z "$FPCC_UPDATE_INTERVALS_US" ]]; then
    FPCC_UPDATE_INTERVALS_US="$FPCC_BASE_RTTS_US"
fi
if [[ -n "$FPCC_BASE_RTTS_US" ]]; then
    FPCC_PATH_ARRAY_ARGS+="--fpcc-base-rtts-us '$FPCC_BASE_RTTS_US' "
fi
if [[ -n "$FPCC_UPDATE_INTERVALS_US" ]]; then
    FPCC_PATH_ARRAY_ARGS+="--fpcc-update-intervals-us '$FPCC_UPDATE_INTERVALS_US'"
fi
RX_LOG="${RX_LOG:-/tmp/fap_rps_rx.log}"
TX_LOG="${TX_LOG:-/tmp/fap_rps_tx.log}"
CPU_LOG="${CPU_LOG:-/tmp/fap_rps_sender_cpu.log}"
LOCAL_LOG_DIR="${LOCAL_LOG_DIR:-$PROJECT_DIR/logs}"
RUN_TIMESTAMP="${RUN_TIMESTAMP:-$(date +%Y%m%dT%H%M%S)}"
SCENARIO_NAME="${SCENARIO_NAME:-rps_fixed_window}"
if [[ -z "$SCENARIO_NAME" || "$SCENARIO_NAME" == *[!A-Za-z0-9._-]* ]]; then
    echo "invalid SCENARIO_NAME=$SCENARIO_NAME" >&2
    exit 2
fi
RUN_LOG_DIR="$LOCAL_LOG_DIR/${RUN_TIMESTAMP}_${SCENARIO_NAME}"
LOGS_ARCHIVED=0
CPU_ISOLATED_NODE1=0
CPU_ISOLATED_NODE2=0

if [[ ! "$CPU_STATS_INTERVAL_MS" =~ ^[0-9]+$ ]]; then
    echo "invalid CPU_STATS_INTERVAL_MS=$CPU_STATS_INTERVAL_MS" >&2
    exit 2
fi
if [[ ! "$CPU_SAMPLER_LCORE" =~ ^[0-9]+$ ]]; then
    echo "invalid CPU_SAMPLER_LCORE=$CPU_SAMPLER_LCORE" >&2
    exit 2
fi

ssh_cmd() {
    local target="$1"
    shift
    local host port
    if [[ "$target" == "node1" || "$target" == "$NODE1_PORT" && "$NODE1_HOST" == "local" ]]; then
        host="$NODE1_HOST"
        port="$NODE1_PORT"
    elif [[ "$target" == "node2" ]]; then
        host="$NODE2_HOST"
        port="$NODE2_PORT"
    elif [[ -n "$REMOTE_HOST" ]]; then
        host="$REMOTE_HOST"
        port="$target"
    else
        host="$NODE2_HOST"
        port="$target"
    fi
    if [[ "$host" == "local" ]]; then
        bash -c "$*"
    else
        ssh -o BatchMode=yes -o ConnectTimeout=10 -p "$port" "$host" "$@"
    fi
}

copy_log() {
    local target="$1"
    local remote_log="$2"
    local local_name="$3"
    local local_log="$RUN_LOG_DIR/$local_name"
    local host port attempt

    if [[ "$target" == "node1" ]]; then
        host="$NODE1_HOST"
        port="$NODE1_PORT"
    elif [[ "$target" == "node2" ]]; then
        host="$NODE2_HOST"
        port="$NODE2_PORT"
    elif [[ -n "$REMOTE_HOST" ]]; then
        host="$REMOTE_HOST"
        port="$target"
    else
        host="$NODE2_HOST"
        port="$target"
    fi

    for attempt in 1 2 3; do
        if [[ "$host" == "local" ]]; then
            if cp "$remote_log" "$local_log"; then
                echo "saved $local_log"
                return 0
            fi
        elif scp -q -o BatchMode=yes -o ConnectTimeout=10 -P "$port" \
            "$host:$remote_log" "$local_log"; then
            echo "saved $local_log"
            return 0
        fi
        sleep 1
    done
    echo "warning: failed to copy $remote_log from $host ($port)" >&2
    return 0
}

archive_logs() {
    if [[ "$LOGS_ARCHIVED" -ne 0 ]]; then
        return
    fi
    LOGS_ARCHIVED=1
    mkdir -p "$RUN_LOG_DIR"
    copy_log node1 "$TX_LOG" tx.log
    copy_log node2 "$RX_LOG" rx.log
    if [[ "$CPU_STATS_INTERVAL_MS" -gt 0 ]]; then
        copy_log node1 "$CPU_LOG" sender_cpu.log
    fi
}

isolate_cpu() {
    local port="$1"
    local state_dir="/tmp/fap_cpu_isolation_${RUN_TIMESTAMP}"

    ssh_cmd "$port" "
        set -euo pipefail
        test -x /usr/bin/chrt
        test -d '/sys/devices/system/cpu/cpu$LCORE'
        mkdir -p '$state_dir'
        if systemctl is-active --quiet irqbalance; then
            echo 1 >'$state_dir/irqbalance_active'
        else
            echo 0 >'$state_dir/irqbalance_active'
        fi
        cat /proc/sys/kernel/sched_rt_runtime_us \
            >'$state_dir/sched_rt_runtime_us'
        : >'$state_dir/irq_affinity'
        for irq in \$(grep -E '$IRQ_MATCH' /proc/interrupts | cut -d: -f1); do
            affinity_file=\"/proc/irq/\$irq/smp_affinity_list\"
            [[ -r \"\$affinity_file\" ]] || continue
            affinity=\$(cat \"\$affinity_file\")
            printf '%s %s\\n' \"\$irq\" \"\$affinity\" \
                >>'$state_dir/irq_affinity'
        done
        sudo systemctl stop irqbalance
        if [[ '$CPU_STRICT_ISOLATION' == 1 ]]; then
            cat '/sys/devices/system/cpu/cpu$LCORE_SIBLING/online' >'$state_dir/sibling_online'
            echo 0 | sudo tee '/sys/devices/system/cpu/cpu$LCORE_SIBLING/online' >/dev/null
        fi
        sudo sysctl -w kernel.sched_rt_runtime_us=-1 >/dev/null
        while read -r irq affinity; do
            echo '$IRQ_ALLOWED_CPUS' | sudo tee \
                \"/proc/irq/\$irq/smp_affinity_list\" >/dev/null 2>&1 || true
        done <'$state_dir/irq_affinity'
        echo "CPU isolation active: lcore=$LCORE sibling-avoided=$LCORE_SIBLING rt=$RT_PRIORITY"
    "
}

restore_cpu() {
    local port="$1"
    local state_dir="/tmp/fap_cpu_isolation_${RUN_TIMESTAMP}"

    ssh_cmd "$port" "
        set +e
        if [[ -f '$state_dir/sibling_online' ]]; then
            cat '$state_dir/sibling_online' | sudo tee '/sys/devices/system/cpu/cpu$LCORE_SIBLING/online' >/dev/null
        fi
        if [[ -f '$state_dir/irq_affinity' ]]; then
            while read -r irq affinity; do
                echo \"\$affinity\" | sudo tee \
                    \"/proc/irq/\$irq/smp_affinity_list\" >/dev/null 2>&1 || true
            done <'$state_dir/irq_affinity'
        fi
        if [[ -f '$state_dir/irqbalance_active' ]] && \
           [[ \$(cat '$state_dir/irqbalance_active') == 1 ]]; then
            sudo systemctl start irqbalance
        fi
        if [[ -f '$state_dir/sched_rt_runtime_us' ]]; then
            sudo sysctl -w kernel.sched_rt_runtime_us=\$(
                cat '$state_dir/sched_rt_runtime_us') >/dev/null
        fi
        echo "CPU isolation restored: lcore=$LCORE"
    " || true
}

cleanup() {
    if [[ "$CPU_ISOLATED_NODE1" -ne 0 ]]; then
        restore_cpu node1
    fi
    if [[ "$CPU_ISOLATED_NODE2" -ne 0 ]]; then
        restore_cpu node2
    fi
    archive_logs
}

prepare_host() {
    local port="$1"
    local ip="$2"

    ssh_cmd "$port" "
        set -euo pipefail
        sudo sysctl -w vm.nr_hugepages=$HUGEPAGES
        test \"\$(cat /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages)\" -eq '$HUGEPAGES'
        mountpoint -q /dev/hugepages
        sudo ip link set '$NETDEV' mtu '$MTU'
        sudo ip addr replace '$ip/24' dev '$NETDEV'
        sudo ip link set '$NETDEV' up
        test \"\$(cat /sys/class/net/$NETDEV/mtu)\" -eq '$MTU'
        test -x '$APP'
        if [[ '$CPU_STATS_INTERVAL_MS' -gt 0 ]]; then
            test -r '$CPU_SAMPLER'
            command -v python3 >/dev/null
            command -v taskset >/dev/null
        fi
    "
}

APP_BASENAME="$(basename "$APP")"
prepare_host node1 "$NODE1_IP"
prepare_host node2 "$NODE2_IP"
ssh_cmd node1 "sudo pkill -INT -x '$APP_BASENAME' 2>/dev/null || true"
ssh_cmd node2 "sudo pkill -INT -x '$APP_BASENAME' 2>/dev/null || true"
ssh_cmd node1 ": >'$TX_LOG'"
ssh_cmd node2 ": >'$RX_LOG'"
if [[ "$CPU_STATS_INTERVAL_MS" -gt 0 ]]; then
    ssh_cmd node1 ": >'$CPU_LOG'"
fi
trap cleanup EXIT

CPU_ISOLATED_NODE1=1
isolate_cpu node1
CPU_ISOLATED_NODE2=1
isolate_cpu node2

ssh_cmd node2 "
    : >'$RX_LOG'
    nohup sudo timeout -s INT '$((DURATION + 12))' \
        chrt -f '$RT_PRIORITY' '$APP' \
        -l '$LCORE' -n 4 -a '$PCI_ADDR' --file-prefix=faprx \
        --huge-dir=/dev/hugepages --socket-mem=512 -- \
        --role receiver --peer-mac '$NODE1_MAC' \
        --src-ip '$NODE2_IP' --dst-ip '$NODE1_IP' \
        --mtu '$MTU' --window '$WINDOW' --rx-window '$RX_WINDOW' \
        --cc '$CC_MODE' $BASELINE_ARGS \
	--fpcc-base-rtt-us '$FPCC_BASE_RTT_US' \
	--fpcc-update-us '$FPCC_UPDATE_US' \
	$FPCC_PATH_ARRAY_ARGS \
	--fpcc-window-gain '$FPCC_WINDOW_GAIN' \
	--fpcc-q0-max '$FPCC_Q0_MAX' \
	--fpcc-target-q-ratio '$FPCC_TARGET_Q_RATIO' \
	--fpcc-ewma-alpha '$FPCC_EWMA_ALPHA' \
	--fpcc-ssprobe '$FPCC_SSPROBE' \
	--fpcc-pru '$FPCC_PRU' --fpcc-pru-trigger '$FPCC_PRU_TRIGGER' \
	--fpcc-start-trigger '$FPCC_START_TRIGGER' \
	--fpcc-rateopt '$FPCC_RATEOPT' \
	--fpcc-update-trace '$FPCC_UPDATE_TRACE' \
	--fpcc-global-window '$FPCC_GLOBAL_WINDOW' \
	--fpcc-ooo-send '$FPCC_OOO_SEND' \
	--fpcc-ooo-delay-mode '$FPCC_OOO_DELAY_MODE' \
	--fpcc-ooo-threshold-us '$FPCC_OOO_THRESHOLD_US' \
	--fpcc-ooo-stable-samples '$FPCC_OOO_STABLE_SAMPLES' \
	--fpcc-ooo-stable-tol-us '$FPCC_OOO_STABLE_TOL_US' \
	--fpcc-ooo-max-skip '$FPCC_OOO_MAX_SKIP' \
	--pacing '$PACING' --line-rate-gbps '$LINE_RATE_GBPS' \
        --rto-us '$RTO_US' \
        --stats-interval-us '$STATS_INTERVAL_US' \
	--histogram-steady-start-us '$HISTOGRAM_STEADY_START_US' \
	--histogram-steady-end-us '$HISTOGRAM_STEADY_END_US' \
        --duration '$((DURATION + 8))' --udp-src-base '$UDP_SRC_BASE' \
        --udp-src-count '$UDP_SRC_COUNT' --physical-paths '$PHYSICAL_PATHS' \
        >'$RX_LOG' 2>&1 </dev/null &
"

sleep 3
ssh_cmd node1 "
    : >'$TX_LOG'
    sudo timeout -s INT '$((DURATION + 5))' \
        chrt -f '$RT_PRIORITY' '$APP' \
        -l '$LCORE' -n 4 -a '$PCI_ADDR' --file-prefix=faptx \
        --huge-dir=/dev/hugepages --socket-mem=512 -- \
        --role sender --peer-mac '$NODE2_MAC' \
        --src-ip '$NODE1_IP' --dst-ip '$NODE2_IP' \
        --mtu '$MTU' --window '$WINDOW' --rx-window '$RX_WINDOW' \
		--cc '$CC_MODE' $BASELINE_ARGS \
	--fpcc-base-rtt-us '$FPCC_BASE_RTT_US' \
	--fpcc-update-us '$FPCC_UPDATE_US' \
	$FPCC_PATH_ARRAY_ARGS \
	--fpcc-window-gain '$FPCC_WINDOW_GAIN' \
	--fpcc-q0-max '$FPCC_Q0_MAX' \
	--fpcc-target-q-ratio '$FPCC_TARGET_Q_RATIO' \
	--fpcc-ewma-alpha '$FPCC_EWMA_ALPHA' \
	--fpcc-ssprobe '$FPCC_SSPROBE' \
	--fpcc-pru '$FPCC_PRU' --fpcc-pru-trigger '$FPCC_PRU_TRIGGER' \
	--fpcc-start-trigger '$FPCC_START_TRIGGER' \
	--fpcc-rateopt '$FPCC_RATEOPT' \
	--fpcc-update-trace '$FPCC_UPDATE_TRACE' \
	--fpcc-global-window '$FPCC_GLOBAL_WINDOW' \
	--fpcc-ooo-send '$FPCC_OOO_SEND' \
	--fpcc-ooo-delay-mode '$FPCC_OOO_DELAY_MODE' \
	--fpcc-ooo-threshold-us '$FPCC_OOO_THRESHOLD_US' \
	--fpcc-ooo-stable-samples '$FPCC_OOO_STABLE_SAMPLES' \
	--fpcc-ooo-stable-tol-us '$FPCC_OOO_STABLE_TOL_US' \
	--fpcc-ooo-max-skip '$FPCC_OOO_MAX_SKIP' \
	--pacing '$PACING' --line-rate-gbps '$LINE_RATE_GBPS' \
        --rto-us '$RTO_US' \
        --stats-interval-us '$STATS_INTERVAL_US' \
	--histogram-steady-start-us '$HISTOGRAM_STEADY_START_US' \
	--histogram-steady-end-us '$HISTOGRAM_STEADY_END_US' \
        --duration '$DURATION' --udp-src-base '$UDP_SRC_BASE' \
        --udp-src-count '$UDP_SRC_COUNT' --physical-paths '$PHYSICAL_PATHS' \
        >'$TX_LOG' 2>&1 &
    sender_wrapper_pid=\$!

    cpu_sampler_pid=''
    if [[ '$CPU_STATS_INTERVAL_MS' -gt 0 ]]; then
        sender_pid=''
        sender_tid=''
        for _ in \$(seq 1 1000); do
            sender_pid=\$(pgrep -n -x fap-transport 2>/dev/null || true)
            if [[ -n \"\$sender_pid\" && -d \"/proc/\$sender_pid/task\" ]]; then
                for task_path in /proc/\"\$sender_pid\"/task/*; do
                    [[ -r \"\$task_path/status\" ]] || continue
                    allowed=\$(awk '\$1 == \"Cpus_allowed_list:\" { print \$2 }' \
                        \"\$task_path/status\")
                    if [[ \"\$allowed\" == '$LCORE' ]]; then
                        sender_tid=\${task_path##*/}
                        break
                    fi
                done
            fi
            [[ -n \"\$sender_tid\" ]] && break
            sleep 0.001
        done
        if [[ -z \"\$sender_pid\" || -z \"\$sender_tid\" ]]; then
            echo 'failed to find sender thread pinned to target lcore' >'$CPU_LOG'
            kill \"\$sender_wrapper_pid\" 2>/dev/null || true
            wait \"\$sender_wrapper_pid\" || true
            exit 1
        fi

        config_seen=0
        for _ in \$(seq 1 3000); do
            if grep -q 'CONFIG role=sender' '$TX_LOG'; then
                config_seen=1
                break
            fi
            [[ -d \"/proc/\$sender_pid\" ]] || break
            sleep 0.001
        done
        if [[ \"\$config_seen\" -ne 1 ]]; then
            echo 'sender exited before CONFIG; CPU sampling not started' >'$CPU_LOG'
            wait \"\$sender_wrapper_pid\" || true
            exit 1
        fi

        taskset -c '$CPU_SAMPLER_LCORE' python3 '$CPU_SAMPLER' \
            --pid \"\$sender_pid\" --tid \"\$sender_tid\" \
            --interval-ms '$CPU_STATS_INTERVAL_MS' --duration-s '$DURATION' \
            --sampler-lcore '$CPU_SAMPLER_LCORE' --target-lcore '$LCORE' \
            >'$CPU_LOG' 2>&1 &
        cpu_sampler_pid=\$!
    fi

    sender_rc=0
    wait \"\$sender_wrapper_pid\" || sender_rc=\$?
    if [[ -n \"\$cpu_sampler_pid\" ]]; then
        wait \"\$cpu_sampler_pid\" || true
    fi
    exit \"\$sender_rc\"
"

sleep 2
ssh_cmd node2 "sudo pkill -INT -x '$APP_BASENAME' 2>/dev/null || true"
sleep 2

echo "===== sender ====="
ssh_cmd node1 "grep -E 'EAL:|mlx5|LINK|CONFIG|RATE|SUMMARY|RTT' '$TX_LOG' | tail -80"
echo "===== receiver ====="
ssh_cmd node2 "grep -E 'EAL:|mlx5|LINK|CONFIG|RATE|SUMMARY|RTT|REORDER' '$RX_LOG' | tail -100"

archive_logs
restore_cpu node1
CPU_ISOLATED_NODE1=0
restore_cpu node2
CPU_ISOLATED_NODE2=0
trap - EXIT
