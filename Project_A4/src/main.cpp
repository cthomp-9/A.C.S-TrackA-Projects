#include "hash_table.hpp"
#include <atomic>
#include <barrier>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <thread>
#include <sched.h>
#include <pthread.h>
using Clock=std::chrono::steady_clock;
using namespace std;
static vector<int> cpus;
static void get_cpus(){cpu_set_t s; CPU_ZERO(&s); if(sched_getaffinity(0,sizeof(s),&s)) throw runtime_error("sched_getaffinity failed"); for(int i=0;i<CPU_SETSIZE;++i) if(CPU_ISSET(i,&s)) cpus.push_back(i);}
static void pin(size_t t){cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpus.at(t%cpus.size()),&s); if(pthread_setaffinity_np(pthread_self(),sizeof(s),&s)) {cerr<<"worker affinity failed\n"; abort();}}
static void require(bool ok,const char* msg){if(!ok) throw runtime_error(msg);}
static double ns(Clock::duration d){return chrono::duration<double,nano>(d).count();}
static double percentile(vector<double>& sorted,double p){return sorted.empty()?0:sorted.at(size_t(ceil(p*sorted.size()))-1);}
struct Op { char type; Key key; Value value; };
struct alignas(64) Result {vector<double> samples; Clock::time_point end; uint64_t hits=0, inserted=0, updated=0, erased=0;};
static void bench(bool striped,size_t n,size_t nt,string workload,size_t ops,uint64_t seed){
    HashTable table(n,striped);
    if(workload!="insert") for(Key k=0;k<n;++k) table.insert(k,k+1);
    vector<Op> trace; trace.reserve(ops);
    mt19937_64 rng(seed);
    if(workload=="insert" || workload=="erase") {
        ops=n; vector<Key> keys(n); iota(keys.begin(),keys.end(),0); shuffle(keys.begin(),keys.end(),rng);
        for(size_t i=0;i<n;++i) trace.push_back({workload=="insert"?'I':(i%5==0?'R':'E'),keys[i],keys[i]+1});
    } else {
        for(size_t i=0;i<ops;++i){Key k=workload=="hot"?0:rng()%n; char type='R'; if(workload=="mixed"||workload=="hot") type=(i%10<3?'I':'R'); trace.push_back({type,k,rng()});}
        shuffle(trace.begin(),trace.end(),rng);
    }
    vector<Result> result(nt); vector<thread> workers; Clock::time_point start;
    barrier gate(static_cast<ptrdiff_t>(nt+1),[&]() noexcept {start=Clock::now();});
    for(size_t t=0;t<nt;++t){auto first=ops*t/nt,last=ops*(t+1)/nt; result[t].samples.reserve((last-first)/32+1);
        workers.emplace_back([&,t,first,last]{pin(t); auto& r=result[t]; uint64_t hits=0,ins=0,upd=0,era=0; gate.arrive_and_wait();
            for(size_t i=first;i<last;++i){const auto& o=trace[i]; bool sample=(i%32==0); Clock::time_point a; if(sample) a=Clock::now();
                if(o.type=='R') hits+=table.find(o.key).has_value(); else if(o.type=='I'){if(table.insert(o.key,o.value)) ++ins; else ++upd;} else era+=table.erase(o.key);
                if(sample) r.samples.push_back(ns(Clock::now()-a));
            } r.end=Clock::now(); r.hits=hits;r.inserted=ins;r.updated=upd;r.erased=era;
        });}
    gate.arrive_and_wait(); for(auto& w:workers) w.join();
    Clock::time_point end=start; vector<double> samples; uint64_t hits=0,ins=0,upd=0,era=0;
    for(auto& r:result){end=max(end,r.end);samples.insert(samples.end(),r.samples.begin(),r.samples.end());hits+=r.hits;ins+=r.inserted;upd+=r.updated;era+=r.erased;}
    // All reads hit; erase workload uses distinct keys. Writes in mixed/hot update existing keys.
    size_t expected_r=0,expected_i=0,expected_e=0; for(const auto& o:trace){expected_r+=o.type=='R';expected_i+=o.type=='I';expected_e+=o.type=='E';}
    require(hits==expected_r && era==expected_e && ins==(workload=="insert"?expected_i:0) && ins+upd==expected_i,"benchmark operation count mismatch");
    sort(samples.begin(),samples.end()); double seconds=ns(end-start)/1e9;
    cout<<(striped?"striped":"global")<<','<<workload<<','<<n<<','<<nt<<','<<seed<<','<<table.count_buckets()<<','<<ops<<','<<expected_r<<','<<expected_i<<','<<expected_e<<','<<seconds<<','<<ops/seconds<<','<<percentile(samples,.95)<<','<<percentile(samples,.99)<<','<<samples.size()<<'\n';
}
struct Packed {atomic<uint64_t> value{0};};
struct alignas(64) Padded {atomic<uint64_t> value{0};};
static_assert(sizeof(Packed)==8 && sizeof(Padded)==64, "unexpected counter layout");
template<class C> static void false_sharing(size_t nt,size_t iterations,uint64_t seed,const char* label){
    // 64-byte aligned array base ensures packed counters start on the same line.
    alignas(64) array<C,CPU_SETSIZE> counters{};
    vector<thread> workers; vector<Clock::time_point> ends(nt); Clock::time_point start;
    barrier gate(static_cast<ptrdiff_t>(nt+1),[&]() noexcept{start=Clock::now();});
    for(size_t t=0;t<nt;++t) workers.emplace_back([&,t]{pin(t);gate.arrive_and_wait();for(size_t i=0;i<iterations;++i) counters[t].value.fetch_add(1,memory_order_relaxed); ends[t]=Clock::now();});
    gate.arrive_and_wait();for(auto& w:workers) { w.join(); }
    for(size_t t=0;t<nt;++t)require(counters[t].value.load()==iterations,"counter mismatch");
    double seconds=ns(*max_element(ends.begin(),ends.end())-start)/1e9;
    cout<<label<<','<<nt<<','<<seed<<','<<sizeof(C)<<','<<iterations<<','<<seconds<<','<<(nt*iterations)/seconds<<'\n';
}
static void stress(bool striped,size_t nt,size_t ops,uint64_t seed){
    HashTable table(nt*512,striped); vector<thread> workers; vector<map<Key,Value>> refs(nt); atomic<bool> good{true};
    // Random private-key histories commute across threads, so replay is exact.
    for(size_t t=0;t<nt;++t) workers.emplace_back([&,t]{pin(t);mt19937_64 rng(seed+101*t);auto& ref=refs[t];
        for(size_t i=0;i<ops;++i){Key k=t*512+rng()%512;Value v=rng();switch(rng()%3){
            case 0:{bool fresh=ref.find(k)==ref.end();ref[k]=v;if(table.insert(k,v)!=fresh)good=false;break;}
            case 1:{auto it=ref.find(k);auto actual=table.find(k);if(it==ref.end()?actual.has_value():(!actual||*actual!=it->second))good=false;break;}
            case 2:if(table.erase(k)!=(ref.erase(k)!=0))good=false;break;
        }} });
    for(auto& w:workers) { w.join(); } workers.clear(); map<Key,Value> expected; for(auto& r:refs)expected.insert(r.begin(),r.end());
    require(good&&table.snapshot_quiescent()==expected,"random stress mismatch");
    // Overlapping keys: all insert same value, then lookup, then erase. Counts and final state deterministic.
    constexpr Key base=1ULL<<40; constexpr size_t keys=256;
    for(int phase=0;phase<3;++phase){atomic<size_t> successes{0};
        for(size_t t=0;t<nt;++t)workers.emplace_back([&,t]{pin(t);vector<Key> order(keys);iota(order.begin(),order.end(),base);mt19937_64 rng(seed+t+phase*1009);shuffle(order.begin(),order.end(),rng);
            for(Key k:order){if(phase==0)successes+=table.insert(k,k+1);else if(phase==1){auto v=table.find(k);if(!v||*v!=k+1)good=false;}else successes+=table.erase(k);}});
        for(auto& w:workers) { w.join(); }workers.clear();if(phase!=1)require(successes==keys,"shared insert/erase count mismatch");
        if(phase==0)for(Key k=base;k<base+keys;++k)expected[k]=k+1;
        if(phase==2)for(Key k=base;k<base+keys;++k)expected.erase(k);
        require(good&&table.snapshot_quiescent()==expected,"shared stress mismatch");
    }
    // Truly overlapping mixed operations on one key range, followed by deterministic cleanup.
    // Values are a pure function of keys: any successful read must return that value.
    for(size_t t=0;t<nt;++t)workers.emplace_back([&,t]{pin(t);mt19937_64 rng(seed+777*t);for(size_t i=0;i<ops;++i){Key k=base+rng()%keys;switch(rng()%3){case 0:table.insert(k,k+1);break;case 1:{auto v=table.find(k);if(v&&*v!=k+1)good=false;break;}case 2:table.erase(k);break;}}});
    for(auto& w:workers) { w.join(); }require(good,"shared mixed read mismatch");auto actual=table.snapshot_quiescent();for(auto [k,v]:actual)if(k>=base)require(k<base+keys&&v==k+1,"shared mixed invariant");for(Key k=base;k<base+keys;++k)table.erase(k);require(table.snapshot_quiescent()==expected,"cleanup mismatch");
    cout<<(striped?"striped":"global")<<","<<nt<<","<<seed<<","<<ops<<",PASS\n";
}
int main(int argc,char** argv){try{get_cpus();string mode=argc>1?argv[1]:"";if(mode=="bench"&&argc==8){string s=argv[2],w=argv[5];require(s=="global"||s=="striped","invalid strategy");size_t n=stoull(argv[3]),t=stoull(argv[4]),o=stoull(argv[6]);require(n&&t&&o&&t<=cpus.size(),"invalid size/threads/ops");require(w=="lookup"||w=="insert"||w=="erase"||w=="mixed"||w=="hot","invalid workload");bench(s=="striped",n,t,w,o,stoull(argv[7]));}
else if(mode=="false"&&argc==6){string s=argv[2];size_t t=stoull(argv[3]),o=stoull(argv[4]);require(t&&o&&t<=cpus.size(),"invalid threads/iterations");if(s=="packed")false_sharing<Packed>(t,o,stoull(argv[5]),"packed");else if(s=="padded")false_sharing<Padded>(t,o,stoull(argv[5]),"padded");else throw runtime_error("invalid counter layout");}
else if(mode=="stress"&&argc==6){string s=argv[2];size_t t=stoull(argv[3]),o=stoull(argv[4]);require((s=="global"||s=="striped")&&t&&o&&t<=cpus.size(),"invalid stress args");stress(s=="striped",t,o,stoull(argv[5]));}else { throw runtime_error("usage: bench strategy n threads workload ops seed | false layout threads iterations seed | stress strategy threads ops seed"); }
return 0;}catch(const exception& e){cerr<<e.what()<<'\n';return 1;}}
