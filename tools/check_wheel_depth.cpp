// clang++ -std=c++17 -O2 -DNFS4_DESKTOP_MESH -Ivita tools/check_wheel_depth.cpp vita/scene_meshes.cpp vita/scene_geometry.cpp -o check-wheel-depth
#include "vehicle_source.hpp"
#include "gxm/wheel_clip.hpp"
#include <cassert>
#include <cstdio>

using namespace nfs4vita;
using namespace nfs4::graphics::wheel_depth;
using scene_geometry::SceneMemory;

static std::array<u8,2*1024*1024> ram{};
template<class T> static void put(u32 address,T x){
    std::memcpy(ram.data()+(address&(ram.size()-1)),&x,sizeof(x));
}
static void put_mesh(u32 addr,int edge,int radius){
    put(addr,u16(2));
    put(addr+16,addr+32);
    const int16_t coords[]={int16_t(edge),0,int16_t(radius),int16_t(edge),0,int16_t(-radius)};
    std::memcpy(ram.data()+addr+32,coords,sizeof(coords));
}

int main(){
    constexpr u32 owner=0x4000,base=0x5000,axes=0x6000,pos=0x7000,skin=0x8000,tyre=0x8100;
    SceneMemory m(ram.data(),unsigned(ram.size()));
    static_assert(!is_wheel(46)&&is_wheel(47)&&is_wheel(56)&&!is_wheel(57));
    for(unsigned region:{0u,1u})for(unsigned model=0;model<50;++model){
        put(owner+0x842,u8(region<<7));
        put(owner+0x8bc,u16(model));
        put(0x80117bc0+4*(model+50*region),base);
        for(unsigned slot=47;slot<=56;++slot){
            const int sign=(slot&1)?-1:1;
            const unsigned flank=slot>=55||slot==51||slot==52?0:(sign<0?41:42);
            // Low detail models need the unsplit shell, even without a liner.
            std::memset(ram.data()+0x117b64,0,57);
            put(0x80117b64+flank,u8(1));
            put(0x80117b64+slot,u8(1));
            put(base+4*flank,skin);
            put(base+4*slot,tyre);
            put_mesh(skin,sign*216,135);
            put_mesh(tyre,sign*30,78);
            // View from the near side, with non-square screen scales.
            const CameraSpaceTransform body={{{0,0,float(-sign)},{0,-.85f,0},{.75f,0,0},{0,0,1400}}};
            for(int i=0;i<12;++i){
                const u32 address=i<9?axes+flank*36+4*i:pos+flank*12+4*(i-9);
                put(address,int32_t(body[i/3][i%3]*(i<9?65536:256)*(i%3==1?-1:1)));
            }
            CameraSpaceTransform wheel=body;
            wheel[3][2]-=170;
            auto sample=[&](){return offset(VehicleSource{m},owner,slot,axes+slot*36,pos+slot*12,tyre,wheel);};
            // Test the plane used by both native renderers. The scalar
            // path below is also used by the translucent arch material.
            for(float steer:{-.36f,0.f,.36f}){
                const float c=std::cos(steer),s=std::sin(steer);
                const float direction=float(-sign);
                const Vec axis={-.75f*s,0,direction*c};
                const Vec forward={.75f*c,0,direction*s};
                float first=0;
                for(int tick=0;tick<32;++tick){
                    const float angle=tick*.19634954f;
                    auto steered=wheel;
                    steered[0]=axis;
                    for(int k=0;k<3;++k){
                        steered[1][k]=body[1][k]*std::cos(angle)+forward[k]*std::sin(angle);
                        steered[2][k]=forward[k]*std::cos(angle)-body[1][k]*std::sin(angle);
                    }
                    Vec gradient{};
                    const nfs4::graphics::VehiclePart part{owner,slot,axes+slot*36,pos+slot*12,tyre};
                    float centre=0;
                    std::array<float,4> clip{};
                    // A stationary hub still needs the full per-vertex depth adjustment.
                    assert(!part.present(VehicleSource{m},{},steered,centre,gradient,clip));
                    const Vec top={sign*30.f,78.f*std::cos(angle),-78.f*std::sin(angle)};
                    const float rim=centre+dot(gradient,top),foot=centre-dot(gradient,top);
                    assert(rim<centre&&centre<foot&&foot>0);
                    assert(170+30*c+78*std::abs(s)+rim<216);
                    if(!tick)first=rim;
                    assert(std::abs(first-rim)<.001f);
                }
            }
            const float straight=sample();
            assert(std::abs(straight-24.4f)<.001f);
            std::swap(wheel[1],wheel[2]);
            assert(std::abs(sample()-straight)<.001f);
            wheel[0][2]*=.96f;
            wheel[2][2]=.28f;
            assert(sample()>straight&&sample()<=.65f*78);
            // The same valid geometry on the far side must stay occluded.
            auto farBody=body;
            farBody[0][2]*=-1.f;
            auto farWheel=farBody;
            farWheel[3][2]+=170;
            assert(clearance(sign,farBody,points(m,skin),farWheel,points(m,tyre))==0);
            Vec farGradient={};
            assert(clearance(sign,farBody,points(m,skin),farWheel,points(m,tyre),&farGradient)==0);
            assert(farGradient==Vec{});
            auto close=body;
            close[3][2]=400;
            auto nearWheel=close;
            nearWheel[3][2]-=170;
            const float bias=clearance(sign,close,points(m,skin),nearWheel,points(m,tyre));
            assert(bias>0&&bias<=.04f*nearWheel[3][2]);
            auto collapsed=body;
            collapsed[1]=collapsed[0];
            assert(clearance(sign,collapsed,points(m,skin),wheel,points(m,tyre))==0);
            CameraSpaceTransform headOn={{{.75f,0,0},{0,-.85f,0},{0,0,1},{0,0,1400}}};
            auto endView=headOn;
            endView[3][0]=sign*170*.75f;
            assert(clearance(sign,headOn,points(m,skin),endView,points(m,tyre))==0);
            wheel=body;
            put_mesh(tyre,sign*200,78);
            assert(sample()>=straight&&sample()<=straight+2.f);
            Vec rear{};
            const float rearCentre=offset(VehicleSource{m},owner,slot,axes+slot*36,pos+slot*12,tyre,wheel,&rear);
            assert(rearCentre+78*rear[1]<0&&rearCentre-78*rear[1]>0);
            put(tyre,u16(257));
            assert(offset(VehicleSource{m},owner,slot,axes+slot*36,pos+slot*12,tyre,wheel,&rear)==0&&rear==Vec{});
            assert(sample()==0);
            put(base+4*slot,0u);
            assert(sample()==0);
        }
        put(0x80117bc0+4*(model+50*region),0u);
    }
    // Oblique view under cornering load. At the opening the outside
    // shoulder must stay behind the skin, even when the tyre is turned
    // towards the camera and the hub sits higher on a lowered suspension.
    const u32 shade=0x8200;
    for(int sign:{-1,1}){
        put_mesh(tyre,sign*29,78);
        put_mesh(skin,sign*213,95);
        put_mesh(shade,sign*197,79);
        for(float view:{.56f,.68f,.8f}){
            const float z=std::sqrt(1-view*view);
            const Vec lateral={.75f*z,0,-sign*view},forward={.75f*view,0,sign*z};
            CameraSpaceTransform body={{lateral,{0,-.85f,0},forward,{0,200,1300}}};
            for(float lock:{-.36f,.36f}){
                const float s=std::sin(lock),c=std::cos(lock);
                float prior=0;
                for(float height:{-78.f,-44.f,-28.f,0.f,18.f}){
                    float start=0;
                    for(int step=0;step<32;++step){
                        const float a=step*.19634954f;
                        auto wheel=body;
                        for(int j=0;j<3;++j){
                            wheel[3][j]+=body[0][j]*sign*172+height*body[1][j];
                            wheel[0][j]=c*body[0][j]-s*body[2][j];
                            float tangent=s*body[0][j]+c*body[2][j];
                            wheel[1][j]=body[1][j]*std::cos(a)+tangent*std::sin(a);
                            wheel[2][j]=tangent*std::cos(a)-body[1][j]*std::sin(a);
                        }
                        Vec g{};
                        std::array<float,4> clip{};
                        auto centre=clearance(float(sign),body,points(m,skin),wheel,points(m,tyre),&g,points(m,shade),&clip);
                        const auto normal=cross(body[1],body[2]);
                        const float inv=1/dot(normal,body[0]);
                        const float outer=172+29*c;
                        const float ray=(-sign*dot(normal,body[3])*inv-outer)/
                            std::sqrt(dot(wheel[3],wheel[3])*dot(normal,normal)*inv*inv);
                        const float h=std::max(0.f,-height/78);
                        Vec bottom={sign*29.f,-78*std::cos(a),78*std::sin(a)};
                        if(height>-78){
                            const float h0=clip[0]*bottom[0]+clip[1]*bottom[1]+clip[2]*bottom[2];
                            assert(std::abs(clip[3]+h0-(.06f*78-height+78))<.001f);
                            assert(clip[3]-h0<0);
                        }else assert((clip==std::array<float,4>{}));
                        float foot=centre+dot(g,bottom);
                        float atLip=centre*(1+h)-foot*h;
                        float shoulder=outer+78*std::abs(s)*std::sqrt(1-h*h);
                        assert(foot>=-.001f);
                        if(h<1)assert(shoulder+atLip*ray<197.f);
                        if(height>=0)assert(centre<-78.f&&2*centre-foot<-156.f);
                        if(step==0){
                            assert(centre<=prior+.001f);
                            prior=start=centre;
                        }else assert(std::abs(centre-start)<.001f);
                    }
                }
            }
        }
    }
    // The native GXM stream keeps the lower half of a wheel rigid.
    // Both triangles share an edge and use a separate reflection stream.
    const mesh::Vertex quad[]={{-1,-1,0,1,0,0,0},{1,-1,0,1,1,0,0},
                              {1,1,0,1,1,1,0},{-1,1,0,1,0,1,0}};
    const mesh::Surface paint[]={{0,0,0},{1,0,0},{1,1,0xffffffff},{0,1,0xffffffff}};
    const u16 indices[]={0,1,2,0,2,3};
    std::vector<mesh::Vertex> clipped;
    mesh::clip_wheel(clipped,quad,indices,6,{0,-1,0,0},paint);
    assert(clipped.size()==9);
    float area=0;
    for(const auto& v:clipped){
        assert(v.y<=0&&v.y>=-1&&v.u==(v.x+1)/2&&v.v==(v.y+1)/2);
        assert(v.color==(v.y==0?0x80808080u:0u));
    }
    for(unsigned i=0;i<clipped.size();i+=3){
        auto a=clipped[i],b=clipped[i+1],c=clipped[i+2];
        area+=.5f*((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x));
    }
    assert(area==2);
    mesh::clip_wheel(clipped,quad,indices,6,{0,-1,0,-1});
    assert(clipped.empty());
    mesh::clip_wheel(clipped,quad,indices,6,{0,-1,0,1});
    assert(clipped.size()==6);
    // A different use of this part number must not move painted panels.
    put_mesh(skin,200,80);
    put(skin+2,u16(2));
    put(skin+24,skin+64);
    put(skin+66,u8(20));
    put(skin+78,u8(22));
    CameraSpaceTransform liner{};
    liner[0][2]=1;
    assert(liner_offset(m,skin,liner)<-80);
    liner[0][2]=0;
    assert(liner_offset(m,skin,liner)==0);
    liner[0][2]=-1;
    put(skin+78,u8(32));
    assert(liner_offset(m,skin,liner)==0);
    std::puts("Passed wheel slots 47-56, split and combined shells, both regions, spin, steering, compressed suspension and invalid meshes");
}
