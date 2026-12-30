#include "game.hpp"
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#include <psp2/display.h>
#endif
#ifdef NFS4_INDEPENDENT_SIM
#include "simulation_loop.hpp"
#endif
#include "phase.hpp"
#include "platform.hpp"
#include "raster.hpp"
#include "renderer.hpp"
#include "draw_packet.hpp"
#include <algorithm>
#include <vector>

namespace nfs4vita {
u16 vram[512][1024];
u32 gpu_draw_env[7]{0,0,0,0,0x7ffff,0,0};
static unsigned origin_x=0,origin_y=0,disp_w=320,disp_h=240;
static bool rgb24=false;
static int horizontal_cycles=2560,vertical_lines=240;
static u32 crt_mode=1;
void gpu_display_control(unsigned op,u32 value){
    if(op==5){origin_x=value&1023;origin_y=(value>>10)&511;}
    if(op==6)horizontal_cycles=int((value>>12)&4095)-int(value&4095);
    if(op==7)vertical_lines=int((value>>10)&1023)-int(value&1023);
    if(op==8)crt_mode=value;
    const int divisors[]={10,8,5,4};
    const int divider=crt_mode&64?7:divisors[crt_mode&3];
    const int w=std::clamp(((horizontal_cycles/divider+2)&~3),0,1024);
    const int h=std::clamp(vertical_lines*(crt_mode&4?2:1),0,512);
    if(w&&h){
        disp_w=w;disp_h=h;rgb24=crt_mode&16;
        graphics_view(origin_x,origin_y,w,h,rgb24);
    }
}
static u32 video_mode=0;
static u32 command[12],address[12],count=0,needed=0,image_index=0,image_size=0;
static unsigned image_x,image_y,image_w;
static bool downloading=false,polyline=false;
void gpu_boot_reset(){count=needed=image_index=image_size=0;downloading=polyline=false;}
u32 gpu_read_data(u32 previous){
    if(!downloading)return previous;
    u32 result=0;
    for(unsigned i=0;i<2 && image_index<image_size;++i,++image_index)
        result|=u32(vram[(image_y+image_index/image_w)&511][(image_x+image_index%image_w)&1023])<<(16*i);
    if(image_index==image_size)downloading=false;
    return result;
}
// An image can start in the middle of DMA and finish on the low half of
// its last word. Consume the padding halfword while leaving the next command
// in the caller's stream. VRAM wraps at the physical row and screen edges.
unsigned upload_vram_words(const u8* bytes,unsigned available){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    if(downloading||image_index>=image_size||!available)return 0;
    const unsigned words=std::min(available,(image_size-image_index+1)/2);
    unsigned left=std::min(words*2,image_size-image_index);
    unsigned row=image_index/image_w,col=image_index%image_w;
    image_index+=left;
    while(left){
        const unsigned x=(image_x+col)&1023;
        const unsigned n=std::min({left,image_w-col,1024-x});
        std::memcpy(&vram[(image_y+row)&511][x],bytes,n*2);
        bytes+=n*2;left-=n;col+=n;
        if(col==image_w){col=0;++row;}
    }
    if(image_index==image_size)graphics_vram_change(image_x,image_y,image_w,image_size/image_w);
    return words;
}
void gpu_boot_command(u32 word,u32 *draw_env){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    if(!downloading && image_index<image_size){
        for(unsigned i=0;i<2 && image_index<image_size;++i,++image_index)
            vram[(image_y+image_index/image_w)&511][(image_x+image_index%image_w)&1023]=u16(word>>(16*i));
        if(image_index==image_size)graphics_vram_change(image_x,image_y,image_w,image_size/image_w);
        return;
    }
    if(polyline && count==2 && (word&0xf000f000)==0x50005000){polyline=false;count=0;return;}
    if(!count){
        const unsigned op=word>>24;
#ifdef NFS4_DIRECT_DRAWS
        if(op>=0x20&&op<0x80)direct::legacy("GP0 primitive",word);
#endif
        if(op==0 || op==1)return;
        if(op>=0xe1 && op<=0xe6){draw_env[op-0xe0]=word&0xffffff;return;}
        if(op==2||(op>=0xa0&&op<0xe0))needed=3;
        else if(op>=0x80&&op<0xa0)needed=4;
        else if(op>=0x20&&op<0x80)needed=primitive_size(op);
        else unavailable("GPU GP0 primitive",word);
    }
    address[count]=current_packet_word;command[count++]=word;
    if(count<needed)return;
    count=0;
    const unsigned op=command[0]>>24;
    if(op>=0x20&&op<0x80){
        draw_packet(command,address,draw_env);
        if(op>=0x40&&op<0x60&&(op&8)){
            if(op&16)command[0]=(op<<24)|(command[2]&0xffffff);
            command[1]=command[needed-1];count=2;polyline=true;
        }
        return;
    }
    unsigned x=command[1]&1023,y=(command[1]>>16)&511;
    const unsigned dim=command[op>=0x80&&op<0xa0?3:2];
    unsigned w=dim&1023,h=(dim>>16)&511;
    if(op>=0xa0&&op<0xe0){downloading=op>=0xc0;image_x=x;image_y=y;image_w=w?w:1024;image_index=0;image_size=image_w*(h?h:512);return;}
    if(op>=0x80&&op<0xa0){
        const unsigned dx=command[2]&1023,dy=(command[2]>>16)&511;
        w=w?w:1024;h=h?h:512;
        std::vector<u16> copy(w*h);
        for(unsigned j=0;j<h;++j)for(unsigned i=0;i<w;++i)copy[j*w+i]=vram[(y+j)&511][(x+i)&1023];
        for(unsigned j=0;j<h;++j)for(unsigned i=0;i<w;++i)vram[(dy+j)&511][(dx+i)&1023]=copy[j*w+i];
        graphics_vram_change(dx,dy,w,h);
        return;
    }
    if(op==2){x&=~15u;w=(w+15)&~15u;}
    else {x+=draw_env[5]&2047;y+=(draw_env[5]>>11)&2047;}
    const u32 rgb=command[0];
    const u16 p=((rgb>>3)&31)|((rgb>>6)&992)|((rgb>>9)&31744);
    const unsigned left=x&1023,first=std::min(w,1024u-left);
    for(unsigned j=0;j<h;++j){
        auto* row=vram[(y+j)&511];
        std::fill_n(row+left,first,p);std::fill_n(row,w-first,p);
    }
    graphics_vram_fill(x,y,w,h,p);
}

// These are the PS1 upload/readback pixels. The 3D render target is separate.
void read_boot_frame(u32 *dst,unsigned pitch,unsigned width,unsigned height){
    const unsigned fit_width=std::min(width,height*4/3);
    const unsigned fit_height=std::min(height,width*3/4);
    const unsigned x0=(width-fit_width)/2,y0=(height-fit_height)/2;
    for(unsigned y=0; y<height; ++y){
        std::fill_n(dst+y*pitch,width,0xff000000u);
        if(y<y0 || y>=y0+fit_height)continue;
        auto row=vram[(origin_y+(y-y0)*disp_h/fit_height)&511];
        for(unsigned x=0;x<fit_width;++x){
            const unsigned sx=x*disp_w/fit_width;
            u32 result;
            if(rgb24){
                auto byte=[&](unsigned i){return u32((row[(i/2)&1023]>>((i&1)*8))&255);};
                const unsigned i=origin_x*2+sx*3;
                result=byte(i)|(byte(i+1)<<8)|(byte(i+2)<<16);
            } else {
                const u16 p=row[(origin_x+sx)&1023];
                auto expand=[](unsigned v){return (v<<3)|(v>>2);};
                result=expand(p&31)|(expand((p>>5)&31)<<8)|(expand((p>>10)&31)<<16);
            }
            dst[y*pitch+x0+x]=0xff000000u|result;
        }
    }
}
struct Rect {int x,y,w,h;};
// Keep the position of each guest word so geometry tracking can recover the
// subpixel coordinates corresponding to this exact packet in the ordering table.
u32 current_packet_word=0;
static void submit_gpu_span(Memory& m,u32 base,unsigned remaining,const u8* packed){
    while(remaining){
        if(packed&&!downloading&&image_index<image_size){
            const unsigned consumed=upload_vram_words(packed,remaining);
            remaining-=consumed;base+=4*consumed;packed+=4*consumed;continue;
        }
        u32 word;
        if(packed)std::memcpy(&word,packed,4);else word=m.ReadU32(base);
        const unsigned op=word>>24;
#ifdef NFS4_DIRECT_DRAWS
        if(!count&&!polyline&&(downloading||image_index>=image_size)&&op>=0x20&&op<0x80)
            direct::legacy("DMA primitive",base);
#endif
        // Complete fixed-size primitives may go straight to the native renderer.
        // The FIFO still owns partial packets, polylines and image transfers.
        if(!count&&!polyline&&(downloading||image_index>=image_size)&&op>=0x20&&op<0x80&&
           !(op>=0x40&&op<0x60&&(op&8))){
            unsigned n=primitive_size(op);
            if(n<=remaining){
                if(packed){
                    draw_packed_words(packed,base,gpu_draw_env);
                    packed+=4*n;
                }else{
                    command[0]=word;address[0]=base;
                    for(unsigned i=1;i<n;++i){address[i]=base+4*i;command[i]=m.ReadU32(address[i]);}
                    draw_packet(command,address,gpu_draw_env);
                }
                remaining-=n;base+=4*n;
                continue;
            }
        }
        current_packet_word=base;
        gpu_boot_command(word,gpu_draw_env);
        --remaining;base+=4;if(packed)packed+=4;
    }
    current_packet_word=0;
}
void submit_gpu_words(Memory& m,u32 base,unsigned remaining){
    const auto* packed=remaining<=UINT32_MAX/4?m.mapped_span(base,remaining*4,false):nullptr;
    submit_gpu_span(m,base,remaining,packed);
}
void LibGpu_DrawPrim(Cpu& c,Memory& m){
#ifdef NFS4_DIRECT_DRAWS
    direct::legacy("DrawPrim",c.A0);
#endif
    submit_gpu_words(m,c.A0+4,m.ReadU32(c.A0)>>24);
}
void submit_gpu_ordering_table(Memory& m,u32 addr,bool require_end){
#ifdef NFS4_DIRECT_DRAWS
    direct::legacy("OT traversal",addr);
#endif
    constexpr unsigned ram_size=0x200000;
    // Links stay in guest RAM even when an opaque road payload is deferred.
#ifdef NFS4_PROJECTED_PRECISION
    const bool native=native_polygons_enabled();
    const auto* ram=m.ordering_ram();
#else
    const auto* ram=m.mapped_span(0,ram_size,false);
#endif
    addr&=0x1ffffc;
    for(unsigned guard=0;guard<0x100000;++guard){
        u32 header;
#ifdef NFS4_PROJECTED_PRECISION
        if(native)header=m.ordering_header(ram,addr);
        else
#endif
            std::memcpy(&header,ram+addr,4);
        const unsigned words=header>>24;
        bool drawn=false;
#ifdef NFS4_PROJECTED_PRECISION
        if(native&&words){
            if(count||polyline||(!downloading&&image_index<image_size))m.flush_draw_packets();
            else if(const auto* polygon=native_polygon_at(m,addr,words)){
                draw_native_polygon(*polygon,addr+4,gpu_draw_env);
                drawn=true;
            }
        }
#endif
        if(words&&!drawn){
            const unsigned base=addr+4;
            if(words<=(ram_size-base)/4){
                const u8* payload=ram+base;
#ifdef NFS4_PROJECTED_PRECISION
                if(native)payload=m.mapped_span(base,words*4,false);
#endif
                submit_gpu_span(m,base,words,payload);
            }else submit_gpu_words(m,base,words);
        }
        const u32 next=header&0xffffff;
        if(next&0x800000){current_packet_word=0;return;}
        addr=next&0x1ffffc;
    }
    if(require_end)unavailable("cyclic ordering table",addr);
}
void LibGpu_DrawOTag(Cpu& c,Memory& m){
    RaceWorkScope measure(RaceWork::CommandList);
    ScopedPhase timing(Phase::Packets);
    submit_gpu_ordering_table(m,c.A0,true);
}
void LibGpu_PutDrawEnv(Cpu& c,Memory& m){
#ifdef NFS4_DIRECT_DRAWS
    direct::put_environment(m,c.A0);
    c.V0=c.A0;
    return;
#endif
    u32 env=c.A0;
    auto s=[&](unsigned o){return int(int16_t(m.ReadU16(env+o)));};
    auto gp=[&](u32 w){m.WriteU32(0x1f801810,w);};
    const int x=s(0),y=s(2),w=s(4),h=s(6),ox=s(8),oy=s(10);
    gp(0xe3000000u|(x&1023)|((y&1023)<<10));
    gp(0xe4000000u|((x+w-1)&1023)|(((y+h-1)&1023)<<10));
    gp(0xe5000000u|(ox&2047)|((oy&2047)<<11));
    gp(0xe1000000u|(m.ReadU8(env+23)?1024:0)|(m.ReadU8(env+22)?512:0)|(m.ReadU16(env+20)&0x9ff));
    gp(0xe2000000u|(((s(14)&255)>>3)<<15)|(((s(12)&255)>>3)<<10)|((((-s(18))&255)>>3)<<5)|(((-s(16))&255)>>3));
    gp(0xe6000000u);
    if(m.ReadU8(env+24)){
        gp(0x60000000u|(m.ReadU32(env+25)&0xffffff));
        gp(u16(x-ox)|(u32(u16(y-oy))<<16));gp(u16(w)|(u32(u16(h))<<16));
    }
    c.V0=c.A0;
}
static Rect rect(Memory& m,u32 a){
    return {int16_t(m.ReadU16(a)),int16_t(m.ReadU16(a+2)),
            std::clamp(int(int16_t(m.ReadU16(a+4))),0,1024),
            std::clamp(int(int16_t(m.ReadU16(a+6))),0,512)};
}
void LibGpu_ClearImage(Cpu& c,Memory& m){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    const auto r=rect(m,c.A0); const u16 p=((c.A1&248)>>3)|((c.A2&248)<<2)|((c.A3&248)<<7);
    for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x)vram[(r.y+y)&511][(r.x+x)&1023]=p;
    graphics_vram_change(r.x,r.y,r.w,r.h);
    c.V0=0;
}
void LibGpu_LoadImage(Cpu& c,Memory& m){
    const auto r=rect(m,c.A0); u32 src=c.A1;
    const auto* packed=m.mapped_span(src,2u*r.w*r.h,false);
#if (defined(NFS4_INDEPENDENT_SIM) || defined(__SWITCH__)) && defined(NFS4_DIRECT_DRAWS)
    // The colour selector reissues the car CLUTs on the next tick. Only
    // the producer writes VRAM. Identical palette rows outside the menu
    // targets need neither a barrier nor a material invalidation.
    // Draw_StopFrame already cleared Display_MenuModelFrame by the time
    // DrawC_MenuColorData runs. This bank is above both framebuffers.
    if(packed&&!Display_RaceActive&&r.h==1&&r.w==16&&
       r.y>=480&&r.y<512&&r.x>=640&&r.x<=1008&&
       !std::memcmp(vram[r.y]+r.x,packed,32)){
        c.V0=0;return;
    }
#endif
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    // Previously visited screens often reinstall the same atlas tiles.
    // Keep the cache only on an exact match outside both render targets.
    if(packed&&!Display_RaceActive&&r.x>=512&&r.y>=0&&r.w>0&&r.h>0&&
       r.w<=1024-r.x&&r.h<=512-r.y){
        bool equal=true;
        for(int y=0;y<r.h;++y){
            if(std::memcmp(vram[r.y+y]+r.x,packed+2*y*r.w,2*r.w)){
                equal=false;break;
            }
        }
        if(equal){
            bool graphics_texture_only(int,int,int,int);
            if(graphics_texture_only(r.x,r.y,r.w,r.h)){c.V0=0;return;}
        }
    }
#endif
#endif
    if(packed){
        const unsigned x=unsigned(r.x)&1023;
        const int first=std::min(r.w,1024-int(x));
        for(int y=0;y<r.h;++y,packed+=2*r.w){
            auto* row=vram[(r.y+y)&511];
            std::memcpy(row+x,packed,2*first);
            if(first<r.w)std::memcpy(row,packed+2*first,2*(r.w-first));
        }
    }else for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x,src+=2)vram[(r.y+y)&511][(r.x+x)&1023]=m.ReadU16(src);
    graphics_vram_change(r.x,r.y,r.w,r.h);
    c.V0=r.w&&r.h?0:0xffffffffu;
}
void LibGpu_StoreImage(Cpu& c,Memory& m){
    const auto r=rect(m,c.A0); u32 dest=c.A1;
#ifdef __SWITCH__
    if(Display_RaceActive&&c.RA==0x800b4384u&&r.w==5&&r.h==5&&c.S1<2){
        void graphics_sun_probe(Memory&,u32,u32);
        graphics_sun_probe(m,dest,0x80121568+4*c.S1);c.V0=0;return;
    }
#endif
#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
    // FlareThing checks the white marker in the previous 5x5 patch. The
    // race is rendered into GXM surfaces, never into the emulated VRAM.
    // Read the already displayed buffer without a GPU fence or full copy.
    if(Display_RaceActive&&c.RA==0x800b4384u&&r.w==5&&r.h==5&&c.S1<2){
        SceDisplayFrameBuf fb{};
        fb.size=sizeof(fb);
        const bool valid=sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_IMMEDIATE)>=0&&
            fb.base&&fb.width&&fb.height&&fb.pitch>=fb.width&&fb.pixelformat==SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
        // Coordinates before adding the double-buffered VRAM page origin.
        const u32 mark=0x80121568+4*c.S1;
        const int x0=int(int16_t(m.ReadU16(mark+8)))-2;
        const int y0=int(int16_t(m.ReadU16(mark+10)))-2;
        unsigned white=0;
        // Screen coordinates are separable. Keep the original half-texel
        // integer rounding, signed clipping and full 25-sample footprint.
        unsigned columns[5]{},rows[5]{};
        if(valid)for(int i=0;i<5;++i){
            const unsigned sx=x0+i,sy=y0+i;
            if(sx<disp_w)columns[i]=(2*sx+1)*fb.width/(2*disp_w);
            if(sy<disp_h)rows[i]=((2*sy+1)*fb.height/(2*disp_h))*fb.pitch;
        }
        for(int y=0;y<5;y++)for(int x=0;x<5;x++){
            u16 sample=0;
            unsigned sx=x0+x,sy=y0+y;
            if(valid&&sx<disp_w&&sy<disp_h){
                const u32 rgb=static_cast<const u32*>(fb.base)[rows[y]+columns[x]];
                sample=((rgb>>3)&31)|((rgb>>6)&992)|((rgb>>9)&31744);
            }
            white+=sample==0x7fff;
            m.WriteU16(dest+2*(5*y+x),sample);
        }
        if(motion_capture_enabled()){
            static unsigned probes=0;
            if((probes++%30)==0)
                log_line("Sun probe scene %u xy %d %d view %u x %u display %d white %u/25",
                         graphics_scene_number(),x0+2,y0+2,disp_w,disp_h,int(valid),white);
        }
        c.V0=0;
        return;
    }
