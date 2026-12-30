// Only a verified local slot is selected at startup. The stock game menu
// initiates all network operations and owns all update prompts.
#include "release_slot.hpp"
#include "../../shared/disc_check.hpp"
#include "release_ui.hpp"
#include <atomic>
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <curl/curl.h>

namespace vita_update {
#include "nfs4_roots.hpp"
constexpr char Disabled[]="ux0:data/nfs4hs/updates.off";
static bool enabled() {
    SceIoStat stat{};
    return sceIoGetstat(Disabled,&stat)<0;
}
static bool toggle(bool on) {
    if(on)return sceIoRemove(Disabled)>=0;
    auto* f=std::fopen(Disabled,"wb");
    return f&&std::fclose(f)==0;
}

struct Network {
    bool ctl=false,curl=false;
    bool open() {
        if(sceSysmoduleIsLoaded(SCE_SYSMODULE_NET)!=SCE_SYSMODULE_LOADED) {
            if(sceSysmoduleLoadModule(SCE_SYSMODULE_NET)<0)return false;
        }
        int state=sceNetShowNetstat();
        if(unsigned(state)==unsigned(SCE_NET_ERROR_ENOTINIT)) {
            alignas(64) static unsigned char pool[512*1024];
            SceNetInitParam params{pool,sizeof(pool),0};
            if(sceNetInit(&params)<0)return false;
        } else if(state<0)return false;
        ctl=sceNetCtlInit()>=0;
        int connection=0;
        if(sceNetCtlInetGetState(&connection)<0||connection!=SCE_NETCTL_STATE_CONNECTED)return false;
        curl=curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
        return curl;
    }
    ~Network() {
        if(curl)curl_global_cleanup();
        if(ctl)sceNetCtlTerm();
        // The LAN menu may have opened a socket in the meantime. Net and
        // its static backing pool remain valid for the process lifetime.
    }
};

struct Transfer {
    const char* url=nullptr;
    unsigned char* data=nullptr;
    size_t limit=0;
    Manifest manifest{};
    Offer offer{};
    int thread=-1;
    unsigned state=0;
    unsigned failure=6;
    std::atomic<unsigned> received{};
    std::atomic<bool> cancelled{},done{};
    FILE* file=nullptr;
    static size_t write(char* block,size_t size,size_t count,void* ptr) {
        auto& t=*static_cast<Transfer*>(ptr);
        size_t pos=t.received.load();
        if(!size||count>(t.limit-pos)/size||t.cancelled.load())return 0;
        size_t n=size*count;
        if(t.file) {
            if(std::fwrite(block,1,n,t.file)!=n) {t.failure=8;return 0;}
        }else std::memcpy(t.data+pos,block,n);
        t.received.store(pos+n);
        return n;
    }
    static int progress(void* ptr,curl_off_t,curl_off_t,curl_off_t,curl_off_t) {
        return static_cast<Transfer*>(ptr)->cancelled.load()?1:0;
    }
    bool fetch(CURL* c) {
        curl_blob ca{const_cast<char*>(roots),sizeof(roots)-1,CURL_BLOB_NOCOPY};
        if(curl_easy_setopt(c,CURLOPT_URL,url)||
           curl_easy_setopt(c,CURLOPT_USERAGENT,"NFS4-Vita/" NFS4_RELEASE_VERSION)||
           curl_easy_setopt(c,CURLOPT_PROTOCOLS_STR,"https")||
           curl_easy_setopt(c,CURLOPT_REDIR_PROTOCOLS_STR,"https")||
           curl_easy_setopt(c,CURLOPT_CAINFO_BLOB,&ca)||
           curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L)||
           curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L)||
           curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,1L)||
           curl_easy_setopt(c,CURLOPT_MAXREDIRS,5L)||
           curl_easy_setopt(c,CURLOPT_FAILONERROR,1L)||
           curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,6L)||
           curl_easy_setopt(c,CURLOPT_TIMEOUT,data?10L:180L)||
           curl_easy_setopt(c,CURLOPT_LOW_SPEED_LIMIT,256L)||
           curl_easy_setopt(c,CURLOPT_LOW_SPEED_TIME,12L)||
           curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L)||
           curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L)||
           curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,progress)||
           curl_easy_setopt(c,CURLOPT_XFERINFODATA,this)||
           curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,write)||
           curl_easy_setopt(c,CURLOPT_WRITEDATA,this))return false;
        long status=0;
        auto result=curl_easy_perform(c);
        if(curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status)!=CURLE_OK)return false;
        if(data&&status==404)failure=7;
        return result==CURLE_OK&&status==200;
    }
    bool run() {
        Network network;
        if(!network.open()||cancelled.load())return false;
        if(!data&&!(file=std::fopen(StagedSelf,"wb"))) {failure=8;return false;}
        CURL* c=curl_easy_init();
        bool ok=c&&fetch(c);
        if(c)curl_easy_cleanup(c);
        if(file&&std::fclose(file)!=0) {ok=false;failure=8;}
        file=nullptr;
        return ok&&!cancelled.load()&&(data?received.load()>0:received.load()==limit);
    }
    static void clear_stage() {
        sceIoRemove(StagedSelf);
        sceIoRemove(StagedManifest);
    }
    unsigned process() {
        if(!run())return failure;
        if(data) {
            manifest.size=received.load();
            auto status=nfs4_update::inspect(data,manifest.size,"vita",offer);
            return status==nfs4_update::Newer?3:status==nfs4_update::Current?2:6;
        }
        if(!nfs4_update::verify(StagedSelf,offer))return 6;
        if(!manifest.save(StagedManifest)||sceIoSync("ux0:",0)<0)return 8;
        return 5;
    }
    static int worker(SceSize,void* arg) {
        auto* t=*static_cast<Transfer**>(arg);
        unsigned result=t->process();
        if(!t->data&&(result!=5||t->cancelled.load()))clear_stage();
        t->done.store(true);
        return int(result);
    }
    void start(bool check) {
        if(thread>=0)return;
        if(!check&&state!=3)return;
        state=check?1:4;
        data=check?manifest.bytes:nullptr;
        limit=check?MaxManifest:offer.size;
        url=check?nfs4_update::ManifestUrl:offer.url;
        received.store(0);
        cancelled.store(false);
        done.store(false);
        failure=6;
        thread=sceKernelCreateThread("NFS4 update",worker,0x10000100,512*1024,0,SCE_KERNEL_CPU_MASK_USER_ALL,nullptr);
        if(thread<0) {state=6;return;}
        auto* ptr=this;
        if(sceKernelStartThread(thread,sizeof(ptr),&ptr)<0) {
            sceKernelDeleteThread(thread);
            thread=-1;
            state=6;
        }
    }
    void collect() {
        if(thread<0||!done.load())return;
        int result=6;
        unsigned timeout=0;
        if(sceKernelWaitThreadEnd(thread,&result,&timeout)<0)return;
        sceKernelDeleteThread(thread);
        thread=-1;
        if(cancelled.load()) {
            if(!data&&result==5)clear_stage();
            state=0;
            return;
        }
        state=unsigned(result);
        if(state!=5)return;
        // This call replaces the game with a fixed offline helper. It can
        // only be reached after "Install" and successful verification.
        if(sceAppMgrLoadExec("app0:install.self",nullptr,nullptr)>=0)std::exit(0);
        clear_stage();
        state=8;
    }
};
static bool recovery_session=false;
void startup() {
    constexpr unsigned recovery=SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER;
    recovery_session=(buttons()&recovery)==recovery;
    if(recovery_session)return;
    Offer active{};
    int slot=active_slot(active);
    if(slot>=0) {
        if(sceAppMgrLoadExec(Installed[slot].self,nullptr,nullptr)>=0)std::exit(0);
        recovery_session=true;
    }
}
const char* check_disc(const char* path) {
    Screen screen;
    return nfs4_disc::check(path, [&](unsigned progress) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        if (screen.title("Checking US disc (SLUS-00826)"))
            psvDebugScreenPrintf("    %u%% complete\n\n    Keep the memory card inserted.\n",progress);
        return true;
    });
}
void disc_help(const char* reason) {
    Screen screen;
    if(!screen.title(reason))return;
    psvDebugScreenPuts("    Copy your US High Stakes BIN (SLUS-00826)\n"
        "    to this folder using VitaShell:\n\n"
        "        ux0:data/nfs4hs/\n\n"
        "    Name the file disc.bin, then reopen the game.\n"
        "    Expected size: 733,165,440 bytes.\n\n"

        "    [O] Close\n");
    screen.choose(SCE_CTRL_CIRCLE);
}
}

namespace nfs4_update_ui {
unsigned query(int action,char* version) {
    using namespace vita_update;
    static Transfer transfer;
    static bool automatic=enabled();
    if(action==4) {
        if(transfer.thread>=0)transfer.cancelled.store(true);
        else transfer.state=0;
    }
    transfer.collect();
    if(action==1) {
        if(toggle(!automatic)) {
            automatic=!automatic;
            if(!automatic&&transfer.state==1)transfer.cancelled.store(true);
            if(!automatic&&transfer.state==3)transfer.state=0;
        } else if(transfer.thread<0)transfer.state=8;
    } else if(action==2||(action==5&&automatic&&!recovery_session)) {
        transfer.start(true);
    } else if(action==3)transfer.start(false);
    unsigned state=transfer.state;
    if(version)std::snprintf(version,32,"%s",state==3||state==4?transfer.offer.version:Version);
    unsigned percent=state==4?unsigned(uint64_t(transfer.received.load())*100/transfer.limit):0;
    return state|(automatic?256u:0u)|(percent<<16);
}
}
