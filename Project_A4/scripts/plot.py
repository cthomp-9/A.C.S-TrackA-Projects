#!/usr/bin/env python3
"""Median of repetitions; percentile summaries are median per-run percentiles."""
import argparse, csv, pathlib, statistics, collections
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
ROOT=pathlib.Path(__file__).resolve().parents[1]
RAW=ROOT/'data/raw'; PRO=ROOT/'data/processed'; PLOTS=ROOT/'plots'
p=argparse.ArgumentParser();p.add_argument('--quick',action='store_true');args=p.parse_args()
suffix='_quick' if args.quick else ''
if args.quick: PRO=PRO/'quick';PLOTS=PLOTS/'quick'
PRO.mkdir(parents=True,exist_ok=True);PLOTS.mkdir(parents=True,exist_ok=True)
def read(path):
    with path.open() as f:return list(csv.DictReader(f))
def write(path, rows):
    if not rows:return
    with path.open('w',newline='') as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]));w.writeheader();w.writerows(rows)
def group(rows,fields):
    result=collections.defaultdict(list)
    for r in rows:result[tuple(r[k] for k in fields)].append(r)
    return result
def med(rows,k):return statistics.median(float(r[k]) for r in rows)
def summary(rows,fields,metrics):
    out=[]
    for keys,rs in group(rows,fields).items():
        r=dict(zip(fields,keys));r['repetitions']=len(rs)
        for k in metrics:r[k]=med(rs,k);r[k+'_min']=min(float(x[k]) for x in rs);r[k+'_max']=max(float(x[k]) for x in rs)
        out.append(r)
    return out
b=summary(read(RAW/f'bench{suffix}.csv'),['strategy','workload','keys','threads'],['ops_per_sec','p95_ns','p99_ns','seconds'])
for r in b:
    r['keys']=int(r['keys']);r['threads']=int(r['threads'])
base={(r['strategy'],r['workload'],r['keys']):r['ops_per_sec'] for r in b if r['threads']==1}
for r in b:
    r['speedup']=r['ops_per_sec']/base[r['strategy'],r['workload'],r['keys']]
    t=r['threads'];s=r['speedup'];r['effective_serial_fraction']=(1/s-1/t)/(1-1/t) if t>1 else ''
write(PRO/'bench_summary.csv',b)
f=summary(read(RAW/f'false_sharing{suffix}.csv'),['layout','threads','bytes_per_counter'],['updates_per_sec','seconds'])
for r in f:r['threads']=int(r['threads'])
write(PRO/'false_sharing_summary.csv',f)
def save(name):
    plt.tight_layout();plt.savefig(PLOTS/name,dpi=160);plt.close()
def lines(ax,rows,metric,groupkey='strategy',scale=1):
    for label,rs in sorted(group(rows,[groupkey]).items()):
        rs=sorted(rs,key=lambda r:r['threads']); x=[r['threads'] for r in rs];y=[r[metric]/scale for r in rs]
        ax.plot(x,y,'o-',label=label[0]);ax.set_xticks(sorted({r['threads'] for r in rows}))
        if metric+'_min' in rs[0]:ax.fill_between(x,[r[metric+'_min']/scale for r in rs],[r[metric+'_max']/scale for r in rs],alpha=.12)
    ax.set_xlabel('Threads');ax.grid(alpha=.25);ax.legend()
workloads=['lookup','insert','erase','mixed']; sizes=sorted({r['keys'] for r in b});tmax=max(r['threads'] for r in b)
for n in sizes:
    for metric,scale,label in [('ops_per_sec',1e6,'Throughput (Mops/s)'),('speedup',1,'Speedup vs own 1-thread'),('p95_ns',1000,'p95 latency (µs)'),('p99_ns',1000,'p99 latency (µs)')]:
        fig,axs=plt.subplots(2,2,figsize=(9,6));fig.suptitle(f'{label} — {n:,} keys')
        for w,ax in zip(workloads,axs.flat):
            rs=[r for r in b if r['keys']==n and r['workload']==w];lines(ax,rs,metric,scale=scale);ax.set_title(w);ax.set_ylabel(label)
            if metric=='speedup':
                x=sorted({r['threads'] for r in rs});ax.plot(x,x,'--',color='gray',label='ideal');ax.legend()
        save(f'{metric}_{n}.png')
