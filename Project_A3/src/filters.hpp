#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

inline uint64_t mix(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
// A compact array: each slot consumes exactly width bits, except final word padding.
class Packed {
    unsigned width; uint64_t mask; std::vector<uint64_t> words;
public:
    Packed(size_t n, unsigned w): width(w), mask((1ULL<<w)-1), words((n*w+63)/64,0) {}
    uint32_t get(size_t i) const {
        size_t bit=i*width, word=bit/64; unsigned shift=bit%64;
        uint64_t v=words[word]>>shift;
        if(shift+width>64) v|=words[word+1]<<(64-shift);
        return v&mask;
    }
    void set(size_t i,uint32_t x) {
        size_t bit=i*width, word=bit/64; unsigned shift=bit%64;
        uint64_t v=x&mask;
        words[word]=(words[word]&~(mask<<shift))|(v<<shift);
        if(shift+width>64){unsigned rem=shift+width-64; uint64_t m=(1ULL<<rem)-1;
            words[word+1]=(words[word+1]&~m)|(v>>(64-shift));}
    }
    size_t bytes() const {return words.capacity()*sizeof(uint64_t);}
    void clear(){std::fill(words.begin(),words.end(),0);}
};

class BlockedBloom {
    struct alignas(64) Block {std::array<uint64_t,8> words{};};
    std::vector<Block> blocks; unsigned k; uint64_t seed;
public:
    BlockedBloom(size_t n,double bpe,unsigned hashes,uint64_t s):
        blocks(std::max<size_t>(1,std::ceil(n*bpe/512.0))), k(hashes),seed(s) {}
    void insert(uint64_t key){
        uint64_t h=mix(key^seed); auto& b=blocks[h%blocks.size()];
        uint64_t z=mix(h); for(unsigned i=0;i<k;++i){z=mix(z); unsigned p=z&511; b.words[p/64]|=1ULL<<(p%64);}
    }
    bool contains(uint64_t key) const {
        uint64_t h=mix(key^seed); const auto& b=blocks[h%blocks.size()];
        uint64_t z=mix(h); for(unsigned i=0;i<k;++i){z=mix(z); unsigned p=z&511; if(!(b.words[p/64]&(1ULL<<(p%64))))return false;}return true;
    }
    size_t bytes()const{return blocks.capacity()*sizeof(Block);}
};

class XORFilter {
    size_t seg; unsigned width; uint64_t seed=0; Packed table;
    std::array<size_t,3> positions(uint64_t h)const{
        return {size_t(h%seg),seg+size_t(mix(h)%seg),2*seg+size_t(mix(h^0x123456789abcdef0ULL)%seg)};
    }
    uint32_t fp(uint64_t h)const{return mix(h^0x57a901bcdef12345ULL)&((1ULL<<width)-1);}
public:
    XORFilter(size_t n,unsigned w):seg((size_t(std::ceil(1.23*n))+32+2)/3),width(w),table(seg*3,w){}
    unsigned build(const std::vector<uint64_t>& keys,uint64_t base){
        const size_t m=seg*3;
        for(unsigned attempt=1;attempt<=50;++attempt){
            seed=mix(base+attempt);std::vector<uint32_t> degree(m,0);std::vector<uint64_t> hashes(m,0);
            for(auto key:keys){auto h=mix(key^seed);for(auto p:positions(h)){++degree[p];hashes[p]^=h;}}
            std::vector<size_t> queue;queue.reserve(m);for(size_t p=0;p<m;++p)if(degree[p]==1)queue.push_back(p);
            struct Edge{uint64_t h;size_t p;};std::vector<Edge> order;order.reserve(keys.size());
            for(size_t q=0;q<queue.size();++q){size_t p=queue[q];if(degree[p]!=1)continue;uint64_t h=hashes[p];order.push_back({h,p});
                for(auto v:positions(h)){--degree[v];hashes[v]^=h;if(degree[v]==1)queue.push_back(v);}}
            if(order.size()!=keys.size())continue;
            table.clear();for(auto it=order.rbegin();it!=order.rend();++it){uint32_t x=fp(it->h);for(auto p:positions(it->h))if(p!=it->p)x^=table.get(p);table.set(it->p,x);}return attempt;
        }throw std::runtime_error("XOR build failed after 50 seeds (input must be unique)");
    }
    bool contains(uint64_t key)const{auto h=mix(key^seed);auto p=positions(h);return (table.get(p[0])^table.get(p[1])^table.get(p[2]))==fp(h);}
    size_t bytes()const{return table.bytes();}
};

class CuckooFilter {
    size_t buckets; unsigned width; uint64_t seed,rng; Packed table; size_t used=0;
    static constexpr unsigned Kicks=500;
    uint32_t fp(uint64_t h)const{return 1+mix(h)%((1ULL<<width)-1);}
    // Reflection is its own inverse. An odd reflection offset with an even
    // bucket count ensures distinct alternate buckets, without power-of-two rounding.
    size_t alternate(size_t i,uint32_t f)const{size_t s=2*(mix(f)%(buckets/2))+1;return s>=i?s-i:s+buckets-i;}
    bool place(size_t b,uint32_t f){for(size_t j=0;j<4;++j){size_t p=4*b+j;if(table.get(p)==0){table.set(p,f);++used;return true;}}return false;}
    bool has(size_t b,uint32_t f)const{for(size_t j=0;j<4;++j)if(table.get(4*b+j)==f)return true;return false;}
    uint64_t random(){rng=mix(rng);return rng;}
public:
    struct Result{bool ok;unsigned evictions;};
    CuckooFilter(size_t b,unsigned w,uint64_t s):buckets(std::max<size_t>(2,b+(b%2))),width(w),seed(s),rng(s),table(buckets*4,w){}
    size_t slots()const{return buckets*4;}
    size_t count()const{return used;}
    double load()const{return double(used)/slots();}
    size_t bytes()const{return table.bytes();}
    Result insert(uint64_t key){auto h=mix(key^seed);auto f=fp(h);size_t i=h%buckets,j=alternate(i,f);
        if(place(i,f)||place(j,f))return {true,0};
        // Every swap is logged. If the kick limit is hit, reverse all swaps
        // so a failed insertion cannot silently drop a previously stored key.
        struct Swap{size_t pos;uint32_t old;};std::array<Swap,Kicks> log;
        size_t b=(random()&1)?i:j;
        for(unsigned k=0;k<Kicks;++k){size_t pos=4*b+(random()&3);uint32_t old=table.get(pos);log[k]={pos,old};table.set(pos,f);f=old;b=alternate(b,f);
            if(place(b,f))return {true,k+1};}
        #ifndef A3_DEMO_BROKEN_ROLLBACK
        for(unsigned k=Kicks;k>0;--k)table.set(log[k-1].pos,log[k-1].old);
#endif
        return {false,Kicks};
    }
    bool contains(uint64_t key)const{auto h=mix(key^seed);auto f=fp(h);size_t i=h%buckets;return has(i,f)||has(alternate(i,f),f);}
    // Only call erase for a key known to be currently stored. Deleting an
    // absent key that is a false positive can erase another key's fingerprint.
    bool erase(uint64_t key){auto h=mix(key^seed);auto f=fp(h);size_t i=h%buckets;
        for(auto b:{i,alternate(i,f)}) {
            for(size_t j=0;j<4;++j)if(table.get(4*b+j)==f){table.set(4*b+j,0);--used;return true;}
        }
        return false;
    }
};
