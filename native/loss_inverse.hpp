#pragma once
#include <immintrin.h>
#include <Eigen/Cholesky>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>

// Invert a symmetric 64 x 64 positive-definite matrix supplied as a packed
// upper triangle. Diagonal corrections are subtracted in double precision.
// All storage is supplied by the calling control worker.
namespace loss19 {
constexpr int N = 64;
using V = __m256d;
inline V load(const double *p) {return _mm256_loadu_pd(p);}
inline void store(double *p,V x) {_mm256_storeu_pd(p,x);}
inline V splat(double x){return _mm256_set1_pd(x);}
inline V zero(){return _mm256_setzero_pd();}
inline double hsum(V x) {
    auto t=_mm_add_pd(_mm256_castpd256_pd128(x),_mm256_extractf128_pd(x,1));
    return _mm_cvtsd_f64(_mm_add_sd(t,_mm_unpackhi_pd(t,t)));
}

// The reference subtracts one from a near-unit diagonal in binary64 before
// narrowing to binary32. A different factorization may move the result by
// a few double ulps. Recompute the group in Eigen when a diagonal lies near
// a binary32 midpoint. The end-to-end float comparison covers off-diagonals.
inline bool wellRounded(double entry, float) {
    // At |entry| in [2^e,2^(e+1)), a binary64 ulp is 2^(e-52).
    // Compare 2^-46 absolute to the distance in binary64 ulps from the
    // binary32 midpoint. Integer arithmetic also pins this test under
    // the Windows compiler's fast floating-point optimizations.
    std::uint64_t bits;
    std::memcpy(&bits,&entry,sizeof(bits));
    const int exponent=int((bits>>52)&2047U)-1023;
    const int shift=6-exponent;
    if(shift>=28) return false;
    const std::uint64_t tolerance=1ULL<<std::max(0,shift);
    constexpr std::uint64_t half=1ULL<<28;
    auto low=bits&(2*half-1);
    return low<half-tolerance || low>half+tolerance;
}
// A binary64 normal has 29 mantissa bits beyond binary32 precision.
// Near a midpoint, small differences in an equivalent solve may change
// the narrowed coefficient. Recompute the complete group using Eigen.
inline __m256i nearMidpoint(V entries) {
    constexpr long long half=1LL<<28, mask=2*half-1, guard=1024;
    auto offset=_mm256_sub_epi64(_mm256_castpd_si256(entries),_mm256_set1_epi64x(half-guard));
    return _mm256_cmpgt_epi64(_mm256_set1_epi64x(2*guard+1),
                              _mm256_and_si256(offset,_mm256_set1_epi64x(mask)));
}

// Use the original LLT and a complete four-column RHS packet to resolve
// coefficients at binary32 rounding boundaries. Eigen's comparison against
// its 64-RHS solve checks panel arithmetic on the target compiler.
inline bool repair(const double *packed,float *delta,double halfPeriod,std::uint64_t needed) {
    using Block = Eigen::Matrix<double,N,N>;
    Block a;
    for(int col=0;col<N;++col) {
        for(int row=col;row<N;++row)a(row,col)=halfPeriod*(*packed++);
        a(col,col)+=1.;
    }
    Eigen::LLT<Block> factor(a);
    if(factor.info()!=Eigen::Success)return false;
    while(needed) {
        int begin=0;
        while(!(needed & (15ULL<<begin)))begin+=4;
        Eigen::Matrix<double,N,4> rhs=Eigen::Matrix<double,N,4>::Zero();
        for(int col=0;col<4;++col)rhs(begin+col,col)=1.;
        factor.solveInPlace(rhs);
        for(int col=0;col<4;++col) {
            const int i=begin+col;
            if(needed & (1ULL<<i)) {
                for(int j=i;j<N;++j)
                    delta[j*N+i]=delta[i*N+j]=float(rhs(j,col)-(i==j));
            }
        }
        needed &= ~(15ULL<<begin);
    }
    return true;
}
inline bool invert(const double *packed, float *delta, double halfPeriod) {
    // Right-looking Cholesky of A = U^T U. Update the trailing matrix once
    // per four pivots. Rows are padded to whole vector lanes inside each tile.
    const double *source=packed;
    alignas(32) double u[N][N]{};
    for (int i=0;i<N;++i) {
        for(int j=i;j<N;++j) u[i][j]=halfPeriod*(*packed++);
        u[i][i]+=1.;
    }
    for(int p=0;p<N;p+=4) {
        for(int i=p;i<p+4;++i) {
            double d=u[i][i];
            if(!(d>0.)) return false;
            double inv=1./std::sqrt(d);
            for(int j=i+1;j<p+4;++j) u[i][j]*=inv;
            for(int j=p+4;j<N;j+=4) store(u[i]+j,_mm256_mul_pd(load(u[i]+j),splat(inv)));
            for(int r=i+1;r<p+4;++r) {
                for(int j=r;j<p+4;++j) u[r][j]=std::fma(-u[i][r],u[i][j],u[r][j]);
                for(int j=p+4;j<N;j+=4) store(u[r]+j,_mm256_fnmadd_pd(splat(u[i][r]),load(u[i]+j),load(u[r]+j)));
            }
            u[i][i]=inv;
        }
        for(int i=p+4;i<N;++i) {
            V a=splat(u[p][i]),b=splat(u[p+1][i]),c=splat(u[p+2][i]),d=splat(u[p+3][i]);
            for(int j=i&~3;j<N;j+=4) {
                V s=_mm256_fnmadd_pd(a,load(u[p]+j),load(u[i]+j));
                s=_mm256_fnmadd_pd(b,load(u[p+1]+j),s);
                s=_mm256_fnmadd_pd(c,load(u[p+2]+j),s);
                store(u[i]+j,_mm256_fnmadd_pd(d,load(u[p+3]+j),s));
            }
        }
    }

    // Invert U. Solve a four-column block and update the remaining columns
    // of each inverse row together, reusing the pivot rows while resident.
    alignas(32) double v[N][N]{};
    for(int i=0;i<N;++i) v[i][i]=u[i][i];
    for(int i=N-1;i>=0;--i) {
        int k=i+1;
        for(;k<N && (k&3);++k) {
            V w=splat(u[i][k]);
            for(int j=k&~3;j<N;j+=4)
                store(v[i]+j,_mm256_fmadd_pd(w,load(v[k]+j),load(v[i]+j)));
        }
        for(;k<N;k+=4) {
            V a=splat(u[i][k]),b=splat(u[i][k+1]),c=splat(u[i][k+2]),d=splat(u[i][k+3]);
            for(int j=k;j<N;j+=4) {
                V s=_mm256_fmadd_pd(a,load(v[k]+j),load(v[i]+j));
                s=_mm256_fmadd_pd(b,load(v[k+1]+j),s);
                s=_mm256_fmadd_pd(c,load(v[k+2]+j),s);
                store(v[i]+j,_mm256_fmadd_pd(d,load(v[k+3]+j),s));
            }
        }
        double d=-u[i][i];
        int j=i+1;
        for(;j<N && (j&3);++j) v[i][j]*=d;
        for(;j<N;j+=4) store(v[i]+j,_mm256_mul_pd(splat(d),load(v[i]+j)));
    }

    // Form upper triangle of U^{-1} U^{-T}. Four adjacent target rows share
    // the same input vector. Mirror the rounded result once per entry.
    std::uint64_t needed=0;
    for(int i=0;i<N;++i) {
        bool safe=true;
        auto ambiguous=_mm256_setzero_si256();
        int j=i;
        for(;j<N && (j&3);++j) {
            V s=zero();
            for(int k=j&~3;k<N;k+=4) s=_mm256_fmadd_pd(load(v[i]+k),load(v[j]+k),s);
            const double entry=hsum(s)-(i==j);
            delta[j*N+i]=delta[i*N+j]=float(entry);
            if(i==j) safe &= wellRounded(entry,delta[i*N+i]);
            else ambiguous=_mm256_or_si256(ambiguous,nearMidpoint(splat(entry)));
        }
        for(;j<N;j+=4) {
            V a=zero(),b=a,c=a,d=a;
            for(int k=j;k<N;k+=4) {
                V w=load(v[i]+k);
                a=_mm256_fmadd_pd(w,load(v[j]+k),a);
                b=_mm256_fmadd_pd(w,load(v[j+1]+k),b);
                c=_mm256_fmadd_pd(w,load(v[j+2]+k),c);
                d=_mm256_fmadd_pd(w,load(v[j+3]+k),d);
            }
            V ab=_mm256_add_pd(_mm256_permute2f128_pd(a,b,0x20),_mm256_permute2f128_pd(a,b,0x31));
            V cd=_mm256_add_pd(_mm256_permute2f128_pd(c,d,0x20),_mm256_permute2f128_pd(c,d,0x31));
            V entries=_mm256_permute4x64_pd(_mm256_hadd_pd(ab,cd),0xd8);
            if(i==j) {
                entries=_mm256_sub_pd(entries,_mm256_setr_pd(1.,0.,0.,0.));
                double diag=_mm_cvtsd_f64(_mm256_castpd256_pd128(entries));
                safe &= wellRounded(diag,float(diag));
            }
            ambiguous=_mm256_or_si256(ambiguous,nearMidpoint(entries));
            _mm_storeu_ps(delta+i*N+j,_mm256_cvtpd_ps(entries));
            for(int t=0;t<4;++t) delta[(j+t)*N+i]=delta[i*N+j+t];
        }
        if(!safe || !_mm256_testz_si256(ambiguous,ambiguous)) needed|=1ULL<<i;
    }
    return !needed || repair(source,delta,halfPeriod,needed);
}
}