plt.figure(figsize=(9,5))
for w in workloads:
    for s in ('global','striped'):
        rs=sorted([r for r in b if r['workload']==w and r['threads']==tmax and r['strategy']==s],key=lambda r:r['keys']);plt.plot([r['keys'] for r in rs],[r['ops_per_sec']/1e6 for r in rs],marker='o',linestyle='-' if s=='striped' else '--',label=f'{w} / {s}')
plt.xscale('log');plt.xlabel('Dataset keys');plt.ylabel('Throughput (Mops/s)');plt.title(f'Dataset scaling at {tmax} threads');plt.grid(alpha=.25);plt.legend(ncol=2,fontsize=8);save('dataset_scaling.png')
plt.figure(figsize=(8,5));hn=next(r['keys'] for r in b if r['workload']=='hot')
for w in ('mixed','hot'):
    for s in ('global','striped'):
        rs=sorted([r for r in b if r['keys']==hn and r['workload']==w and r['strategy']==s],key=lambda r:r['threads']);plt.plot([r['threads'] for r in rs],[r['ops_per_sec']/1e6 for r in rs],'o-',label=f'{s} / {w}')
plt.xticks(sorted({r['threads'] for r in b}));plt.xlabel('Threads');plt.ylabel('Throughput (Mops/s)');plt.title('Uniform mixed workload vs single hot key');plt.legend();plt.grid(alpha=.25);save('hot_key.png')
fig,ax=plt.subplots(figsize=(7,4));lines(ax,f,'updates_per_sec','layout',1e6);ax.set_ylabel('Atomic increments (millions/s)');ax.set_title('False sharing: packed vs padded per-thread counters');save('false_sharing.png')
# Extract numeric perf counts, preserving unavailable rows and raw logs.
perf=[]
if not args.quick:
    for path in sorted((RAW/'perf').glob('*.txt')):
        if path.name in ('status.txt','events.txt'):continue
        s,w,t,rep=path.stem.split('_')
        for line in path.read_text().splitlines():
            cols=line.split(';')
            if len(cols)<3:continue
            try: value=float(cols[0]);status='measured'
            except ValueError:value='';status=cols[0]
            perf.append(dict(strategy=s,workload=w,threads=t,repetition=rep,event=cols[2],count=value,status=status,running_percent=cols[4] if len(cols)>4 else ''))
write(PRO/'perf_counts.csv',perf)
# Separate process-level counters, normalized by the number of timed operations.
perf_summary=[]
for (s,w,t,event),rs in group([r for r in perf if r['status']=='measured'],['strategy','workload','threads','event']).items():
    vals=[]
    for r in rs:
        runpath=RAW/'perf'/f"{s}_{w}_{t}_{r['repetition']}.csv"
        try:
            op=int(read(runpath)[0]['operations']); vals.append(float(r['count'])/op)
        except (OSError,IndexError,KeyError,ValueError):continue
    if vals:perf_summary.append(dict(strategy=s,workload=w,threads=int(t),event=event,repetitions=len(vals),count_per_timed_op=statistics.median(vals)))
write(PRO/'perf_summary.csv',perf_summary)
for event in ('cycles','LLC-load-misses','cache-misses','mem_load_l3_hit_retired.xsnp_hitm'):
    rs=[r for r in perf_summary if r['event']==event]
    if not rs:continue
    fig,axs=plt.subplots(1,2,figsize=(9,4))
    for w,ax in zip(('mixed','hot'),axs):
        subset=[r for r in rs if r['workload']==w]
        if subset:lines(ax,subset,'count_per_timed_op')
        ax.set_title(w);ax.set_ylabel(f'{event} / timed op')
    fig.suptitle('Whole-process perf counts (includes setup/cleanup)')
    save('perf_'+event.replace('.','_')+'.png')
print(f'Plots: {PLOTS}; summaries: {PRO}')
