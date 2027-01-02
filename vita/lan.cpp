#include "lan_socket.hpp"
#include "lan.hpp"
#include "lan_pursuit.hpp"
#include "lan_music.hpp"
#include "lan_setup.hpp"
#include "lan_knockout.hpp"
#include "../shared/update/menu.hpp"
#if defined(__SWITCH__) || defined(__vita__)
#include "driving_menu.hpp"
#endif
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
#include "simulation_loop.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#ifndef NFS4_DESKTOP_MESH
#include "game.hpp"
#include "platform.hpp"
#endif

namespace nfs4lan {
using u32=std::uint32_t;
using byte=unsigned char;
#ifdef NFS4_DESKTOP_MESH
struct Memory {
    byte* ram;
    u32 ReadU32(u32 a){u32 v;std::memcpy(&v,ram+(a&0x1fffff),4);return v;}
    byte ReadU8(u32 a){return ram[a&0x1fffff];}
    void WriteU32(u32 a,u32 x){std::memcpy(ram+(a&0x1fffff),&x,4);}
    void WriteU8(u32 a,byte x){ram[a&0x1fffff]=x;}
};
#define LAN_LOG(...) do{std::printf("[LAN] " __VA_ARGS__);std::puts("");std::fflush(stdout);}while(false)
#else
using Memory=nfs4vita::Memory;
#define LAN_LOG(...) nfs4vita::log_line("[LAN] " __VA_ARGS__)
#endif
namespace {
constexpr u32 setup=0x801144a4,record=setup+0x3d4,human=0x80110d0c;
constexpr unsigned port=7614,players=4,cars=9;
using namespace motion;
enum Phase : u32 { Lobby, Offer, Commit, Ready, Drive, Leave };
constexpr u32 knockedOut=1; // Leave reason, only from the paired host
using Settings=std::array<u32,race::Words>;

// LAN 5. Hosts relay snapshots, never addresses. Only the game thread
// touches the sockets, the menu and the per-driver interpolation queues.
enum Header : unsigned {
    Magic, Sender, Echo, Seq, Stage, Side, Count, Seat, Mask, Song, Payload
};
struct Packet {
    static constexpr unsigned capacity=368; // 1472 bytes + UDP and IPv4 headers
    static_assert(Payload+players*race::Words+music::Words<=capacity);
    static_assert(Payload+6*Words+pursuit::Words<=capacity);
    std::array<u32,capacity> w{};
    unsigned length=Payload;
    u32& operator[](unsigned i){return w[i];}
    u32 operator[](unsigned i)const{return w[i];}
    void append(const u32* p,unsigned n){
        std::copy_n(p,n,w.begin()+length);length+=n;
    }
    void send(Udp& udp,const Address& dest)const{
        byte buf[capacity*4];
        for(unsigned k=0;k<length;k++)
            for(unsigned j=0;j<4;j++)buf[4*k+j]=byte(w[k]>>(8*j));
        udp.send(dest,buf,length*4);
    }
    bool decode(const byte* p,int len){
        if(len<int(Payload*4)||len>int(capacity*4)||len%4)return false;
        length=unsigned(len)/4;
        for(unsigned k=0;k<length;k++,p+=4)
            w[k]=u32(p[0])|(u32(p[1])<<8)|(u32(p[2])<<16)|(u32(p[3])<<24);
        if(w[Magic]!=0x054c344e||!w[Sender]||!w[Seq]||w[Stage]>Leave||
           !w[Count]||w[Count]>players||w[Seat]>=players||
           (w[Side]!=unsigned(Role::Host)&&w[Side]!=unsigned(Role::Join)))return false;
        const bool host=w[Side]==unsigned(Role::Host);
        if(w[Stage]==Offer&&!host)
            return length==Payload+race::Words&&race::valid(&w[Payload]);
        if(w[Stage]==Commit&&host){
            if(w[Count]<2||!w[Seat]||w[Seat]>=w[Count]||
               length!=Payload+w[Count]*race::Words+music::Words||
               !music::valid(&w[length-music::Words]))return false;
            for(unsigned i=0;i<w[Count];++i)
                if(!race::valid(&w[Payload+i*race::Words]))return false;
            return true;
        }
        if(w[Stage]!=Drive)return length==Payload;
        if(w[Mask]>=(1u<<cars)||!w[Mask]||!music::validSong(w[Song]))return false;
        unsigned k=Payload;
        for(unsigned i=0;i<cars;i++)if(w[Mask]&(1u<<i)){
            if(k+Words>length)return false;
            State s;
            std::copy_n(&w[k],Words,s.begin());
            if(!s.valid())return false;
            k+=Words;
        }
        return k==length||(host&&k+1==length&&stats::validClock(w[k]))||
            (host&&k+pursuit::Words==length&&(w[k]&~pursuit::End)==pursuit::Tag);
    }
};

struct Peer {
    bool supportsPursuit=false;
    Address address{};
    u32 id=0,seen=0,seq=0;
    Phase phase=Lobby;
    bool paired=false,selected=false;
    Settings offer{};
};
struct Dismissed {
    Address address{};
    u32 id=0;
};
struct Vehicle {
    u32 car=0,seen=0,serial=0,ack=0,hit=cars,flags=0;
    State state{};
    History history{};
    State trafficPose{},trafficHalf{};
    bool civilian=false,patrolCar=false,changed=false;
    finish::Lap lap{};
    bool retired=false;
    bool fresh()const{return !retired&&state[Frame]&&now()-seen<350;}
    void accept(const State& next){
        if(next[Frame]<=state[Frame])return;
        history.push(next,civilian&&traffic::cosmeticChange(state,next));
        if(civilian&&history.size==1)trafficPose={};
        state=next;seen=now();
    }
};

std::atomic<Status> display{Status::Off};
std::atomic<bool> stop{false};
struct Session {
    Udp udp;
    Role role=Role::Off;
    Phase phase=Lobby;
    Address target{};
    Peer peers[players]{};
    Vehicle grid[cars]{};
    Settings settings[players]{};
    music::Player songs{};
    race::Names names{};
    stats::MissionPage missionPage{};
    race::Stock stock{};
    race::Knockout knockout{};
    Dismissed dismissed[players-1]{};
    u32 playlist[music::Words]{},missionClock=0;
    u32 id=0,seq=0,steps=0,lastSent=0,received=0,song=0;
    unsigned self=0,count=1,total=0,decimation=0,held=0;
    u32 sections=0;
    traffic::Clock trafficClock{};
    bool pursuitRace=false;
    pursuit::Board police{};
    blockade::State cordon{};
    u32 ioMicros=0,peakMicros=0,maxLead=0,intervals=0,contacts=0,appliedContacts=0;
    bool inGame=false,connected=false,pink=false,native=false;
    bool waiting=false,launch=false,results=false;
    unsigned readyCount=0,modeHint=0,trackHint=0;
    unsigned selected()const{
        if(!host())return readyCount;
        unsigned n=waiting;
        for(unsigned i=1;i<players;i++)if(online(i)&&peers[i].selected)++n;
        return n;
    }
    // FE command 5 has already passed the original car and event checks.
    // Defer it in the normal menu loop. Players can still back out and
    // change car while the remaining drivers are making their selections.
    unsigned frontend(Memory& m,u32 key,u32 command,bool before){
        if(!before&&command&&status()==Status::Eliminated&&m.ReadU32(command)==5){
            m.WriteU32(command,0);
            return 0;
        }
        if(!native||inGame||!command)return 0;
        if(before){
            if(!waiting)return 0;
            if((key==0x10||key==2)&&!launch){
                waiting=false;lastSent=now()-1000;
                LAN_LOG("menu unready");
            }
            return 1;
        }
        if(m.ReadU32(command)==5){
            m.WriteU32(command,0);
            if(!waiting)LAN_LOG("menu ready");
            waiting=true;lastSent=now()-1000;
        }
        if(!waiting)return 0;
        if(host()&&present()>=2&&selected()==present()){
            // A discovery datagram is not a confirmed seat. Once the
            // host locks the roster it must not hold the offer barrier.
            for(auto& peer:peers)if(!peer.paired)peer={};
            launch=true;send();
        }
        if(launch){
            waiting=false;
            m.WriteU32(command,5);
            LAN_LOG("menu start %u drivers",present());
        }
        return 0;
    }
    bool host()const{return role==Role::Host;}
    bool online(unsigned i)const{return i!=self&&peers[i].id&&peers[i].paired;}
    unsigned present()const{
        if(!host())return count;
        unsigned n=1;
        for(unsigned i=1;i<players;i++)if(online(i))++n;
        return n;
    }
    unsigned slot(unsigned index)const{
        if(!index)return self;
        return index<=self?index-1:index;
    }
    unsigned find(u32 car)const{
        if(car)for(unsigned i=0;i<total;++i)if(grid[i].car==car)return i;
        return cars;
    }
    void show(Status s){
        if(display.exchange(s)!=s)LAN_LOG("status %u",unsigned(s));
    }
    void sendTo(unsigned index,Phase stage,const Dismissed* out=nullptr){
        auto& peer=peers[index];
        Packet p;
        p[Magic]=0x054c344e;p[Sender]=id;p[Echo]=out?out->id:peer.id;
        p[Seq]=++seq;p[Stage]=stage;p[Side]=unsigned(role);
        p[Seat]=host()?index:self;
        p[Count]=host()&&phase<Commit?present():count;
        if(stage==Leave&&out)p[Mask]=knockedOut;
        if(stage==Lobby){
            p[Mask]=(host()?selected():unsigned(waiting))|(launch?0x100u:0);
            p[Song]=modeHint|(trackHint<<8);
        }
        // Offer/Commit's unused song word negotiates the optional police
        // extension. Earlier LAN 5 peers can still read the base datagram.
        if(stage==Offer&&!host()){
            p[Song]=pursuit::Tag;
            p.append(settings[0].data(),race::Words);
        }
        if(stage==Commit&&host()){
            if(peer.supportsPursuit)p[Song]=pursuit::Tag;
            for(unsigned i=0;i<count;++i)p.append(settings[i].data(),race::Words);
            p.append(playlist,music::Words);
        }
        if(stage==Drive){
            p[Song]=song;
            // Include all drivers each tick. Rotate spare bandwidth among
            // AI, traffic and cops, keeping the datagram below the IPv4 MTU.
            unsigned room=6;
            for(unsigned i=0;i<count;++i){
                auto& v=grid[i];
                if(!host()&&i!=self)continue;
                if(host()&&i==index&&v.ack==v.serial)continue;
                if(!v.state[Frame])continue;
                p[Mask]|=1u<<i;--room;
            }
            // Send removals and respawns first, then resume the normal
            // rotating schedule for nearby cars, police and opponents.
            if(host())for(unsigned i=count;i<total&&room;++i){
                if(grid[i].changed&&grid[i].state[Frame]){p[Mask]|=1u<<i;--room;}
            }
            if(host()&&total>count)for(unsigned j=0;j<total-count&&room;++j){
                const unsigned i=count+(steps*2+j)%(total-count);
                if(!(p[Mask]&(1u<<i))&&grid[i].state[Frame]){
                    p[Mask]|=1u<<i;--room;
                }
            }
            for(unsigned i=0;i<total;i++)if(p[Mask]&(1u<<i))p.append(grid[i].state.data(),Words);
            if(host()&&missionClock)p.append(&missionClock,1);
            if(host()&&pursuitRace&&peer.supportsPursuit&&police[pursuit::Frame])
                p.append(police.data(),pursuit::Words);
        }
        p.send(udp,out?out->address:peer.id?peer.address:target);
    }
    void send(){
        if(host()){
            if(!knockout.locked&&phase<=Offer&&present()<players)sendTo(0,phase);
            for(unsigned i=1;i<players;++i)if(peers[i].id)sendTo(i,phase);
        }else sendTo(0,phase);
        lastSent=now();
    }
    void clear(){
        native=waiting=launch=false;
        knockout={};
        if(udp.fd!=invalid){
            phase=Leave;
            for(int k=0;k<3;k++)
                for(unsigned i=0;i<players;++i)if(peers[i].id)sendTo(i,Leave);
        }
        udp.close();role=Role::Off;connected=inGame=false;
    }
    void reset(unsigned bound){
        static u32 serial=0;
        for(auto& peer:peers)peer={};
        for(auto& v:grid)v=Vehicle{};
        for(auto& s:settings)s={};
        results=false;stock={};phase=Lobby;self=total=0;count=1;
        decimation=held=seq=steps=received=song=contacts=appliedContacts=0;
        ioMicros=peakMicros=intervals=maxLead=0;
        connected=inGame=pink=native=waiting=launch=false;
        readyCount=modeHint=trackHint=0;
        id=micros()*2654435761u^(++serial*0x9e3779b9u)^bound;
        if(!id)id=1;
        lastSent=now()-1000;
        show(host()?Status::Hosting:Status::Looking);
    }
    void fail(Status s){
        if(inGame){
            if(udp.fd!=invalid){
                phase=Leave;send();udp.close();
            }
            connected=false;
        }else clear();
        show(s);
    }
    void leave(unsigned i){
        peers[i]={};
        if(!host()||phase>=Commit){
            if(host()&&phase==Drive&&present()>1){
                grid[i].retired=true;
                LAN_LOG("driver %u left",i+1);
                return;
            }
            fail(Status::Lost);return;
        }
        if(phase==Lobby&&present()==1){
            if(knockout.locked){clear();show(Status::Off);return;}
            launch=false;show(Status::Hosting);
        }
        lastSent=now()-1000;
    }
    unsigned identify(const Packet& p,const Address& src){
        if(p[Side]==unsigned(role)||(p[Echo]&&p[Echo]!=id))return players;
        if(!host()&&src.sin_port!=target.sin_port)return players;
        if(hostIp(target)!=0xffffffffu&&!same(src,target))return players;
        unsigned free=players;
        for(unsigned i=host()?1u:0u;i<(host()?players:1u);i++){
            const auto& peer=peers[i];
            if(peer.id&&same(src,peer.address))return p[Sender]==peer.id?i:players;
            if(!peer.id&&free==players)free=i;
        }
        if(knockout.locked){
            // If the initial notice was lost, answer the eliminated driver's
            // next heartbeat without reserving another lobby seat.
            if(p[Stage]!=Leave&&p[Echo]==id)
                for(const auto& out:dismissed)if(out.id==p[Sender]&&same(src,out.address))
                    sendTo(p[Seat],Leave,&out);
            return players;
        }
        if(phase>Offer||launch||p[Stage]>Offer||free==players)return players;
        auto& peer=peers[free];
        peer.address=src;peer.id=p[Sender];lastSent=now()-1000;
        return free;
    }
    void motionPacket(const Packet& p,unsigned from){
        if(p[Count]!=count||p[Seat]!=(host()?from:self)||p[Mask]>=(1u<<total)||
           (host()?p[Mask]!=(1u<<from):!(p[Mask]&1)))return;
        if(!host()&&pursuitRace){
            unsigned start=Payload;
            for(unsigned i=0;i<total;++i)if(p[Mask]&(1u<<i))start+=Words;
            if(start+pursuit::Words!=p.length)return;
            pursuit::Board next;
            std::copy_n(&p.w[start],pursuit::Words,next.begin());
            if(!next.valid(count,sections)||next[pursuit::Frame]<police[pursuit::Frame]||
               (police.ended()&&!next.ended()))return;
            police=next;
            std::copy_n(&police[pursuit::Cordon],blockade::Words,cordon.data);
        }
        if(!host())song=p[Song];
        unsigned k=Payload;
        for(unsigned i=0;i<total;i++)if(p[Mask]&(1u<<i)){
            State s;
            std::copy_n(&p.w[k],Words,s.begin());k+=Words;
            auto& v=grid[i];
            if(host()){
                // Ignore old pre-impact packets until the owner acknowledges
                // this driver's correction, independently of all other pairs.
                if(s[Impact]!=v.serial)continue;
                if(pursuitRace){
                    // A guest cannot give itself (or cancel) an arrest.
                    const auto flags=police.row(i)[pursuit::Flags];
                    if(s[Result]==3||flags&(pursuit::Busted|pursuit::Retired)){
                        s[Result]=s[Finish]=0;
                        std::fill_n(&s[LapTime],4,0u);
                    }
                }
                if(v.ack!=v.serial){
                    LAN_LOG("ack %u tick %u driver %u",v.serial,steps,i+1);
                    v.ack=v.serial;v.history.clear();v.state={};
                }
            }else if(i==self){
                if(s[Impact]>v.ack&&s[Partner]<total&&(s[Partner]!=i||pursuitRace))v.state=s;
                continue;
            }
            if(v.patrolCar&&!patrol::valid(s,sections,total))continue;
            if(v.civilian&&!traffic::valid(s,sections)){
                // Earlier LAN 5 hosts send ordinary AI poses with empty
                // input. Only allow this fallback before the first pose.
                if(v.state[Frame]||s[Input])continue;
                v.civilian=false;
            }
            v.accept(s);
        }
        if(!host()&&k<p.length&&settings[0][race::Stages])missionClock=p.w[k];
        ++received;
    }
    void poll(){
        byte buf[Packet::capacity*4+1];
        for(unsigned j=0;j<48;j++){
            Address src{};
            const int n=udp.read(src,buf,sizeof(buf));
            if(n<0)break;
            Packet p;
            if(!localIp(hostIp(src))||!p.decode(buf,n))continue;
            const unsigned i=identify(p,src);
            if(i==players)continue;
            auto& peer=peers[i];
            if(int32_t(p[Seq]-peer.seq)<=0||(peer.paired&&!p[Echo]))continue;
            const auto stage=Phase(p[Stage]);
            if(stage==Leave){
                if(!host()&&peer.paired&&p[Mask]==knockedOut){
                    LAN_LOG("knockout eliminated");
                    fail(Status::Eliminated);return;
                }
                leave(i);
                if(udp.fd==invalid)return;
                continue;
            }
            // A driver may dismiss the results screen before the others.
            // Keep the existing identity alive across that boundary; don't
            // treat the previous race's state as a new lobby selection.
            if(peer.paired&&p[Echo]&&((phase==Drive&&stage==Lobby&&peer.phase==Drive)||
               (phase==Lobby&&stage==Drive&&peer.phase==Lobby))){
                peer.seen=now();peer.seq=p[Seq];continue;
            }
            if(stage<peer.phase||(!p[Echo]&&stage>Offer))continue;
            if((stage>=Ready&&phase<Commit)||(host()&&stage==Commit&&phase<Commit))continue;
            if(!host()&&stage==Commit&&phase<Offer)continue;
            if(p[Echo]&&!peer.paired){
                peer.paired=true;
                if(phase==Lobby)show(Status::Paired);
                lastSent=now()-1000;
                LAN_LOG("paired %08x with %08x",id,peer.id);
            }
            peer.seen=now();peer.seq=p[Seq];peer.phase=stage;
            if(phase==Lobby&&p[Echo]){
                peer.selected=stage>=Offer||bool(p[Mask]&1);
                if(!host()){
                    readyCount=std::min(p[Mask]&7u,players);
                    if(stage==Lobby){modeHint=p[Song]&255;trackHint=p[Song]>>8;}
                    if(stage==Offer||(p[Mask]&0x100))launch=true;
                }
            }
            if(phase<Commit&&!host()&&p[Echo]){
                count=p[Count];self=p[Seat];
                if(stage==Commit){
                    peer.supportsPursuit=p[Song]==pursuit::Tag;
                    for(unsigned a=0;a<count;++a)
                        std::copy_n(&p.w[Payload+a*race::Words],race::Words,settings[a].begin());
                    std::copy_n(&p.w[p.length-music::Words],music::Words,playlist);
                }
            }
            if(host()&&stage==Offer){
                peer.supportsPursuit=p[Song]==pursuit::Tag;
                std::copy_n(&p.w[Payload],race::Words,peer.offer.begin());
            }
            if(stage==Drive&&inGame)motionPacket(p,i);
        }
        if(phase==Lobby||phase==Drive){
            // First-frame shader compilation and loading from disc may
            // stall simulation even after the physics barrier. Once all
            // cars are moving we can use the normal disconnect timeout.
            for(unsigned i=0;i<players;i++){
                if(!peers[i].id)continue;
                const u32 timeout=phase==Lobby||results||grid[i].state[Frame]<210?25000u:5000u;
                if(now()-peers[i].seen<=timeout)continue;
                LAN_LOG("timeout driver %u after %u ms at step %u",i+1,now()-peers[i].seen,steps);
                leave(i);
                if(udp.fd==invalid)return;
            }
        }
        if(phase!=Drive&&now()-lastSent>=(phase==Lobby?200u:55u))send();
    }
    bool all(Phase wanted)const{
        if(!host())return peers[0].paired&&peers[0].phase>=wanted;
        if(present()<2)return false;
        for(unsigned i=1;i<players;i++)
            if(peers[i].id&&(!peers[i].paired||peers[i].phase<wanted))return false;
        return true;
    }
    bool wait(Phase wanted){
        const u32 began=now();
        lastSent=began-1000;
        for(;;){
            poll();
            if(udp.fd==invalid)return false;
            if(all(wanted))return true;
            if(now()-began>120000||stop.exchange(false)||aborted()){
                fail(Status::Lost);return false;
            }
            rest();
        }
    }
    void compact(){
        count=1;
        for(unsigned i=1;i<players;i++)if(peers[i].paired){
            if(count!=i){peers[count]=peers[i];peers[i]={};}
            ++count;
        }
    }
    void prepare(Memory& m){
        if(role==Role::Off||inGame)return;
        auto& local=settings[0];
        stock.finish(m);
        music::capture(m,playlist);
        if(!race::capture(m,local.data())||!music::valid(playlist)){
            LAN_LOG("rejected mode %u track %u car %u count %u",m.ReadU32(setup),
                m.ReadU32(setup+0x3c),m.ReadU32(record),m.ReadU32(setup+0x3c4));
            fail(Status::Unsupported);return;
        }
        if(host()&&pink){local[race::Mode]=6;local[race::Laps]=2;}
        phase=Offer;show(Status::Waiting);
        if(host()){
            if(!wait(Offer))return;
            // A saved elimination round can have fewer rows than the lobby.
            if(knockout.racers&&present()>knockout.racers){
                fail(Status::Unsupported);return;
            }
            compact();
            for(unsigned i=1;i<count;++i)settings[i]=peers[i].offer;
            phase=Commit;
            if(!wait(Commit))return;
        }else{
            if(!wait(Commit))return;
            phase=Commit;send();
        }
        const u32* roster[players]{};
        for(unsigned i=0;i<count;i++)roster[i]=settings[i].data();
        if(!race::install(m,roster,count,self)){fail(Status::Unsupported);return;}
        total=m.ReadU32(setup+0x3c4);
        if(total<count||total>cars){fail(Status::Unsupported);return;}
        songs.install(m,playlist,host()?id:peers[0].id);
        results=false;missionClock=0;police={};cordon={};trafficClock={};
        pursuitRace=settings[0][race::Mode]==1&&!settings[0][race::Stages]&&
            m.ReadU32(setup+0x14)&&(host()||peers[0].supportsPursuit);
        inGame=connected=true;
        show(Status::Loading);
        LAN_LOG("palettes %u vs %u",m.ReadU32(record+12),m.ReadU32(record+0xb4+12));
        LAN_LOG("setup track %u flags %u grid %u car %u vs %u",settings[0][race::Track],
            settings[0][race::Conditions],m.ReadU32(record+0x54),m.ReadU32(record),m.ReadU32(record+0xb4));
        LAN_LOG("driver %u of %u mode %u laps %u cars %u",self+1,count,m.ReadU32(setup),m.ReadU32(setup+4),total);
    }
    void car(Memory& m,u32 address){
        if(!inGame||address<0x80010000||address>0x801ff600)return;
        const auto rec=m.ReadU32(address+0x288);
        if(rec<record||(rec-record)%race::Stride)return;
        const unsigned index=(rec-record)/race::Stride;
        if(index>=total)return;
        const unsigned i=slot(index);
        auto& v=grid[i];
        v.car=address;
        v.civilian=i>=count&&m.ReadU32(rec+4)==4;
        v.patrolCar=pursuitRace&&i>=count&&(m.ReadU32(rec+4)==8||m.ReadU32(rec+4)==16);
        if(index&&index<count){
            v.flags=m.ReadU32(rec+4);
            m.WriteU32(rec+4,(v.flags&0x40)|1u);
            names.before(m,index,i);
        }
    }
    void cleanup(Memory& m){
        if(!inGame)return;
        missionPage.end(m);
        names.after(m);
        for(unsigned i=1;i<count;++i)if(grid[slot(i)].flags)
            m.WriteU32(record+i*race::Stride+4,grid[slot(i)].flags);
        restoreScores(m,true);
        finish::post(m,count,self);
        if(native&&connected&&phase==Drive&&(results||grid[self].state[Result])){
            // Keep a finished room together for the next event. Continue
            // packet sequence numbers so a delayed race packet cannot
            // become a new offer. A quit or connection failure still leaves.
            for(auto& peer:peers){
                peer.phase=Lobby;peer.selected=false;peer.seen=now();
            }
            for(auto& v:grid)v=Vehicle{};
            steps=received=decimation=held=contacts=appliedContacts=0;
            intervals=ioMicros=maxLead=peakMicros=total=song=readyCount=0;
            results=inGame=connected=launch=waiting=pink=false;
            phase=Lobby;
            if(host()){
                const unsigned out=knockout.finish(m);
                if(out<knockout.racers)
                    LAN_LOG("knockout racers %u eliminated %u locked %u",knockout.racers,out+1,unsigned(knockout.locked));
                if(knockout.locked&&out<count&&online(out)){
                    for(auto& notice:dismissed)if(!notice.id){
                        notice={peers[out].address,peers[out].id};
                        for(int k=0;k<3;++k)sendTo(out,Leave,&notice);
                        break;
                    }
                    peers[out]={};
                }
                compact();
                // An empty room must not hold the native Start Race command.
                // The host continues against the remaining CPU competitors.
                if(knockout.locked&&count==1){clear();show(Status::Off);return;}
            }
            show(Status::Paired);send();return;
        }
        // The host may dismiss the standings before we leave the race.
        const bool out=status()==Status::Eliminated;
        clear();show(out?Status::Eliminated:Status::Off);
    }
    void result(Memory& m,u32 car,const State& s){
        if(!s[Result])return;
        if(m.ReadU32(car+0x390)<2){
            m.WriteU32(car+0x390,s[Result]);
            m.WriteU32(car+0x354,m.ReadU32(0x8011f368));
        }
        if(!s[Finish])return;
        if(m.ReadU32(car+0x364)!=s[Finish])
            LAN_LOG("peer result %u -> %u first %u",m.ReadU32(car+0x364),s[Finish],s[LapTime]);
        m.WriteU32(car+0x264,s[Progress]);
        m.WriteU32(car+0x360,s[Progress]);
        m.WriteU32(car+0x350,(s[Progress]+1)*m.ReadU32(0x8013dabc));
        m.WriteU32(car+0x364,s[Finish]);
        for(unsigned j=0;j<s[Progress];j++)m.WriteU32(car+0x368+4*j,s[LapTime+j]);
    }
    void retire(Memory& m,unsigned i){
        auto& v=grid[i];
        if(!v.car)return;
        if(m.ReadU32(v.car+0x390)<2){
            m.WriteU32(v.car+0x390,3);
            m.WriteU32(v.car+0x354,m.ReadU32(0x8011f368));
        }
        effects::controls(m,v.car,nullptr);
    }
    void capturePolice(Memory& m,bool ending=false){
        if(!host()||!pursuitRace||police.ended())return;
        police[pursuit::Header]=pursuit::Tag|(ending?pursuit::End:0);
        police[pursuit::Frame]=steps+1;
        spikes::capture(m,&police[pursuit::Belt]);
        // The physical barricade can remain in place while the dispatcher
        // moves from deployment (1) to the active roadblock (2).
        police[pursuit::RoadblockPhase]=std::min(2u,m.ReadU32(blockade::Status));
        if(!police[pursuit::RoadblockPhase])cordon.clear(m);
        std::copy_n(cordon.data,blockade::Words,&police[pursuit::Cordon]);
        for(unsigned i=0;i<count;++i){
            auto& v=grid[i];
            if(!v.car)continue;
            auto row=police.row(i);
            const auto prior=row[pursuit::Flags],spike=(row[pursuit::Timers]>>16)&511;
            pursuit::capture(m,v.car,row,v.retired);
            // Retain the host's relocation after a stop or spike hit
            // until acknowledged. A self partner denotes a reset.
            if(!i||v.retired||ending)continue;
            const auto flags=row[pursuit::Flags],flat=(row[pursuit::Timers]>>16)&511;
            if(((prior&pursuit::Pull)&&!(flags&pursuit::Pull))||
               (!(prior&pursuit::Busted)&&(flags&pursuit::Busted))||
               (bool(spike)!=bool(flat))){
                v.hit=cars;
                v.state[Impact]=++v.serial;v.state[Partner]=i;
                v.state[Point]=m.ReadU32(v.car+8)&65535;
            }
        }
    }
    void applyPolice(Memory& m){
        if(!pursuitRace||host()||!police[pursuit::Frame])return;
        unsigned arrested=0;
        for(unsigned i=0;i<count;i++)if(grid[i].car){
            const auto row=police.row(i);
            pursuit::apply(m,grid[i].car,row,i==self);
            arrested+=(row[pursuit::Flags]&pursuit::Busted)!=0;
        }
        m.WriteU32(pursuit::Arrests,arrested);
        m.WriteU32(blockade::Status,police[pursuit::RoadblockPhase]);
        spikes::apply(m,&police[pursuit::Belt]);
    }
    void restoreScores(Memory& m,bool copied){
        if(!pursuitRace||!police[pursuit::Frame])return;
        for(unsigned j=0;j<count;j++){
            const unsigned i=slot(j);
            if(!grid[i].car)continue;
            pursuit::scores(m,copied?finish::Stats+j*finish::Stride:grid[i].car+0x34c,police.row(i));
        }
    }
    void applyPatrol(Memory& m,const Vehicle& v){
        const auto& pose=v.trafficPose;
        const unsigned target=patrol::target(pose);
        patrol::apply(m,v.car,pose[Frame]?&pose:nullptr,
            target&&target<=total?grid[target-1].car:0u);
    }
    u32 contactStrength(Memory& m,u32 car,u32 other){
        // Cars_DoExtraCarCollisionProcessing can clear +190 before the
        // next network tick. The engine retains the last contact for AI.
        const auto value=m.ReadU32(car+0x190);
        if(!value&&pursuitRace&&m.ReadU32(car+0x1b0)==other&&
           m.ReadU32(pursuit::Clock)-m.ReadU32(car+0x1b8)<=2)return m.ReadU32(car+0x1b4);
        return value;
    }
    void snapshot(Memory& m){
        capturePolice(m);
        auto& s=grid[self].state;
        const auto own=grid[self].car;
        const auto prior=s[Finish];
        s.capture(m,own,steps+1);
        s[Input]=m.ReadU32(0x8013f0d0);
        s[Impact]=grid[self].ack;
        if(!s.valid()&&steps%30==0)LAN_LOG("invalid local state at step %u",steps);
        if(s[Finish]&&!prior)LAN_LOG("local result %u first %u",s[Finish],s[LapTime]);
        if(!host())return;
        song=songs.current(m);
        for(unsigned i=1;i<total;i++){
            auto& v=grid[i];
            if(!v.car)continue;
            if(v.hit<total){
                auto& hit=v.state;
                const u32 other=grid[v.hit].car;
                hit[Impact]=++v.serial;hit[Partner]=v.hit;
                hit[Strength]=contactStrength(m,v.car,other);
                hit[OtherStrength]=contactStrength(m,other,v.car);
                for(unsigned j=0;j<3;j++)hit[Point+j]=m.ReadU32(v.car+0x1a0+j*4);
                v.hit=cars;
                LAN_LOG("contact %u tick %u guest velocity %d %d driver %u",v.serial,steps,
                    int(m.ReadU32(v.car+0xac)),int(m.ReadU32(v.car+0xb4)),i+1);
            }
            if(i>=count||v.retired||v.serial!=v.ack){
                if(v.retired)retire(m,i);
                v.state.capture(m,v.car,std::max(steps+1,v.state[Frame]+1));
                if(v.patrolCar){
                    const auto previous=v.state[Impact];
                    const auto target=find(patrol::chasedCar(m,v.car));
                    patrol::capture(m,v.car,v.state,target<total?target+1:0);
                    v.changed=previous!=v.state[Impact];
                }else if(v.civilian){
                    const auto previous=v.state[Input];
                    traffic::capture(m,v.car,v.state);
                    // Prioritise actual spawns and removals over ordinary
                    // changes of direction, paint or driving mode.
                    v.changed=((previous^v.state[Input])&(traffic::Active|traffic::Hidden))!=0;
                }
                // During teleport/respawn the engine temporarily clears
                // transforms. Do not spoil the other snapshots in this tick.
                if(!v.state.valid())v.state[Frame]=0;
            }
        }
    }
    void restoreContact(Memory& m,u32 car,u32 other,unsigned strength,const State& s){
        if(pursuitRace&&s[strength]){
            m.WriteU32(car+0x1b0,other);m.WriteU32(car+0x1b4,s[strength]);
            m.WriteU32(car+0x1b8,m.ReadU32(pursuit::Clock));
        }
        m.WriteU32(car+0x190,s[strength]);m.WriteU32(car+0x194,other);
        m.WriteU32(car+0x198,0x50001);
        for(unsigned j=0;j<3;++j)m.WriteU32(car+0x1a0+4*j,s[Point+j]);
    }
    void apply(Memory& m){
        auto& v=grid[self];
        if(!host()){
            songs.follow(m,song);
            const State& s=v.state;
            if(s[Impact]>v.ack&&s[Partner]<total&&grid[s[Partner]].car){
                const u32 other=grid[s[Partner]].car;
                s.write(m,v.car);effects::damage(m,v.car,&s[Effects]);
                if(pursuitRace&&s[Partner]==self){
                    if(s[Point]<sections)traffic::place(m,v.car,s[Point],true);
                }else{
                    restoreContact(m,v.car,other,Strength,s);
                    restoreContact(m,other,v.car,OtherStrength,s);
                }
                v.ack=s[Impact];++appliedContacts;
                LAN_LOG("resolved %u tick %u velocity %d %d",v.ack,steps,int(s[Velocity]),int(s[Velocity+2]));
            }
        }
        const bool resync=!host()&&trafficClock.advance(grid[0].state[Frame]);
        for(unsigned i=0;i<total;++i){
            auto& r=grid[i];
            if(i==self||!r.car||(host()&&(i>=count||r.serial!=r.ack)))continue;
            if(r.retired){retire(m,i);continue;}
            if(r.civilian){
                if(resync)r.trafficPose={};
                if(!r.fresh())r.history.clear();
                const double time=resync&&r.history.size
                    ?std::max(trafficClock.time,double(r.history.at(0)[Frame])):trafficClock.time;
                traffic::advance(m,r.car,r.history,time,r.trafficPose,r.trafficHalf);
                continue;
            }
            if(r.patrolCar){
                // The guest never generates traffic during a lost packet
                // burst. Hide stale cars until the host sends a fresh pose.
                if(!r.fresh())r.trafficPose={};
                else if(!r.history.sample(r.trafficPose))r.trafficPose=r.state;
                applyPatrol(m,r);
                continue;
            }
            if(!r.fresh())continue;
            State pose;
            if(r.history.sample(pose))pose.write(m,r.car);
            effects::apply(m,r.car,&r.state[Effects]);
            result(m,r.car,r.state);
            if(i<count&&!pursuitRace)stats::apply(m,r.car,&r.state[Stats]);
        }
        applyPolice(m);
    }
    // A scene may not be resident until several frames AFTER Ready.
    // Keep pumping the network at the start lights without queueing more
    // local simulation steps. A guest follows the host, the host follows
    // each confirmed driver. Never block the renderer or wait mid-lap.
    bool loadingBehind()const{
        if(!native||steps<12||steps>=210)return false;
        for(unsigned i=0;i<count;++i)if(online(i)&&steps>grid[i].state[Frame]+8)return true;
        return false;
    }
    void tick(Memory& m,u32 tick){
        if(!inGame)return;
        if(!connected){
            for(unsigned i=0;i<count;++i)if(i!=self)retire(m,i);
            return;
        }
        // The results view starts a second simulation for the replay,
        // with reset cars. Never send these poses or overwrite the frozen
        // finish times. Keep the room alive until the native FE resumes.
        if(steps&&(results||(m.ReadU32(setup+0x24)==2&&m.ReadU32(0x80118300)))){
            if(!results){
                results=true;
                restoreScores(m,false);
                finish::prepare(m,count,self);
                LAN_LOG("results %u drivers",count);
            }
            poll();
            if(connected&&now()-lastSent>=100)send();
            return;
        }
        sections=m.ReadU32(traffic::Sections);
        if(!steps){
            for(unsigned i=0;i<count;++i)if(!grid[slot(i)].car||m.ReadU32(human+4*i)!=grid[slot(i)].car){
                LAN_LOG("roster error slot %u got %08x expected %08x",i,m.ReadU32(human+4*i),grid[slot(i)].car);
                fail(Status::Lost);return;
            }
            // No client drives until every machine has loaded its car models.
            // Host repeats the committed roster while slower peers are loading.
            if(!host())phase=Ready;
            if(!wait(Ready))return;
            phase=Ready;send();
            phase=Drive;show(Status::Racing);
        }
        const u32 began=micros();
        if(settings[0][race::Stages]){
            const auto clock=stats::missionClock(m,count,host()?0:missionClock);
            if(host())missionClock=clock;
        }
        if(!settings[0][race::Stages]){
            for(unsigned i=0;i<count;++i)grid[i].lap.observe(m,grid[i].car,sections);
        }
        snapshot(m);
        send();poll();
        if(!connected)return;
        apply(m);
        auto& other=grid[slot(1)].state;
        auto& own=grid[self].state;
        if(other[Frame]&&steps>other[Frame])maxLead=std::max(maxLead,steps-other[Frame]);
        const u32 cost=micros()-began;
        ioMicros+=cost;peakMicros=std::max(peakMicros,cost);
        if(++intervals==512){
            LAN_LOG("io %u peak %u paced 0 lead %u contacts %u confirmed %u applied %u held %u",
                ioMicros,peakMicros,maxLead,contacts,grid[1].ack,appliedContacts,held);
            intervals=ioMicros=peakMicros=maxLead=0;
        }
        if(++steps==1||steps%90==0)
            LAN_LOG("tick %u rx %u seq %u own %d %d peer %d %d speed %d %d laps %u %u",
                tick,received,other[Frame],int(own[Position])>>8,int(own[Position+2])>>8,
                int(other[Position])>>8,int(other[Position+2])>>8,int(own[Speed])>>16,
                int(other[Speed])>>16,own[Progress],other[Progress]);
    }
    void controls(Memory& m,u32 address){
        const unsigned i=find(address);
        if(!inGame||results||i>=count||i==self)return;
        const auto& v=grid[i];
        const bool live=connected&&v.fresh();
        const u32 pedals=live?v.state[Pedals]:0;
        m.WriteU8(address+0x43c,byte(pedals));
        m.WriteU8(address+0x43d,live?byte(pedals>>8):byte(180));
        m.WriteU8(address+0x43e,byte(pedals>>16)&7);
        m.WriteU32(address+0x44c,live?u32(int8_t(v.state[Steering])):0);
        effects::controls(m,address,live?&v.state[Effects]:nullptr);
    }
} game;
}

bool remotePursuit(){
    return game.inGame&&!game.host()&&game.pursuitRace&&game.phase==Drive;
}
bool pursuitEnded(){
    return remotePursuit()&&!game.results&&game.police.ended();
}
bool prepareBlockade(Memory& m,u32* args){
    return remotePursuit()&&!game.results&&game.connected&&game.cordon.prepare(m,args);
}
bool hasRemoteTraffic(){
    if(!game.connected||game.host()||game.results||game.phase!=Drive)return false;
    for(unsigned i=game.count;i<game.total;++i)
        if(game.grid[i].civilian||game.grid[i].patrolCar)return true;
    return false;
}
bool remoteTraffic(u32 car){
    if(!car||!game.connected||game.host()||game.results||game.phase!=Drive)return false;
    const unsigned i=game.find(car);
    return i<game.total&&(game.grid[i].civilian||game.grid[i].patrolCar);
}
unsigned presentTraffic(Memory& m,u32* changes){
    if(!hasRemoteTraffic())return 0;
    // Both physics steps have now run. Commit the precomputed endpoint
    // without sampling again, even if audio or rendering repeats this call.
    game.applyPolice(m);
    unsigned n=0;
    for(unsigned i=game.count;i<game.total;++i){
        const auto& v=game.grid[i];
        if(v.patrolCar&&v.car){game.applyPatrol(m,v);continue;}
        if(!v.civilian||!v.car)continue;
        const auto& pose=v.trafficPose;
        // apply() already checked the timeout for this tick. A clock
        // change during physics must not hide a car between the two passes.
        const bool live=pose[Frame]!=0;
        traffic::apply(m,v.car,live?&pose:nullptr);
        if(!live||!(pose[Input]&traffic::Active)||!m.ReadU32(v.car+0x884))continue;
        const auto colour=traffic::colour(pose[Input]);
        if((m.ReadU8(v.car+0x840)&7u)!=colour){
            changes[2*n]=v.car;changes[2*n+1]=colour;++n;
        }
    }
    return n;
}

bool admitInput(){
    if(!game.connected||game.results||game.phase!=Drive)return true;
    if(game.loadingBehind()){
        game.poll();
        if(!game.connected)return true;
        if(game.loadingBehind()){
            if(now()-game.lastSent>=50)game.send();
            ++game.held;
            return false;
        }
    }
    // Pace against recent owners only. Stalled peers cannot stop a race.
    for(unsigned i=0;i<game.count;i++)if(i!=game.self){
        const auto& v=game.grid[i];
        if(v.fresh()&&now()-v.seen<=75&&game.steps>v.state[Frame]+4){
            if(++game.decimation<4)return true;
            game.decimation=0;++game.held;
            return false;
        }
    }
    game.decimation=0;
    return true;
}
bool input(Memory& m,u32 address){
    if(!game.inGame)return false;
    const unsigned i=game.find(address);
    if(i>=game.count||i==game.self)return false;
    const auto& v=game.grid[i];
    // Bypass Replay_SaveInput for network drivers. Its two local replay
    // rings and Control_Human both assume physical controllers.
    m.WriteU32(0x8013e504,game.connected&&!game.results&&v.fresh()?v.state[Input]:0);
    return true;
}
bool pair(Memory&,u32 a,u32 b,bool contact){
    if(!game.connected||game.results||game.phase!=Drive||a==b)return false;
    const unsigned i=game.find(a),j=game.find(b);
    if(i>=game.total||j>=game.total)return false;
    if(!game.host()&&(game.grid[i].civilian||game.grid[j].civilian||
                    game.grid[i].patrolCar||game.grid[j].patrolCar))return !contact;
    if(i>=game.count&&j>=game.count)return false;
    // Secondary officers get their own spawn on the first AI update.
    // Until then the native placeholder cars occupy the same slice.
    if(game.settings[0][race::Stages]&&game.steps<6&&i<game.count&&j<game.count)return !contact;
    if(!game.host())return !contact;
    if(contact){
        if(i&&i<game.count)game.grid[i].hit=j;
        if(j&&j<game.count)game.grid[j].hit=i;
        ++game.contacts;
    }
    return false;
}
void cancel(){stop.store(true);}
// Run on the game thread before the platform shuts down its socket service.
// start(Off) deliberately ignores requests while a race is in progress.
void shutdown(){
    game.clear();
    stop=false;
    game.show(Status::Off);
}
Status status(){return display.load();}
void start(Role mode,const char* address){
    if(game.inGame)return;
    game.clear();stop=false;
    if(mode==Role::Off){game.show(Status::Off);return;}
    LAN_LOG("opening %s",mode==Role::Host?"host":"guest");
    unsigned bound=mode==Role::Host?port:port+1;
    while(!game.udp.open(bound)){
        if(mode==Role::Host||++bound>=port+players){game.show(Status::Error);return;}
    }
    game.target=endpoint(mode==Role::Host?port+1:port);
    game.target.sin_addr.s_addr=0xffffffff;
    if(address&&*address&&!parse(game.target,address)){
        game.udp.close();game.show(Status::Error);return;
    }
    game.role=mode;game.reset(bound);
}
// Keep the original four Game Setup items and their vtables untouched.
// Only virtual rows use the temporary strings in Draw__9tMenuNFS4.
namespace {
using GraphicsProvider=unsigned (*)(int,int,char (*)[32],unsigned);
#if defined(__SWITCH__) || defined(__vita__)
constexpr GraphicsProvider graphics=nfs4::graphics::graphics_options;
DrivingMenu<Memory> drivingPage;
#elif defined(NFS4_DESKTOP_MESH)
GraphicsProvider graphics=nullptr;
#else
constexpr GraphicsProvider graphics=nullptr;
#endif
// Game Options > Display uses tOptionsMenu, a separate eight-row screen.
// Preserve all eight HUD controls behind Race HUD. Its actual iterators,
// enabled state, selected item and save data are owned by the original game.
struct GraphicsMenu {
#if defined(NFS4_DESKTOP_MESH) || defined(__SWITCH__)
    static constexpr unsigned capacity=12;
#else
    static constexpr unsigned capacity=11;
#endif
    char rows[capacity][32]{};
    u32 screen=0,count=0,selected=0,animation=0;
    bool hud=false,advanced=false;
    unsigned first=0,total=0;

