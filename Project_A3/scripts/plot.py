#!/usr/bin/env python3
"""Create processed CSV summaries and plots; no data are invented."""
import argparse
from pathlib import Path
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import pandas as pd

p=argparse.ArgumentParser()
p.add_argument('--raw', default='data/raw')
p.add_argument('--processed', default='data/processed')
p.add_argument('--plots', default='plots')
a=p.parse_args(); raw=Path(a.raw); out=Path(a.processed); plots=Path(a.plots)
out.mkdir(parents=True,exist_ok=True); plots.mkdir(parents=True,exist_ok=True)
acc=pd.read_csv(raw/'accuracy.csv'); look=pd.read_csv(raw/'lookup.csv'); dyn=pd.read_csv(raw/'dynamic.csv'); build=pd.read_csv(raw/'build.csv'); clock=pd.read_csv(raw/'clock.csv')
if acc.empty or look.empty or dyn.empty or build.empty: raise SystemExit('Incomplete data: run all benchmarks first.')
if (acc.false_negatives!=0).any() or (dyn.remaining_false_negatives!=0).any() or (build.insert_failures!=0).any(): raise SystemExit('Correctness failure: investigate before plotting.')
# Verify all runs and experiment cells are present before using the data.
reps=sorted(acc.rep.unique()); sizes=sorted(acc.n.unique()); base=['n','filter','sweep','target_fpr','width']
if len(sizes)!=3 or any(len(g)!=len(reps) for _,g in acc.groupby(base)) or len(acc)!=len(reps)*33 or len(look)!=len(acc)*3 or len(build)!=len(acc) or len(dyn)!=len(reps)*18 or len(clock)!=len(reps): raise SystemExit('Incomplete or duplicate experiment cells.')
if any(set(g.negative_pct)!={0,50,90} or len(g)!=3 for _,g in look.groupby(['rep']+base)): raise SystemExit('Missing/duplicate lookup workload.')

def summarize(df, keys):
    cols=[c for c in df.select_dtypes('number') if c not in keys+['rep']]
    r=df.groupby(keys)[cols].agg(['mean','std']).reset_index()
    r.columns=['_'.join(str(x) for x in c if x!='') if isinstance(c,tuple) else c for c in r.columns]
    # std is undefined for one trial; leave it missing in CSV rather than pretending it is zero.
    return r
A=summarize(acc,base); L=summarize(look,base+['negative_pct']); D=summarize(dyn,['width','target_load']); B=summarize(build,base); C=clock.agg(['mean','std'])
for name,df in [('accuracy',A),('lookup',L),('dynamic',D),('build',B),('clock',C)]: df.to_csv(out/f'{name}_summary.csv',index=(name=='clock'))

def new(): plt.figure(figsize=(8.5,5.2))
def finish(name,x,y,title):
    plt.xlabel(x); plt.ylabel(y); plt.title(title); plt.grid(True,alpha=.25); plt.legend(); plt.tight_layout(); plt.savefig(plots/f'{name}.png',dpi=170); plt.close()
def series(g,x,y,label, scale_x=1,scale_y=1,errors=True):
    g=g.sort_values(x); sd=y.replace('_mean','_std'); err=g[sd].fillna(0)*scale_y if errors and sd in g else None
    plt.errorbar(g[x]*scale_x,g[y]*scale_y,yerr=err,marker='o',capsize=3,label=label)
T=A[A.sweep=='target']; TL=L[L.sweep=='target']; TB=B[B.sweep=='target']; nominal=0.01; mid=sizes[1]
for n in sizes:
    new()
    for f,g in T[T.n==n].groupby('filter'): series(g,'bpe_mean','fpr_mean',f,scale_y=100)
    plt.yscale('symlog',linthresh=.0001); finish(f'space_accuracy_{n}','Allocated bits per stored key','Achieved false positives (%)',f'Space vs. accuracy ({n:,} keys)')
# Full target grid in CSV; display all three nominal targets for each lookup metric at middle size.
for metric,label in [('mops','Lookup throughput (million queries/s)'),('p95_ns','p95 lookup latency (ns)'),('p99_ns','p99 lookup latency (ns)')]:
    for target in [.05,.01,.001]:
        new()
        for f,g in TL[(TL.n==mid)&(TL.target_fpr==target)].groupby('filter'): series(g,'negative_pct',metric+'_mean',f)
        plt.xticks([0,50,90]);finish(f'{metric}_negative_{target:g}','Negative lookups (%)',label,f'{label} | {mid:,} keys, nominal FPR {target*100:g}%')
    new()
    for f,g in TL[(TL.target_fpr==nominal)&(TL.negative_pct==90)].groupby('filter'): series(g,'n',metric+'_mean',f,scale_x=1/1e6)
    finish(f'{metric}_size','Stored keys (millions)',label,'Size sweep | 90% negative, nominal FPR 1%')
W=A[A.sweep=='width']; new()
for f,g in W.groupby('filter'): series(g,'width','fpr_mean',f,scale_y=100)
plt.xticks([8,12,16]);plt.yscale('symlog',linthresh=.0001);finish('width_fpr','Fingerprint width (bits)','Achieved false positives (%)',f'Fingerprint width ({sizes[0]:,} keys)')
new()
for f,g in W.groupby('filter'): series(g,'width','bpe_mean',f)
plt.xticks([8,12,16]);finish('width_bpe','Fingerprint width (bits)','Allocated bits per entry','Space cost of wider fingerprints')
# Group by requested occupancy but x coordinate is achieved occupancy, not desired occupancy.
for metric,label,x in [('insert_mops','Insertion attempts (million/s)','start_load_mean'),('insert_success_mops','Successful insertions (million/s)','start_load_mean'),('delete_mops','Deletions (million/s)','delete_start_load_mean'),('failure_rate','Insertion failures (%)','start_load_mean'),('insert_evictions','Evictions per attempted insertion','start_load_mean')]:
    new()
    for w,g in D.groupby('width'):
        g=g.copy(); y=metric+'_mean'; factor=100 if metric=='failure_rate' else 1
        if metric=='insert_evictions':
            g[y]=g[y]/g.insert_attempts_mean;g[metric+'_std']=g[metric+'_std']/g.insert_attempts_mean
        series(g,x,y,f'{w}-bit',scale_x=100,scale_y=factor)
    finish(f'dynamic_{metric}','Actual starting load (%)',label,'Cuckoo filter: occupancy stress test')
new()
for f,g in TB[TB.target_fpr==nominal].groupby('filter'): series(g,'n','mkeys_per_sec_mean',f,scale_x=1/1e6)
finish('build_size','Stored keys (millions)','Build rate (million keys/s)','Construction cost | nominal FPR 1%')
print(f'Created {len(list(plots.glob("*.png")))} plots and processed CSVs. Repetitions: {len(reps)}')
