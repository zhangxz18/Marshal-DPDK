#!/usr/bin/env python3
"""Manage Intel Tofino switch over SSH + bfshell using environment variables."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess


def get_switch_config(switch):
    addr = os.environ.get(f'TOFINO{switch}_ADDR', '').strip()
    ver = os.environ.get(f'TOFINO{switch}_SDE_VER', '9.0.0').strip()
    if not addr:
        raise RuntimeError(
            f'TOFINO{switch}_ADDR is not set. Copy testbed.env.example to '
            'testbed.env and configure your switch management address.'
        )
    return addr, ver


def run(switch, command, data=None, tty=False):
    address, _ = get_switch_config(switch)
    switch_user = os.environ.get('TOFINO_SSH_USER', '').strip()
    jump_host = os.environ.get('TOFINO_JUMP_HOST', '').strip()
    jump_port = os.environ.get('TOFINO_JUMP_PORT', '22').strip()
    ssh_cmd = ['sudo', '-n', '-u', switch_user, 'ssh'] if switch_user else ['ssh']
    ssh_cmd += (['-tt'] if tty else []) + [
        '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=10',
        'root@' + address, command,
    ]
    if jump_host:
        inner = shlex.join(ssh_cmd)
        return subprocess.run(
            ['ssh'] + (['-tt'] if tty else []) + [
                '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=10',
                '-p', jump_port, jump_host, inner,
            ],
            input=data, check=True,
        )
    return subprocess.run(ssh_cmd, input=data, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('switch', type=int, choices=(1, 2))
    sub = parser.add_subparsers(dest='op', required=True)
    cmd = sub.add_parser('command')
    cmd.add_argument('command')
    put = sub.add_parser('put')
    put.add_argument('source', type=Path)
    put.add_argument('destination')
    for name in ('bfrt', 'ucli'):
        p = sub.add_parser(name)
        p.add_argument('remote_file')
    args = parser.parse_args()
    if args.op == 'command':
        run(args.switch, args.command)
    elif args.op == 'put':
        run(args.switch, 'cat > ' + shlex.quote(args.destination),
            args.source.read_bytes())
    else:
        _, version = get_switch_config(args.switch)
        sde = '/root/SDE/{0}/bf-sde-{0}'.format(version)
        run(args.switch, 'SDE={0} SDE_INSTALL={0}/install '
            'LD_LIBRARY_PATH={0}/install/lib '
            '{0}/install/bin/bfshell {1} {2}'.format(
                sde, '-b' if args.op == 'bfrt' else '-f',
                shlex.quote(args.remote_file)), data=b'exit\n', tty=True)


if __name__ == '__main__':
    main()
