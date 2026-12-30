#pragma once
// Only the release game and the offline installer include this file, once each.
#define NFS4_UPDATE_IMPLEMENTATION
#include "../../shared/update/update.hpp"
#include <cstdio>
#include <cstring>

namespace vita_update {
using nfs4_update::Offer;
using nfs4_update::MaxManifest;
using nfs4_update::Version;
constexpr char StagedSelf[]="ux0:data/nfs4hs/update.part";
constexpr char StagedManifest[]="ux0:data/nfs4hs/update.manifest";
struct Slot {const char* self; const char* manifest;};
constexpr Slot Installed[]={{"app0:nfs4-a.self","app0:nfs4-a.txt"},
                            {"app0:nfs4-b.self","app0:nfs4-b.txt"}};

struct Manifest {
    unsigned char bytes[MaxManifest+1];
    size_t size=0;
    bool read(const char* path, Offer& offer) {
        auto* f=std::fopen(path,"rb");
        if(!f)return false;
        size=std::fread(bytes,1,sizeof(bytes),f);
        bool ok=!std::ferror(f)&&std::feof(f);
        std::fclose(f);
        return ok&&nfs4_update::parse(bytes,size,"vita",offer);
    }
    bool save(const char* path)const {
        auto* f=std::fopen(path,"wb");
        if(!f)return false;
        bool ok=std::fwrite(bytes,1,size,f)==size;
        return std::fclose(f)==0&&ok;
    }
};

inline bool newer(const Offer& candidate,const Offer& previous) {
    uint32_t a[3],b[3];
    if(!nfs4_update::versionParts(candidate.version,a)||!nfs4_update::versionParts(previous.version,b))return false;
    for(int i=0;i<3;++i)if(a[i]!=b[i])return a[i]>b[i];
    return false;
}

// Only consider complete, signed releases newer than this binary. When a
// slot itself starts, it cannot dispatch recursively to its own version.
inline int active_slot(Offer& active) {
    Manifest data;
    int choice=-1;
    for(int i=0;i<2;++i) {
        Offer candidate{};
        if(data.read(Installed[i].manifest,candidate) &&
           (choice<0||newer(candidate,active)) &&
           nfs4_update::verify(Installed[i].self,candidate)) {
            active=candidate;
            choice=i;
        }
    }
    return choice;
}
}
