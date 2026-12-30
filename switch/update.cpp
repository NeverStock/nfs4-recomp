#include <switch.h>
#include <curl/curl.h>
#include "update_install.hpp"
// libnx defines the input block size, the shared verifier the digest length.
#pragma push_macro("SHA256_BLOCK_SIZE")
#undef SHA256_BLOCK_SIZE
#define NFS4_UPDATE_IMPLEMENTATION
#include "../shared/update/update.hpp"
#pragma pop_macro("SHA256_BLOCK_SIZE")
#include "../shared/disc_check.hpp"

#include "update_state.hpp"

namespace nfs4vita {
void switch_log_line(const char*);
bool switch_socket_init();
const char* switch_check_disc(const char* path) {
    bool showing=false;
    auto* problem=nfs4_disc::check(path,[&](unsigned progress) {
        if (!appletMainLoop()) return false;
        if (!showing) { consoleInit(nullptr); showing=true; }
        std::printf("\x1b[2;3HChecking US disc (SLUS-00826) ... %u%%",progress);
        consoleUpdate(nullptr);
        return true;
    });
    if (showing) consoleExit(nullptr);
    return problem;
}
}

namespace nfs4_update_ui {
namespace {
using namespace nfs4_switch_update;
namespace update = nfs4_update;
State ui;
Thread worker{};
Mutex guard{};
CondVar wake{};
bool ready=false, canonical=false;

bool online(){
    if(R_FAILED(nifmInitialize(NifmServiceType_User)))return false;
    NifmInternetConnectionType type{};
    NifmInternetConnectionStatus status{};
    u32 strength=0;
    const Result rc=nifmGetInternetConnectionStatus(&type,&strength,&status);
    nifmExit();
    return R_SUCCEEDED(rc) && status==NifmInternetConnectionStatus_Connected;
}

struct Network {
    bool curl=online() && nfs4vita::switch_socket_init() &&
              curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
    ~Network(){if(curl)curl_global_cleanup();}
};

struct Transfer {
    unsigned epoch;
    size_t limit;
    char* manifest;
    std::FILE* output;
    size_t received=0;
    long status=0;
    bool writeError=false;

