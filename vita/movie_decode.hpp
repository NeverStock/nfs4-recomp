#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace nfs4vita::movie_decode {
// The MDEC output is drained in DMA-sized slices. Keep the storage for
// subsequent frames and only compact unread data when a new decode starts.
struct Output {
    std::vector<uint32_t> words;
    size_t first = 0;
    size_t size() const {return words.size()-first;}
    bool empty() const {return first==words.size();}
    void clear(){words.clear();first=0;}
    void compact(){
        if(first)words.erase(words.begin(),words.begin()+first);
        first=0;
    }
    void push_back(uint32_t word){words.push_back(word);}
    uint32_t pop(){
        const auto value=words[first++];
        if(empty())clear();
        return value;
    }
    bool transfer(void* dst, size_t n){
        if(!dst || !n || n>size())return false;
        std::memcpy(dst,words.data()+first,n*sizeof(uint32_t));
        first+=n;
        if(empty())clear();
        return true;
    }
};

struct Transform {
    alignas(16) int16_t coefficients[64];
    void prepare(const int16_t* scale){
        for(int i=0;i<64;++i)coefficients[i]=scale[i]/8;
    }
    // |input| <= 1024 and |coefficient| <= 4096. The two unscaled
    // sums fit in 26 and 28 signed bits plus the rounding bias.
    // Preserve truncation towards zero, including for negative sums.
    void idct(int* block) const {
        int temp[64];
        for(int pass=0;pass<2;++pass){
            const int* src=pass?temp:block;
            int* dst=pass?block:temp;
            for(int y=0;y<8;++y){
#ifdef __ARM_NEON
                int32x4_t lo=vdupq_n_s32(4095),hi=lo;
                for(int z=0;z<8;++z){
                    int16_t val=int16_t(src[y+8*z]);
                    if(!val)continue;
                    int16x8_t coeff=vld1q_s16(coefficients+8*z);
                    lo=vmlal_n_s16(lo,vget_low_s16(coeff),val);
                    hi=vmlal_n_s16(hi,vget_high_s16(coeff),val);
                }
                auto trunc13=[](int32x4_t n){
                    auto fix=vandq_s32(vshrq_n_s32(n,31),vdupq_n_s32(8191));
                    return vshrq_n_s32(vaddq_s32(n,fix),13);
                };
                vst1q_s32(dst+8*y,trunc13(lo));
                vst1q_s32(dst+8*y+4,trunc13(hi));
#else
                for(int x=0;x<8;++x){
                    int sum=4095;
                    for(int z=0;z<8;++z)sum+=src[y+8*z]*coefficients[x+8*z];
                    dst[x+8*y]=sum/8192;
                }
#endif
            }
        }
    }
};

// Four pixels share a chroma sample. Away from exact half steps the
// decimal coefficients give the same nearest integer for every integer Y.
// Resolve ties with the original floating-point expression (round to even).
inline void convert(const int* cr,const int* cb,const int* y,int xx,int yy,
                    uint8_t* dst,bool is_signed){
    const int mask=is_signed?0:128;
    for(int py=0;py<8;py+=2)for(int px=0;px<8;px+=2){
        const int c=(px+xx)/2+(py+yy)*4;
        int r=cr[c],b=cb[c];
        constexpr int bias=32768*10000+5000;
        int nr=bias+14020*r,ng=bias-3437*b-7143*r,nb=bias+17720*b;
        int dr=nr/10000-32768,dg=ng/10000-32768,db=nb/10000-32768;
        bool tie=nr%10000==0 || ng%10000==0 || nb%10000==0;
        for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
            int luma=y[px+dx+8*(py+dy)];
            int ri=luma+dr,gi=luma+dg,bi=luma+db;
            if(tie){
                ri=int(std::nearbyint(luma+1.402*r));
                gi=int(std::nearbyint(luma+(-0.3437*b-0.7143*r)));
                bi=int(std::nearbyint(luma+1.772*b));
            }
            auto* p=dst+4*(px+xx+dx+16*(py+yy+dy));
            p[0]=uint8_t(std::clamp(ri,-128,127)^mask);
            p[1]=uint8_t(std::clamp(gi,-128,127)^mask);
            p[2]=uint8_t(std::clamp(bi,-128,127)^mask);
        }
    }
}
}
