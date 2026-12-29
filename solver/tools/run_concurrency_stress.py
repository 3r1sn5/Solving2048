#!/usr/bin/env python3
"""Measure shared TT/static-RZ throughput, with pinned workers and checked outputs.

Example:
  python3 solver/tools/run_concurrency_stress.py --output result/concurrency_stress

The output directory must be new. Timed operations exclude setup, file I/O and
proof audits. CPU affinity and per-process resource usage accompany raw results.
This is a data-structure benchmark, not a multi-worker DFS benchmark.
"""
import argparse
import csv
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tarfile
import time

ROOT = Path(__file__).resolve().parents[2]


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def cpu_order():
    """One logical CPU per physical core first, then sibling CPUs; respect cpuset."""
    available = os.sched_getaffinity(0)
    groups = {}
    for cpu in sorted(available):
        base = Path('/sys/devices/system/cpu') / f'cpu{cpu}' / 'topology'
        core = ((base / 'physical_package_id').read_text().strip(),
                (base / 'core_id').read_text().strip())
        groups.setdefault(core, []).append(cpu)
    ordered = sorted(groups.values(), key=lambda g: g[0])
    return [g[depth] for depth in range(max(map(len, ordered)))
            for g in ordered if depth < len(g)]


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n')


def summarize(out, records):
    if not records:
        return
    with (out / 'trials.csv').open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    rows = []
    for name in sorted(set(r['workload'] for r in records)):
        baseline = statistics.median(r['ops_per_second'] for r in records
                                     if r['workload'] == name and r['threads'] == 1) \
            if any(r['workload'] == name and r['threads'] == 1 for r in records) else None
        for threads in sorted(set(r['threads'] for r in records if r['workload'] == name)):
            trials = [r for r in records if r['workload'] == name and r['threads'] == threads]
            rate = statistics.median(r['ops_per_second'] for r in trials)
            row = dict(workload=name, threads=threads, trials=len(trials),
                       median_ops_per_second=rate,
                       min_ops_per_second=min(r['ops_per_second'] for r in trials),
                       max_ops_per_second=max(r['ops_per_second'] for r in trials),
                       speedup_vs_1_thread=rate / baseline if baseline else None,
                       efficiency=rate / baseline / threads if baseline else None,
                       median_seconds=statistics.median(r['seconds'] for r in trials),
                       median_cpu_to_wall=statistics.median(r['cpu_seconds'] / r['seconds'] for r in trials),
                       cas_retries_per_write=sum(r['cas_retries'] for r in trials) /
                           max(1, sum(r['writes'] for r in trials)) if name.startswith('tt_') else None,
                       comparisons_per_read=sum(r['comparisons'] for r in trials) /
                           max(1, sum(r['reads'] for r in trials)) if name.startswith('tt_') and name != 'tt_append' else None,
                       hit_rate=sum(r['hits'] for r in trials) /
                           max(1, sum(r['reads'] for r in trials)),
                       entries=trials[0]['entries'], validation='PASS')
            rows.append(row)
    with (out / 'summary.csv').open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    write_json(out / 'summary.json', rows)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--snapshot', type=Path, default=ROOT / 'result/rzone_ntuple_v1_20261201/target32/32_NTuple8_connected_TT.rz')
    p.add_argument('--threads', default='1,2,4,8,16,20,40')
    p.add_argument('--repeats', type=int, default=3)
    p.add_argument('--seconds', type=float, default=2)
    p.add_argument('--tt-entries', type=int, default=262144, help='prepopulated entries per phase')
    p.add_argument('--append-entries', type=int, default=2097152, help='fixed total unique TT publications')
    p.add_argument('--lanes', type=int, default=64, help='fixed total RZ proof DAG replays; eight orientations')
    p.add_argument('--max-cells', type=int, default=8)
    p.add_argument('--suites', nargs='+', choices=['tt', 'rz', 'rz-growth'], default=['tt', 'rz', 'rz-growth'])
    p.add_argument('--skip-build', action='store_true')
    args = p.parse_args()
    args.output = args.output.resolve()
    args.snapshot = args.snapshot.resolve()
    cpus = cpu_order()
    threads = [int(n) for n in args.threads.split(',')]
    if not threads or min(threads) < 1 or max(threads) > len(cpus):
        p.error('thread counts must fit the available cpuset')
    if len(set(threads)) != len(threads) or args.repeats < 1 or args.seconds <= 0:
        p.error('need distinct thread counts and positive repeat/duration')
    if args.output.exists():
        p.error('output directory must be new')
    args.output.mkdir(parents=True)
    out = args.output
    metadata = dict(status='PREPARING', started=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    command=sys.argv, host=platform.node(), platform=platform.platform(),
                    cpu_order=cpus, affinity=sorted(os.sched_getaffinity(0)),
                    loadavg_start=os.getloadavg(), parameters=vars(args).copy(),
                    git_head=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
                    git_status=subprocess.check_output(['git', 'status', '--short'], cwd=ROOT, text=True),
                    timing='pinned worker operations only; excludes setup, snapshot I/O and audits',
                    limits='shared host; no DFS; synthetic TT payload matches production fields; constructed RZ query distribution',
                    counter_scope='CAS retries instrumented only for TT bucket-head publication; excludes allocator/page CAS; RZ CAS retries are not instrumented (raw zero placeholders)')
    metadata['parameters'] = {k: str(v) if isinstance(v, Path) else v for k, v in metadata['parameters'].items()}
    metadata['snapshot_sha256'] = digest(args.snapshot)
    (out / 'lscpu.txt').write_text(subprocess.check_output(['lscpu'], text=True))
    (out / 'cpu_topology.csv').write_text(subprocess.check_output(['lscpu', '-p=CPU,CORE,SOCKET,NODE'], text=True))
    (out / 'memory_start.txt').write_text(Path('/proc/meminfo').read_text())
    source_paths = ['solver/concurrency_bench.cpp', 'solver/append_table.h', 'solver/paged_directory.h',
                    'solver/rzone_pattern.h', 'solver/rzone.h',
                    'solver/rzone.cpp', 'solver/rzone_ntuple.h', 'solver/rzone_ntuple.cpp',
                    'solver/rz_file.cpp', 'solver/game_api.cpp', 'solver/search.h', '2048.cpp',
                    'solver/tools/run_concurrency_stress.py', 'makefile']
    metadata['source_sha256'] = {s: digest(ROOT / s) for s in source_paths}
    (out / 'working-tree.patch').write_bytes(subprocess.check_output(['git', 'diff', 'HEAD'], cwd=ROOT))
    for source in source_paths:
        dest = out / 'source' / source
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes((ROOT / source).read_bytes())
    candidates = subprocess.check_output(
        ['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'], cwd=ROOT)
    with tarfile.open(out / 'source.tar.gz', 'w:gz') as archive:
        for name in sorted(set(os.fsdecode(s) for s in candidates.split(b'\0') if s)):
            path = Path(name)
            if path.parts[0] != 'result' and (ROOT / path).is_file() and \
                    (path.suffix in ('.cpp', '.h', '.hpp', '.py') or name == 'makefile'):
                archive.add(ROOT / path, arcname=name)
    metadata['source_archive_sha256'] = digest(out / 'source.tar.gz')
    write_json(out / 'metadata.json', metadata)
    records = []
    started = time.monotonic()
    try:
        if not args.skip_build:
            with (out / 'build.log').open('w') as f:
                subprocess.run(['make', 'solver-concurrency-bench'], cwd=ROOT, stdout=f,
                               stderr=subprocess.STDOUT, check=True)
        binary = out / 'solver_concurrency_bench'
        binary.write_bytes((ROOT / 'bin/solver_concurrency_bench').read_bytes())
        binary.chmod(0o755)
        metadata['binary_sha256'] = digest(binary)
        metadata['status'] = 'RUNNING'
        write_json(out / 'metadata.json', metadata)
        for suite in args.suites:
            command = [str(binary), '--suite', suite, '--snapshot', str(args.snapshot),
                       '--output', str(out / 'proofs'), '--threads', args.threads,
                       '--cpus', ','.join(map(str, cpus)), '--seconds', str(args.seconds),
                       '--repeats', str(args.repeats), '--tt-entries', str(args.tt_entries),
                       '--append-entries', str(args.append_entries), '--lanes', str(args.lanes),
                       '--max-cells', str(args.max_cells)]
            metadata['current_suite'] = suite
            write_json(out / 'metadata.json', metadata)
            print(f'Starting {suite}', flush=True)
            with (out / f'{suite}.stderr.log').open('w') as err, \
                    (out / f'{suite}.jsonl').open('w') as raw:
                process = subprocess.Popen(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=err, text=True)
                try:
                    for line in process.stdout:
                        raw.write(line)
                        raw.flush()
                        record = json.loads(line)
                        records.append(record)
                        summarize(out, records)
                        print(f'{record["workload"]:22s} threads={record["threads"]:2d} '
                              f'repeat={record["repeat"]} rate={record["ops_per_second"]:,.0f}/s PASS', flush=True)
                    code = process.wait()
                except BaseException:
                    process.terminate()
                    process.wait()
                    raise
                if code:
                    raise RuntimeError(f'{suite} exited {code}; see {suite}.stderr.log')
        expected = len(threads) * args.repeats * sum({'tt': 4, 'rz': 3, 'rz-growth': 1}[s] for s in args.suites)
        if len(records) != expected:
            raise RuntimeError(f'incomplete matrix: {len(records)} of {expected} trials')
        metadata['status'] = 'COMPLETE'
        metadata['completed_trials'] = len(records)
    except BaseException as e:
        metadata['status'] = 'FAILED'
        metadata['error'] = repr(e)
        raise
    finally:
        metadata['elapsed_seconds'] = time.monotonic() - started
        metadata['loadavg_end'] = os.getloadavg()
        metadata['finished'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        write_json(out / 'metadata.json', metadata)
    print('Complete:', out / 'summary.csv', flush=True)


if __name__ == '__main__':
    main()
