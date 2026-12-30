#if defined(__vita__) && defined(NFS4_DIRECT_DRAWS)
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/libime.h>
#include <psp2/sysmodule.h>
#include <psp2/io/stat.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/message_dialog.h>
#include <psp2/power.h>
#include <psp2/rtc.h>
#include <psp2/touch.h>
#include "feedback.hpp"
#include "sound.hpp"
#include "issue_ui.hpp"
#include "game.hpp"
#include "platform.hpp"
#include "controls.hpp"
#include <memory>
#include <new>
#include <cstring>

namespace nfs4vita {
unsigned direct_frame_number();
std::string audio_history_json();
namespace issues {
u32 paused_fields=0;
bool self_test=false;
namespace {
Memory* ram=nullptr;
SceTouchPanelInfo panel{};
Touch touch;
History history;
bool available=false;
constexpr char root[]="ux0:data/nfs4hs/reports";
constexpr char tests[]="ux0:data/nfs4hs/report-test";
constexpr unsigned limit=500;
using Text=std::array<SceWChar16,limit+1>;

static_assert(Hotkeys::r==SCE_CTRL_RTRIGGER&&Hotkeys::right==SCE_CTRL_RIGHT&&Hotkeys::down==SCE_CTRL_DOWN);
Hotkeys keys;
Event action=Event::None;
SDL_Texture *badge=nullptr,*notice=nullptr;
constexpr int note_width=412;
u32 note_started=0;
bool note_visible=false;
std::string last_saved;
bool show_list_test=false;

SDL_Texture* upload(SDL_Renderer* gpu,const u32* data,int w,int h){
    auto* tex=SDL_CreateTexture(gpu,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,w,h);
    if(tex){
        SDL_SetTextureBlendMode(tex,SDL_BLENDMODE_NONE);
        if(SDL_UpdateTexture(tex,nullptr,data,w*4)<0){SDL_DestroyTexture(tex);tex=nullptr;}
    }
    return tex;
}
void notify(SDL_Renderer* gpu,const std::string& text,u32 accent){
    constexpr int h=34;
    std::unique_ptr<u32[]> pixels(new(std::nothrow) u32[note_width*h]);
    if(!pixels)return;
    ui::Canvas c{pixels.get(),note_width,h};
    c.rect(0,0,note_width,h,ui::navy);c.rect(0,0,5,h,accent);
    c.text(16,10,text,accent,2,32);
    if(notice){sceGxmDisplayQueueFinish();SDL_DestroyTexture(notice);}
    notice=upload(gpu,pixels.get(),note_width,h);
    note_visible=notice!=nullptr;
    note_started=u32(sceKernelGetProcessTimeWide());
}

void draw_status(SDL_Renderer* gpu,u32 now){
    if(touch.enabled){
        if(!badge){
            std::array<u32,ui::badge_w*ui::badge_h> pixels;
            ui::badge({pixels.data(),ui::badge_w,ui::badge_h});
            badge=upload(gpu,pixels.data(),ui::badge_w,ui::badge_h);
        }
        SDL_Rect dest{width-ui::badge_w-12,10,ui::badge_w,ui::badge_h};
        if(badge)SDL_RenderCopy(gpu,badge,nullptr,&dest);
    }
    if(note_visible){
        if(now-note_started<4500000u){
            SDL_Rect dest{width-note_width-12,touch.enabled?44:10,note_width,34};
            SDL_RenderCopy(gpu,notice,nullptr,&dest);
        }else{
            // Keep the small texture alive until the next safe replacement.
            note_visible=false;
        }
    }
}

// Inspect pixels after scanout in the one-shot test. No GPU queue stalls
// for drawing the badge during ordinary play.
void check_status(){
    sceGxmDisplayQueueFinish();sceDisplayWaitVblankStart();
    SceDisplayFrameBuf fb{};fb.size=sizeof(fb);
    if(sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_IMMEDIATE)<0||!fb.base||
       fb.width!=width||fb.height!=height||fb.pitch<width){log_line("Issue overlay unavailable");return;}
    auto count=[&](int x,int y,int w,int h,u32 color){
        unsigned n=0;
        for(int j=0;j<h;++j)for(int i=0;i<w;++i){
            u32 v=static_cast<u32*>(fb.base)[(y+j)*fb.pitch+x+i];
            if(((v^color)&0xffffff)==0)++n;
        }
        return n;
    };
    const int left=width-ui::badge_w-12;
    log_line("Issue overlay dot %u label %u saved text %u",
             count(left,10,22,28,ui::green),count(left+22,10,92,28,ui::paper),
             count(width-note_width+2,44,note_width-14,34,ui::green));
}

Point touch_point(const SceTouchReport& s){
    return {std::clamp((int(s.x)-panel.minDispX)*width/(panel.maxDispX-panel.minDispX+1),0,width-1),
            std::clamp((int(s.y)-panel.minDispY)*height/(panel.maxDispY-panel.minDispY+1),0,height-1)};
}

Event read_touch(u32 now){
    static unsigned skip=0;
    if(!available||(!touch.enabled&&++skip%6))return Event::None;
    SceTouchData sample{};
    if(sceTouchPeek(SCE_TOUCH_PORT_FRONT,&sample,1)<=0)return Event::None;
    Point p[SCE_TOUCH_MAX_REPORT];
    const auto count=std::min<unsigned>(sample.reportNum,SCE_TOUCH_MAX_REPORT);
    for(unsigned i=0;i<count;++i)p[i]=touch_point(sample.report[i]);
    return touch.update(p,count,now);
}

std::string metadata(unsigned scene,bool world,bool movie,u32 tick){
    std::string s="  \"schema\":1,\n  \"title_id\":\"NFSH00004\",\n  \"renderer\":\"GXM\",\n";
    auto num=[&](const char* k,auto v){s+="  "+quote(k)+":"+std::to_string(v)+",\n";};
    s+="  \"build\":"+quote(__DATE__ " " __TIME__)+",\n";
    s+="  \"source\":"+quote(self_test?"self_test":"r_down")+",\n";
    s+="  \"surface\":"+quote(movie?"video":world?"world":"frontend")+",\n";
    num("width",width);num("height",height);
    num("game_frame",direct_frame_number());num("scene",scene);num("display_tick",tick);
    num("cpu_mhz",scePowerGetArmClockFrequency());num("gpu_mhz",scePowerGetGpuClockFrequency());
    s+="  \"present_intervals_us\":"+history.json()+",\n";
    s+="  \"audio_windows\":"+audio_history_json()+",\n";
    auto pad=pad_sample(0);
    num("buttons_pressed_psx",unsigned(u16(~pad.buttons)));
    s+="  \"sticks\":["+std::to_string(pad.lx)+","+std::to_string(pad.ly)+","+
       std::to_string(pad.rx)+","+std::to_string(pad.ry)+"],\n";
    num("race_active",int(Display_RaceActive));
    if(Display_RaceActive){
        constexpr unsigned setup=0x801144a4,cam=0x80110570;
        auto& m=*ram;
        const u32 track=m.ReadU32(setup+0x3c),car=m.ReadU32(0x80110d0c);
        num("track_slot",track&15);num("track_flags_raw",track);
        num("mode_raw",m.ReadU32(setup));num("laps",m.ReadU32(setup+4));
        num("mirror_raw",m.ReadU32(setup+0x2c));
        num("reverse_raw",m.ReadU32(setup+0x30));
        num("weather_raw",m.ReadU32(setup+0x48));num("night_raw",m.ReadU32(setup+0x54));
        num("camera_mode",m.ReadU16(cam+0x70));
        if(car&&!(car&3)&&(car&0x1fffffffu)<0x200000-0xac){
            num("player_x_raw",int32_t(m.ReadU32(car+0xa0)));
            num("player_y_raw",int32_t(m.ReadU32(car+0xa4)));
            num("player_z_raw",int32_t(m.ReadU32(car+0xa8)));
        }
    }
    return s;
}

bool save(const u32* image,const std::string& context,const std::string& description,
          const std::string& steps,const SceDateTime& date,std::string& id){
    const std::string dir=self_test?tests:root;
    sceIoMkdir(dir.c_str(),0777);
    char stamp[48];
    std::snprintf(stamp,sizeof(stamp),"%04u%02u%02u-%02u%02u%02u-%06u",
                  date.year,date.month,date.day,date.hour,date.minute,date.second,date.microsecond);
    std::string path,tmp;
    for(int n=0;;++n){
        if(n==100)return false;
        id=std::string(stamp)+"-"+std::to_string(n);
        path=dir+"/"+id;tmp=path+".part";
        SceIoStat st{};
        if(sceIoGetstat(path.c_str(),&st)>=0)continue;
        if(sceIoGetstat(tmp.c_str(),&st)>=0)continue;
        if(sceIoMkdir(tmp.c_str(),0777)>=0)break;
        return false;
    }
    const auto png=tmp+"/capture.png",json=tmp+"/report.json";
    std::string body="{\n  \"id\":"+quote(id)+",\n  \"local_time\":"+quote(stamp)+",\n"+
        "  \"description\":"+quote(description)+",\n  \"reproduction\":"+quote(steps)+",\n"+
        context+"  \"image\":\"capture.png\"\n}\n";
    bool ok=false;
    if(auto f=std::fopen(png.c_str(),"wb")){
        ok=write_png(f,image,body);
        ok=std::fclose(f)==0&&ok;
    }
    if(ok){
        ok=false;
        if(auto f=std::fopen(json.c_str(),"wb")){
            ok=std::fwrite(body.data(),1,body.size(),f)==body.size();
            ok=std::fclose(f)==0&&ok;
        }
    }
    if(ok&&sceIoRename(tmp.c_str(),path.c_str())>=0){
        log_line("Issue saved %s",path.c_str());return true;
    }
    // Only clean up files created by this invocation in the private staging directory.
    sceIoRemove(png.c_str());sceIoRemove(json.c_str());sceIoRmdir(tmp.c_str());
    return false;
}

// SDL's Vita GXM RenderPresent performs sceCommonDialogUpdate. Draw the
// frozen frame behind the OS dialogs. The clean RGB snapshot never changes.
// Pause before the GPU readback, and restore on all error/cancel paths.
struct ReportAudio {
    ReportAudio(){set_rumble({});report_audio_pause(true);}
    ~ReportAudio(){report_audio_pause(false);}
};

struct Modal {
    SDL_Renderer* gpu;
    SDL_Texture* backdrop=nullptr;
    bool browser=false;
    u32 start=sceDisplayGetVcount();
    explicit Modal(SDL_Renderer* renderer,const u32* image):gpu(renderer){
        static bool initialized=false;
        if(!initialized){
            SceAppUtilInitParam init{};SceAppUtilBootParam boot{};
            sceAppUtilInit(&init,&boot);
            SceCommonDialogConfigParam options{};sceCommonDialogConfigParamInit(&options);
            sceCommonDialogSetConfigParam(&options);initialized=true;
        }
        if(image)backdrop=upload(gpu,image,width,height);
    }
    void present(SDL_Texture* layer=nullptr,const SDL_Rect* rect=nullptr){
        if(backdrop)SDL_RenderCopy(gpu,backdrop,nullptr,nullptr);
        else{SDL_SetRenderDrawColor(gpu,0,0,0,255);SDL_RenderClear(gpu);}
        if(layer)SDL_RenderCopy(gpu,layer,nullptr,rect);
        SDL_RenderPresent(gpu);
    }
    ~Modal(){
        // Never replay dialog navigation or elapsed keyboard time into the game.
        for(unsigned i=0;i<90&&!self_test&&!browser;++i){
            SceCtrlData p{};
            if(sceCtrlPeekBufferPositive(0,&p,1)<=0||!(p.buttons&(SCE_CTRL_CROSS|SCE_CTRL_CIRCLE|SCE_CTRL_START|SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_RIGHT)))break;
            present();
        }
        sceGxmDisplayQueueFinish();
        if(backdrop)SDL_DestroyTexture(backdrop);
        paused_fields+=sceDisplayGetVcount()-start;
        touch.blocked=true;history={};
    }
    // Only used for errors. Closing this dialog does not discard a draft.
    void message(const std::string& label){
        SceMsgDialogParam params{};sceMsgDialogParamInit(&params);
        SceMsgDialogUserMessageParam user{};
        user.msg=reinterpret_cast<const SceChar8*>(label.c_str());
        user.buttonType=SCE_MSG_DIALOG_BUTTON_TYPE_OK;
        params.mode=SCE_MSG_DIALOG_MODE_USER_MSG;params.userMsgParam=&user;
        int rc=sceMsgDialogInit(&params);
        if(rc<0){log_line("Issue message init failed %08x",unsigned(rc));return;}
        unsigned frames=0;
        while(sceMsgDialogGetStatus()==SCE_COMMON_DIALOG_STATUS_RUNNING){
            present();
            if(self_test&&++frames==15)sceMsgDialogClose();
            if(self_test&&frames==90)sceMsgDialogAbort();
        }
        sceMsgDialogTerm();
    }
};

// Keep a private copy of each edit. IME scratch storage can be reset on
// close. Both the keyboard's Enter key and its collapse key lead to review.
struct Keyboard {
    Text& draft;
    Text initial;
    std::array<SceWChar16,SCE_IME_MAX_TEXT_LENGTH+SCE_IME_MAX_PREEDIT_LENGTH+1> output{};
    alignas(16) std::array<u32,SCE_IME_WORK_BUFFER_SIZE/sizeof(u32)> work{};
    unsigned length=0,caret=0;
    bool done=false,dirty=true;
    explicit Keyboard(Text& field):draft(field),initial(field){
        while(length<limit&&draft[length])++length;
        caret=length;
    }
    static void event(void* user,const SceImeEventData* e){
        auto& k=*static_cast<Keyboard*>(user);
        if(k.done)return;
        switch(e->id){
        case SCE_IME_EVENT_UPDATE_TEXT:{
            const auto* src=e->param.text.str?e->param.text.str:k.output.data();
            unsigned n=0;
            while(n<limit&&src[n]){k.draft[n]=src[n];++n;}
            k.draft[n]=0;k.length=n;
            k.caret=std::min(n,unsigned(e->param.text.caretIndex));k.dirty=true;
            break;
        }
        case SCE_IME_EVENT_UPDATE_CARET:
            k.caret=std::min(k.length,unsigned(e->param.caretIndex));k.dirty=true;
            break;
        case SCE_IME_EVENT_PRESS_CLOSE:
        case SCE_IME_EVENT_PRESS_ENTER:k.done=true;break;
        }
    }
};

struct Editor {
    Modal& modal;
    std::unique_ptr<u32[]> pixels{new(std::nothrow) u32[width*ui::form_h]};
    SDL_Texture* layer=nullptr;
    SDL_Rect rect{};
    explicit Editor(Modal& owner):modal(owner){}
    void clear(){
        if(layer){sceGxmDisplayQueueFinish();SDL_DestroyTexture(layer);layer=nullptr;}
    }
    ~Editor(){clear();}
    bool update(int top,int h){
        if(!layer||rect.h!=h){
            clear();rect={0,top,width,h};
            layer=upload(modal.gpu,pixels.get(),width,h);
            return layer!=nullptr;
        }
        sceGxmDisplayQueueFinish();
        return SDL_UpdateTexture(layer,nullptr,pixels.get(),width*4)==0;
    }
    void present(){modal.present(layer,&rect);}

