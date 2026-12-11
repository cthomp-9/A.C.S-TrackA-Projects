#!/usr/bin/env python3
import argparse,csv,math,pathlib,statistics,collections
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
ROOT=pathlib.Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser();p.add_argument('--quick',action='store_true');p.add_argument('--ghz',type=float,default=2.5,help='assumed effective clock for peak upper estimate; document this');p.add_argument('--flops-per-cycle',type=float,default=32,help='optimistic FP32 FLOPs/cycle per worker (two 256-bit FMAs)');p.add_argument('--l1-kib',type=float,default=48);p.add_argument('--l2-kib',type=float,default=1280);p.add_argument('--l3-mib',type=float,default=20);a=p.parse_args()
raw=ROOT/'data'/('smoke' if a.quick else 'raw'); processed=ROOT/'data'/('smoke_processed' if a.quick else 'processed');fig=ROOT/('smoke_figures' if a.quick else 'figures');processed.mkdir(exist_ok=True);fig.mkdir(exist_ok=True)
if min(a.ghz,a.flops_per_cycle,a.l1_kib,a.l2_kib,a.l3_mib)<=0:p.error('positive model parameters required')
def read(name):
    with (raw/(name+'.csv')).open() as f:return list(csv.DictReader(f))
def write(name,rows):
    if not rows:return
    with (processed/name).open('w',newline='') as f:w=csv.DictWriter(f,fieldnames=list(rows[0]));w.writeheader();w.writerows(rows)
keys=['m','k','n','target_density','density','nnz','pattern','algorithm','mode','threads','layout','tile']
ints={'m','k','n','nnz','threads','tile'}
def summarize(name):
    groups=collections.defaultdict(list)
    for r in read(name):groups[tuple(r[k] for k in keys)].append(r)
    out=[]
    for key,rs in groups.items():
        r={k:int(v) if k in ints else float(v) if k in ['density','target_density'] else v for k,v in zip(keys,key)}
        times=[float(x['seconds']) for x in rs]; m,k,n=r['m'],r['k'],r['n'];nnz=r['nnz'];sparse=r['algorithm']=='csr'; flops=2*(nnz if sparse else m*k)*n
        # Footprint-based traffic proxy: stored A, full B, and one output write.
        # Does not count write allocation, rereads, C reloads, or unused B rows.
        abytes=8*nnz+4*(m+1) if sparse else 4*m*k; ws=abytes+4*k*n+4*m*n
        t=statistics.median(times);r.update(repetitions=len(rs),seconds=t,min_seconds=min(times),max_seconds=max(times),cv_percent=100*statistics.stdev(times)/statistics.mean(times) if len(times)>1 else 0,conversion_seconds=statistics.median(float(x['conversion_seconds']) for x in rs),max_abs_error=max(float(x['max_abs_error']) for x in rs),flops=flops,working_set_bytes=ws,ai_model=flops/ws,gflops=flops/t/1e9)
        out.append(r)
    write(name+'_summary.csv',out);return out
D={k:summarize(k) for k in ['scaling','density','size','layout']}
bwg=collections.defaultdict(list)
for r in read('bandwidth'):bwg[int(r['threads'])].append(float(r['gbps']))
bw={t:statistics.median(v) for t,v in bwg.items()};write('bandwidth_summary.csv',[dict(threads=t,median_gbps=bw[t],min_gbps=min(bwg[t]),max_gbps=max(bwg[t]),peak_model_gflops=t*a.ghz*a.flops_per_cycle) for t in sorted(bw)])
def shape(r):return (r['m'],r['k'],r['n'])
def select(rows,**kw):return [r for r in rows if all(r[k]==v for k,v in kw.items())]
def save(name):plt.tight_layout();plt.savefig(fig/(name+'.png'),dpi=170,bbox_inches='tight');plt.close()
def line(rows,x,y,label,**kw):
    rs=sorted(rows,key=lambda r:r[x]);plt.plot([r[x] for r in rs],[r[y] for r in rs],marker='o',label=label,**kw)
