#pragma once
#include <immintrin.h>
#include <algorithm>
namespace poly {
// The first 64 rows of a 192-row force window are the previous raw block's
// last 64 rows. A worker owns disjoint ports across all 128 output rows.
template<int V> static __forceinline void convertPortGroup(const ForceRow *rows,
    const float *taps,const float *previous,const float *current,int p,int port,
    int skip,float *force,unsigned *nonzero) {
    constexpr int width=8*V;
    const auto magnitude=_mm256_set1_epi32(0x7fffffff);
    bool active=false;
    for(int k=0;k<192 && !active;++k){
        const auto *x=k<64?previous+k*p+port:current+(k-64)*p+port;
        auto any=_mm256_castps_si256(_mm256_loadu_ps(x));
        for(int v=1;v<V;++v)any=_mm256_or_si256(any,_mm256_castps_si256(_mm256_loadu_ps(x+8*v)));
        active=!_mm256_testz_si256(any,magnitude);
    }
    __m256i seen[V]{};
    for(int row=0;row<128;++row){
        __m256 a[V]{};
        if(active && row>=skip){
            const int begin=rows[row].first, end=rows[row].end;
            const auto *w=taps+row*192;
            const int cut=std::min(end,64);
            for(int k=begin;k<cut;++k){
                const auto weight=_mm256_broadcast_ss(w+k);
                const auto *x=previous+k*p+port;
                for(int v=0;v<V;++v)a[v]=_mm256_fmadd_ps(weight,_mm256_loadu_ps(x+8*v),a[v]);
            }
            for(int k=std::max(begin,64);k<end;++k){
                const auto weight=_mm256_broadcast_ss(w+k);
                const auto *x=current+(k-64)*p+port;
                for(int v=0;v<V;++v)a[v]=_mm256_fmadd_ps(weight,_mm256_loadu_ps(x+8*v),a[v]);
            }
        }
        for(int v=0;v<V;++v){
            _mm256_storeu_ps(force+row*p+port+8*v,a[v]);
            seen[v]=_mm256_or_si256(seen[v],_mm256_castps_si256(a[v]));
        }
    }
    const auto zero=_mm256_setzero_si256();
    const auto one=_mm256_set1_epi32(1);
    for(int v=0;v<V;++v){
        const auto silent=_mm256_cmpeq_epi32(_mm256_and_si256(seen[v],magnitude),zero);
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(nonzero+port+8*v),_mm256_andnot_si256(silent,one));
    }
}
static void convertPortRange(const ForceRow *rows,const float *taps,const float *previous,
    const float *current,int p,int begin,int end,int skip,float *force,unsigned *nonzero){
    int port=begin;
    for(;port+64<=end;port+=64)convertPortGroup<8>(rows,taps,previous,current,p,port,skip,force,nonzero);
    for(;port+32<=end;port+=32)convertPortGroup<4>(rows,taps,previous,current,p,port,skip,force,nonzero);
    for(;port+16<=end;port+=16)convertPortGroup<2>(rows,taps,previous,current,p,port,skip,force,nonzero);
    for(;port<end;port+=8)convertPortGroup<1>(rows,taps,previous,current,p,port,skip,force,nonzero);
}
}