    bool input(Text& text,bool steps){
        if(sceSysmoduleIsLoaded(SCE_SYSMODULE_IME)!=SCE_SYSMODULE_LOADED&&
           sceSysmoduleLoadModule(SCE_SYSMODULE_IME)<0){
            log_line("Issue IME unavailable");return false;
        }
        std::unique_ptr<Keyboard> k(new(std::nothrow) Keyboard(text));
        if(!k)return false;
        SceImeParam p{};sceImeParamInit(&p);
        p.type=SCE_IME_TYPE_DEFAULT;
        p.option=SCE_IME_OPTION_NO_ASSISTANCE;
        p.maxTextLength=limit;p.initialText=k->initial.data();p.inputTextBuffer=k->output.data();
        p.work=k->work.data();p.arg=k.get();p.handler=Keyboard::event;
        int rc=sceImeOpen(&p);
        if(rc<0){log_line("Issue IME open failed %08x",unsigned(rc));return false;}
        unsigned frames=0;
        while(!k->done){
            rc=sceImeUpdate();
            if(rc<0||k->done)break;
            if(self_test){
                // Exercise the same edit and collapse callbacks as manual input.
                ++frames;
                if(frames==12){
                    const char16_t* sample=steps?u"Change camera":u"Shadow under car";
                    const unsigned n=std::char_traits<char16_t>::length(sample);
                    std::copy_n(sample,n+1,k->output.begin());
                    SceImeEventData edit{};edit.id=SCE_IME_EVENT_UPDATE_TEXT;
                    edit.param.text.str=k->output.data();edit.param.text.caretIndex=n;
                    Keyboard::event(k.get(),&edit);
                }else if(frames==35){
                    SceImeEventData close{};close.id=SCE_IME_EVENT_PRESS_CLOSE;
                    Keyboard::event(k.get(),&close);
                    k->output.fill(0);
                }
            }
            if(k->dirty){
                ui::typing({pixels.get(),width,ui::input_h},text.data(),k->length,k->caret,steps);
                if(!update(0,ui::input_h)){rc=-1;break;}
                k->dirty=false;
            }
            present();
        }
        int closed=sceImeClose();
        if(self_test||rc<0||closed<0)
            log_line("Issue IME %s %u units update %08x close %08x",steps?"steps":"description",
                     k->length,unsigned(rc),unsigned(closed));
        return k->done||rc>=0;
    }

