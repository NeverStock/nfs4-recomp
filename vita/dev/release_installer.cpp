// Offline installer. No network, no command-line paths and no replacement
// of eboot.bin, the running version, the LiveArea files or any user data.
#include "release_slot.hpp"
#include "release_ui.hpp"
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>

namespace vita_update {
constexpr Slot Targets[]={{"ux0:app/NFSH00004/nfs4-a.self","ux0:app/NFSH00004/nfs4-a.txt"},
                          {"ux0:app/NFSH00004/nfs4-b.self","ux0:app/NFSH00004/nfs4-b.txt"}};
constexpr char Pending[]="ux0:app/NFSH00004/nfs4-update.pending";

// The output is an inactive slot. Publish its signed manifest last so an
// interruption can never make a partial copy the active executable.
static bool install() {
    Manifest incoming;
    Offer offered{},installed{};
    if(!incoming.read(StagedManifest,offered)||!nfs4_update::verify(StagedSelf,offered))return false;
    int active=active_slot(installed);
    if(active>=0&&!newer(offered,installed))return false;
    char title[32]{};
    // Process zero refers to this title, parameter 12 is the SFO title ID.
    if(sceAppMgrAppParamGetString(0,12,title,sizeof(title))<0||
       std::strcmp(title,"NFSH00004")!=0)return false;
    if(sceAppMgrUmount("app0:")<0)return false;
    const auto& target=Targets[active==0?1:0];
    auto* src=std::fopen(StagedSelf,"rb");
    if(!src)return false;
    auto* dst=std::fopen(target.self,"wb");
    bool ok=dst!=nullptr;
    unsigned char buf[8192];
    for(unsigned left=offered.size;ok&&left;) {
        unsigned n=left>sizeof(buf)?sizeof(buf):left;
        ok=std::fread(buf,1,n,src)==n&&std::fwrite(buf,1,n,dst)==n;
        left-=n;
    }
    std::fclose(src);
    if(dst&&std::fclose(dst)!=0)ok=false;
    if(!ok||sceIoSync("ux0:",0)<0||!nfs4_update::verify(target.self,offered))return false;
    if(!incoming.save(Pending)||sceIoSync("ux0:",0)<0)return false;
    Manifest saved;
    Offer check{};
    if(!saved.read(Pending,check)||saved.size!=incoming.size||
       std::memcmp(saved.bytes,incoming.bytes,saved.size)!=0)return false;
    // A failed commit still leaves the previous slot and eboot.bin intact.
    sceIoRemove(target.manifest);
    if(sceIoRename(Pending,target.manifest)<0)return false;
    sceIoRemove(StagedSelf);
    sceIoRemove(StagedManifest);
    return true;
}
}

int main() {
    vita_update::Screen screen;
    screen.title("Installing verified game update...");
    bool ok=vita_update::install();
    if(screen.title(ok?"Update installed":"Could not install update")) {
        psvDebugScreenPuts(ok?"    Open the game again to play.\n":
            "    Your current game is still installed.\n"
            "    Check free space and homebrew permissions.\n"
            "    You can also install the latest VPK.\n");
        psvDebugScreenPuts("\n    [O] Close\n");
        screen.choose(SCE_CTRL_CIRCLE);
    }
    return ok?0:1;
}
