#!/usr/bin/env python3
"""Run from any directory. No third-party dependencies for measurements."""
import argparse, csv, os, pathlib, random, shutil, subprocess, sys
ROOT = pathlib.Path(__file__).resolve().parents[1]
os.chdir(ROOT)
RAW = ROOT / 'data/raw'
RAW.mkdir(parents=True, exist_ok=True)
BIN = str(ROOT / 'bin/a4')

def choose_cpus():
    allowed = sorted(os.sched_getaffinity(0))
    physical = {}
    for c in allowed:
        try:
            base = pathlib.Path(f'/sys/devices/system/cpu/cpu{c}/topology')
            key = tuple((base / name).read_text().strip() for name in ('physical_package_id', 'core_id'))
        except OSError:
            key = ('unknown', c)
        physical.setdefault(key, c)
    # One exposed logical CPU per reported core. WSL topology may differ from host.
    return sorted(physical.values())

CPUS = choose_cpus()

def command(args, threads):
    return ['taskset', '-c', ','.join(map(str, CPUS[:threads]))] + list(map(str, args))

def run(args, t):
    return subprocess.check_output(command(args, t), text=True).strip()

def envlog():
    with (RAW/'environment.txt').open('w') as f:
        f.write(f'Selected CPU IDs: {CPUS}\nWorker t pinned to selected CPU t. One logical CPU per reported core.\n')
        f.write('Flags: -std=c++20 -pthread -Wall -Wextra -O3 -DNDEBUG; TSan: -O1 -g -fsanitize=thread -fno-omit-frame-pointer\n')
        for cmd in [['date','-Iseconds'],['uname','-a'],['cat','/etc/os-release'],['lscpu'],['lscpu','-e'],['g++','--version'],['python3','--version'],['perf','--version'],['valgrind','--version'],['free','-h']]:
            f.write('\n$ '+' '.join(cmd)+'\n'); f.flush()
            try:
                subprocess.run(cmd,stdout=f,stderr=f,check=False)
            except OSError as e: f.write(str(e)+'\n')
        for p in [pathlib.Path('/sys/devices/system/cpu/smt/active'), pathlib.Path('/proc/sys/kernel/perf_event_paranoid')]+[pathlib.Path(f'/sys/devices/system/cpu/cpu{c}/cpufreq/{name}') for c in CPUS for name in ('scaling_governor','scaling_cur_freq','scaling_min_freq','scaling_max_freq')]:
            try: f.write(f'{p}: {p.read_text().strip()}\n')
            except OSError: f.write(f'{p}: unavailable\n')
        f.write('Frequency/governor not changed by scripts; record host power mode/background load in report.\n')

def validate(quick=False):
    t=len(CPUS); counts=sorted({1,min(2,t),min(4,t),t})
    path=RAW/('validation_quick.csv' if quick else 'validation.csv')
    with path.open('w') as f:
        f.write('strategy,threads,seed,operations_per_thread_per_random_phase,status\n')
        def tests(seeds, operations):
            for seed in seeds:
                for threads in counts:
                    for strategy in ('global','striped'):
                        line=run([BIN,'stress',strategy,threads,operations,seed],threads)
                        f.write(line+'\n');f.flush()
        tests(range(1,3) if quick else range(1,6),2000 if quick else 20000)
        if quick:
            print('Quick stress tests passed; run full validate for submission.'); return
        race_ok=False
        with (RAW/'race_detection.txt').open('w') as log:
            def attempt(cmd):
                log.write('$ '+' '.join(cmd)+'\n');log.flush()
                try:
                    r=subprocess.run(cmd,stdout=log,stderr=log,timeout=240)
                    log.write(f'Exit code: {r.returncode}\n');log.flush();return r.returncode
                except (OSError,subprocess.TimeoutExpired) as e:
                    log.write(str(e)+'\n');log.flush();return -1
            if attempt(['make','tsan'])==0:
                codes=[attempt(command([str(ROOT/'bin/a4_tsan'),'stress',s,t,3000,77],t)) for s in ('global','striped')]
                race_ok=all(c==0 for c in codes)
                if not race_ok:
                    log.flush(); txt=(RAW/'race_detection.txt').read_text(errors='replace')
                    if 'WARNING: ThreadSanitizer:' in txt:
                        raise RuntimeError('ThreadSanitizer reported a race/deadlock; inspect race_detection.txt')
            if not race_ok and shutil.which('valgrind'):
                # Helgrind can misinterpret C++20 library barriers; stress mode does not use them.
                codes=[attempt(command(['valgrind','--tool=helgrind','--error-exitcode=99',BIN,'stress',s,min(4,t),1000,77],min(4,t))) for s in ('global','striped')]
                if 99 in codes: raise RuntimeError('Helgrind reported possible errors; inspect race_detection.txt')
                race_ok=all(c==0 for c in codes)
            if race_ok: log.write('RESULT: Race detector completed successfully for both strategies in tested stress workload.\n')
            else: log.write('RESULT: Race detector unavailable or unable to complete. Additional stress tests follow in validation.csv; this does not prove absence of races.\n')
        if not race_ok: tests(range(101,121),30000)
    print('Stress tests passed; inspect data/raw/race_detection.txt for race-tool status.')

