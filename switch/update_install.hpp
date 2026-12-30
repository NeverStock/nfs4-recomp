#pragma once
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace nfs4_switch_update {

inline constexpr const char* Executable = "sdmc:/switch/nfs4hs/nfs4.nro";
inline constexpr const char* Staging    = "sdmc:/switch/nfs4hs/nfs4.download";
inline constexpr const char* Previous   = "sdmc:/switch/nfs4hs/nfs4.previous";
inline constexpr const char* Disabled   = "sdmc:/switch/nfs4hs/updates.off";
inline constexpr const char* LastCheck  = "sdmc:/switch/nfs4hs/updates.last";

// Only update our canonical installation. A second NRO on the same SD
// must never silently replace the copy used by the HOME shortcut.
inline bool is_install(const char* path, bool home) {
    if(!home && (!path || (std::strcmp(path,Executable) && std::strcmp(path,Executable+5))))return false;
    struct stat s{};
    return stat(Executable,&s)==0 && S_ISREG(s.st_mode);
}

inline bool automatic(const char* path=Disabled) {
    struct stat s{};
    return stat(path,&s)!=0 && errno==ENOENT;
}

inline bool set_automatic(bool on,const char* path=Disabled) {
    if(on)return std::remove(path)==0 || errno==ENOENT;
    auto* f=std::fopen(path,"wb");
    return f && std::fclose(f)==0;
}

inline bool due(std::time_t now,const char* path=LastCheck) {
    auto* f=std::fopen(path,"rb");
    if(!f)return true;
    long long previous=0;
    const bool ok=std::fscanf(f,"%lld",&previous)==1;
    std::fclose(f);
    return !ok || previous<=0 || previous>now || now-previous>=86400;
}

inline void checked(std::time_t now,const char* path=LastCheck) {
    if(auto* f=std::fopen(path,"wb")){
        std::fprintf(f,"%lld\n",static_cast<long long>(now));
        std::fclose(f);
    }
}

enum class Swap { Installed, Kept, Recover };

// libnx does not support rename over an existing SD file. The staged
// file is closed and verified before either rename. Restore on failure.
inline Swap install_verified(const char* current,const char* staged,const char* backup) {
    if(std::remove(backup)!=0 && errno!=ENOENT)return Swap::Kept;
    if(std::rename(current,backup)!=0)return Swap::Kept;
    if(std::rename(staged,current)==0)return Swap::Installed;
    return std::rename(backup,current)==0 ? Swap::Kept : Swap::Recover;
}

}
