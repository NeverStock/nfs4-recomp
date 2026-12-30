#pragma once
// IPv4 datagrams. Addresses and ports stay in network byte order.
#include <cstdint>
#ifdef __vita__
#include <psp2/sysmodule.h>
#include <psp2/net/net.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/ctrl.h>
#include <psp2/power.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#ifndef __vita__
#include <chrono>
#include <thread>
#endif

#ifdef __SWITCH__
namespace nfs4vita { bool switch_socket_init(); bool switch_cancel_lan(); }
#endif
namespace nfs4lan {
#ifdef __vita__
using Address=SceNetSockaddrIn;
using Socket=int;
constexpr Socket invalid=-1;
inline std::uint32_t now(){return sceKernelGetProcessTimeWide()/1000;}
inline std::uint32_t micros(){return sceKernelGetProcessTimeWide();}
inline void rest(){sceKernelPowerTick(SceKernelPowerTickType(0));sceKernelDelayThread(5000);}
inline bool aborted(){
    SceCtrlData pad{};
    return sceCtrlPeekBufferPositive(0,&pad,1)>0&&(pad.buttons&SCE_CTRL_SELECT)&&(pad.buttons&SCE_CTRL_DOWN);
}
inline unsigned hostIp(const Address& a){return sceNetNtohl(a.sin_addr.s_addr);}
#else
using Address=sockaddr_in;
#ifdef _WIN32
using Socket=SOCKET;
constexpr Socket invalid=INVALID_SOCKET;
#else
using Socket=int;
constexpr Socket invalid=-1;
#endif
inline std::uint32_t now(){
    using namespace std::chrono;
    return std::uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
inline std::uint32_t micros(){
    using namespace std::chrono;
    return std::uint32_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}
inline void rest(){std::this_thread::sleep_for(std::chrono::milliseconds(5));}
#ifdef __SWITCH__
inline bool aborted(){return nfs4vita::switch_cancel_lan();}
#else
inline bool aborted(){return false;}
#endif
inline unsigned hostIp(const Address& a){return ntohl(a.sin_addr.s_addr);}
#endif
inline bool localIp(unsigned ip){
    return (ip>>24)==10||(ip>>24)==127||(ip>>20)==0xac1||
           (ip>>16)==0xc0a8||(ip>>16)==0xa9fe;
}
inline bool same(const Address& a,const Address& b){
    return a.sin_addr.s_addr==b.sin_addr.s_addr&&a.sin_port==b.sin_port;
}
inline Address endpoint(unsigned port){
    Address a{};
#ifdef __vita__
    a.sin_len=sizeof(a);a.sin_family=SCE_NET_AF_INET;a.sin_port=sceNetHtons(port);
#else
#if defined(__APPLE__) || defined(__SWITCH__)
    a.sin_len=sizeof(a);
#endif
    a.sin_family=AF_INET;a.sin_port=htons(port);
#endif
    return a;
}
inline bool parse(Address& a,const char* s){
#ifdef __vita__
    int ok=sceNetInetPton(SCE_NET_AF_INET,s,&a.sin_addr);
#else
    int ok=inet_pton(AF_INET,s,&a.sin_addr);
#endif
    return ok==1&&localIp(hostIp(a));
}

struct Udp {
    Socket fd=invalid;
    bool initialized=false;
    bool open(unsigned port){
        close();
#ifdef __SWITCH__
        if(!nfs4vita::switch_socket_init())return false;
#endif
        int one=1;
#ifdef __vita__
        // Even sceNetHtons and sceNetInetPton are imports from SceNet.
        // Bootstrap the module before constructing the first address.
        if(!initialized){
            alignas(64) static unsigned char pool[256*1024];
            if(sceSysmoduleIsLoaded(SCE_SYSMODULE_NET)!=SCE_SYSMODULE_LOADED&&
               sceSysmoduleLoadModule(SCE_SYSMODULE_NET)<0)return false;
            int rc=sceNetShowNetstat();
            if(unsigned(rc)==unsigned(SCE_NET_ERROR_ENOTINIT)){
                SceNetInitParam p{pool,sizeof(pool),0};
                rc=sceNetInit(&p);
            }
            if(rc<0)return false;
            initialized=true;
        }
        auto a=endpoint(port);
        fd=sceNetSocket("NFS4LAN",SCE_NET_AF_INET,SCE_NET_SOCK_DGRAM,0);
        if(fd<0){fd=invalid;return false;}
        if(sceNetSetsockopt(fd,SCE_NET_SOL_SOCKET,SCE_NET_SO_NBIO,&one,sizeof(one))<0||
           sceNetSetsockopt(fd,SCE_NET_SOL_SOCKET,SCE_NET_SO_BROADCAST,&one,sizeof(one))<0||
           sceNetBind(fd,reinterpret_cast<SceNetSockaddr*>(&a),sizeof(a))<0){close();return false;}
#else
#ifdef _WIN32
        if(!initialized){
            WSADATA wsa{};
            if(WSAStartup(MAKEWORD(2,2),&wsa))return false;
            initialized=true;
        }
#endif
        auto a=endpoint(port);
        fd=socket(AF_INET,SOCK_DGRAM,0);
        if(fd==invalid)return false;
#ifdef _WIN32
        u_long on=1;
        bool ok=ioctlsocket(fd,FIONBIO,&on)==0;
#else
        bool ok=fcntl(fd,F_SETFL,O_NONBLOCK)==0;
#endif
        if(!ok||setsockopt(fd,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&one),sizeof(one))||
           bind(fd,reinterpret_cast<sockaddr*>(&a),sizeof(a))){close();return false;}
#endif
        return true;
    }
    void close(){
        if(fd==invalid)return;
#ifdef __vita__
        sceNetSocketClose(fd);
#elif defined(_WIN32)
        closesocket(fd);
#else
        ::close(fd);
#endif
        fd=invalid;
    }
    void send(const Address& a,const unsigned char* data,unsigned len){
#ifdef __vita__
        sceNetSendto(fd,data,len,SCE_NET_MSG_DONTWAIT,reinterpret_cast<const SceNetSockaddr*>(&a),sizeof(a));
#else
        sendto(fd,reinterpret_cast<const char*>(data),len,0,reinterpret_cast<const sockaddr*>(&a),sizeof(a));
#endif
    }
    int read(Address& a,unsigned char* data,unsigned size){
#ifdef __vita__
        unsigned n=sizeof(a);
        return sceNetRecvfrom(fd,data,size,SCE_NET_MSG_DONTWAIT,reinterpret_cast<SceNetSockaddr*>(&a),&n);
#else
#ifdef _WIN32
        int n=sizeof(a);
#else
        socklen_t n=sizeof(a);
#endif
        return int(recvfrom(fd,reinterpret_cast<char*>(data),size,0,reinterpret_cast<sockaddr*>(&a),&n));
#endif
    }
};
}
