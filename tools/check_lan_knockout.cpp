// Standalone desktop test, compile with C++17 and -lws2_32 on Windows.
#define NFS4_DESKTOP_MESH
#include "../vita/lan.cpp"
#include <cassert>

namespace nfs4lan {
namespace {
constexpr u32 manager=race::Knockout::Manager,table=0x80160000;
constexpr u32 screen=0x80180000,sp=0x80181000,key=sp+0x100;
byte ram[0x200000]{};
Memory memory{ram};

Address loopback(Udp& socket){
    assert(socket.open(0));
    Address a{};
#ifdef _WIN32
    int size=sizeof(a);
#else
    socklen_t size=sizeof(a);
#endif
    assert(getsockname(socket.fd,reinterpret_cast<sockaddr*>(&a),&size)==0);
    assert(parse(a,"127.0.0.1"));
    return a;
}
void runRound(Session& host,unsigned original,unsigned active,unsigned last,bool knockout=true){
    const unsigned event=original==6?3:6;
    memory.WriteU8(race::Knockout::Front+4,2);
    memory.WriteU32(manager+4,1);
    memory.WriteU32(manager+8,event);
    memory.WriteU32(manager+0xc,original-active);
    memory.WriteU32(manager+0x10,active);
    memory.WriteU32(manager+0x18,table);
    memory.WriteU8(table+12,8);
    memory.WriteU8(table+14,6);
    const u32 desc=table+0x24+84*(6+event);
    memory.WriteU8(desc+1,original-1);
    memory.WriteU8(desc+5,knockout);
    memory.WriteU8(desc+6,original);
    host.knockout.stream(memory);
    assert(host.knockout.racers==(knockout?active:0));
    memory.WriteU32(manager+0x18,0);
    memory.WriteU32(setup,2);
    memory.WriteU32(setup+0x24,2);
    memory.WriteU32(setup+0x3c4,active);
    memory.WriteU32(finish::RacerCount,active);
    for(unsigned i=0;i<active;++i){
        const auto row=finish::Stats+i*finish::Stride;
        memory.WriteU32(row+0x80,2);
        memory.WriteU32(row+0x88,i==last?200:100+i);
    }
    host.phase=Drive;
    host.native=host.connected=host.inGame=host.results=true;
    host.cleanup(memory);
}

void test(bool early){
    Session host;
    Udp sink;
    const Address other=loopback(sink),server=loopback(host.udp),client=loopback(game.udp);
    host.role=Role::Host;host.reset(1);host.target=other;
    host.count=early?2:4;
    const unsigned seat=early?1:2;
    game.role=Role::Join;game.reset(2);game.target=server;
    game.self=seat;game.count=host.count;
    game.phase=early?Lobby:Drive;
    game.native=true;game.inGame=game.connected=!early;game.waiting=early;
    game.peers[0]={server,host.id,now(),0,game.phase,true};
    for(unsigned i=1;i<host.count;++i)
        host.peers[i]={i==seat?client:other,i==seat?game.id:100+i,now(),0,Drive,true};

    if(!early){
        runRound(host,6,6,seat,false); // Ordinary Special Event
        assert(!host.knockout.locked&&host.present()==4);
        runRound(host,6,6,5); // CPU last
        assert(host.knockout.locked&&host.present()==4);
    }else{
        runRound(host,4,2,1); // Final ends the series with both seats retained
        assert(!host.knockout.locked&&host.present()==2);
    }
    runRound(host,early?4:6,early?4:5,seat);
    if(!early){
        // Drop the entire initial notification burst, then send another
        // lobby heartbeat with the same session identity.
        Address source{};
        byte buffer[1400];
        while(game.udp.read(source,buffer,sizeof(buffer))>0){}
        host.target.sin_addr.s_addr=0xffffffff;
        game.sendTo(0,Lobby);
        for(int i=0;i<5;++i){host.poll();rest();}
        host.target=other;
    }
    for(int i=0;i<100&&game.udp.fd!=invalid;++i){game.poll();rest();}
    assert(game.udp.fd==invalid&&status()==Status::Eliminated);
    if(early){
        // Last guest is out. The host continues locally with the AI.
        assert(host.role==Role::Off&&!host.waiting);
        assert(!game.waiting);
        memory.WriteU32(screen+4,187);
        assert(menu(memory,screen,0,0,0)==0x10200);
        assert(menu(memory,screen,0,sp,0)==0x4c414e);
        assert(std::strcmp(reinterpret_cast<char*>(ram+(sp&0x1fffff)+0x28),"KNOCKED OUT")==0);
        memory.WriteU32(key,2);
        assert(menu(memory,screen,key,0,0)==0&&memory.ReadU32(key)==0x10);
    }else{
        game.cleanup(memory);
        assert(status()==Status::Eliminated&&game.role==Role::Off);
        assert(host.phase==Lobby&&host.count==3&&host.present()==3&&host.knockout.locked);
        assert(!host.peers[3].id&&host.peers[1].id==101&&host.peers[2].id==103);
        Packet probe;
        probe[Side]=unsigned(Role::Join);probe[Sender]=game.id;
        host.target.sin_addr.s_addr=0xffffffff;
        assert(host.identify(probe,client)==players);
        probe[Sender]++;
        assert(host.identify(probe,client)==players); // New identity is also rejected
        host.target=other;
        runRound(host,6,4,0); // Host defeat ends the event
        assert(!host.knockout.locked&&host.present()==3);
        host.target.sin_addr.s_addr=0xffffffff;
        assert(host.identify(probe,client)==3);
    }
    host.clear();game.clear();sink.close();
}
}
}
int main(){
    nfs4lan::test(false);
    nfs4lan::test(true);
    std::puts("PASS Knockout, AI and human elimination, late join lock and room transitions");
}