    ui::Choice review(const Text& description,const Text& steps,const std::string& warning){
        using ui::Choice;
        ui::review({pixels.get(),width,ui::form_h},description,steps,warning);
        if(!update(ui::form_y,ui::form_h))return Choice::None;
        // A finger, Cross or Circle may still be down from the IME.
        // Do not allow that very same press to select any action here.
        bool armed=false;
        unsigned frames=0;
        for(;;){
            present();
            SceCtrlData pad{};SceTouchData t{};
            if(self_test){
                ++frames;
                if(frames<=3)pad.buttons=SCE_CTRL_CIRCLE;
                if(frames>=22)pad.buttons=steps[0]?SCE_CTRL_CROSS:SCE_CTRL_SQUARE;
            }else{
                if(sceCtrlPeekBufferPositive(0,&pad,1)<=0)continue;
                if(available)sceTouchPeek(SCE_TOUCH_PORT_FRONT,&t,1);
            }
            const auto bits=pad.buttons&(SCE_CTRL_CROSS|SCE_CTRL_TRIANGLE|SCE_CTRL_SQUARE|SCE_CTRL_CIRCLE);
            if(!bits&&!t.reportNum){armed=true;continue;}
            if(!armed)continue;
            if(bits&SCE_CTRL_CROSS)return Choice::Save;
            if(bits&SCE_CTRL_TRIANGLE)return Choice::Description;
            if(bits&SCE_CTRL_SQUARE)return Choice::Steps;
            if(bits&SCE_CTRL_CIRCLE)return Choice::Cancel;
            if(t.reportNum==1){
                auto hit=ui::hit(touch_point(t.report[0]));
                if(hit!=Choice::None)return hit;
            }
            armed=false;
        }
    }
};

std::vector<ui::Row> load_rows(bool& error){
    std::vector<ui::Row> items;
    std::string path=self_test?tests:root;
    const int dir=sceIoDopen(path.c_str());
    if(dir<0){error=unsigned(dir)!=0x80010002u;return items;}
    SceIoDirent ent{};
    int rc=0;
    while((rc=sceIoDread(dir,&ent))>0){
        std::string id=ent.d_name;
        if(!valid_id(id))continue;
        const std::string prefix=path+"/"+id+"/";
        SceIoStat st{};
        if(sceIoGetstat((prefix+"capture.png").c_str(),&st)<0||st.st_size<1)continue;
        auto f=std::fopen((prefix+"report.json").c_str(),"rb");
        if(!f)continue;
        std::string data;
        char buf[1024];
        while(data.size()<32768){
            size_t n=std::fread(buf,1,sizeof(buf),f);data.append(buf,n);
            if(n<sizeof(buf))break;
        }
        std::fclose(f);
        if(ui::field(data,"id")!=id||ui::field(data,"image")!="capture.png")continue;
        auto surface=ui::field(data,"surface");
        items.push_back({id,ui::field(data,"description"),
                         surface=="world"?"RACE":surface=="video"?"VIDEO":"MENU"});
    }
    error=rc<0;sceIoDclose(dir);
    std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){return a.id>b.id;});
    return items;
}