def title(s):return ' × '.join(map(str,s))
# 1: report scalar and SIMD baselines plus all speedup types.
scaling=[]
for s in sorted({shape(r) for r in D['scaling']}):
    rows=[r for r in D['scaling'] if shape(r)==s];plt.figure(figsize=(8,5))
    for alg in ['dense','csr']:
        base=select(rows,algorithm=alg,mode='scalar',threads=1)[0]['seconds']
        simd_base=select(rows,algorithm=alg,mode='simd',threads=1)[0]['seconds']
        for r in select(rows,algorithm=alg):
            r2=dict(r);r2.update(speedup=base/r['seconds'],thread_speedup=(base if r['mode']=='scalar' else simd_base)/r['seconds'],simd_speedup_same_threads=select(rows,algorithm=alg,mode='scalar',threads=r['threads'])[0]['seconds']/r['seconds']);scaling.append(r2)
        for mode in ['scalar','simd']:line([r for r in scaling if shape(r)==s and r['algorithm']==alg and r['mode']==mode],'threads','speedup',alg+' '+mode)
    plt.xlabel('Threads');plt.ylabel('Speedup vs. same kernel scalar 1T');plt.title('SIMD and thread scaling — '+title(s));plt.grid(alpha=.25);plt.legend();save('01_scaling_'+'_'.join(map(str,s)))
write('speedup.csv',scaling)
# 2: paired density runtime and crossover for each structure/shape/thread count.
cross=[];amort=[]
for s,pat,t in sorted({(shape(r),r['pattern'],r['threads']) for r in D['density']}):
    rows=[r for r in D['density'] if shape(r)==s and r['pattern']==pat and r['threads']==t];ds=sorted(select(rows,algorithm='dense'),key=lambda r:r['density']);ss=sorted(select(rows,algorithm='csr'),key=lambda r:r['density']);plt.figure(figsize=(8,5));line(ds,'density','seconds','Dense');line(ss,'density','seconds','CSR');pairs=[]
    for d,q in zip(ds,ss):
        assert d['density']==q['density'];delta=d['seconds']-q['seconds'];x=d['density'];pairs.append((x,delta));n=math.floor(q['conversion_seconds']/delta)+1 if delta>0 else None
        amort.append(dict(m=s[0],k=s[1],n=s[2],pattern=pat,threads=t,density=x,dense_seconds=d['seconds'],csr_seconds=q['seconds'],conversion_seconds=q['conversion_seconds'],one_use_csr_seconds=q['seconds']+q['conversion_seconds'],csr_speedup=d['seconds']/q['seconds'],minimum_reuses=n if n is not None else 'never'))
    found=[]
    for (x0,y0),(x1,y1) in zip(pairs,pairs[1:]):
        if y0==0:found.append((x0,x0,x0))
        elif y0*y1<0:found.append((x0,x1,x0+(x1-x0)*(-y0)/(y1-y0)))
    if pairs[-1][1]==0:found.append((pairs[-1][0],pairs[-1][0],pairs[-1][0]))
    for lo,hi,x in found:plt.axvline(x,ls='--',alpha=.5,color='gray');cross.append(dict(m=s[0],k=s[1],n=s[2],pattern=pat,threads=t,lower_density=lo,upper_density=hi,estimated_density=x,status='interpolated' if lo!=hi else 'measured tie'))
    if not found:cross.append(dict(m=s[0],k=s[1],n=s[2],pattern=pat,threads=t,lower_density='',upper_density='',estimated_density='',status='no crossover in sampled range; '+('CSR faster throughout' if pairs[0][1]>0 else 'dense faster throughout')))
    plt.xscale('log');plt.yscale('log');plt.xlabel('Actual density (fraction nonzero)');plt.ylabel('Median seconds');plt.title(f'Density break-even — {title(s)}, {pat}, {t}T');plt.legend();plt.grid(alpha=.25);save('02_density_'+'_'.join(map(str,s))+f'_{pat}_{t}T')
write('crossovers.csv',cross);write('conversion_amortization.csv',amort)
# 3: cache working set and achieved performance, single thread for cache capacities.
for t in sorted({r['threads'] for r in D['size']}):
    plt.figure(figsize=(8,5))
    for alg in ['dense','csr']:
        for d in [.05,.5]:line(select(D['size'],algorithm=alg,target_density=d,threads=t),'working_set_bytes','gflops',f'{alg}, {d:.0%} density')
    if t==1:
        for size,label in [(a.l1_kib*1024,'L1D'),(a.l2_kib*1024,'L2'),(a.l3_mib*1024**2,'L3')]:plt.axvline(size,ls='--',alpha=.5,label=label)
    plt.xscale('log');plt.yscale('log');plt.xlabel('Modeled working set (bytes)');plt.ylabel('Executed GFLOP/s');plt.title(f'Working-set transitions — {t}T');plt.grid(alpha=.25);plt.legend(fontsize=8);save(f'03_working_set_{t}T')
