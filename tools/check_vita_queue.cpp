// Host stress test of the GXM producer/worker handoff with real SDL semaphores.
// Build with C++17, the SDL2 include directory and SDL2 library.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../vita/gxm/packet_queue.hpp"

namespace {
struct Command {
    unsigned serial, count;
    std::array<unsigned,64> words;
    Command()=default;
    Command(const Command&)=delete;
    Command& operator=(const Command&)=delete;
};
using Block=std::vector<unsigned>;
unsigned completed;
void verify(bool condition){if(!condition)std::abort();}
void prepare(const Command& cmd,Block& block){
    if((cmd.serial&2047)==31)SDL_Delay(1);
    verify(cmd.count==cmd.serial%64+1);
    for(unsigned i=0;i<cmd.count;++i)verify(cmd.words[i]==((cmd.serial*397u)^i));
    block.push_back(cmd.serial);
}
void commit(Block& block){
    for(auto n:block){verify(n==completed);++completed;}
    block.clear();
}
}
int main(){
    SDL_SetMainReady();
    verify(SDL_Init(SDL_INIT_TIMER)==0);
    for(unsigned lanes=0;lanes<=2;++lanes){
        PacketQueue<Command,Block,prepare,commit> queue;
        verify(queue.start(lanes)==lanes);
        completed=0;
        unsigned next=0;
        auto send=[&]{
            queue.emplace([&](Command& cmd){
                cmd.serial=next;cmd.count=next%64+1;
                for(unsigned i=0;i<cmd.count;++i)cmd.words[i]=(next*397u)^i;
            });
            ++next;
        };
        for(unsigned run=0;run<50;++run){
            for(unsigned length:{0,1,31,32,33,127,128,129,417,2049}){
                for(unsigned i=0;i<length;++i)send();
                queue.drain();
                verify(completed==next);
            }
        }
        for(int i=0;i<53;++i)send();
        queue.close();
        verify(completed==next);
        std::printf("%u workers, %u ordered commands\n",lanes,completed);
    }
    SDL_Quit();
}