void browse(SDL_Renderer* gpu){
    ReportAudio audio;
    Modal modal(gpu,nullptr);
    modal.browser=true;
    std::unique_ptr<u32[]> pixels(new(std::nothrow) u32[width*height]);
    if(!pixels){modal.message("Not enough memory for the list.");return;}
    bool error=false;
    const auto items=load_rows(error);
    unsigned index=0,frame=0;
    for(unsigned i=0;i<items.size();++i)if(items[i].id==last_saved){index=i;break;}
    if(self_test)log_line("Issue list opened %u selected %s",unsigned(items.size()),
                          items.empty()?"empty":items[index].id.c_str());
    bool dirty=true,preview=false,bad_image=false;
    u32 previous=~0u,repeat=0;
    for(;;){
        if(dirty){
            dirty=false;bad_image=false;
            if(preview){
                auto file=std::string(self_test?tests:root)+"/"+items[index].id+"/capture.png";
                auto f=std::fopen(file.c_str(),"rb");
                preview=f&&read_preview(f,pixels.get());
                if(f)std::fclose(f);
                bad_image=!preview;
                if(self_test)log_line("Issue preview %u",unsigned(preview));
            }
            ui::Canvas c{pixels.get(),width,height};
            if(!preview)ui::panel(c,items,index,error,bad_image);
            if(modal.backdrop){sceGxmDisplayQueueFinish();SDL_DestroyTexture(modal.backdrop);}
            modal.backdrop=upload(gpu,pixels.get(),width,height);
            if(!modal.backdrop){modal.message("Cannot show reports.");return;}
        }
        modal.present();
        SceCtrlData pad{};
        if(self_test){
            ++frame;
            if(frame==1||frame>=38)pad.buttons=Hotkeys::r|Hotkeys::right;
            if(frame==10||frame==28)pad.buttons=SCE_CTRL_CROSS;
            if(frame>60){log_line("Issue list close failed");break;}
        }else if(sceCtrlPeekBufferPositive(0,&pad,1)<=0)continue;
        const u32 bits=keys.sample(pad.buttons,true);
        const auto event=keys.take();
        if(event==Event::List){
            if(self_test)log_line("Issue list closed R+Right %u",frame);
            break;
        }
        const auto pressed=bits&~previous;
        previous=bits;
        keys.consumed|=bits&(SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_CROSS|SCE_CTRL_CIRCLE);
        if(pressed&SCE_CTRL_CIRCLE){
            if(!preview)break;
            preview=false;dirty=true;
        }else if(!items.empty()&&(pressed&SCE_CTRL_CROSS)){
            preview=!preview;dirty=true;
        }else if(!items.empty()&&!preview){
            const u32 dir=pad.buttons&(SCE_CTRL_UP|SCE_CTRL_DOWN);
            if(!dir||(pad.buttons&Hotkeys::r))repeat=0;
            else if(++repeat==1||(repeat>=22&&repeat%5==0)){
                const unsigned next=(dir&SCE_CTRL_UP)?(index?index-1:index):
                    (index+1<items.size()?index+1:index);
                dirty=next!=index;index=next;
            }
        }
    }
    if(self_test)keys.sample(0,true);
}

