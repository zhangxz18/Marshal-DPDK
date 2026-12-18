#!/usr/bin/env python3
"""Run the existing transport runner with isolated logs and the new topology."""
import datetime
import hashlib
import json
import os
import shlex
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def main():
    env = os.environ.copy()
    stamp = datetime.datetime.now().strftime('%Y%m%dT%H%M%S_%f')
    defaults = dict(NODE1_IP='10.10.0.1', NODE2_IP='10.10.0.2',
                    APP='/tmp/fap_nsdi27_20260916/fap-transport',
                    LINE_RATE_GBPS='100', DURATION='1', WINDOW='25',
                    RX_WINDOW='4096', STATS_INTERVAL_US='100',
                    FPCC_SSPROBE='off', FPCC_PRU='off',
                    FPCC_START_TRIGGER='first-tx-rtt',
                    SCENARIO_NAME='dualswitch', RUN_TIMESTAMP=stamp,
                    LOCAL_LOG_DIR=str(ROOT / 'logs' / 'dualswitch_20260917'))
    for name, value in defaults.items():
        env.setdefault(name, value)
    run_name = env['RUN_TIMESTAMP'] + '_' + env['SCENARIO_NAME']
    out = Path(env['LOCAL_LOG_DIR']) / run_name
    out.mkdir(parents=True, exist_ok=False)
    for name, suffix in [('TX_LOG', 'tx'), ('RX_LOG', 'rx'), ('CPU_LOG', 'cpu')]:
        env[name] = '/tmp/fap_nsdi27_20260916/' + run_name + '_' + suffix + '.log'
    knobs = ('FPCC_', 'UDP_', 'HISTOGRAM_', 'NODE', 'LINE_', 'CC_', 'CPU_', 'MPRDMA_')
    manifest = {k: v for k, v in env.items() if k in defaults or
                k.startswith(knobs) or k in ('PACING', 'RTO_US', 'MTU',
                                             'PHYSICAL_PATHS', 'TX_LOG', 'RX_LOG')}
    (out / 'parameters.json').write_text(json.dumps(manifest, indent=2) + '\n')
    hashes = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
              for p in (ROOT / 'host/fap_transport').glob('*')
              if p.suffix in ('.c', '.h') or p.name == 'meson.build'}
    (out / 'local_source_hashes.json').write_text(json.dumps(hashes, indent=2) + '\n')
    node1_host = env.get('NODE1_HOST', 'local')
    node2_host = env.get('NODE2_HOST', '').strip()
    node1_port = env.get('NODE1_PORT', '22')
    node2_port = env.get('NODE2_PORT', '22')
    netdev = env.get('NETDEV', 'enp23s0f0np0')
    if not node2_host:
        raise RuntimeError(
            'NODE2_HOST is not set. Copy testbed.env.example to testbed.env '
            'and configure your receiver management SSH target.'
        )

    def run_on(host, port, command):
        if host == 'local':
            return subprocess.run(['bash', '-c', command],
                                  capture_output=True, text=True)
        return subprocess.run(['ssh', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=10',
                               '-p', port, host, command],
                              capture_output=True, text=True)

    binary_hashes = []
    for label, host, port in (('node1', node1_host, node1_port),
                              ('node2', node2_host, node2_port)):
        check = run_on(host, port, 'sha256sum ' + shlex.quote(env['APP']))
        if check.returncode != 0:
            raise RuntimeError(f'sha256sum failed on {label}: {check.stderr}')
        (out / ('binary_' + label + '.sha256')).write_text(check.stdout)
        binary_hashes.append(check.stdout.split()[0])
    if len(set(binary_hashes)) != 1:
        raise RuntimeError('Sender and receiver binaries differ')
    print(out, flush=True)
    rc = 1
    try:
        with (out / 'runner.log').open('w') as log:
            rc = subprocess.run(['bash', str(ROOT / 'host/scripts/run_rps_fixed_window.sh')],
                                env=env, stdout=log, stderr=subprocess.STDOUT).returncode
    finally:
        # The existing runner and mlx5 change the data-interface MTU.
        # Restore the documented baseline; management interfaces are untouched.
        for label, host, port in (('node1', node1_host, node1_port),
                                  ('node2', node2_host, node2_port)):
            result = run_on(host, port, f'sudo -n ip link set {shlex.quote(netdev)} mtu 9000')
            (out / ('restore_' + label + '.log')).write_text(
                'returncode=%d\n%s%s' % (result.returncode, result.stdout, result.stderr))
            if result.returncode:
                rc = rc or result.returncode
    logs_valid = True
    for filename in ('tx.log', 'rx.log'):
        path = out / filename
        if path.exists():
            if 'SUMMARY role=' not in path.read_text():
                logs_valid = False
            for line in path.read_text().splitlines():
                if 'SUMMARY' in line or 'RTT scope=total' in line:
                    print(line)
        else:
            logs_valid = False
    if not logs_valid:
        rc = rc or 1
    (out / 'exit_code.txt').write_text(str(rc) + '\n')
    return rc


if __name__ == '__main__':
    sys.exit(main())