# 4: layout and tile comparisons, with SIMD/scalar and one/max threads.
layout=[]
for s in sorted({shape(r) for r in D['layout']}):
    for t in sorted({r['threads'] for r in D['layout']}):
        rows=[r for r in D['layout'] if shape(r)==s and r['threads']==t];plt.figure(figsize=(9,5));labels=['row/16','row/64','row/256','col/64'];x=list(range(len(labels)))
        for i,(alg,mode) in enumerate([(a,v) for a in ['dense','csr'] for v in ['scalar','simd']]):
            base=select(rows,algorithm=alg,mode=mode,layout='row',tile=64)[0]['seconds'];vals=[]
            for lab in labels:
                l,w=lab.split('/');r=select(rows,algorithm=alg,mode=mode,layout=l,tile=int(w))[0];ratio=r['seconds']/base;vals.append(ratio);layout.append(dict(r,runtime_ratio_vs_row64=ratio))
            plt.bar([j+(i-1.5)*.19 for j in x],vals,width=.18,label=alg+' '+mode)
        plt.xticks(x,labels);plt.yscale('log');plt.axhline(1,color='gray',ls='--');plt.ylabel('Runtime / row-major tile 64');plt.title(f'Layout and tiling — {title(s)}, {t}T');plt.legend();save('04_layout_'+'_'.join(map(str,s))+f'_{t}T')
write('layout_ratios.csv',layout)
# 5: roofline model. Footprint-based AI is a reference, not actual traffic or counters.
roof=[]
for t in sorted({r['threads'] for r in D['size']}):
    peak=t*a.ghz*a.flops_per_cycle;band=bw[t];rows=select(D['size'],threads=t);positive=[r['ai_model'] for r in rows if r['ai_model']>0];lo=min(min(positive)/2,peak/band/2);hi=max(max(positive)*2,peak/band*2);xs=[10**(math.log10(lo)+i*(math.log10(hi)-math.log10(lo))/199) for i in range(200)];plt.figure(figsize=(8,5));plt.plot(xs,[min(peak,band*x) for x in xs],color='black',label=f'Modeled DRAM roof ({band:.1f} GB/s; {peak:.0f} GFLOP/s)');
    for alg in ['dense','csr']:
        rs=select(rows,algorithm=alg);plt.scatter([r['ai_model'] for r in rs],[r['gflops'] for r in rs],label=alg,alpha=.75)
    for r in rows:
        bound=min(peak,band*r['ai_model']);roof.append(dict(r,bandwidth_gbps=band,peak_model_gflops=peak,roof_model_gflops=bound,roof_fraction=r['gflops']/bound if bound else 0))
    plt.xscale('log');plt.yscale('log');plt.xlabel('Modeled arithmetic intensity (FLOP/byte)');plt.ylabel('Executed GFLOP/s');plt.title(f'Roofline interpretation — {t}T');plt.grid(alpha=.25);plt.legend(fontsize=8);save(f'05_roofline_{t}T')
write('roofline.csv',roof)
# 6: conversion overhead, one use vs repeated use.
for s,pat,t in sorted({((r['m'],r['k'],r['n']),r['pattern'],r['threads']) for r in amort}):
    rows=[r for r in amort if (r['m'],r['k'],r['n'])==s and r['pattern']==pat and r['threads']==t];plt.figure(figsize=(8,5))
    for key,label in [('dense_seconds','Dense'),('csr_seconds','CSR, kernel only'),('one_use_csr_seconds','CSR, including conversion')]:line(rows,'density',key,label)
    plt.xscale('log');plt.yscale('log');plt.xlabel('Actual density');plt.ylabel('Seconds');plt.title(f'Conversion cost — {title(s)}, {pat}, {t}T');plt.legend();plt.grid(alpha=.25);save('06_conversion_'+'_'.join(map(str,s))+f'_{pat}_{t}T')
(processed/'model_assumptions.txt').write_text(f'Frequency assumption: {a.ghz} GHz; assumed per-worker throughput {a.flops_per_cycle} FP32 FLOP/cycle.\nCache markers: L1D {a.l1_kib} KiB, L2 {a.l2_kib} KiB, L3 {a.l3_mib} MiB.\nTraffic model counts A representation + full B + one C write, not actual DRAM traffic; sparse kernels may not touch all B rows, and cache-resident points may exceed DRAM line.\nBandwidth = median logical STREAM-like triad rate; write allocate not counted.\n')
print('Saved plots:',len(list(fig.glob('*.png'))),'and processed CSVs in',processed.relative_to(ROOT))
