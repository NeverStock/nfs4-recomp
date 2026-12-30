#pragma once
#include <cstdint>

namespace nfs4lan {
enum class Role : unsigned { Off, Host, Join };
enum class Status : unsigned { Off, Hosting, Looking, Paired, Waiting, Loading, Racing, Lost, Error, Unsupported, Eliminated };
enum class Hook : unsigned { Menu, Setup, Car, Tick, Controls, Cleanup, Input, AfterCar, Music, MusicInput, PursuitEnd, Blockade, TrafficHalf };
void start(Role role,const char* address=nullptr);
void cancel();
void shutdown();
Status status();
bool admitInput();
bool remoteTraffic(std::uint32_t car);
bool hasRemoteTraffic();
bool remotePursuit();
bool pursuitEnded();
#ifndef NFS4_DESKTOP_MESH
}
namespace nfs4vita { struct Memory; }
namespace nfs4lan {
unsigned menu(nfs4vita::Memory&,unsigned screen,unsigned key,unsigned stack,unsigned row);
bool input(nfs4vita::Memory& m, std::uint32_t address);
bool pair(nfs4vita::Memory& m, std::uint32_t first, std::uint32_t second, bool contact);
unsigned presentTraffic(nfs4vita::Memory&,std::uint32_t* changes);
bool prepareBlockade(nfs4vita::Memory&,std::uint32_t* args);
void step(Hook hook,nfs4vita::Memory& m,std::uint32_t value=0);
#endif
}