void capture(SDL_Renderer* gpu,unsigned scene,bool world,bool movie){
    ReportAudio audio;
    const auto tick=sceDisplayGetVcount();
    const auto context=metadata(scene,world,movie,tick);
    SceDateTime date{};sceRtcGetCurrentClockLocalTime(&date);
    // Readback only on a user action, after the display queue has retired.
    sceGxmDisplayQueueFinish();sceDisplayWaitVblankStart();
    SceDisplayFrameBuf fb{};fb.size=sizeof(fb);
    std::unique_ptr<u32[]> image;
    if(sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_IMMEDIATE)>=0&&fb.base&&
       fb.width==width&&fb.height==height&&fb.pitch>=width&&fb.pixelformat==SCE_DISPLAY_PIXELFORMAT_A8B8G8R8){
        image.reset(new(std::nothrow) u32[width*height]);
        if(image)for(unsigned y=0;y<height;++y)
            std::memcpy(image.get()+y*width,static_cast<const u32*>(fb.base)+y*fb.pitch,width*4);
    }
    Modal modal(gpu,image.get());
    if(!image){log_line("Issue readback failed");modal.message("Cannot read frame.");return;}
    Text description{},steps{};
    // Wait for release of the original capture shortcut before opening IME.
    for(int i=0;i<30&&!self_test;++i){
        SceCtrlData p{};
        if(sceCtrlPeekBufferPositive(0,&p,1)<=0||!(p.buttons&SCE_CTRL_DOWN))break;
        modal.present();
    }
    Editor editor(modal);
    if(!editor.pixels){modal.message("Not enough memory for the report.");return;}
    using ui::Choice;
    Choice next=Choice::Description;
    std::string warning;
    bool confirm_discard=false;
    for(;;){
        if(next==Choice::Description||next==Choice::Steps){
            bool extra=next==Choice::Steps;
            if(!editor.input(extra?steps:description,extra)){
                if(self_test){log_line("Issue test keyboard failed");return;}
                warning="KEYBOARD UNAVAILABLE. TRY AGAIN";
            }
        }
        next=editor.review(description,steps,warning);
        warning.clear();
        if(next==Choice::None){modal.message("Cannot open report form.");return;}
        if(self_test)log_line("Issue review choice %u",unsigned(next));
        if(next==Choice::Cancel){
            if(confirm_discard){notify(gpu,"REPORT CANCELLED",ui::gold);return;}
            confirm_discard=true;
            warning="PRESS ○ AGAIN TO CANCEL";
            continue;
        }
        confirm_discard=false;
        if(next!=Choice::Save)continue;
        std::string id;
        if(save(image.get(),context,utf8(description.data(),limit),utf8(steps.data(),limit),date,id)){
            last_saved=id;
            notify(gpu,"✓ SAVED  "+clock_label(id)+"   R + →",ui::green);
            show_list_test=self_test;
            return;
        }
        log_line("Issue save failed");
        if(self_test)return;
        warning="SAVE FAILED. CHECK FREE SPACE ON UX0";
    }
}
}

