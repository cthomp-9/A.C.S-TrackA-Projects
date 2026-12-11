#!/usr/bin/env python3
import argparse, csv, os, random, subprocess, pathlib, statistics, shlex
ROOT=pathlib.Path(__file__).resolve().parents[1]; os.chdir(ROOT)
RAW=ROOT/'data/raw'; RAW.mkdir(parents=True,exist_ok=True)
HEADER='rep,m,k,n,target_density,density,nnz,pattern,algorithm,mode,threads,layout,tile,seconds,conversion_seconds,max_abs_error'.split(',')
parser=argparse.ArgumentParser(); parser.add_argument('experiment',choices=['scaling','density','size','layout','bandwidth','all']); parser.add_argument('--reps',type=int,default=5); parser.add_argument('--max-threads',type=int); parser.add_argument('--cpus',help='comma-separated Linux CPU IDs, one per distinct physical core if known'); parser.add_argument('--quick',action='store_true',help='smoke test only, not report data'); args=parser.parse_args()
allowed=os.sched_getaffinity(0); cores={}
for line in subprocess.check_output(['lscpu','-p=CPU,CORE,SOCKET'],text=True).splitlines():
    if line.startswith('#'):continue
    cpu,core,socket=map(int,line.split(','));
    if cpu in allowed:cores.setdefault((socket,core),cpu)
cpus=[int(c) for c in args.cpus.split(',')] if args.cpus else sorted(cores.values())
if not cpus or len(set(cpus))!=len(cpus) or not set(cpus)<=allowed:parser.error('invalid CPU selection')
max_t=args.max_threads or min(len(cpus),10)
if not 1<=max_t<=len(cpus) or args.reps<1:parser.error('invalid max threads or repetitions')
cpus=cpus[:max_t]; threads=sorted({t for t in [1,2,4,8,max_t] if t<=max_t})
if args.quick:threads=sorted({1,min(2,max_t)}); max_t=threads[-1]; cpus=cpus[:max_t]
env=os.environ.copy();env.update(OMP_DYNAMIC='FALSE',OMP_PROC_BIND='close',OMP_PLACES=','.join('{'+str(c)+'}' for c in cpus),OMP_NUM_THREADS=str(max_t))
# Pin each process to the selected CPU set. OpenMP then assigns workers in list order.
base=['taskset','-c',','.join(map(str,cpus)),str(ROOT/'build/benchmark')]
if not (ROOT/'build/benchmark').exists():parser.error('run bash scripts/build.sh first')
if args.quick: RAW=ROOT/'data/smoke'; RAW.mkdir(exist_ok=True)
print('Selected CPU IDs:',cpus,'thread counts:',threads,flush=True)
settings=f'CPU IDs: {cpus}\nThread counts: {threads}\nRepetitions: {args.reps}\nOMP_PLACES={env["OMP_PLACES"]}\nOMP_PROC_BIND=close\nSeed=42; configuration shuffle seed=2026\nTopology from lscpu may be virtualized; inspect system_info.txt.\n'
# Do not silently mix experiments from different configurations.
settings_file=RAW/'run_settings.txt'
if settings_file.exists() and settings_file.read_text()!=settings:parser.error('settings differ from existing results; archive or remove old experiment CSVs and run_settings.txt first')
settings_file.write_text(settings)
def case(shape,d,pat,alg,mode,t,layout='row',tile=64):return (*shape,d,pat,alg,mode,t,layout,tile,args.reps)
def cases(kind):
    square=(512,512,512) if not args.quick else (48,48,48)
    rect=(512,1024,128) if not args.quick else (31,65,19)
    if kind=='scaling':
        return [case(s,.1,'random',a,v,t) for s in [square,rect] for a in ['dense','csr'] for v in ['scalar','simd'] for t in threads]
    if kind=='density':
        ds=[.001,.005,.01,.02,.05,.1,.2,.3,.4,.5,.75,1.] if not args.quick else [.001,.1,.5,1.]
        return [case(s,d,p,a,'simd',t) for s in [square,rect] for p in ['random','band'] for d in ds for t in sorted({1,max_t}) for a in ['dense','csr']]
    if kind=='size':
        sizes=[32,64,128,256,512,768,1024,1536,2048] if not args.quick else [16,32,64]
        return [case((s,s,s),d,'random',a,'simd',t) for s in sizes for d in [.05,.5] for t in sorted({1,max_t}) for a in ['dense','csr']]
    if kind=='layout':
        return [case(s,.1,'random',a,v,t,l,w) for s in [square,rect] for a in ['dense','csr'] for v in ['scalar','simd'] for t in sorted({1,max_t}) for l,w in [('row',16),('row',64),('row',256),('col',64)]]
def run(kind):
    path=RAW/(kind+'.csv'); tmp=path.with_suffix('.tmp'); print('\n'+kind,flush=True)
    with tmp.open('w',newline='') as f:
        w=csv.writer(f); w.writerow(['threads','rep','seconds','gbps'] if kind=='bandwidth' else HEADER)
        jobs=[(t,args.reps) for t in threads] if kind=='bandwidth' else cases(kind)
        random.Random(2026).shuffle(jobs)
        for i,job in enumerate(jobs,1):
            command=base+(['bandwidth'] if kind=='bandwidth' else ['bench'])+list(map(str,job))
            result=subprocess.run(command,env=env,text=True,capture_output=True)
            if result.returncode:raise RuntimeError(shlex.join(command)+'\n'+result.stderr)
            rows=list(csv.reader(result.stdout.splitlines())); expected=4 if kind=='bandwidth' else len(HEADER)
            if len(rows)!=args.reps or any(len(row)!=expected for row in rows):raise RuntimeError('unexpected benchmark output')
            w.writerows(rows); f.flush()
            if i==1 or i%10==0 or i==len(jobs):print(f'  {i}/{len(jobs)} configurations',flush=True)
    tmp.replace(path);print('Saved',path.relative_to(ROOT),flush=True)
for exp in (['scaling','density','size','layout','bandwidth'] if args.experiment=='all' else [args.experiment]):run(exp)
