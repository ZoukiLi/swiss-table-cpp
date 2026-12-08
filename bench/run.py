"""Generate one trace per workload; run independent processes and verify every timed round."""
import argparse
import csv
import hashlib
import json
import os
import platform
import random
import statistics
import subprocess
from pathlib import Path

MASK = (1 << 64) - 1


def mix64(x):
    x = ((x ^ (x >> 30)) * 0xbf58476d1ce4e5b9) & MASK
    x = ((x ^ (x >> 27)) * 0x94d049bb133111eb) & MASK
    return x ^ (x >> 31)


def write_trace(path, n, q, hit_pct, seed):
    # 可逆混合把 [0,n) 和 [n,2n) 映射成两个不相交的 64 位键集合。
    keys = [mix64((seed + i) & MASK) for i in range(2 * n)]
    rng = random.Random(seed + n)
    hit_count = q * hit_pct // 100
    hits = [rng.randrange(n) for _ in range(hit_count)]
    query_ids = hits + [n + rng.randrange(n) for _ in range(q - hit_count)]
    rng.shuffle(query_ids)
    checksum = sum(i + 1 for i in hits)
    with path.open("wb") as f:
        f.write(f"SWISS1 {n} {q} {hit_count} {checksum}\n".encode())
        for k in keys[:n]:
            f.write(f"{k:016x}\n".encode())
        for i in query_ids:
            f.write(f"{keys[i]:016x}\n".encode())
    return hit_count, checksum, hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cpp", required=True)
    p.add_argument("--rust")
    p.add_argument("--java", help="java executable; also set --classes")
    p.add_argument("--classes", help="directory containing JavaMap.class")
    p.add_argument("--absl", action="store_true", help="C++ executable built with SWISS_WITH_ABSL")
    p.add_argument("--scalar-only", action="store_true", help="omit SSE2 on other architectures")
    p.add_argument("--sizes", type=int, nargs="+", default=[12288, 98304])
    p.add_argument("--hit", type=int, nargs="+", default=[0, 50, 100])
    p.add_argument("--queries", type=int, default=131072)
    p.add_argument("--seed", type=int, default=20261126)
    p.add_argument("--warmup", type=int, default=12)
    p.add_argument("--rounds", type=int, default=7)
    p.add_argument("--forks", type=int, default=3)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    if (min(a.sizes + [a.queries, a.rounds, a.forks]) < 1 or a.warmup < 0
            or any(not 0 <= pct <= 100 for pct in a.hit) or bool(a.java) != bool(a.classes)):
        p.error("invalid dimensions or incomplete Java arguments")
    a.out.mkdir(parents=True, exist_ok=True)
    traces = a.out / "traces"
    traces.mkdir(exist_ok=True)
    cpp_modes = ["scalar", "cpp-mix", "cpp-default"]
    if not a.scalar_only:
        cpp_modes.append("sse2")
    if a.absl:
        cpp_modes.append("absl-mix")
    commands = {name: [a.cpp] for name in cpp_modes}
    if a.rust:
        commands.update({name: [a.rust] for name in ("rust-default", "rust-mix")})
    if a.java:
        commands.update({name: [a.java, "-Xms128m", "-Xmx512m", "-cp", a.classes, "JavaMap"]
                         for name in ("java-default", "java-mix32")})
    jobs = []
    manifest = {}
    for n in a.sizes:
        for pct in a.hit:
            path = traces / f"keys-{n}-hit-{pct}.txt"
            hits, checksum, sha = write_trace(path, n, a.queries, pct, a.seed)
            manifest[path.name] = {"sha256": sha, "hits": hits, "checksum": checksum}
            for fork in range(a.forks):
                for name in commands:
                    jobs.append((n, pct, path, hits, checksum, name, fork))
    random.Random(a.seed).shuffle(jobs)
    meta = {"system": platform.platform(), "machine": platform.machine(), "seed": a.seed,
            "queries": a.queries, "warmup": a.warmup, "rounds": a.rounds, "forks": a.forks,
            "affinity": sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else None,
            "traces": manifest}
    (a.out / "manifest.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf8")
    groups = {}
    with (a.out / "rounds.csv").open("w", newline="") as output:
        writer = csv.writer(output)
        writer.writerow(["keys", "hit_pct", "mode", "fork", "round", "ns_per_op",
                         "hits", "checksum", "capacity_metric"])
        for n, pct, path, hits, checksum, name, fork in jobs:
            cmd = [*commands[name], name, str(path), str(a.warmup), str(a.rounds)]
            proc = subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True)
            samples = []
            for row in csv.reader(proc.stdout.splitlines()):
                idx, ns, got, total, cap = row
                if int(idx) != len(samples) or (int(got), int(total)) != (hits, checksum):
                    raise ValueError(f"invalid result: {name} {row}")
                samples.append(float(ns))
                writer.writerow([n, pct, name, fork, *row])
            if len(samples) != a.rounds:
                raise ValueError(f"missing samples: {name}")
            groups.setdefault((n, pct, name), []).append(statistics.median(samples))
    with (a.out / "summary.csv").open("w", newline="") as output:
        writer = csv.writer(output)
        writer.writerow(["keys", "hit_pct", "mode", "median_ns_op", "fork_min", "fork_max"])
        for case, samples in sorted(groups.items()):
            writer.writerow([*case, statistics.median(samples), min(samples), max(samples)])
    print(f"{len(jobs)} processes verified; {a.out / 'summary.csv'}")


if __name__ == "__main__":
    main()
