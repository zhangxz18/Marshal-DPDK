#!/usr/bin/env python3
"""Run a frozen, repeated four-method comparison; never replace old results."""
import argparse
import datetime
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from plot_nsdi_fpcc_summary import (parse_goodput, weighted_goodput,
    parse_reorder_histograms, parse_rtt_histograms, histogram_metrics)

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scenario', choices=('homogeneous', 'heterogeneous'))
    parser.add_argument('--repetitions', type=int, default=3)
    parser.add_argument('--profile', type=Path, help='Explicit frozen scenario/algorithm overrides')
    parser.add_argument('--methods', nargs='+', choices=('rrps', 'marshal', 'falcon', 'mprdma'),
                        default=['rrps', 'marshal', 'falcon', 'mprdma'])
    args = parser.parse_args()
    if args.repetitions < 1:
        parser.error('repetitions must be positive')
    profile = json.loads(args.profile.read_text()) if args.profile else {}
    scenario_profile = profile.get('scenarios', {}).get(args.scenario, {})
    stamp = datetime.datetime.now().strftime('%Y%m%dT%H%M%S_%f')
    batch = ROOT / 'logs/dualswitch_20260917' / ('formal_' + stamp + '_' + args.scenario)
    batch.mkdir(parents=True, exist_ok=False)
    config = 'config_dualswitch_heterogeneous.py' if args.scenario == 'heterogeneous' else 'config_dualswitch.py'
    config = scenario_profile.get('switch_config', config)
    (batch / 'profile.json').write_text(json.dumps(profile, indent=2) + '\n')
    switch_script_dir = os.environ.get('TOFINO_SCRIPT_DIR', '/root/fap_switch_scripts').rstrip('/')
    with (batch / 'switch_config.log').open('w') as log:
        subprocess.run([sys.executable, str(ROOT / 'switch/scripts/dualswitch.py'), '1',
                        'bfrt', switch_script_dir + '/' + config],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    switch_log = (batch / 'switch_config.log').read_text()
    stages = scenario_profile.get('stages', 26 if args.scenario == 'heterogeneous' else 1)
    if 'Traceback' in switch_log or 'path3_stages=%d ' % stages not in switch_log:
        raise RuntimeError('Switch configuration did not confirm the requested stage count')
    records = []
    print(batch, flush=True)
    for repetition in range(1, args.repetitions + 1):
        offset = (repetition - 1) % len(args.methods)
        methods = args.methods[offset:] + args.methods[:offset]
        for method in methods:
            env = os.environ.copy()
            for key in list(env):
                if key.startswith(('FPCC_', 'MPRDMA_', 'HISTOGRAM_', 'UDP_')) or key in (
                        'APP', 'CC_MODE', 'PACING', 'WINDOW', 'RX_WINDOW', 'DURATION',
                        'RUN_TIMESTAMP', 'SCENARIO_NAME', 'LOCAL_LOG_DIR'):
                    del env[key]
            bases = scenario_profile.get('control_bases_us', [22., 22., 22., 43. if stages == 26 else 22.])
            name = '%s_%s_r%d' % (args.scenario, method, repetition)
            env.update(APP='/tmp/fap_nsdi27_20260916/fap-transport-final',
                       CC_MODE={'marshal': 'fpcc', 'mprdma': 'mprdma-full'}.get(method, method),
                       WINDOW='32', RX_WINDOW='4096', DURATION='1', RTO_US='10000',
                       MTU='4096', LINE_RATE_GBPS='100', PHYSICAL_PATHS='4',
                       UDP_SRC_BASE='10000', UDP_SRC_COUNT='8', PACING='off',
                       FPCC_BASE_RTTS_US=','.join(map(str, bases)),
                       FPCC_UPDATE_INTERVALS_US=','.join(map(str, bases)),
                       FPCC_WINDOW_GAIN='0.5', FPCC_Q0_MAX='2', FPCC_EWMA_ALPHA='0.2',
                       FPCC_TARGET_Q_RATIO='0.04', FPCC_RATEOPT='on',
                       FPCC_SSPROBE='on' if method == 'marshal' else 'off',
                       FPCC_PRU='on' if method == 'marshal' else 'off',
                       FPCC_OOO_SEND='on' if method == 'marshal' and stages > 1 else 'off',
                       FPCC_OOO_DELAY_MODE='static', FPCC_GLOBAL_WINDOW='off',
                       FPCC_START_TRIGGER='first-tx-rtt', FPCC_PRU_TRIGGER='rtt',
                       FPCC_UPDATE_TRACE='off', FPCC_OOO_THRESHOLD_US='1',
                       FPCC_OOO_MAX_SKIP='100', MPRDMA_LATE_ACK_PACKETS='32',
                       HISTOGRAM_STEADY_START_US='500000', HISTOGRAM_STEADY_END_US='1000000',
                       STATS_INTERVAL_US='100', RUN_TIMESTAMP=stamp,
                       SCENARIO_NAME=name, LOCAL_LOG_DIR=str(batch))
            env.update(profile.get('common_env', {}))
            env.update(scenario_profile.get('environment', {}))
            env.update(profile.get('method_env', {}).get(method, {}))
            env.update(scenario_profile.get('method_env', {}).get(method, {}))
            run = batch / (stamp + '_' + name)
            with (batch / (name + '.log')).open('w') as log:
                subprocess.run([sys.executable, str(ROOT / 'host/scripts/run_dualswitch.py')],
                               env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
            tx = (run / 'tx.log').read_text()
            rx = (run / 'rx.log').read_text()
            sender = re.search(r'SUMMARY role=sender ([^\n]+)', tx)
            receiver = re.search(r'SUMMARY role=receiver ([^\n]+)', rx)
            if not sender or not receiver:
                raise RuntimeError('Missing transport summary: ' + str(run))
            counts = dict(re.findall(r'(\w+)=(\d+)', sender.group(1)))
            rx_counts = dict(re.findall(r'(\w+)=(\d+)', receiver.group(1)))
            if int(counts['outstanding']) or counts['acked_packets'] != rx_counts['unique_packets']:
                raise RuntimeError('Delivery accounting mismatch: ' + str(run))
            goodput = list(weighted_goodput(parse_goodput(run / 'tx.log'), .5, 1.))
            ood = histogram_metrics(parse_reorder_histograms(run / 'rx.log')['ooo_steady'])
            rtt = histogram_metrics(parse_rtt_histograms(run / 'tx.log', float('inf'))['valid_data_ack_steady'])
            record = dict(scenario=args.scenario, method=method, repetition=repetition,
                          directory=str(run), control_bases_us=bases,
                          measured_bases_us=scenario_profile.get('measured_bases_us', [10.2, 10.2, 10.2, 31.2 if stages == 26 else 10.2]),
                          logical_rates_gbps=profile.get('logical_rates_gbps', [25,25,12.5,12.5]),
                          switch_stages=stages, app=env['APP'],
                          goodput_gbps=goodput, total_gbps=sum(goodput), ood=ood, rtt_us=rtt,
                          sender=counts, receiver=rx_counts)
            records.append(record)
            (batch / 'results.json').write_text(json.dumps(records, indent=2) + '\n')
            print('%s r%d: %.2f Gbps, OOD avg=%.2f p99=%.0f max=%.0f, retx=%s' % (
                method, repetition, sum(goodput), ood['average'], ood['p99'], ood['maximum'], counts['retransmissions']), flush=True)
    print('COMPLETE ' + str(batch), flush=True)


if __name__ == '__main__':
    main()
