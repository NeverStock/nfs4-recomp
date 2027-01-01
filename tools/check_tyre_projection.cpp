// Compile against the generated handheld geometry.cpp with dead code elimination.
#include "geometry.cpp"
#include <cassert>
#include <cstdio>
#include <random>

int main(){
    using namespace nfs4vita::geometry;
    std::mt19937 rng(271);
    unsigned rejected=0;
    for(unsigned i=0;i<200000;++i){
        PreviewTransform pose{};
        for(auto& r:pose.rotation)r=int16_t(rng());
        for(auto& t:pose.translation)t=i%4?int16_t(rng()):int32_t(rng());
        pose.h=i%5?256u:uint16_t(rng());
        pose.ox=int32_t(rng());pose.oy=int32_t(rng());
        int16_t a[3],b[3];
        for(auto& x:a)x=int16_t(rng());
        for(auto& x:b)x=int16_t(rng());
        if(i%16==0){
            std::fill_n(pose.rotation,9,0);
            pose.translation[0]=0;
            pose.translation[2]=int(i/16%6)-2;
            pose.h=i%32?0:256;
        }
        unsigned char bytes[16]{};
        std::memcpy(bytes,a,6);
        std::memcpy(bytes+8,b,6);
        const auto first=calculate_preview(pose,a),second=calculate_preview(pose,b);
        const auto expected=skid_pair(first,second);
        TyreProjection partial;
        SkidPair actual{};
        partial.classify(pose,bytes,actual);
        assert(actual.depth==expected.depth&&actual.sides==expected.sides);
        rejected+=actual.sides!=3;
        partial.emit(pose,bytes,actual);
        static_assert(sizeof(actual.vertices)==8*sizeof(float));
        assert(std::memcmp(actual.vertices,expected.vertices,sizeof(actual.vertices))==0);
    }
    std::printf("PASS 200000 pairs, %u outside a horizontal plane, matching depth, side tests and vertex bits\n",rejected);
}
