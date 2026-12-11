#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include <immintrin.h>
#include <omp.h>
using namespace std;
using Clock=chrono::steady_clock;
using Vec=vector<float>;
struct CSR { vector<int> row, col; Vec val; };
struct Problem { int m,k,n; Vec a,b; };
static volatile float sink=0;
static double elapsed(Clock::time_point a){return chrono::duration<double>(Clock::now()-a).count();}
Problem make_problem(int m,int k,int n,double density,string pattern,unsigned seed){
    mt19937 rng(seed); uniform_real_distribution<float> dist(-1,1);
    Problem p{m,k,n,Vec(size_t(m)*k,0),Vec(size_t(k)*n)};
    long long total=llround(density*double(m)*k);
    vector<int> cols(k); iota(cols.begin(),cols.end(),0);
    for(int i=0;i<m;i++){
        int count=int(total/m)+(i<total%m);
        if(pattern=="random") shuffle(cols.begin(),cols.end(),rng);
        for(int j=0;j<count;j++){
            int col=pattern=="band" ? (int((long long)i*k/m)+j)%k : cols[j];
            float x=dist(rng); if(x==0) x=0.5f;
            p.a[size_t(i)*k+col]=x;
        }
    }
    // Same B for all densities and patterns, using an independent RNG.
    mt19937 brng(seed+12345); for(float &v:p.b) v=dist(brng);
    return p;
}
CSR convert(const Problem&p){
    CSR s; s.row.reserve(p.m+1); s.row.push_back(0);
    for(int i=0;i<p.m;i++){
        for(int k=0;k<p.k;k++) if(float a=p.a[size_t(i)*p.k+k];a!=0){s.col.push_back(k);s.val.push_back(a);}
        s.row.push_back(int(s.val.size()));
    }
    return s;
}
Vec layout_b(const Problem&p,bool column){
    if(!column)return p.b;
    Vec b(p.b.size()); for(int k=0;k<p.k;k++)for(int j=0;j<p.n;j++)b[size_t(j)*p.k+k]=p.b[size_t(k)*p.n+j];
    return b;
}
// Update one output row segment. SIMD spans 8 independent output columns.
template<bool SIMD,bool COL> inline void update(float*c,const float*b,float a,int k,int j0,int j1,int K,int N){
    int j=j0;
    if constexpr(SIMD){
        __m256 aa=_mm256_set1_ps(a);
        if constexpr(COL){
            const __m256i offsets=_mm256_setr_epi32(0,K,2*K,3*K,4*K,5*K,6*K,7*K);
            for(;j+8<=j1;j+=8){
                __m256 bb=_mm256_i32gather_ps(b+size_t(j)*K+k,offsets,4);
                _mm256_storeu_ps(c+j,_mm256_fmadd_ps(aa,bb,_mm256_loadu_ps(c+j)));
            }
        }else{
            const float* br=b+size_t(k)*N;
            for(;j+8<=j1;j+=8)_mm256_storeu_ps(c+j,_mm256_fmadd_ps(aa,_mm256_loadu_ps(br+j),_mm256_loadu_ps(c+j)));
        }
    }
    for(;j<j1;j++) c[j]+=a*(COL?b[size_t(j)*K+k]:b[size_t(k)*N+j]);
}
// Each thread owns disjoint output rows. Zeroing C is included in timing.
template<bool SIMD,bool COL> void dense(const Problem&p,const Vec&b,Vec&c,int threads,int tile){
    const int M=p.m,K=p.k,N=p.n;
    #pragma omp parallel for schedule(static) num_threads(threads)
    for(int ii=0;ii<M;ii+=8){
        int im=min(ii+8,M);
        for(int i=ii;i<im;i++)fill(c.data()+size_t(i)*N,c.data()+size_t(i+1)*N,0);
        for(int jj=0;jj<N;jj+=tile)for(int kk=0;kk<K;kk+=32)
            for(int i=ii;i<im;i++)for(int k=kk;k<min(kk+32,K);k++)
                update<SIMD,COL>(c.data()+size_t(i)*N,b.data(),p.a[size_t(i)*K+k],k,jj,min(jj+tile,N),K,N);
    }
}
template<bool SIMD,bool COL> void sparse(const Problem&p,const CSR&s,const Vec&b,Vec&c,int threads,int tile){
    const int K=p.k,N=p.n;
    #pragma omp parallel for schedule(static) num_threads(threads)
    for(int ii=0;ii<p.m;ii+=8){
        for(int i=ii;i<min(ii+8,p.m);i++){
            float* cr=c.data()+size_t(i)*N; fill(cr,cr+N,0);
            for(int jj=0;jj<N;jj+=tile)for(int x=s.row[i];x<s.row[i+1];x++)
                update<SIMD,COL>(cr,b.data(),s.val[x],s.col[x],jj,min(jj+tile,N),K,N);
        }
    }
}
void multiply(const Problem&p,const CSR&s,const Vec&b,Vec&c,string alg,bool simd,bool col,int threads,int tile){
    if(alg=="dense"){
        if(simd && col)dense<true,true>(p,b,c,threads,tile); else if(simd)dense<true,false>(p,b,c,threads,tile);
        else if(col)dense<false,true>(p,b,c,threads,tile);else dense<false,false>(p,b,c,threads,tile);
    }else{
        if(simd && col)sparse<true,true>(p,s,b,c,threads,tile); else if(simd)sparse<true,false>(p,s,b,c,threads,tile);
        else if(col)sparse<false,true>(p,s,b,c,threads,tile);else sparse<false,false>(p,s,b,c,threads,tile);
    }
}
// Independent reference: direct i,j,k loop with double-precision accumulation.
double check(const Problem&p,const Vec&c,bool full){
    double worst=0; mt19937 rng(9123);
    size_t count=full?c.size():min<size_t>(64,c.size());
    for(size_t x=0;x<count;x++){
        size_t idx=full?x:(x==0?0:x==1?c.size()-1:rng()%c.size());
        int i=idx/p.n,j=idx%p.n; double expected=0,scale=0;
        for(int k=0;k<p.k;k++){double v=double(p.a[size_t(i)*p.k+k])*p.b[size_t(k)*p.n+j];expected+=v;scale+=abs(v);}
        double err=abs(c[idx]-expected); worst=max(worst,err);
        if(!isfinite(c[idx]) || err>2e-5*scale+2e-6)throw runtime_error("reference mismatch at output index "+to_string(idx));
    }
    return worst;
}
void check_csr(const Problem&p,const CSR&s){
    if(s.row.size()!=size_t(p.m+1)||s.row.front()!=0||s.row.back()!=int(s.val.size())||s.col.size()!=s.val.size())throw runtime_error("CSR shape");
    for(int i=0;i<p.m;i++){
        int x=s.row[i]; if(x>s.row[i+1])throw runtime_error("CSR row order");
        for(int k=0;k<p.k;k++)if(p.a[size_t(i)*p.k+k]!=0){
            if(x>=s.row[i+1]||s.col[x]!=k||s.val[x]!=p.a[size_t(i)*p.k+k])throw runtime_error("CSR mismatch");
            x++;
        }
        if(x!=s.row[i+1])throw runtime_error("CSR extra entries");
    }
}
void validate(){
    int tests=0; double worst=0; int mt=min(4,omp_get_max_threads());
    for(auto shape:vector<vector<int>>{{1,1,1},{3,5,7},{19,23,37},{37,19,65},{64,64,64}})
        for(double d:{0.,0.001,0.1,0.5,1.})for(string pat:{"random","band"}){
            auto p=make_problem(shape[0],shape[1],shape[2],d,pat,123+tests);auto s=convert(p);check_csr(p,s);Vec c(size_t(p.m)*p.n);
            for(bool col:{false,true}){auto b=layout_b(p,col);
                for(string a:{"dense","csr"})for(bool v:{false,true})for(int t:{1,mt})for(int tile:{7,32,65}){
                    fill(c.begin(),c.end(),999);multiply(p,s,b,c,a,v,col,t,tile);worst=max(worst,check(p,c,true));tests++;
                }
            }
        }
    // A hand-computed case, independent of the randomized reference.
    Problem p{2,3,2,{1,0,2,0,3,0},{1,2,3,4,5,6}};auto s=convert(p);Vec c(4);multiply(p,s,p.b,c,"csr",true,false,mt,32);
    if(c!=Vec{11,14,9,12})throw runtime_error("hand case failed");
    cout<<"PASS: "<<tests<<" full-output randomized/edge-case checks plus hand case; max abs error="<<worst<<"; multithread workers="<<mt<<'\n';
}
void verify_team(int threads){
    int actual=0;
    #pragma omp parallel num_threads(threads)
    {
        #pragma omp single
        actual=omp_get_num_threads();
    }
    if(actual!=threads)throw runtime_error("OpenMP team size mismatch");
}
void benchmark(int argc,char**argv){
    if(argc!=13)throw runtime_error("bench M K N density pattern algorithm scalar|simd threads row|col tile reps");
    int m=stoi(argv[2]),k=stoi(argv[3]),n=stoi(argv[4]),t=stoi(argv[9]),tile=stoi(argv[11]),reps=stoi(argv[12]);
    double d=stod(argv[5]); string pat=argv[6],alg=argv[7],mode=argv[8],layout=argv[10];
    if(m<1||k<1||n<1||t<1||tile<1||reps<1||d<0||d>1||(pat!="random"&&pat!="band")||(alg!="dense"&&alg!="csr")||(mode!="scalar"&&mode!="simd")||(layout!="row"&&layout!="col"))throw runtime_error("bad arguments");
    verify_team(t);
    auto p=make_problem(m,k,n,d,pat,42); auto s=convert(p);check_csr(p,s); auto b=layout_b(p,layout=="col");Vec c(size_t(m)*n);
    multiply(p,s,b,c,alg,mode=="simd",layout=="col",t,tile);check(p,c,false);
    vector<double> times(reps),errors(reps),conversions(reps,0);
    for(int r=0;r<reps;r++){
        auto start=Clock::now(); multiply(p,s,b,c,alg,mode=="simd",layout=="col",t,tile);times[r]=elapsed(start);
        errors[r]=check(p,c,false);sink=c.back();
    }
    // Measure format conversion after all kernel timings, not between them.
    if(alg=="csr") for(int r=0;r<reps;r++){
        auto start=Clock::now();auto fresh=convert(p);conversions[r]=elapsed(start);
        if(fresh.val.size()!=s.val.size())throw runtime_error("conversion mismatch");
        sink=float(fresh.val.size());
    }
    for(int r=0;r<reps;r++)cout<<r<<','<<m<<','<<k<<','<<n<<','<<d<<','<<double(s.val.size())/(double(m)*k)<<','<<s.val.size()<<','<<pat<<','<<alg<<','<<mode<<','<<t<<','<<layout<<','<<tile<<','<<times[r]<<','<<conversions[r]<<','<<errors[r]<<'\n';
}
void bandwidth(int threads,int reps){
    verify_team(threads);
    size_t n=16*1024*1024;Vec a(n,0),b(n,1),c(n,2); // 64 MiB per array
    for(int r=-1;r<reps;r++){
        auto start=Clock::now();
        #pragma omp parallel for schedule(static) num_threads(threads)
        for(long long i=0;i<(long long)n;i+=8){auto x=_mm256_loadu_ps(b.data()+i),y=_mm256_loadu_ps(c.data()+i);_mm256_storeu_ps(a.data()+i,_mm256_fmadd_ps(_mm256_set1_ps(3),y,x));}
        double sec=elapsed(start);if(a[n-1]!=7||a[0]!=7)throw runtime_error("bandwidth mismatch");sink=a[n-1];
        if(r>=0)cout<<threads<<','<<r<<','<<sec<<','<<3*n*sizeof(float)/sec/1e9<<'\n';
    }
}
int main(int argc,char**argv){try{cout<<setprecision(12);omp_set_dynamic(0);if(argc<2)throw runtime_error("use validate, bench or bandwidth");string cmd=argv[1];if(cmd=="validate")validate();else if(cmd=="bench")benchmark(argc,argv);else if(cmd=="bandwidth"&&argc==4)bandwidth(stoi(argv[2]),stoi(argv[3]));else throw runtime_error("unknown command");}catch(const exception&e){cerr<<e.what()<<'\n';return 1;}}
