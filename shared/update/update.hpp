#pragma once
#include <stdint.h>
#include <stddef.h>
#include "release.hpp"

namespace nfs4_update {
inline constexpr char Version[] = NFS4_RELEASE_VERSION;
inline constexpr char ManifestUrl[] = "https://github.com/NeverStock/nfs4-recomp/releases/latest/download/nfs4-updates.txt";
inline constexpr size_t MaxManifest = 4096;
struct Offer { char version[32]; char url[256]; uint32_t size; uint8_t sha256[32]; };
enum Status { Invalid, Current, Newer };
Status inspect(const void* data, size_t count, const char* platform, Offer& offer);
inline bool parse(const void* data, size_t count, const char* platform, Offer& offer) {
    return inspect(data, count, platform, offer) == Newer;
}
bool verify(const char* path, const Offer& offer);
}

#ifdef NFS4_UPDATE_IMPLEMENTATION
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define uECC_PLATFORM 0
#define uECC_WORD_SIZE 4
#define uECC_SUPPORTS_secp160r1 0
#define uECC_SUPPORTS_secp192r1 0
#define uECC_SUPPORTS_secp224r1 0
#define uECC_SUPPORTS_secp256k1 0
#define uECC_SUPPORT_COMPRESSED_POINT 0
#include "micro-ecc/uECC.c"

namespace nfs4_update {
namespace digest {
#include "sha256/sha256.c"
}
static bool unhex(const char* s, uint8_t* out, size_t bytes) {
    for (size_t i=0; i<2*bytes; ++i) {
        char c=s[i];
        int d = c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1;
        if (d<0) return false;
        if (i&1) out[i/2] |= d;
        else out[i/2] = uint8_t(d<<4);
    }
    return true;
}
static bool number(const char*& p, uint32_t& n, char delimiter, unsigned digits) {
    n=0;
    const char* start=p;
    while (*p>='0' && *p<='9') {
        if (p-start >= digits || (p>start && *start=='0')) return false;
        n=n*10+(*p++-'0');
    }
    if (p==start || *p!=delimiter) return false;
    if (delimiter) ++p;
    return true;
}
static bool versionParts(const char* p, uint32_t parts[3]) {
    return number(p,parts[0],'.',5) && number(p,parts[1],'.',5) && number(p,parts[2],0,5);
}
Status inspect(const void* data, size_t count, const char* platform, Offer& offer) {
    offer={};
    constexpr size_t trailer=10+128+1;
    if (!data || !platform || count>MaxManifest || count<=trailer+14) return Invalid;
    const auto* bytes=static_cast<const uint8_t*>(data);
    const size_t length=count-trailer;
    if (bytes[count-1]!='\n' || bytes[length-1]!='\n' || memchr(data,0,count) ||
        memcmp(data,"NFS4-UPDATE-1 ",14) || memcmp(bytes+length,"signature ",10)) return Invalid;
    uint8_t pub[64], sig[64], hash[32];
    digest::SHA256_CTX ctx;
    digest::sha256_init(&ctx);
    digest::sha256_update(&ctx,bytes,length);
    digest::sha256_final(&ctx,hash);
    if (!unhex(NFS4_SIGNER_HEX,pub,sizeof(pub)) ||
        !unhex(reinterpret_cast<const char*>(bytes)+length+10,sig,sizeof(sig)) ||
        !uECC_verify(pub,hash,sizeof(hash),sig,uECC_secp256r1())) return Invalid;
    const char* file = !strcmp(platform,"vita") ? "nfs4.self" : !strcmp(platform,"switch") ? "nfs4.nro" : nullptr;
    if (!file) return Invalid;
    const char* p=reinterpret_cast<const char*>(data)+14;
    const char* end=reinterpret_cast<const char*>(data)+length;
    const char* eol=static_cast<const char*>(memchr(p,'\n',end-p));
    if (!eol || size_t(eol-p)>=sizeof(offer.version)) return Invalid;
    Offer found{};
    memcpy(found.version,p,eol-p);
    uint32_t local[3], remote[3];
    if (!versionParts(found.version,remote) || !versionParts(Version,local)) return Invalid;
    p=eol+1;
    while (p<end) {
        eol=static_cast<const char*>(memchr(p,'\n',end-p));
        if (!eol) return Invalid;
        auto split=static_cast<const char*>(memchr(p,' ',eol-p));
        if (!split || split==p) return Invalid;
        bool match=size_t(split-p)==strlen(platform) && !memcmp(p,platform,split-p);
        p=split+1;
        uint32_t size;
        if (!number(p,size,' ',9) || !size || size>536870912 || eol-p!=64) return Invalid;
        uint8_t digestBytes[32];
        if (!unhex(p,digestBytes,32)) return Invalid;
        if (match) {
            if (found.size || size>67108864) return Invalid;
            found.size=size;
            memcpy(found.sha256,digestBytes,32);
        }
        p=eol+1;
    }
    if (!found.size) return Invalid;
    snprintf(found.url,sizeof(found.url),"https://github.com/NeverStock/nfs4-recomp/releases/download/v%s/%s",found.version,file);
    offer=found;
    for (int i=0; i<3; ++i) if (remote[i]!=local[i]) return remote[i]>local[i] ? Newer : Current;
    return Current;
}
bool verify(const char* path, const Offer& offer) {
    if (!offer.size || offer.size>67108864) return false;
    FILE* f=fopen(path,"rb");
    if (!f) return false;
    digest::SHA256_CTX ctx;
    digest::sha256_init(&ctx);
    uint8_t buffer[4096], hash[32];
    uint32_t total=0;
    while (total<=offer.size) {
        size_t n=fread(buffer,1,sizeof(buffer),f);
        if (!n) break;
        digest::sha256_update(&ctx,buffer,n);
        total+=n;
    }
    bool ok=total==offer.size && feof(f) && !ferror(f);
    fclose(f);
    digest::sha256_final(&ctx,hash);
    return ok && !memcmp(hash,offer.sha256,32);
}
}
#endif