void init(Memory& memory){
    ram=&memory;
    available=sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT,&panel)>=0&&panel.maxDispX>panel.minDispX&&
              panel.maxDispY>panel.minDispY&&sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT,SCE_TOUCH_SAMPLING_STATE_START)>=0;
    log_line("Issue touch available %u, panel %d x %d",unsigned(available),panel.maxDispX+1,panel.maxDispY+1);
}

u32 filter_buttons(u32 buttons){
    if(self_test)return buttons;
    return keys.sample(buttons,touch.enabled);
}

// Decide before the final blit is presented. On the capture frame leave out
// both the badge and the toast so the readback contains only the game.
void overlay(SDL_Renderer* gpu,unsigned scene,bool world,bool movie){
    if(!ram||(!self_test&&race_test_enabled()))return;
    const u32 now=u32(sceKernelGetProcessTimeWide());
    Event toggle=Event::None;
    if(self_test){
        static bool menu_done=false,world_done=false;
        if(!touch.enabled){
            Point p[]={{10,10},{950,10}};
            touch.update(p,2,now-1000000);toggle=touch.update(p,2,now);
            touch.update(nullptr,0,now);
        }else if(show_list_test){
            keys.sample(Hotkeys::r|Hotkeys::right,true);
            show_list_test=false;
        }else if((!menu_done&&!movie&&!Display_RaceActive&&direct_frame_number()>=200)||
                 (!world_done&&world&&scene>=100)){
            if(world)world_done=true;else menu_done=true;
            keys.sample(Hotkeys::r|Hotkeys::down,true);
        }else keys.sample(0,true);
    }else{
        toggle=read_touch(now);
        if(touch.enabled){
            SceCtrlData pad{};
            if(sceCtrlPeekBufferPositive(0,&pad,1)>0)filter_buttons(pad.buttons);
        }
    }
    if(toggle!=Event::None){
        history={};keys={};
        notify(gpu,touch.enabled?"R + ↓  SCREENSHOT    R + →  REPORTS":"DEBUG OFF",ui::green);
    }
    action=keys.take();
    if(action!=Event::Capture)draw_status(gpu,now);
}

void presented(SDL_Renderer* gpu,unsigned scene,bool world,bool movie){
    if(!ram||!touch.enabled)return;
    history.record(u32(sceKernelGetProcessTimeWide()));
    const Event event=action;action=Event::None;
    if(event==Event::Capture){
        if(self_test)log_line("Issue R+Down capture %u",scene);
        capture(gpu,scene,world,movie);
        if(self_test)keys.sample(0,true);
    }else if(event==Event::List){
        if(self_test)check_status();
        browse(gpu);
    }
}
}
}
#endif
