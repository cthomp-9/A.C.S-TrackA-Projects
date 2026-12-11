#include "filters.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <unordered_set>
using Clock=std::chrono::steady_clock;
using Keys=std::vector<uint64_t>;
static volatile uint64_t sink=0;
static double seconds(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
static void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
// mix is a permutation of uint64_t, so disjoint input index ranges cannot collide.
static uint64_t key_at(uint64_t i,uint64_t seed){return mix(i^seed);}
static Keys keys_at(size_t n,uint64_t start,uint64_t seed){Keys k(n);for(size_t i=0;i<n;++i)k[i]=key_at(start+i,seed);return k;}
static void validate(){
    for(unsigned w:{4,5,7,8,10,12,13,16}){Packed p(1003,w);std::vector<uint32_t> ref(1003);for(size_t i=0;i<ref.size();++i){ref[i]=mix(i)&((1u<<w)-1);p.set(i,ref[i]);}for(size_t i=0;i<ref.size();++i)require(p.get(i)==ref[i],"packed read/write failed");}
    auto keys=keys_at(10000,0,42);auto neg=keys_at(10000,10000,42);std::unordered_set<uint64_t> truth(keys.begin(),keys.end());
    BlockedBloom b(keys.size(),11,7,42);XORFilter x(keys.size(),12);CuckooFilter c(4000,12,42);
    for(auto k:keys){b.insert(k);require(c.insert(k).ok,"validation cuckoo insert failed");}x.build(keys,42);
    for(auto k:keys)require(b.contains(k)&&x.contains(k)&&c.contains(k),"positive lookup failed");
    size_t f[3]={};for(auto k:neg){require(!truth.count(k),"negative set overlaps");f[0]+=b.contains(k);f[1]+=x.contains(k);f[2]+=c.contains(k);}
    for(size_t i=0;i<keys.size();i+=2){require(c.erase(keys[i]),"delete failed");truth.erase(keys[i]);}
    for(auto k:truth)require(c.contains(k),"deleting lost a surviving key");
    for(size_t i=0;i<keys.size();i+=2){require(c.insert(keys[i]).ok,"reinsertion failed");truth.insert(keys[i]);}
    for(auto k:truth)require(c.contains(k),"reinsertion lost a key");
    // Randomized insert/delete/query against exact reference. Only erase known members.
    CuckooFilter d(512,8,123);std::unordered_set<uint64_t> live;std::mt19937_64 rng(52);
    for(size_t step=0;step<20000;++step){uint64_t k=key_at(rng()%1300,99);switch(rng()%3){
        case 0:if(!live.count(k)&&d.insert(k).ok)live.insert(k);break;
        case 1:if(live.count(k)){require(d.erase(k),"random delete failed");live.erase(k);}break;
        default:if(live.count(k))require(d.contains(k),"random positive lookup failed");break;}
        require(d.count()==live.size(),"count invariant failed");}
    for(auto k:live)require(d.contains(k),"random final state failed");
    // Force insertion failure and verify rollback preserves every original member.
    CuckooFilter tiny(2,8,13);Keys stored;bool failed=false;
    for(size_t i=0;i<100;++i){auto k=key_at(i,7);auto r=tiny.insert(k);if(!r.ok){failed=true;for(auto old:stored)require(tiny.contains(old),"rollback lost existing member");require(tiny.count()==stored.size(),"rollback count failed");break;}stored.push_back(k);}
    require(failed,"failure test did not force failure");
    std::cout<<"PASS: packed widths, full positive checks, disjoint negatives, delete/reinsert, randomized reference, forced rollback\n";
    std::cout<<"Validation negative false positives (of 10000): Bloom="<<f[0]<<" XOR="<<f[1]<<" Cuckoo="<<f[2]<<"\n";
}
struct QuerySet{int negative;Keys keys;};
static std::vector<QuerySet> make_queries(const Keys& keys,size_t q,uint64_t seed){
    std::vector<QuerySet> sets;std::mt19937_64 rng(seed+773);
    for(int pct:{0,50,90}){QuerySet s{pct,{}};s.keys.reserve(q);size_t negatives=q*pct/100;
        for(size_t i=0;i<q-negatives;++i)s.keys.push_back(keys[rng()%keys.size()]);
        for(size_t i=0;i<negatives;++i)s.keys.push_back(key_at(keys.size()+2000000+i,seed));
        std::shuffle(s.keys.begin(),s.keys.end(),rng);sets.push_back(std::move(s));}return sets;
}
static double percentile(std::vector<double>& a,double p){return a[std::max<size_t>(1,size_t(std::ceil(p*a.size())))-1];}
struct Output{
    std::ofstream accuracy,lookup,dynamic,build,clock;
    Output(const std::string& dir):accuracy(dir+"/accuracy.csv"),lookup(dir+"/lookup.csv"),dynamic(dir+"/dynamic.csv"),build(dir+"/build.csv"),clock(dir+"/clock.csv"){
        require(accuracy&&lookup&&dynamic&&build&&clock,"cannot open csv files");
        for(auto* f:{&accuracy,&lookup,&dynamic,&build,&clock})*f<<std::setprecision(12);
        accuracy<<"rep,n,filter,sweep,target_fpr,width,bytes,bpe,negative_count,false_positives,fpr,false_negatives,load\n";
        lookup<<"rep,n,filter,sweep,target_fpr,width,negative_pct,queries,seconds,mops,p95_ns,p99_ns,tail_samples,positive_answers\n";
        dynamic<<"rep,width,target_load,capacity,prefill_attempts,prefill_failures,prefill_evictions,start_load,insert_attempts,insert_success,insert_failures,insert_evictions,insert_seconds,insert_mops,insert_success_mops,failure_rate,delete_start_load,delete_attempts,delete_success,delete_seconds,delete_mops,end_load,remaining_false_negatives,deleted_positive_rate\n";
        build<<"rep,n,filter,sweep,target_fpr,width,seconds,mkeys_per_sec,build_attempts,insert_failures,evictions\n";
        clock<<"rep,p50_ns,p95_ns,p99_ns\n";
    }
};
static void clock_overhead(Output& o,int rep){std::vector<double> v;for(size_t i=0;i<20000;++i){auto t=Clock::now();auto e=Clock::now();v.push_back(std::chrono::duration<double,std::nano>(e-t).count());}std::sort(v.begin(),v.end());o.clock<<rep<<','<<percentile(v,.5)<<','<<percentile(v,.95)<<','<<percentile(v,.99)<<std::endl;}
template<class F> static void measure(Output& o,const F& f,const Keys& keys,const Keys& neg,const std::vector<QuerySet>& qs,int rep,const char* name,const char* sweep,double target,unsigned w,double load){
    size_t fn=0,fp=0;for(auto k:keys)fn+=!f.contains(k);for(auto k:neg)fp+=f.contains(k);
    o.accuracy<<rep<<','<<keys.size()<<','<<name<<','<<sweep<<','<<target<<','<<w<<','<<f.bytes()<<','<<8.0*f.bytes()/keys.size()<<','<<neg.size()<<','<<fp<<','<<double(fp)/neg.size()<<','<<fn<<','<<load<<std::endl;
    require(fn==0,"benchmark false negative");
    for(const auto& q:qs){
        uint64_t count=0;for(size_t i=0;i<std::min<size_t>(q.keys.size(),50000);++i)count+=f.contains(q.keys[i]);sink=count;
        count=0;auto t=Clock::now();for(auto k:q.keys)count+=f.contains(k);double elapsed=seconds(t);sink=count;
        // Individual timing is a separate pass, not mixed into throughput.
        size_t stride=std::max<size_t>(1,q.keys.size()/20000);std::vector<double> lat;lat.reserve(20001);
        for(size_t i=0;i<q.keys.size();i+=stride){auto a=Clock::now();bool found=f.contains(q.keys[i]);auto b=Clock::now();sink=found;lat.push_back(std::chrono::duration<double,std::nano>(b-a).count());}
        std::sort(lat.begin(),lat.end());o.lookup<<rep<<','<<keys.size()<<','<<name<<','<<sweep<<','<<target<<','<<w<<','<<q.negative<<','<<q.keys.size()<<','<<elapsed<<','<<q.keys.size()/elapsed/1e6<<','<<percentile(lat,.95)<<','<<percentile(lat,.99)<<','<<lat.size()<<','<<count<<std::endl;
    }
}
static void buildrow(Output& o,int rep,size_t n,const char* name,const char* sweep,double target,unsigned w,double t,unsigned tries,size_t fails,uint64_t kicks){o.build<<rep<<','<<n<<','<<name<<','<<sweep<<','<<target<<','<<w<<','<<t<<','<<n/t/1e6<<','<<tries<<','<<fails<<','<<kicks<<std::endl;}
static void bloom_case(Output& o,const Keys& keys,const Keys& neg,const std::vector<QuerySet>& qs,int rep,uint64_t seed,double target,double bpe,unsigned k){
    auto t=Clock::now();BlockedBloom f(keys.size(),bpe,k,seed);for(auto key:keys)f.insert(key);double elapsed=seconds(t);
    buildrow(o,rep,keys.size(),"Bloom","target",target,0,elapsed,1,0,0);measure(o,f,keys,neg,qs,rep,"Bloom","target",target,0,-1);}
static void xor_case(Output& o,const Keys& keys,const Keys& neg,const std::vector<QuerySet>& qs,int rep,uint64_t seed,const char* sweep,double target,unsigned w){
    auto t=Clock::now();XORFilter f(keys.size(),w);unsigned tries=f.build(keys,seed);double elapsed=seconds(t);
    buildrow(o,rep,keys.size(),"XOR",sweep,target,w,elapsed,tries,0,0);measure(o,f,keys,neg,qs,rep,"XOR",sweep,target,w,-1);}
static void cuckoo_case(Output& o,const Keys& keys,const Keys& neg,const std::vector<QuerySet>& qs,int rep,uint64_t seed,const char* sweep,double target,unsigned w){
    auto t=Clock::now();CuckooFilter f(size_t(std::ceil(keys.size()/(4*.85))),w,seed);size_t fails=0;uint64_t kicks=0;
    for(auto key:keys){auto r=f.insert(key);fails+=!r.ok;kicks+=r.evictions;}double elapsed=seconds(t);
    buildrow(o,rep,keys.size(),"Cuckoo",sweep,target,w,elapsed,1,fails,kicks);require(fails==0,"Cuckoo baseline insertion failed; inspect build.csv");
    measure(o,f,keys,neg,qs,rep,"Cuckoo",sweep,target,w,f.load());}
static void dynamic_case(Output& o,int rep,uint64_t seed,size_t capacity,unsigned w,double target){
    CuckooFilter f(capacity/4,w,seed);capacity=f.slots();Keys live;live.reserve(capacity);size_t goal=size_t(capacity*target),attempts=0,failures=0;uint64_t pre_kicks=0;
    size_t limit=goal+capacity/50;while(live.size()<goal&&attempts<limit){auto key=key_at(attempts++,seed);auto r=f.insert(key);pre_kicks+=r.evictions;if(r.ok)live.push_back(key);else ++failures;}
    double start=f.load();size_t batch=std::max<size_t>(1,capacity/100);auto additions=keys_at(batch,capacity*3,seed);std::vector<unsigned char> success(batch);uint64_t kicks=0;size_t ok=0;
    auto t=Clock::now();for(size_t i=0;i<batch;++i){auto r=f.insert(additions[i]);success[i]=r.ok;ok+=r.ok;kicks+=r.evictions;}double it=seconds(t);
    for(size_t i=0;i<batch;++i)if(success[i])live.push_back(additions[i]);
    double delstart=f.load();std::mt19937_64 rng(seed+5);std::shuffle(live.begin(),live.end(),rng);size_t deletes=std::min(batch,live.size()),deleted=0;
    t=Clock::now();for(size_t i=0;i<deletes;++i)deleted+=f.erase(live[i]);double dt=seconds(t);
    require(deleted==deletes,"dynamic deletion failed");require(f.count()==live.size()-deletes,"dynamic count mismatch");size_t fn=0,still_positive=0;
    for(size_t i=deletes;i<live.size();++i)fn+=!f.contains(live[i]);
    for(size_t i=0;i<deletes;++i)still_positive+=f.contains(live[i]);
    o.dynamic<<rep<<','<<w<<','<<target<<','<<capacity<<','<<attempts<<','<<failures<<','<<pre_kicks<<','<<start<<','<<batch<<','<<ok<<','<<batch-ok<<','<<kicks<<','<<it<<','<<batch/it/1e6<<','<<ok/it/1e6<<','<<double(batch-ok)/batch<<','<<delstart<<','<<deletes<<','<<deleted<<','<<dt<<','<<deletes/dt/1e6<<','<<f.load()<<','<<fn<<','<<double(still_positive)/deletes<<std::endl;
    require(fn==0,"dynamic surviving key false negative");
}
int main(int argc,char** argv){try{
    std::string mode=argc>1?argv[1]:"--quick";if(mode=="--validate"){validate();return 0;}require(mode=="--quick"||mode=="--full","use --validate, --quick, or --full");bool quick=mode=="--quick";
    std::string dir=argc>2?argv[2]:"data/raw";int reps=argc>3?std::stoi(argv[3]):(quick?1:3);require(reps>0,"reps must be positive");std::filesystem::create_directories(dir);Output o(dir);
    std::vector<size_t> sizes=quick?std::vector<size_t>{10000,50000,100000}:std::vector<size_t>{1000000,5000000,10000000};
    size_t q=quick?20000:1000000,negcount=quick?20000:1000000;
    for(int rep=1;rep<=reps;++rep){clock_overhead(o,rep);uint64_t seed=mix(98765+rep);
        for(size_t n:sizes){std::cout<<"rep "<<rep<<"/"<<reps<<" n="<<n<<std::endl;auto keys=keys_at(n,0,seed);auto neg=keys_at(negcount,n,seed);auto qs=make_queries(keys,q,seed);
            // Nominal targets are approximate, achieved FPR is the real metric.
            for(int i=0;i<3;++i){double targets[]={.05,.01,.001},bpes[]={7,11,18};unsigned hashes[]={5,7,10},xw[]={5,7,10},cw[]={7,10,13};
                double target=targets[i];bloom_case(o,keys,neg,qs,rep,seed,target,bpes[i],hashes[i]);xor_case(o,keys,neg,qs,rep,seed,"target",target,xw[i]);cuckoo_case(o,keys,neg,qs,rep,seed,"target",target,cw[i]);}
            if(n==sizes.front())for(unsigned w:{8,12,16}){xor_case(o,keys,neg,qs,rep,seed,"width",-1,w);cuckoo_case(o,keys,neg,qs,rep,seed,"width",-1,w);}
        }
        std::cout<<"rep "<<rep<<" dynamic load sweep"<<std::endl;
        for(unsigned w:{8,12,16})for(double load:{.50,.70,.85,.90,.95,.97})dynamic_case(o,rep,seed,quick?20000:1000000,w,load);
    }std::cout<<"PASS: all benchmark correctness checks; CSVs in "<<dir<<std::endl;
}catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<'\n';return 1;}}