    static size_t write(char* data,size_t size,size_t count,void* opaque){
        auto& t=*static_cast<Transfer*>(opaque);
        if(t.epoch!=ui.epoch || !size || count>(t.limit-t.received)/size)return 0;
        const auto bytes=size*count;
        if(t.manifest)std::memcpy(t.manifest+t.received,data,bytes);
        else if(std::fwrite(data,1,bytes,t.output)!=bytes){ t.writeError=true; return 0; }
        t.received+=bytes;
        // Reserve the last percent until verification and both SD renames finish.
        if(t.output)ui.percent=unsigned(t.received*99/t.limit);
        return bytes;
    }
    static int progress(void* opaque,curl_off_t,curl_off_t,curl_off_t,curl_off_t){
        return static_cast<Transfer*>(opaque)->epoch!=ui.epoch;
    }
    bool fetch(const char* url){
        CURL* handle=curl_easy_init();
        if(!handle)return false;
        // devkitPro curl uses libnx SSL with the OS trust store.
        auto set=[&](CURLoption key,auto value){return curl_easy_setopt(handle,key,value)==CURLE_OK;};
        const bool ready=
            set(CURLOPT_URL,url) && set(CURLOPT_USERAGENT,"NFS4-Switch-Updater") &&
            set(CURLOPT_PROTOCOLS,long(CURLPROTO_HTTPS)) &&
            set(CURLOPT_REDIR_PROTOCOLS,long(CURLPROTO_HTTPS)) &&
            set(CURLOPT_SSL_VERIFYPEER,1L) && set(CURLOPT_SSL_VERIFYHOST,2L) &&
            set(CURLOPT_FOLLOWLOCATION,1L) && set(CURLOPT_MAXREDIRS,5L) &&
            set(CURLOPT_NOSIGNAL,1L) && set(CURLOPT_CONNECTTIMEOUT,5L) &&
            set(CURLOPT_TIMEOUT,manifest?10L:240L) && set(CURLOPT_FAILONERROR,1L) &&
            set(CURLOPT_MAXFILESIZE_LARGE,curl_off_t(limit)) &&
            set(CURLOPT_WRITEFUNCTION,&write) && set(CURLOPT_WRITEDATA,this) &&
            set(CURLOPT_NOPROGRESS,0L) && set(CURLOPT_XFERINFOFUNCTION,&progress) &&
            set(CURLOPT_XFERINFODATA,this);
        const CURLcode result=ready?curl_easy_perform(handle):CURLE_FAILED_INIT;
        curl_easy_getinfo(handle,CURLINFO_RESPONSE_CODE,&status);
        curl_easy_cleanup(handle);
        if(result!=CURLE_OK || status!=200 || !received){
            char reason[100];
            std::snprintf(reason,sizeof(reason),"Switch update transfer failed, curl %d HTTP %ld",int(result),status);
            nfs4vita::switch_log_line(reason);
            return false;
        }
        return true;
    }
};

Code download(unsigned epoch,const update::Offer& next){
    s64 freeBytes=0;
    auto* sd=fsdevGetDeviceFileSystem("sdmc");
    if(sd && R_SUCCEEDED(fsFsGetFreeSpace(sd,"/",&freeBytes)) && freeBytes<s64(next.size)+131072)
        return StorageError;
    auto* file=std::fopen(Staging,"wb");
    if(!file)return StorageError;
    Transfer transfer{epoch,next.size,nullptr,file};
    const bool complete=transfer.fetch(next.url) && transfer.received==next.size;
    const bool closed=std::fclose(file)==0;
    if(!complete || !closed || epoch!=ui.epoch || !update::verify(Staging,next)){
        std::remove(Staging);
        return transfer.writeError || !closed ? StorageError : NetworkError;
    }
    // Resolve a last-moment cancel before entering the SD transaction.
    mutexLock(&guard);
    const bool apply=epoch==ui.epoch;
    if(apply)ui.committing=true;
    mutexUnlock(&guard);
    if(!apply){std::remove(Staging);return Available;}
    const auto result=install_verified(Executable,Staging,Previous);
    if(result!=Swap::Installed){
        std::remove(Staging);
        if(result==Swap::Recover)nfs4vita::switch_log_line("SD error. Restore nfs4.previous as nfs4.nro.");
        return StorageError;
    }
    nfs4vita::switch_log_line("Switch update installed, previous NRO saved.");
    return Installed;
}

Code run(Task task,unsigned epoch,update::Offer& offer){
    if(!canonical)return StorageError;
    const bool background=task==Task::Automatic;
    if(background && !due(std::time(nullptr)))return Idle;
    Network net;
    if(!net.curl || epoch!=ui.epoch)return NetworkError;
    if(task==Task::Install)return download(epoch,offer);
    char buf[update::MaxManifest];
    Transfer transfer{epoch,sizeof(buf),buf,nullptr};
    if(!transfer.fetch(update::ManifestUrl))
        return transfer.status==404 ? Unpublished : NetworkError;
    const auto status=update::inspect(buf,transfer.received,"switch",offer);
    if(status==update::Status::Invalid)return NetworkError;
    if(status==update::Status::Newer && (offer.size<4096 || offer.size>64*1024*1024))
        return NetworkError;
    if(epoch==ui.epoch)checked(std::time(nullptr));
    return status==update::Status::Current ? Current : Available;
}

void work(void*){
    mutexLock(&guard);
    for(;;){
        if(ui.save){
            ui.save=false;
            const bool enabled=ui.enabled;
            mutexUnlock(&guard);
            const bool ok=set_automatic(enabled);
            const bool stored=ok ? enabled : automatic();
            mutexLock(&guard);
            if(!ok && !ui.save){
                ui.enabled=stored;
                if(ui.pending==Task::None && ui.state!=Installed)ui.state=StorageError;
            }
            continue;
        }
        if(ui.stopping)break;
        if(ui.pending==Task::None){
            condvarWait(&wake,&guard);
            continue;
        }
        const auto task=ui.pending;
        const unsigned epoch=ui.epoch;
        auto offer=ui.offer;
        ui.pending=Task::None;
        mutexUnlock(&guard);
        const Code result=run(task,epoch,offer);
        mutexLock(&guard);
        ui.committing=false;
        if(epoch!=ui.epoch)continue;
        ui.offer=offer;
        ui.state=result;
    }
    mutexUnlock(&guard);
}
}

void prepare(const char* self,bool home){
    char version[64];
    std::snprintf(version,sizeof(version),"Switch %s",update::Version);
    nfs4vita::switch_log_line(version);
    canonical=is_install(self,home);
    ui.enabled=automatic();
}
void start(){
    if(R_SUCCEEDED(threadCreate(&worker,work,nullptr,nullptr,0x20000,0x30,-2))){
        ready=R_SUCCEEDED(threadStart(&worker));
        if(!ready)threadClose(&worker);
    }
    if(!ready)ui.state=StorageError;
}
void shutdown(){
    if(!ready)return;
    mutexLock(&guard);
    ui.stopping=true;
    ui.cancel();
    condvarWakeOne(&wake);
    mutexUnlock(&guard);
    threadWaitForExit(&worker);
    threadClose(&worker);
    ready=false;
}

// The stock menu is the only source of commands. No network, SD, signing,
// frame presentation or blocking joins run on the caller's thread.
unsigned query(int action,char* version){
    mutexLock(&guard);
    if(ready && action){
        ui.action(action);
        if(ui.save || ui.pending!=Task::None)condvarWakeOne(&wake);
    }
    const unsigned value=ui.read(version);
    mutexUnlock(&guard);
    return value;
}
}