#endif
    auto* packed=m.mapped_span(dest,2u*r.w*r.h,true);
    if(packed){
        const unsigned x=unsigned(r.x)&1023;
        const int first=std::min(r.w,1024-int(x));
        for(int y=0;y<r.h;++y,packed+=2*r.w){
            const auto* row=vram[(r.y+y)&511];
            std::memcpy(packed,row+x,2*first);
            if(first<r.w)std::memcpy(packed+2*first,row,2*(r.w-first));
        }
    }else for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x,dest+=2)m.WriteU16(dest,vram[(r.y+y)&511][(r.x+x)&1023]);
    c.V0=r.w&&r.h?0:0xffffffffu;
}
void LibGpu_MoveImage(Cpu& c,Memory& m){
#ifdef NFS4_INDEPENDENT_SIM
    pipeline::acquire();
#endif
    const auto r=rect(m,c.A0);
#if ((defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)) || defined(__SWITCH__)) && defined(NFS4_DIRECT_DRAWS)
    // RPause_CopyBackToFrontBuffer. Only the native targets contain
    // race colour. All other moves still transfer guest texture data.
    if(c.RA==0x800ddb80&&Display_RaceActive&&graphics_pause_copy(r.x,r.y,r.w,r.h,c.A1,c.A2)){
        c.V0=0;
        return;
    }
#endif
    std::vector<u16> copy(r.w*r.h);
    for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x)copy[y*r.w+x]=vram[(r.y+y)&511][(r.x+x)&1023];
    for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x)vram[(c.A2+y)&511][(c.A1+x)&1023]=copy[y*r.w+x];
    graphics_vram_change(c.A1,c.A2,r.w,r.h);
    c.V0=r.w&&r.h?0:0xffffffffu;
}
void LibGpu_PutDispEnv(Cpu& c,Memory& m){
    const auto r=rect(m,c.A0);
    if(r.w&&r.h){origin_x=r.x;origin_y=r.y;disp_w=r.w;disp_h=r.h;rgb24=m.ReadU8(c.A0+17)!=0;graphics_view(r.x,r.y,r.w,r.h,rgb24);}
    if(Display_RaceActive)present_boot_image();
    c.V0=c.A0;
}
void LibGpu_DrawSync(Cpu& c,Memory&){c.V0=0;}
void LibGpu_SetVideoMode(Cpu& c,Memory&){c.V0=video_mode;video_mode=c.A0!=0;}
void LibGpu_GetVideoMode(Cpu& c,Memory&){c.V0=video_mode;}
}
