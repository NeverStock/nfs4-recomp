/* One-time receiver for the original game disc. Installed/launched by the
 * paired bridge, it has one destination, one allowed peer and a pinned digest. */
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "sha256.h"
#include "media_config.h"

static const char part[]="ux0:data/nfs4hs/disc.bin.part";
static const char final[]="ux0:data/nfs4hs/disc.bin";
static FILE *logfile;
static uint8_t buf[65536],network[1024*1024];
static void record(const char *msg,int number){
    if(logfile){fprintf(logfile,"%s %d\n",msg,number);fflush(logfile);}
}
static int receive_exact(int sock,void *dst,int len){
    int have=0;
    while(have<len){int n=sceNetRecv(sock,(char*)dst+have,len-have,0);if(n<=0)return 0;have+=n;}
    return 1;
}
static int hash_file(const char *path,unsigned length){
    FILE *f=fopen(path,"rb");if(!f)return 0;
    SHA256_CTX ctx;sha256_init(&ctx);unsigned pos=0;size_t n;
    while((n=fread(buf,1,sizeof(buf),f))){sha256_update(&ctx,buf,n);pos+=n;sceKernelPowerTick(0);}
    uint8_t hash[32];sha256_final(&ctx,hash);int ok=!ferror(f)&&pos==length&&!memcmp(hash,disc_digest,32);fclose(f);return ok;
}
static int transfer(int sock){
    uint8_t key[32];
    if(!receive_exact(sock,key,sizeof(key)) || memcmp(key,transfer_key,32))return 0;
    FILE *already=fopen(final,"rb");
    if(already){fclose(already);int ok=hash_file(final,disc_length);record("existing image verified",ok);
        unsigned n=sceNetHtonl(ok?disc_length:0xffffffffu);sceNetSend(sock,&n,4,0);if(ok)sceNetSend(sock,"OK",2,0);return ok;}
    FILE *f=fopen(part,"ab");if(!f){record("open partial failed",errno);return 0;}
    if(fseek(f,0,SEEK_END)!=0){fclose(f);return 0;}
    long offset=ftell(f);if(offset<0||(unsigned)offset>disc_length){fclose(f);return 0;}
    unsigned pos=(unsigned)offset,net=sceNetHtonl(pos);
    if(sceNetSend(sock,&net,4,0)!=4){fclose(f);return 0;}
    record("resuming disc bytes",pos);
    unsigned mark=pos/(8u*1024*1024);
    while(pos<disc_length){
        unsigned want=disc_length-pos;if(want>sizeof(buf))want=sizeof(buf);
        int n=sceNetRecv(sock,buf,want,0);
        if(n<=0 || fwrite(buf,1,n,f)!=(unsigned)n){fclose(f);record("interrupted at bytes",pos);return 0;}
        pos+=n;
        if(pos/(8u*1024*1024)!=mark){mark=pos/(8u*1024*1024);fflush(f);record("received bytes",pos);sceKernelPowerTick(0);}
    }
    if(fclose(f)!=0)return 0;
    record("verifying disc bytes",pos);
    if(!hash_file(part,disc_length)){record("sha256 mismatch",pos);return 0;}
    if(rename(part,final)!=0){record("commit failed",errno);return 0;}
    record("disc SHA256 verified and committed",pos);sceNetSend(sock,"OK",2,0);return 1;
}
int main(void){
    logfile=fopen("ux0:data/nfs4hs/media-transfer.log","w");record("media receiver",1);
    int rc=sceSysmoduleLoadModule(SCE_SYSMODULE_NET);record("net module",rc);
    SceNetInitParam net={network,sizeof(network),0};rc=sceNetInit(&net);record("net init",rc);
    SceNetSockaddrIn pc_addr={0};pc_addr.sin_len=sizeof(pc_addr);pc_addr.sin_family=SCE_NET_AF_INET;pc_addr.sin_port=sceNetHtons(disc_port);
    sceNetInetPton(SCE_NET_AF_INET,transfer_host,&pc_addr.sin_addr);
    int client=sceNetSocket("NFS4 media",SCE_NET_AF_INET,SCE_NET_SOCK_STREAM,0);
    if(client>=0){
        rc=sceNetConnect(client,(SceNetSockaddr*)&pc_addr,sizeof(pc_addr));record("connect to media host",rc);
        if(rc==0 && sceNetSend(client,transfer_key,32,0)==32 && transfer(client)){
            sceNetSocketClose(client);fclose(logfile);return 0;
        }
        sceNetSocketClose(client);
    }
    int server=sceNetSocket("NFS4 disc",SCE_NET_AF_INET,SCE_NET_SOCK_STREAM,0);
    if(server<0){record("socket failed",server);return 1;}
    SceNetSockaddrIn addr={0};addr.sin_len=sizeof(addr);addr.sin_family=SCE_NET_AF_INET;addr.sin_port=sceNetHtons(disc_port);
    sceNetCtlInit();SceNetCtlInfo info={0};
    if(sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS,&info)==0)
        sceNetInetPton(SCE_NET_AF_INET,info.ip_address,&addr.sin_addr);
    int one=1;sceNetSetsockopt(server,SCE_NET_SOL_SOCKET,SCE_NET_SO_REUSEADDR,&one,sizeof(one));
    rc=sceNetBind(server,(SceNetSockaddr*)&addr,sizeof(addr));if(rc<0){record("bind failed",rc);return 1;}
    rc=sceNetListen(server,1);if(rc<0){record("listen failed",rc);return 1;}
    SceNetInAddr pc={0};sceNetInetPton(SCE_NET_AF_INET,transfer_host,&pc);
    record("listening",disc_port);
    for(;;){
        SceNetSockaddrIn peer={0};unsigned len=sizeof(peer);
        int sock=sceNetAccept(server,(SceNetSockaddr*)&peer,&len);if(sock<0)break;
        int timeout=15000000;sceNetSetsockopt(sock,SCE_NET_SOL_SOCKET,SCE_NET_SO_RCVTIMEO,&timeout,sizeof(timeout));
        int ok=peer.sin_addr.s_addr==pc.s_addr && transfer(sock);
        sceNetSocketClose(sock);if(ok)break;
    }
    sceNetSocketClose(server);if(logfile)fclose(logfile);return 0;
}
