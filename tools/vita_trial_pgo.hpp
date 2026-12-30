#pragma once
// Used only by the training build. The records are length-prefixed so
// the host never has to open a path supplied by the device.
#include <cstdio>
#include <cstring>
#include <cstdlib>
extern "C" {
#include <gcov.h>
extern const gcov_info* __start_nfsprofile[];
extern const gcov_info* __stop_nfsprofile[];
}
namespace nfs4vita::training {
struct Sink {
    FILE* f;
    bool ok=true;
    unsigned entries=0;
    void put(const void* p,unsigned n) {
        if(n&&fwrite(p,1,n,f)!=n)ok=false;
    }
    void word(unsigned n){put(&n,4);}
};
static void name(const char* full,void* context){
    auto& s=*static_cast<Sink*>(context);
    const char* leaf=full;
    for(auto p=full;*p;++p)if(*p=='/'||*p=='\\')leaf=p+1;
    s.word(strlen(leaf));s.put(leaf,strlen(leaf));++s.entries;
}
static void dump(const void* data,unsigned size,void* context){
    if(!size)return;
    auto& s=*static_cast<Sink*>(context);
    s.word(size);s.put(data,size);
}
inline unsigned save(){
    Sink s{fopen("ux0:data/nfs4hs/arm-training.bin","wb")};
    if(!s.f)return 0;
    s.word(0x3150474e);
    for(auto it=__start_nfsprofile;it!=__stop_nfsprofile;++it){
        __gcov_info_to_gcda(*it,name,dump,[](unsigned n,void*){return std::malloc(n);},&s);
        s.word(0);
    }
    s.word(0);
    return fclose(s.f)==0&&s.ok?s.entries:0;
}
}
