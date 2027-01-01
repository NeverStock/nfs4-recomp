// Compile with -DNFS4_DESKTOP_MESH for desktop NEON or SSE2, or -D__vita__ on ARM for Vita.
#include "../shared/graphics/wheel_depth.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

using namespace nfs4::graphics::wheel_depth;

int main(){
    std::mt19937 rng(83577);
    unsigned cases=0;
    for(unsigned n=0;n<=256;++n)for(unsigned offset=0;offset<8;++offset){
        std::vector<std::uint8_t> bytes(6*n+offset);
        Points points{bytes.empty()?nullptr:bytes.data()+offset,n};
        for(unsigned trial=0;trial<16;++trial){
            int left=32767,right=-32768,radius=0;
            for(unsigned i=0;i<n;++i){
                std::int16_t v[3];
                for(auto& c:v)c=std::int16_t(int(rng()%1025)-512);
                if(trial==0&&i+1==n)v[1]=-32768;
                if(trial==1&&i==0)v[0]=-32768;
                if(trial==2&&i+1==n)v[2]=32767;
                if(trial==3)v[0]=42;
                if(trial==4)v[0]=-37;
                if(trial==5)v[i%3]=-32768;
                if(trial==6)v[i%3]=32767;
                if(trial>=12)for(auto& c:v)c=std::int16_t(int(rng()%65536)-32768);
                std::memcpy(bytes.data()+offset+6*i,v,6);
                left=std::min(left,int(v[0]));
                right=std::max(right,int(v[0]));
                radius=std::max({radius,std::abs(int(v[1])),std::abs(int(v[2]))});
            }
            const auto b=tyre_bounds(points);
            assert(b.left==(n?left:0)&&b.right==(n?right:0)&&b.radius==radius);
            const float reach=2.25f*float(rng()%180);
            for(float side:{-1.f,1.f}){
                float y=float(int(rng()%65536)-32768)/64.f;
                float z=float(int(rng()%65536)-32768)/64.f;
                if(n&&trial%2==0){
                    const auto p=points[trial%n];
                    y=p[1]+side*reach;
                    z=p[2]-side*reach;
                }
                float expected=0;
                for(unsigned i=0;i<n;++i){
                    const auto p=points[i];
                    if(std::abs(p[2]-z)<=reach&&std::abs(p[1]-y)<=reach)
                        expected=std::max(expected,side*p[0]);
                }
                assert(arch_edge(points,side,y,z,reach)==expected);
                ++cases;
            }
        }
    }
    std::printf("PASS %u wheel scans including exact boundaries, signed extremes, tails and odd addresses\n",cases);
}
