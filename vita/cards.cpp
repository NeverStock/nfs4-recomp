#include "game.hpp"
#include "platform.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace nfs4vita {
namespace {
constexpr int block=8192,frame=128;
// Return sites in FRONT.BIN. Only the overwrite callback deletes a file as
// the first step of a replacement. A standalone delete must still persist.
constexpr u32 overwrite_delete=0x80050b70,create_save=0x800501bc,
              write_header=0x800501fc,write_data=0x8005025c;
using Image=std::array<u8,16*block>;
struct Card {
    Image image{};
    std::vector<u8> before;
    std::string pending_name;
    std::string path;
    bool loaded=false, valid=false, seen=false;
    u8 *entry(int b){return image.data()+b*frame;}
    void checksum(int b){u8 *p=entry(b);p[127]=0;for(int i=0;i<127;++i)p[127]^=p[i];}
    void format(){
        image.fill(0);image[0]='M';image[1]='C';checksum(0);
        for(int i=1;i<=35;++i){
            auto *p=entry(i);
            if(i>15)std::fill_n(p,4,255);else p[0]=0xa0;
            p[8]=p[9]=255;checksum(i);
        }
        valid=true;
    }
    void load(const char *file){
        if(loaded)return;
        loaded=true;path=file;
        auto *fp=std::fopen(file,"rb");
        if(!fp && errno==ENOENT)fp=std::fopen((path+".bak").c_str(),"rb");
        if(!fp){if(errno==ENOENT)format();return;}
        const bool complete=std::fread(image.data(),1,image.size(),fp)==image.size();
        valid=complete && image[0]=='M' && image[1]=='C';std::fclose(fp);
    }
    void stage(const std::string& name){
        if(before.empty()){
            before.assign(image.begin(),image.end());
            pending_name=name;
        }
    }
    void finish_save(bool committed){
        if(before.empty())return;
        if(!committed)std::copy(before.begin(),before.end(),image.begin());
        std::vector<u8>().swap(before);
        pending_name.clear();
    }
    bool save(){
        const auto temp=path+".tmp",backup=path+".bak";
        FILE *fp=std::fopen(temp.c_str(),"wb");if(!fp)return false;
        bool ok=std::fwrite(image.data(),1,image.size(),fp)==image.size();
        if(std::fclose(fp)!=0 || !ok)return false;
        if(std::rename(temp.c_str(),path.c_str())==0)return true;
        if(std::remove(backup.c_str())!=0 && errno!=ENOENT)return false;
        if(std::rename(path.c_str(),backup.c_str())!=0)return false;
        if(std::rename(temp.c_str(),path.c_str())==0){std::remove(backup.c_str());return true;}
        std::rename(backup.c_str(),path.c_str());return false;
    }
    std::string name(int b){auto p=entry(b)+10;return std::string(p,std::find(p,p+20,0));}
    u32 size(int b){auto p=entry(b)+4;return p[0]|(u32(p[1])<<8)|(u32(p[2])<<16)|(u32(p[3])<<24);}
    int find(const std::string& n){for(int b=1;b<=15;++b)if(*entry(b)==0x51&&name(b)==n)return b;return 0;}
    std::vector<int> chain(int b){
        std::vector<int> result;unsigned seen=0;
        while(b>=1 && b<=15 && !(seen&(1u<<b))){
            result.push_back(b);seen|=1u<<b;
            auto p=entry(b);b=1+p[8]+256*p[9];
        }
        return result;
    }
};
Card cards[2];
#ifdef __SWITCH__
constexpr const char *files[]={"sdmc:/switch/nfs4hs/carda.sav","sdmc:/switch/nfs4hs/cardb.sav"};
constexpr const char *test_files[]={"sdmc:/switch/nfs4hs/test-carda.sav","sdmc:/switch/nfs4hs/test-cardb.sav"};
#elif defined(__vita__)
constexpr const char *files[]={"ux0:data/nfs4hs/carda.sav","ux0:data/nfs4hs/cardb.sav"};
constexpr const char *test_files[]={"ux0:data/nfs4hs/test-carda.sav","ux0:data/nfs4hs/test-cardb.sav"};
#else
constexpr const char *files[]={"build/vita/host/carda.sav","build/vita/host/cardb.sav"};
constexpr const char *test_files[]={"build/vita/host/test-carda.sav","build/vita/host/test-cardb.sav"};
#endif
bool isolated(){
    // Bind both slots before the initial automatic load. Never redirect a
    // running test back to a player's card if scripted input is cancelled.
#ifdef __SWITCH__
    static const bool enabled=race_test_enabled();
#else
    static const bool enabled=save_test_enabled()||pause_test_enabled();
#endif
    return enabled;
}
Card& slot(u32 channel){
    unsigned i=(channel>>4)&1;
    cards[i].load(isolated()?test_files[i]:files[i]);
    return cards[i];
}
bool testing_save=false,overwrite_pending=false;
unsigned test_payload=0;
u32 func=0, command=0, result=0;
std::string guest_name(Memory& m,u32 addr){
    std::string s;for(int i=0;i<21;++i){char ch=char(m.ReadU8(addr+i));if(!ch)break;s+=ch;}return s;
}
bool glob(const std::string& p,const std::string& n){
    if(p.empty())return true;
    unsigned i=0;for(;i<p.size();++i){if(p[i]=='*')return true;if(i>=n.size() || (p[i]!='?'&&p[i]!=n[i]))return false;}
    return i==n.size();
}
void post(Cpu& c,u32 cmd,u32 status){command=cmd;result=status;c.V0=1;}
void reset(){
    func=command=result=0;
    for(auto& card:cards){card.finish_save(false);card.seen=false;}
}
void finish(Cpu& c,Memory& m){
    const u32 cmd=command;command=0;
    if(func){Cpu saved=c;c.A0=cmd;c.A1=result;Dispatcher_Call(c,m,func);c=saved;}
}
void file_io(Cpu& c,Memory& m,bool write){
    const u32 bytes=m.ReadU32(c.SP+16);
    Card& card=slot(c.A0);
    if(command || (bytes&127)){if(write)card.finish_save(false);c.V0=0;return;}
    const auto name=guest_name(m,c.A1);
    const bool header=c.RA==write_header&&c.A3==0&&bytes==512;
    if(write&&!card.before.empty()&&(name!=card.pending_name||(!header&&c.RA!=write_data)))
        card.finish_save(false);
    const int b=card.find(name);
    u32 error=0;
    if(!card.valid)error=2;
    else if(!b)error=5;
    else {
        const auto chain=card.chain(b);
        const u32 length=card.size(b);
        if(length>chain.size()*block || c.A3>length || bytes>length-c.A3)error=2;
        else{
            const bool defer=header&&!card.before.empty();
            if(write)card.stage(name);
            for(u32 i=0;i<bytes;++i){
                u32 j=c.A3+i;auto& v=card.image[chain[j/block]*block+j%block];
                if(write)v=m.ReadU8(c.A2+i);else m.WriteU8(c.A2+i,v);
            }
            if(write&&!defer){
                log_line("Card %u commit %u bytes",(c.A0>>4)&1,bytes);
                if(!card.save())error=2;
                card.finish_save(!error);
                if(testing_save&&!error&&c.RA==write_data)test_payload=bytes;
                log_line("Card commit result %u",error);
            }
        }
    }
    if(write&&error)card.finish_save(false);
    post(c,write?4:3,error);
}
template<class F> void change(Card& card,Cpu& c,F action){
    // Preserve the last committed image if storage is full or unavailable.
    std::vector<u8> old(card.image.begin(),card.image.end());
    const bool valid=card.valid;
    action();
    if(card.save())c.V0=0;
    else{std::copy(old.begin(),old.end(),card.image.begin());card.valid=valid;c.V0=2;}
}
}
void tick_cards(Cpu& c,Memory& m){if(command&&func)finish(c,m);}
#ifdef NFS4_DIRECT_DRAWS
bool save_test_confirming(){return testing_save&&overwrite_pending;}
void card_menu_event(bool begin,u32 result){
    if(begin){
        log_line("Save menu opened mode %u",result);
        testing_save=isolated();
        overwrite_pending=false;
        test_payload=0;
        return;
    }
    log_line("Save menu returned %d",int(result));
    if(!testing_save)return;
    testing_save=false;
    auto& card=cards[0];
    bool verified=false;
    if(result==1&&test_payload==0x1500&&card.path==test_files[0]){
        // Reopen the file rather than trusting the emulated card's cache.
        // A full card image would exceed the available Vita thread stack.
        if(auto *fp=std::fopen(card.path.c_str(),"rb")){
            std::array<u8,1024> data;
            verified=true;
            for(size_t i=0;i<card.image.size();i+=data.size())
                if(std::fread(data.data(),1,data.size(),fp)!=data.size()||
                   std::memcmp(data.data(),card.image.data()+i,data.size())){
                    verified=false;
                    break;
                }
            if(std::fgetc(fp)!=EOF||std::ferror(fp)||!std::feof(fp))verified=false;
            if(std::fclose(fp))verified=false;
        }
    }
    log_line("Save test result %u payload %u readback %u",result,test_payload,unsigned(verified));
}
#endif
void LibMcrd_MemCardInit(Cpu& c,Memory&){reset();c.V0=1;}
void LibMcrd_MemCardEnd(Cpu& c,Memory&){reset();c.V0=0;}
void LibMcrd_MemCardStart(Cpu& c,Memory&){c.V0=0;}
void LibMcrd_MemCardStop(Cpu& c,Memory&){c.V0=0;}
void LibMcrd_MemCardCallback(Cpu& c,Memory&){c.V0=func;func=c.A0;}
void LibMcrd_MemCardExist(Cpu& c,Memory&){auto& s=slot(c.A0);post(c,1,!s.valid?2:s.seen?0:3);}
void LibMcrd_MemCardAccept(Cpu& c,Memory&){auto& s=slot(c.A0);post(c,2,!s.valid?2:s.seen?0:3);s.seen=true;}
void LibMcrd_MemCardSync(Cpu& c,Memory& m){
    if(!command){c.V0=0xffffffffu;return;}
    if(c.A1)m.WriteU32(c.A1,command);if(c.A2)m.WriteU32(c.A2,result);
    finish(c,m);c.V0=1;
}
void LibMcrd_MemCardFormat(Cpu& c,Memory&){
    if(command){c.V0=0xffffffffu;return;}
    Card& card=slot(c.A0);card.finish_save(false);
    change(card,c,[&]{card.format();});card.seen=c.V0==0;
}
void LibMcrd_MemCardUnformat(Cpu& c,Memory&){if(command)c.V0=0xffffffffu;else{slot(c.A0).seen=false;c.V0=1;}}
void LibMcrd_MemCardCreateFile(Cpu& c,Memory& m){
    if(command){c.V0=0xffffffffu;return;}
    Card& card=slot(c.A0);auto name=guest_name(m,c.A1);
    const bool staged=c.RA==create_save;
    if(!staged||card.pending_name!=name)card.finish_save(false);
    if(!card.valid||name.size()>20){c.V0=2;return;}
    if(card.find(name)){
        if(testing_save)overwrite_pending=true;
        log_line("Card %u overwrite prompt",(c.A0>>4)&1);
        c.V0=6;
        return;
    }
    const u32 n=std::max(1u,c.A2);std::vector<int> free;
    for(int b=1;b<=15&&free.size()<n;++b)if(*card.entry(b)==0xa0)free.push_back(b);
    if(free.size()<n){card.finish_save(false);c.V0=7;return;}
    auto create=[&]{
        for(unsigned i=0;i<n;++i){
            const int b=free[i];auto p=card.entry(b);std::fill_n(p,frame,0);
            p[0]=i==0?0x51:i+1==n?0x53:0x52;
            const u16 next=i+1==n?0xffff:free[i+1]-1;p[8]=next;p[9]=next>>8;
            if(!i){u32 size=n*block;for(unsigned j=0;j<4;++j)p[4+j]=size>>(8*j);std::copy(name.begin(),name.end(),p+10);}
            card.checksum(b);std::fill_n(card.image.data()+b*block,block,0);
        }
    };
    if(staged){card.stage(name);create();c.V0=0;}
    else change(card,c,create);
}
void LibMcrd_MemCardDeleteFile(Cpu& c,Memory& m){
    if(command){c.V0=0xffffffffu;return;}
    Card& card=slot(c.A0);card.finish_save(false);
    const auto name=guest_name(m,c.A1);
    int b=card.find(name);
    if(!card.valid || !b){c.V0=card.valid?5:2;return;}
    auto erase=[&]{for(int i:card.chain(b)){*card.entry(i)=0xa0;card.checksum(i);}};
    // iMCRD_HandleError ignores the deletion result and retries CreateFile.
    // A failed disk write would repeatedly ask for overwrite permission.
    // Keep the old image on disk until the game supplies both header and data.
    if(c.RA==overwrite_delete){card.stage(name);erase();c.V0=0;}
    else change(card,c,erase);
}
void LibMcrd_MemCardReadFile(Cpu& c,Memory& m){file_io(c,m,false);}
void LibMcrd_MemCardWriteFile(Cpu& c,Memory& m){file_io(c,m,true);}
// This game's generated SDK does not include MemCardOpen. These two APIs
// report the SDK's "no open file" result, exactly as on the PC port.
void LibMcrd_MemCardReadData(Cpu& c,Memory&){c.V0=0;}
void LibMcrd_MemCardWriteData(Cpu& c,Memory&){c.V0=0;}
void LibMcrd_MemCardGetDirentry(Cpu& c,Memory& m){
    if(command){c.V0=0xffffffffu;return;}
    Card& card=slot(c.A0);if(!card.valid){c.V0=2;return;}
    std::string pattern=guest_name(m,c.A1);
    u32 skip=m.ReadU32(c.SP+16),limit=m.ReadU32(c.SP+20),count=0,out=0;
    for(int i=1;i<=15;++i){
        if(*card.entry(i)!=0x51)continue;
        auto name=card.name(i);if(!glob(pattern,name))continue;
        if(count++<skip || out>=limit)continue;
        u32 dest=c.A2+40*out++;
        for(unsigned j=0;j<40;++j)m.WriteU8(dest+j,j<name.size()?name[j]:0);
        m.WriteU32(dest+20,0x50);m.WriteU32(dest+24,card.size(i));
    }
    if(c.A3)m.WriteU32(c.A3,count);c.V0=0;
}
}