BENCH_HEADER='strategy,workload,keys,threads,seed,buckets,operations,reads,inserts_or_updates,erases,seconds,ops_per_sec,p95_ns,p99_ns,latency_samples'
FALSE_HEADER='layout,threads,seed,bytes_per_counter,iterations_per_thread,seconds,updates_per_sec'

def sweep(quick=False):
    counts=sorted({1,*[x for x in (2,4,8,16) if x<=len(CPUS)],len(CPUS)})
    sizes=[10000,100000,1000000]
    reps=5; ops=500000; iters=1000000
    if quick: sizes=[10000];counts=sorted({1,min(2,len(CPUS))});reps=1;ops=20000;iters=10000
    jobs=[(s,n,t,w,seed) for seed in range(1,reps+1) for n in sizes for t in counts for w in ('lookup','insert','erase','mixed') for s in ('global','striped')]
    jobs += [(s,100000 if not quick else 10000,t,'hot',seed) for seed in range(1,reps+1) for t in counts for s in ('global','striped')]
    random.Random(4320).shuffle(jobs)
    suffix='_quick' if quick else ''
    with (RAW/f'bench{suffix}.csv').open('w') as f:
        f.write(BENCH_HEADER+'\n')
        for i,(s,n,t,w,seed) in enumerate(jobs,1):
            f.write(run([BIN,'bench',s,n,t,w,ops,seed],t)+'\n');f.flush()
            if i%20==0 or i==len(jobs):print(f'Hash table: {i}/{len(jobs)}',flush=True)
    jobs=[(s,t,seed) for t in counts for seed in range(1,reps+1) for s in ('packed','padded')]
    random.Random(6320).shuffle(jobs)
    with (RAW/f'false_sharing{suffix}.csv').open('w') as f:
        f.write(FALSE_HEADER+'\n')
        for s,t,seed in jobs:
            f.write(run([BIN,'false',s,t,iters,seed],t)+'\n');f.flush()
    print('False sharing complete.')

def counters():
    out=RAW/'perf';out.mkdir(exist_ok=True)
    status=out/'status.txt'
    if not shutil.which('perf'):
        status.write_text('perf not installed or unavailable in PATH. No counters measured.\n'); print(status.read_text());return
    listing=subprocess.run(['perf','list'],capture_output=True,text=True)
    (out/'events.txt').write_text(listing.stdout+listing.stderr)
    events=['cycles','instructions','cache-references','cache-misses','LLC-loads','LLC-load-misses']
    # Architecture-specific event only when listed. Generic cache misses are not direct coherence counts.
    if 'mem_load_l3_hit_retired.xsnp_hitm' in listing.stdout.lower():events.append('mem_load_l3_hit_retired.xsnp_hitm')
    tmax=len(CPUS)
    with status.open('w') as f:
        f.write('perf stat counts entire process (setup, workers, cleanup); separate from timed CSVs. Do not treat as exact kernel-only counts. Unsupported/permission-denied events are not zero.\n')
        for s in ('global','striped'):
            for w in ('mixed','hot'):
                for t in sorted({1,tmax}):
                    for rep in range(1,4):
                        tag=f'{s}_{w}_{t}_{rep}'
                        cmd=command(['perf','stat','-x',';','--no-big-num','-e',','.join(events),'--',BIN,'bench',s,100000,t,w,2000000,rep],t)
                        r=subprocess.run(cmd,capture_output=True,text=True)
                        (out/f'{tag}.txt').write_text(r.stderr)
                        (out/f'{tag}.csv').write_text(BENCH_HEADER+'\n'+r.stdout if r.returncode==0 else r.stdout)
                        f.write(f'{tag}: exit {r.returncode}\n');f.flush()
                        if r.returncode!=0 and ('permission' in r.stderr.lower() or 'not supported' in r.stderr.lower() or 'not found' in r.stderr.lower()):
                            f.write('Stopped: platform/permission failure. See raw error.\n'); print('perf unavailable; see data/raw/perf/status.txt');return
    print('Counter runs complete; inspect raw perf results for unsupported events.')

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('stage',choices=['env','validate','bench','perf','all']);p.add_argument('--quick',action='store_true');a=p.parse_args()
    subprocess.run(['make'],check=True)
    print('Selected CPUs:',CPUS,flush=True)
    if a.stage in ('env','all'): envlog()
    if a.stage in ('validate','all'): validate(a.quick)
    if a.stage in ('bench','all'): sweep(a.quick)
    if a.stage in ('perf','all') and not a.quick: counters()
