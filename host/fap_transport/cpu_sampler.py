#!/usr/bin/env python3
"""Sample one Linux thread's scheduled CPU time at a fixed interval."""

import argparse
import os
import time


def read_cpu_time_ns(path: str) -> int:
    with open(path, "r", encoding="ascii") as schedstat:
        return int(schedstat.read().split()[0])


def sample(path: str) -> tuple[int, int]:
    before_ns = time.monotonic_ns()
    cpu_time_ns = read_cpu_time_ns(path)
    after_ns = time.monotonic_ns()
    return (before_ns + after_ns) // 2, cpu_time_ns


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--tid", type=int, required=True)
    parser.add_argument("--interval-ms", type=float, required=True)
    parser.add_argument("--duration-s", type=float, required=True)
    parser.add_argument("--sampler-lcore", type=int, required=True)
    parser.add_argument("--target-lcore", type=int, required=True)
    args = parser.parse_args()

    if args.interval_ms <= 0 or args.duration_s <= 0:
        raise SystemExit("interval and duration must be positive")

    schedstat_path = f"/proc/{args.pid}/task/{args.tid}/schedstat"
    interval_ns = round(args.interval_ms * 1_000_000)
    duration_ns = round(args.duration_s * 1_000_000_000)
    start_wall_ns, previous_cpu_ns = sample(schedstat_path)
    previous_wall_ns = start_wall_ns
    deadline_ns = start_wall_ns + interval_ns
    affinity = ",".join(str(cpu) for cpu in sorted(os.sched_getaffinity(args.tid)))

    print(
        f"# pid={args.pid} tid={args.tid} interval_ms={args.interval_ms:g} "
        f"sampler_lcore={args.sampler_lcore} target_lcore={args.target_lcore} "
        f"target_affinity={affinity} source={schedstat_path}",
        flush=True,
    )
    print(
        "time_s elapsed_ms cpu_time_ns delta_cpu_ns cpu_util_percent",
        flush=True,
    )

    while deadline_ns - start_wall_ns <= duration_ns:
        remaining_ns = deadline_ns - time.monotonic_ns()
        if remaining_ns > 0:
            time.sleep(remaining_ns / 1_000_000_000)
        try:
            now_wall_ns, now_cpu_ns = sample(schedstat_path)
        except FileNotFoundError:
            break

        delta_wall_ns = now_wall_ns - previous_wall_ns
        delta_cpu_ns = now_cpu_ns - previous_cpu_ns
        elapsed_ns = now_wall_ns - start_wall_ns
        cpu_percent = 100.0 * delta_cpu_ns / delta_wall_ns if delta_wall_ns else 0.0
        print(
            f"{elapsed_ns / 1e9:.9f} {elapsed_ns / 1e6:.3f} "
            f"{now_cpu_ns} {delta_cpu_ns} {cpu_percent:.3f}",
            flush=True,
        )
        previous_wall_ns = now_wall_ns
        previous_cpu_ns = now_cpu_ns
        deadline_ns += interval_ns


if __name__ == "__main__":
    main()