    static bool match(Memory& m,u32 p){
        if(!p||(m.ReadU32(p+4)&65535)!=0x1de||m.ReadU32(p+0x30))return false;
        for(unsigned i=0;i<8;++i){
            const u32 item=m.ReadU32(p+16+4*i);
            if(!item||m.ReadU32(item+4)!=(i?0x1e1+i:0x1e0))return false;
        }
        return true;
    }
    void refresh(int index,int delta){
#if defined(__vita__) && defined(NFS4_INDEPENDENT_SIM)
        // No previous GXM frame may still be reading the preferences.
        if(delta)nfs4vita::pipeline::acquire();
#endif
        count=std::min(capacity,graphics(index,delta,rows,capacity));
        for(unsigned i=0;i<count;++i){
            rows[i][31]=0;
            auto* split=std::strchr(rows[i],'|');
            if(!split||split==rows[i]||split-rows[i]>15||std::strlen(split+1)>15){
                count=0;
                break;
            }
            *split=0;
        }
        if(!count){
            std::strcpy(rows[0],"DISPLAY");
            std::strcpy(rows[0]+8,"UNAVAILABLE");
            count=1;
        }
        total=count;
        if(total<=7)advanced=false;
        // Keep the optional scaling controls next to the four race settings.
        unsigned race_rows=4;
#if defined(__SWITCH__)
        if(total==12)race_rows+=2;
#elif defined(NFS4_DESKTOP_MESH)
        if(total>7&&(!std::strcmp(rows[total-5],"UPSCALER")||!std::strcmp(rows[total-5],"METALFX")))
            ++race_rows;
#endif
        first=advanced?total-race_rows:0;
        count=total<=7?total:advanced?race_rows:total-race_rows;
        selected=std::min(selected,count);
    }
    unsigned input(Memory& m,u32 address){
        constexpr unsigned left=0x800,right=0x1000,up=0x200,down=0x400,back=0x10,ok=2,startKey=0x2000;
        const auto key=m.ReadU32(address);
        if(key<=1)return 0;
        const bool accept=key==ok||key==startKey;
        if(hud){
            if(key!=back)return 0;
            hud=false;
            refresh(-1,0);
            selected=count;
        }else if(key==back){
            if(!advanced)return 0;
            advanced=false;
            refresh(-1,0);
            selected=count;
        }else if(key==up||key==down){
            selected=(selected+(key==up?count:1))%(count+1);
        }else if(key==left||key==right||accept){
            if(selected<count)refresh(int(first+selected),key==left?-1:1);
            else if(!advanced&&total>7){
                advanced=true;
                selected=0;
                refresh(-1,0);
            }else hud=true;
        }else{
            return 0;
        }
        m.WriteU32(address,1);
        return key==up?3:key==left?5:key==right?6:4;
    }
    static void text(Memory& m,u32 dst,const char* s){
        unsigned i=0;
        for(;i<15&&s[i];++i)m.WriteU8(dst+i,byte(s[i]));
        m.WriteU8(dst+i,0);
    }
    u32 draw(Memory& m,u32 sp,u32 i){
        if(i>count)return 0;
        const u32 item=m.ReadU32(screen+16+i*4);
        const u32 fade=m.ReadU32(item+0x20)&65535;
        if(fade>=128)return 0;
        const char* label=i<count?rows[first+i]:(!advanced&&total>7?"RACE GRAPHICS":"RACE HUD");
        const char* value=i<count?label+std::strlen(label)+1:"OPTIONS";
        // Scratch tMenuItemLeftRightFade at +20, label and value at +50/+60.
        // Only the fields read by MyLeftRightDraw are needed.
        m.WriteU32(sp+0x24,sp+0x50);
        m.WriteU32(sp+0x28,i==selected?128:0);
        m.WriteU32(sp+0x40,fade);
        m.WriteU32(sp+0x48,i==selected?animation:0);
        text(m,sp+0x50,label);
        text(m,sp+0x60,value);
        return m.ReadU32(item+4);
    }
    unsigned handle(Memory& m,u32 p,u32 key,u32 stack,u32 row){
        if(!graphics||!match(m,p))return 0;
        if(screen!=p){
            *this={};screen=p;
            refresh(-1,0);
        }
        if(key)return input(m,key);
        if(hud)return 0;
        if(stack)return draw(m,stack,row);
        animation=(animation+1)%61;
        return count+1;
    }
} displayPage;
// Keep the release check out of the game loop. Only GAME SETUP polls the
// provider, and the result is frozen across the entire native row draw.
struct Updates {
    enum State : unsigned { Idle, Checking, Current, Available, Downloading, Installed,
                            Unavailable, Unpublished, StorageError };
    Nfs4UpdateProvider provider=nullptr;
    bool started=false, notified=false, automatic=false;
    unsigned state=Idle, percent=0;
    char version[32]{};
    void run(int action){
        if(!provider)return;
        std::memset(version,0,sizeof(version));
        unsigned result=provider(action,version);
        version[sizeof(version)-1]=0;
        state=result&255;
        automatic=(result&256)!=0;
        percent=std::min(100u,result>>16);
    }
    bool busy()const{return state==Downloading||state==Checking;}
    unsigned rows()const{return state==Idle?4:5;}
    const char* label(unsigned i,char (&info)[16])const{
        if(i==0)return busy()?"CANCEL":state==Available?"UPDATE NOW":state==Installed?"BACK":"CHECK NOW";
        if(i==1)return automatic?"AUTO ON":"AUTO OFF";
        if(i==2)return state==Available?"LATER":"BACK";
        if(i==3){
            std::snprintf(info,sizeof(info),"%s %.9s",state==Available||state==Downloading?"NEW":"VER",version);
            return info;
        }
        switch(state){
        case Checking:return "CHECKING";
        case Current:return "UP TO DATE";
        case Available:return "NEW UPDATE";
        case Downloading:std::snprintf(info,sizeof(info),"%u%% DONE",percent);return info;
        case Installed:return "RESTART";
        case Unpublished:return "NO RELEASE";
        case StorageError:return "DISK ERROR";
        default:return "FAILED";
        }
    }
} updates;
struct FrontMenu {
    enum Focus { Stock, Network, Choices, UpdateItem, UpdatePage } focus=Stock;
    u32 screen=0,choice=0;
    Status last=Status::Off;
    // Mirror tMenuItemGoToMenuNFS4Button's offset at +0x24. All English
    // LAN labels fit the FE's minimum span of 140 plus a 25 pixel gap.
    struct Ticker {
        unsigned x=14;
        unsigned advance(bool selected){
            if(!selected && x<16)return x=14;
            constexpr unsigned span=140+25;
            x=(x+span-(selected?2:4))%span;
            return x;
        }
    } network, updateItem;
    std::array<Ticker,5> options{};
    static bool root(Memory& m,u32 p){
        if(!p || (m.ReadU32(p+4)&65535)!=181 || m.ReadU32(p+0x20))return false;
        for(unsigned i=0;i<4;++i){
            const u32 item=m.ReadU32(p+16+4*i);
            if(!item || m.ReadU32(item+4)!=92+i)return false;
        }
        return true;
    }
    bool searching()const{return last==Status::Hosting||last==Status::Looking;}
    unsigned count()const{return searching()?1:last==Status::Paired&&game.host()?3:2;}
    unsigned rows()const{
        if(last==Status::Paired)return 4;
        return count()+(last!=Status::Off); // Status text is never selectable.
    }
    void update(){
        const auto state=status();
        if(last!=state){
            last=state;choice=0;options={};
            if(state==Status::Eliminated)focus=Choices;
        }
    }
    void pollUpdates(){
        if(!updates.provider||last!=Status::Off||game.waiting)return;
        auto old=updates.state;
        updates.run(updates.started?0:5);
        updates.started=true;
        if(updates.state==Updates::Available){
            if(!updates.notified && (focus==Stock||focus==UpdateItem)){
                focus=UpdatePage;choice=2;options={};
            }
            if(focus==UpdatePage){
                updates.notified=true;
                // A held confirm during a check must never start installation.
                if(old!=Updates::Available)choice=2;
            }
        }
    }
    // Return zero to dispatch normally, one to consume without a sound,
    // or the same navigation sound that the original menu would play.
    unsigned input(Memory& m,u32 address){
        const u32 key=m.ReadU32(address),selected=m.ReadU32(screen+8);
        constexpr unsigned up=0x200,down=0x400,back=0x10,ok=2,startKey=0x2000;
        if(key<=1)return 0;
        unsigned sound=1;
        if(focus==UpdatePage){
            const auto was=updates.state;
            if(key==down||key==up){
                choice=(choice+(key==up?2:1))%3;
                sound=key==up?3:4;
            }else if(key==back||(choice==2&&(key==ok||key==startKey))){
                if(updates.busy())updates.run(4);
                else {focus=UpdateItem;choice=0;options={};}
                sound=4;
            }else if(choice==1&&(key==ok||key==startKey||key==0x800||key==0x1000)){
                if(!updates.busy()){updates.run(1);sound=4;}
            }else if(choice==0&&(key==ok||key==startKey)){
                if(updates.state==Updates::Installed)focus=UpdateItem;
                else updates.run(updates.busy()?4:updates.state==Updates::Available?3:2);
                sound=4;
            }
            if(updates.state==Updates::Available&&was!=Updates::Available)choice=2;
        }else if(focus==UpdateItem){
            if(key==up)focus=Network;
            else if(key==down||key==back){focus=Stock;m.WriteU32(screen+8,0);}
            else if(key==ok||key==startKey){
                focus=UpdatePage;choice=updates.state==Updates::Available?2:0;
                options={};updateItem={};updates.notified|=updates.state==Updates::Available;
            }
            sound=key==up?3:4;
        }else if(focus==Stock){
            if(!((key==up&&selected==0)||(key==down&&selected==3)))return 0;
            focus=key==up&&updates.provider?UpdateItem:Network;
            sound=key==up?3:4;
        }else if(focus==Network){
            if(key==down&&updates.provider){
                focus=UpdateItem;sound=4;
            }else if(key==up||key==down||key==back){
                focus=Stock;
                m.WriteU32(screen+8,key==up?3:0);
                sound=key==up?3:4;
            }else if(key==ok||key==startKey){
                focus=Choices;choice=0;options={};
                network={};
                LAN_LOG("menu opened");
                sound=4;
            }
        }else if(key==up||key==down){
            const unsigned n=count();
            choice=(choice+(key==up?n-1:1))%n;
            if(n>1)sound=key==up?3:4;
        }else if(key==back||key==ok||key==startKey){
            if(last==Status::Paired&&key!=back&&choice<count()-1){
                // Only the host opens RACE TYPE. Guests use the game's
                // own car screen directly, with no dummy track selection.
                game.native=true;
                game.pink=game.host()&&choice==1;
                focus=Stock;
                m.WriteU32(screen+8,0);
                m.WriteU32(address,ok);
                LAN_LOG("menu %s",game.host()?(game.pink?"high stakes":"race type"):"select car");
                if(!game.host()||game.pink){
                    m.WriteU32(address,1);
                    return game.pink?0x4c414fu:0x4c414eu;
                }
                return 0;
            }
            if(searching()||last==Status::Paired){
                start(Role::Off);choice=0;
            }else if(key==back){
                if(last!=Status::Off)start(Role::Off);
                focus=Network;
            }else{
                start(choice?Role::Join:Role::Host);
                game.native=game.role!=Role::Off;
            }
            update();
            sound=4;
        }
        m.WriteU32(address,1);
        return sound;
    }
    unsigned draw(Memory& m,u32 sp,unsigned i){
        const char* label="LAN GAME";
        bool highlight=focus==Network&&i==4;
        unsigned word=0x4c414eu;
        unsigned x=14;
        char info[16]{};
        static constexpr const char* modes[]={"RACE TYPE","TEST DRIVE","SINGLE RACE","HOT PURSUIT",
                                               "TOURNAMENT","SPECIAL EVENT","HIGH STAKES"};
        auto hint=modes[game.modeHint<=6?game.modeHint:0];
        static constexpr const char* tracks[]={"","SNOWY RIDGE","","DOLPHIN COVE",
            "ROUTE ADONF","KINDIAK PARK","CELTIC RUINS","LANDSTRASSE",
            "DURHAM ROAD","RACEWAY 2","RACEWAY","RACEWAY 3"};
        const char* track=tracks[game.trackHint<=11?game.trackHint:0];
        if(!screen&&last==Status::Eliminated){
            label=i?"BACK":"KNOCKED OUT";
            highlight=i==1;
        }else if(game.waiting){
            if(i==0){
                std::snprintf(info,sizeof(info),"READY %u OF %u",game.selected(),game.present());
                label=info;
            }else if(i==1)label=hint;
            else if(i==2&&*track)label=track;
            else label="BACK TO CAR";
            highlight=i==(*track?3u:2u);
        }else if(focus==UpdatePage){
            label=updates.label(i,info);highlight=i==choice;
        }else if(focus==Choices){
            highlight=i==choice;
            if(searching())label=i?(last==Status::Hosting?"HOSTING":"SEARCHING"):"CANCEL";
            else if(last==Status::Paired){
                if(i==0)label=game.host()?"RACE TYPE":"SELECT CAR";
                else if(i==1&&game.host())label="HIGH STAKES";
                else if(i==count()-1)label="LEAVE";
                else if(i==count()){
                    std::snprintf(info,sizeof(info),"PLAYERS %u/4",game.present());
                    label=info;
                }else label=hint;
            }else if(i==count()){
                label=last==Status::Error?"NETWORK ERROR":
                      last==Status::Eliminated?"KNOCKED OUT":
                      last==Status::Unsupported?"INVALID RACE":"HOST LOST";
            }else label=i==0?"HOST LAN":"JOIN LAN";
        }else if(i==5&&updates.provider){
            label=updates.state==Updates::Available?"NEW UPDATE":"UPDATES";
            highlight=focus==UpdateItem;
        }else if(i<4){
            const auto item=m.ReadU32(screen+16+4*i);
            word=m.ReadU32(item)&1?~0u:m.ReadU32(item+4);
        }
        // Draw__9tMenuNFS4 frame: arguments at +10..+18, text X at +1c,
        // RECT at +20, 16 label bytes before the saved registers at +38.
        if((focus==Choices||focus==UpdatePage) && i<options.size())x=options[i].advance(highlight);
        else if(i==5)x=updateItem.advance(highlight);
        else if(i==4)x=network.advance(highlight);
        m.WriteU32(sp+0x10,highlight?128:0);
        m.WriteU32(sp+0x14,0);m.WriteU32(sp+0x18,0);
        m.WriteU32(sp+0x1c,x);
        m.WriteU32(sp+0x20,10|((43+i*18)<<16));
        m.WriteU32(sp+0x24,115|(11<<16));
        if(word==0x4c414eu){
            unsigned k=0;
            for(;k<15&&label[k];++k)m.WriteU8(sp+0x28+k,byte(label[k]));
            m.WriteU8(sp+0x28+k,0);
        }
        return word;
    }
} front;
}
// Input, draw range, and per-row material use the same state on both ports.
// Low byte is the first row, next byte is end-exclusive. Bit 16 replaces
// the original row loop only while the virtual entry has focus.
unsigned menu(Memory& m,u32 screen,u32 key,u32 stack,u32 row){
#ifdef NFS4_DESKTOP_MESH
    // F11 or a resize while this page is visible invalidates its cached rows.
    if(row==0x108u){
        if(displayPage.screen==screen&&!displayPage.hud&&graphics)displayPage.refresh(-1,0);
        row=0x100u;
    }
#endif
    if(row==0x113u){
        if(game.inGame&&game.count>1&&m.ReadU32(setup)==1&&m.ReadU32(setup+0x1ac)){
            const unsigned view=(screen/180)%game.count;
            if(view){
                const unsigned i=game.slot(view);
                game.missionPage.begin(m,i,&game.grid[i].state[Stats]);
            }
        }
        return 0;
    }
    if(row==0x114u){game.missionPage.end(m);return 0;}
    if(row==0x112u){
        if(game.host()&&game.phase==Lobby){
            game.stock.stream(m);
            if(game.native){
                if(!game.knockout.locked)for(auto& out:game.dismissed)out={};
                game.knockout.stream(m);
            }
        }
        return 0;
    }
    if(row==0x110u||row==0x111u)return game.frontend(m,key,stack,row==0x110u);
    if(row>=0x100u)return displayPage.handle(m,screen,key,stack,row-0x100u);
    if(!stack&&!key)displayPage.screen=0;
    if(!stack&&game.host()&&game.phase==Lobby)game.stock.menu(m,m.ReadU32(screen+4)&65535);
#if defined(__SWITCH__) || defined(__vita__)
    if(!game.waiting&&drivingPage.match(m,screen)){
        if(key)return drivingPage.input(m,screen,key);
        if(stack)return drivingPage.draw(m,screen,stack,row);
        front={};
        return drivingPage.range();
    }
    if(!stack&&!key)drivingPage={};
#endif
    if(stack)return front.draw(m,stack,row);
    if(game.waiting&&!key)
        return game.trackHint&&game.trackHint!=2&&game.trackHint<=11?0x10400u:0x10300u;
    if(!FrontMenu::root(m,screen)){
        if(!key)front={};
        // A guest may already be choosing a car or waiting for the next
        // race when the host leaves the results page. Keep the FE's Back
        // transition and prevent an accidental offline Test Drive.
        if(status()==Status::Eliminated&&(m.ReadU32(screen+4)&65535)==187){
            if(!key){front.last=Status::Eliminated;return 0x10200u;}
            const auto button=m.ReadU32(key);
            if(button!=0x10&&button!=2&&button!=0x2000)return 1;
            m.WriteU32(key,0x10);
        }
        return 0;
    }
    // Backing out of a series returns to Game Setup.
    if(game.host()&&game.phase==Lobby)game.knockout={};
    if(screen!=front.screen){
        front={};front.screen=screen;
        if(game.native||status()==Status::Lost||status()==Status::Unsupported)
            front.focus=FrontMenu::Choices;
    }
    front.update();
    if(key)return front.input(m,key);
    front.pollUpdates();
    const auto mainRows=updates.provider?6u:5u;
    if(front.focus==FrontMenu::Stock)return 4|(mainRows<<8);
    const auto n=front.focus==FrontMenu::UpdatePage?updates.rows():
        (front.focus==FrontMenu::Network||front.focus==FrontMenu::UpdateItem)?mainRows:front.rows();
    // Draw__9tMenuNFS4 reserves 0x10500 for the old LAN highlight and
    // redraws four stock buttons. Mark our all-virtual page separately.
    return (front.focus==FrontMenu::UpdatePage ? 0x30000u : 0x10000u)|(n<<8);
}
void step(Hook hook,Memory& m,u32 arg){
    if(game.role==Role::Off)return;
    switch(hook){
    case Hook::Menu:
        if(!game.inGame){
            if(stop.exchange(false))start(Role::Off);
            else{
                if(game.host()&&game.phase==Lobby){
                    constexpr u32 fe=0x801158b8;
                    const u32 mode=m.ReadU8(fe+4);
                    game.modeHint=game.pink?6:mode==2?(m.ReadU8(fe+0x122)?5:4):
                        mode==1?3:(game.stock.active||m.ReadU8(fe+0x12a))?2:1;
                    // GetTrack copies a 48-byte FE record whose first
                    // byte is the circuit ID. Events choose their own track.
                    const u32 table=m.ReadU32(0x80115d0c);
                    const unsigned category=m.ReadU8(fe+0x46);
                    const unsigned index=m.ReadU8(fe+0x23+category);
                    game.trackHint=0;
                    if(mode!=2&&category<8&&index<11&&table>=0x80010000&&table<0x801ffde0){
                        const unsigned id=m.ReadU8(table+index*48);
                        if(id<=10&&id!=1)game.trackHint=id+1;
                    }
                }
                game.poll();
            }
        }
        break;
    case Hook::Setup:game.prepare(m);break;
    case Hook::Car:game.car(m,arg);break;
    case Hook::Tick:game.tick(m,arg);break;
    case Hook::TrafficHalf:
        // The counter is incremented immediately after this hook. The odd
        // step already used presentTraffic before the game's audio pass.
        if(!(arg&1)&&hasRemoteTraffic()){
            for(unsigned i=game.count;i<game.total;++i){
                const auto& r=game.grid[i];
                if(r.civilian&&r.car)
                    traffic::apply(m,r.car,r.trafficHalf[Frame]?&r.trafficHalf:nullptr);
            }
        }
        break;
    case Hook::Controls:game.controls(m,arg);break;
    case Hook::Input:input(m,arg);break;
    case Hook::AfterCar:if(game.inGame)game.names.after(m);break;
    case Hook::Music:
        if(game.inGame){
            game.songs.queue(m);
            LAN_LOG("music position %u",game.songs.current(m));
        }
        break;
    case Hook::MusicInput:
        if(arg==21&&game.connected&&!game.host())game.songs.input(m);
        break;
    case Hook::Blockade:
        if(game.host()&&game.connected&&game.pursuitRace&&!game.results)game.cordon.create(m,arg);
        break;
    case Hook::PursuitEnd:
        // The last arrest can jump straight from the AI pass to the
        // replay without another sim tick. Freeze the live rows now.
        if(arg==2&&game.host()&&game.pursuitRace&&game.connected&&game.steps&&
           !game.results&&!game.police.ended()){
            game.capturePolice(m,true);
            game.send();game.send();
        }
        break;
    case Hook::Cleanup:game.cleanup(m);break;
    }
}
}
NFS4_UPDATE_EXPORT void nfs4_set_update_provider(Nfs4UpdateProvider provider){
    nfs4lan::updates={};
    nfs4lan::updates.provider=provider;
}
#ifdef NFS4_DESKTOP_MESH
#ifdef _WIN32
#define LAN_EXPORT extern "C" __declspec(dllexport)
#else
#define LAN_EXPORT extern "C" __attribute__((visibility("default")))
#endif
LAN_EXPORT void nfs4_set_graphics_provider(nfs4lan::GraphicsProvider provider){
    nfs4lan::graphics=provider;
}
LAN_EXPORT void nfs4_lan_start(unsigned mode,const char* address){
    if(mode<=2)nfs4lan::start(nfs4lan::Role(mode),address);
}
LAN_EXPORT unsigned nfs4_lan_menu(unsigned char* ram,unsigned screen,unsigned key,unsigned stack,unsigned row){
    if(!ram||(row>5&&(row<0x100u||row>0x108u)&&(row<0x110u||row>0x114u)))return 0;
    if(row==0x108u&&(key||stack))return 0;
    nfs4lan::Memory m{ram};
    return nfs4lan::menu(m,screen,key,stack,row);
}
LAN_EXPORT unsigned nfs4_lan_status(){return unsigned(nfs4lan::status());}
LAN_EXPORT void nfs4_lan_cancel(){nfs4lan::cancel();}
LAN_EXPORT unsigned nfs4_lan_remote_traffic(unsigned car){return nfs4lan::remoteTraffic(car);}
LAN_EXPORT unsigned nfs4_lan_remote_pursuit(){return nfs4lan::remotePursuit();}
LAN_EXPORT unsigned nfs4_lan_pursuit_ended(){return nfs4lan::pursuitEnded();}
LAN_EXPORT unsigned nfs4_lan_prepare_blockade(unsigned char* ram,unsigned* args){
    if(!ram||!args)return 0;
    nfs4lan::Memory m{ram};return nfs4lan::prepareBlockade(m,args);
}
LAN_EXPORT unsigned nfs4_lan_present_traffic(unsigned char* ram,unsigned* changes){
    if(!ram||!changes)return 0;
    nfs4lan::Memory m{ram};return nfs4lan::presentTraffic(m,changes);
}
LAN_EXPORT unsigned nfs4_lan_admit_input(){return nfs4lan::admitInput();}
LAN_EXPORT unsigned nfs4_lan_input(unsigned char* ram,unsigned address){
    if(!ram)return 0;
    nfs4lan::Memory m{ram};return nfs4lan::input(m,address);
}
LAN_EXPORT unsigned nfs4_lan_pair(unsigned char* ram,unsigned first,unsigned second,unsigned contact){
    if(!ram)return 0;
    nfs4lan::Memory m{ram};return nfs4lan::pair(m,first,second,contact!=0);
}
LAN_EXPORT void nfs4_lan_step(unsigned hook,unsigned char* ram,unsigned value){
    if(!ram||hook>unsigned(nfs4lan::Hook::TrafficHalf))return;
    nfs4lan::Memory m{ram};nfs4lan::step(nfs4lan::Hook(hook),m,value);
}
#endif
