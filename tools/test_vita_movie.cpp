// Standalone differential check. c++ -O2 -std=c++17 -Ivita tools/test_vita_movie.cpp
#include "movie_decode.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace nfs4vita::movie_decode;

static void reference(int* block, const int16_t* scale){
    int64_t temp[64];
    for(int pass=0;pass<2;++pass){
        for(int x=0;x<8;++x)for(int y=0;y<8;++y){
            int64_t sum=0;
            for(int z=0;z<8;++z)sum+=int64_t(block[y+8*z])*(scale[x+8*z]/8);
            temp[x+8*y]=(sum+4095)/8192;
        }
        std::copy_n(temp,64,block);
    }
}

int main(){
    std::mt19937 random(0x4ecc0);
    Transform transform{};
    for(int t=0;t<45000;++t){
        int src[64],test[64],cr[64],cb[64],y[64];
        int16_t scale[64];
        for(int j=0;j<64;++j){
            scale[j]=t<2?INT16_MIN:int16_t(random());
            src[j]=test[j]=t==0?-1024:t==1?1023:int(random()%2048)-1024;
            // Exercise exact .5 offsets, both signs, clipping and custom scales.
            int range=t%3?512:16384;
            y[j]=int(random()%(2*range+1))-range;
            cr[j]=t%5==3?250:int(random()%(2*range+1))-range;
            cb[j]=t%5==4?-125:int(random()%(2*range+1))-range;
        }
        transform.prepare(scale);
        transform.idct(test);
        reference(src,scale);
        assert(std::equal(src,src+64,test));
        const bool sign=t&1;
        uint8_t dst[1024]{};
        for(int q=0;q<4;++q)convert(cr,cb,y,(q&1)*8,q/2*8,dst,sign);
        for(int j=0;j<256;++j){
            int c=(j%16)/2+(j/32)*8;
            int luma=y[j%8+(j/16%8)*8];
            auto channel=[=](double offset){
                return uint8_t(std::clamp(int(std::nearbyint(luma+offset)),-128,127)^(sign?0:128));
            };
            assert(dst[4*j]==channel(1.402*cr[c]));
            assert(dst[4*j+1]==channel(-0.3437*cb[c]-0.7143*cr[c]));
            assert(dst[4*j+2]==channel(1.772*cb[c]));
        }
    }

    Output out;
    uint32_t slice[32];
    for(unsigned i=0;i<40;++i)out.push_back(i);
    assert(!out.transfer(nullptr,32) && !out.transfer(slice,41));
    assert(out.transfer(slice,32));
    for(unsigned i=0;i<32;++i)assert(slice[i]==i);
    out.compact();
    out.push_back(40);
    for(unsigned i=32;i<=40;++i)assert(out.pop()==i);
    assert(out.empty());
    std::puts("45000 IDCT blocks, 11520000 pixels, sliced FIFO passed");
}
