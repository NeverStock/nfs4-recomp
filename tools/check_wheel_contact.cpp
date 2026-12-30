// clang++ -std=c++17 -O2 -DNFS4_DESKTOP_MESH -Ivita tools/check_wheel_contact.cpp vita/scene_meshes.cpp vita/scene_geometry.cpp -o check-contact
#include "vehicle_source.hpp"
#include <cassert>
#include <cstdio>

using namespace nfs4vita;
using namespace nfs4::graphics::wheel_contact;
using scene_geometry::SceneMemory;

static std::array<u8,2*1024*1024> ram{};
static constexpr u32 owner=0x4000,table=0x5000,axes=0x6000,origins=0x7000;
template<class T> static void put(u32 address,T x){
    std::memcpy(ram.data()+(address&(ram.size()-1)),&x,sizeof(x));
}
static void matrix(unsigned slot,const CameraSpaceTransform& t){
    for(int i=0;i<12;++i){
        const auto addr=i<9?axes+slot*36+4*i:origins+slot*12+4*(i-9);
        put(addr,int32_t(t[i/3][i%3]*(i<9?65536:256)*(i%3==1?-1:1)));
    }
    put(0x80117b64+slot,u8(1));
}

int main(){
    SceneMemory memory(ram.data(),unsigned(ram.size()));
    const CameraSpaceTransform body={{{0,0,1},{0,-.875f,0},{.75f,0,0},{0,0,1400}}};
    put(owner+0x138,160*256);
    put(owner+0xa4,160*256);
    put(owner+0x154,65536);
    put(owner+0x110,65536);
    auto roll=[](float a){
        put(owner+0xf0,int32_t(65536*std::cos(a)));
        put(owner+0xf4,int32_t(65536*std::sin(a)));
        put(owner+0xfc,int32_t(-65536*std::sin(a)));
        put(owner+0x100,int32_t(65536*std::cos(a)));
    };
    // A view can start on a non-zero slot. The descriptor must recover
    // the same matrix and translation bases, even for split body meshes.
    auto part=[&](unsigned slot){
        return nfs4::graphics::VehiclePart{owner,slot,axes+36*slot,origins+12*slot,memory.ReadU32(table+4*slot)};
    };
    auto sample=[&](){return part(47).begin(VehicleSource{memory},nullptr);};
    for(unsigned model=0;model<50;++model)for(unsigned region:{0u,1u}){
        put(owner+0x842,u8(region<<7));
        put(owner+0x8bc,u16(model));
        put(0x80117bc0+4*(model+50*region),table);
        std::memset(ram.data()+0x117b64,0,57);
        matrix(model%2?41:0,body);
        CameraSpaceTransform wheels[4];
        for(unsigned j=0;j<4;++j){
            const unsigned slot=(j<2?49:51)+j+region*2;
            const int sign=(j&1)?1:-1;
            const bool axle=j>=2 && model%2;
            const u32 mesh=0x8000+slot*128;
            auto& wheel=wheels[j];
            wheel=body;
            wheel[3]=add(body[3],map(body,{axle?0.f:sign*160.f,-80,j<2?310.f:-310.f}));
            if(j<2)matrix(47+j,wheel);
            matrix(slot,wheel);
            put(table+4*slot,mesh);
            put(mesh,u16(2));put(mesh+16,mesh+32);
            const int offset=axle?sign*160:0;
            const int16_t pts[]={int16_t(offset-32),0,80,int16_t(offset+32),-80,0};
            std::memcpy(ram.data()+mesh+32,pts,sizeof(pts));
        }
        roll(0);
        const auto neutral=sample();
        auto t=body;
        assert(neutral.valid&&!neutral.apply(41,t)&&t==body);
        // A kerb reaches the left front tyre first. The other three
        // suspension samples and all body attachments must be unaffected.
        put(owner+0x28c,-160*256);put(owner+0x290,16*256);put(owner+0x294,310*256);
        put(owner+0x29c,65536);
        const auto kerb=sample();
        assert(kerb.contacts==1&&kerb.travel[0]==16&&kerb.after[0]==0);
        for(int i=1;i<4;++i)assert(kerb.travel[i]==0);
        put(owner+0x290,56*256);
        const auto bump=sample();
        assert(bump.contacts==1&&bump.travel[0]==56&&bump.after[0]==0);
        for(int i=1;i<4;++i)assert(bump.travel[i]==0);
        put(owner+0x290,16*256);
        // A full-rate render between two simulation ticks can see
        // a previous contact behind the rear axle. Keep that sample.
        put(owner+0x13c,540*256);
        put(owner+0x28c+3*0x30,160*256);put(owner+0x290+3*0x30,12*256);
        put(owner+0x294+3*0x30,-680*256);put(owner+0x29c+3*0x30,65536);
        const auto rear=sample();
        assert(rear.contacts==9&&rear.travel[3]==12&&rear.travel[0]==16);
        put(owner+0x29c+3*0x30,0);
        put(owner+0x28c,3000*256);
        assert(!sample().contacts);
        put(owner+0x29c,0);
        for(float angle:{-.32f,-.03f,.03f,.32f}){
            roll(angle);
            const auto physical=sample();
            assert(physical.valid);
            // The race draw path gets a scaled, rotated view. Make the
            // camera independent of the physics fallback by clearing roll.
            scene_geometry::TrackView view{};
            const float s=std::sin(angle),c=std::cos(angle);
            view.camera={int32_t(-1400*256*c),int32_t((160-1400*s)*256),0};
            for(int i=0;i<3;++i){
                view.axes[0][i]=int32_t(65536*(body[0][i]*c-body[1][i]*s));
                view.axes[1][i]=int32_t(65536*(body[0][i]*s+body[1][i]*c));
                view.axes[2][i]=int32_t(65536*body[2][i]);
            }
            roll(0);
            const auto pose=part(41).begin(VehicleSource{memory},&view);
            assert(pose.valid);
            for(unsigned j=0;j<4;++j)
                assert(std::abs(physical.before[j]-pose.before[j])<.05f);
            for(unsigned slot=0;slot<47;++slot){
                auto original=body;
                original[3]=add(body[3],map(body,{float(slot),35.f,-470.f}));
                auto actual=original;
                float depth=7.f;
                Vec slope{};
                std::array<float,4> clip{};
                const auto draw=part(slot);
                assert(!draw.present(VehicleSource{memory},pose,actual,depth,slope,clip));
                assert(actual==original && draw.controls_depth()==(slot==3||slot==5));
                if(!draw.controls_depth())assert(depth==7.f);
            }
            const CameraSpaceTransform dual={{{0,0,1},{0,-1/.875f,0},{1/.75f,0,0},{}}};
            for(unsigned j=0;j<4;++j){
                assert(pose.travel[j]>=-20.001f);
                auto wheel=wheels[j];
                const auto draw=part((j<2?49:51)+j+region*2);
                assert(draw.wheel()&&draw.controls_depth());
                float depth=0;
                Vec slope{};
                std::array<float,4> clip{};
                const bool moved=draw.present(VehicleSource{memory},pose,wheel,depth,slope,clip);
                assert(moved==(pose.travel[j]!=0));
                for(unsigned k=0;k<3;++k)assert(wheel[k]==wheels[j][k]);
                const auto motion=local(dual,sub(wheel[3],wheels[j][3]));
                assert(std::abs(motion[0])+std::abs(motion[2])<.001f);
                assert(std::abs(motion[1]-pose.travel[j])<.001f);
                if(j<2){
                    auto disc=wheels[j];
                    pose.apply(j+47,disc);
                    assert(disc==wheel);
                }
                // Project the actual transformed circumference back to world height.
                const Vec up={std::sin(angle),std::cos(angle),0};
                float low=1000;
                for(float side:{-32.f,32.f})for(int k=0;k<360;++k){
                    const float a=k*.017453293f;
                    const float axle=j>=2&&model%2?((j&1)?160.f:-160.f):0.f;
                    const auto p=add(sub(wheel[3],body[3]),map(wheel,{axle+side,80*std::sin(a),80*std::cos(a)}));
                    low=std::min(low,160+dot(local(dual,p),up));
                }
                assert(std::abs(low-pose.after[j])<.05f);
                // Even a hard landing beyond the old 1/4-radius cap must
                // leave the lowest point of the tyre on the support plane.
                assert(low>=-.05f);
                if(pose.before[j]<0)assert(std::abs(low)<.05f);
            }
        }
        roll(1.5f);
        assert(!sample().valid);
        roll(.1f);
        put(owner+0xa4,250*256);
        assert(!sample().valid);
        put(owner+0xa4,160*256);
        put(0x80117b64+47,u8(0));
        assert(!sample().valid);
    }
    std::puts("OK: 100 synthetic table entries, 100 kerbs, 400 rolls, 18800 unchanged attachment transforms, 1600 wheel envelopes, neutral, air, rollover and missing geometry");
}
