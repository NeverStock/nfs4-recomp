// Compile with -std=c++17 -Ivita. The fixtures live in a unique temporary directory.
#include "disc_cache.hpp"
#include <chrono>
#include <cassert>
#include <memory>
#include <filesystem>
using namespace std::chrono;
using Cache=nfs4vita::DiscCache<32,2352>;
static unsigned char value(unsigned sector,unsigned offset){
    return (sector*8359u^(sector>>4)^offset*351u)&255;
}
static bool fetch(Cache& cache,unsigned sector,unsigned off,unsigned bytes){
    unsigned char actual[2352];
    if(!cache.get(sector,off,bytes,actual))return false;
    for(unsigned i=0;i<bytes;++i)assert(actual[i]==value(sector,off+i));
    return true;
}
static void wait_for(Cache& cache,unsigned sector){
    const auto limit=steady_clock::now()+seconds(5);
    for(;;){
        if(fetch(cache,sector,24,2048))return;
        assert(steady_clock::now()<limit);
        std::this_thread::yield();
    }
}
static void run(bool split){
    unsigned char raw[2352];
    const unsigned total=1075;
    const std::string path=split?"split.bin":"whole.bin";
    for(unsigned part=0;part<=(split?1u:0u);++part){
        std::string name=path+(split?part?".001":".000":"");
        auto* f=std::fopen(name.c_str(),"wb");
        assert(f);
        for(unsigned i=part*1024;i<(split&&!part?1024:total);++i){
            for(unsigned j=0;j<2352;++j)raw[j]=value(i,j);
            assert(std::fwrite(raw,1,2352,f)==2352);
        }
        std::fclose(f);
    }
    auto owner=std::make_unique<Cache>();auto& cache=*owner;
    assert(cache.start(path,split));
    for(unsigned i=0;i<total;i+=32){
        cache.request(i);
        wait_for(cache,i);
        for(unsigned k=i;k<i+32;k++)assert(fetch(cache,k,0,2352)==(k<total));
    }
    for(unsigned i=0;i<5000;++i){
        unsigned first=i*13%34*32;
        cache.request(first);
        fetch(cache,first,13,1887);
        if(i%37==0)std::this_thread::sleep_for(microseconds(3));
    }
    std::printf("split %u, requests %u hits %u\n",unsigned(split),cache.accepted,cache.served);
}
static void check_banks(){
    auto cache=std::make_unique<nfs4vita::BankCache>();
    unsigned fills=0;
    auto read=[](unsigned lba,unsigned char* dst){
        for(unsigned j=0;j<2352;++j)dst[j]=value(lba,j);
        return lba!=999;
    };
    auto check=[&](unsigned lba){
        const auto* bytes=cache->fetch(lba,read,fills);
        assert(bytes);
        for(unsigned j=0;j<2352;++j)assert(bytes[j]==value(lba,j));
    };
    for(unsigned i=0;i<cache->slots;++i){check(i);check(i);}
    assert(!cache->fetch(999,read,fills));
    for(unsigned i=cache->slots;i>0;--i)check(i-1);
    assert(fills==cache->slots);
    check(231);check(231);check(0);
    assert(fills==cache->slots+2);
    for(unsigned i=1000;i<2000;++i)check(i);
    std::puts("PASS bank reloads, failed reads and eviction");
}

static void check_pending(){
    auto cache=std::make_unique<Cache>();
    auto& slot=cache->items[2];
    slot.first=1024;
    for(unsigned state:{Cache::Empty,Cache::Requested,Cache::Reading,Cache::Ready,Cache::Empty}){
        slot.state.store(state,std::memory_order_release);
        const bool wait=state==Cache::Requested||state==Cache::Reading;
        assert(!cache->in_flight(1023)&&!cache->in_flight(1056));
        assert(cache->in_flight(1024)==wait&&cache->in_flight(1055)==wait);
    }
    std::puts("PASS pending sectors, block boundaries, retirement and failed read");
}

static void check_seek_window(){
    auto owner=std::make_unique<Cache>();
    auto& c=*owner;
    // Freeze the worker between hints so an accidental eviction cannot
    // be masked by an immediate read of the same block.
    for(auto& s:c.items){
        s.first=32000+32*unsigned(&s-c.items);
        s.length=32;
        s.state.store(Cache::Ready);
    }
    c.cursor=7;
    unsigned char out;
    c.hint_stream(32240);
    assert(c.get(32240,0,1,&out)&&c.accepted==2);
    assert(c.in_flight(32256)&&c.in_flight(32288));
    c.cursor=7;
    c.hint_stream(32240);
    assert(c.get(32240,0,1,&out)&&c.accepted==2);
    // The previous block is missing. Fetching it must retain the next one.
    c.items[6].state.store(Cache::Empty);
    c.hint_stream(32208);
    assert(c.in_flight(32208)&&c.get(32224,0,1,&out)&&c.accepted==3);
    std::puts("PASS read-ahead keeps active and adjacent sectors on seek");
}

int main(){
    check_seek_window();
    check_pending();
    check_banks();
    namespace fs=std::filesystem;
    const auto work=fs::temp_directory_path()/("nfs4-cache-"+std::to_string(steady_clock::now().time_since_epoch().count()));
    const auto cwd=fs::current_path();
    if(!fs::create_directory(work))return 1;
    fs::current_path(work);
    run(false);run(true);
    for(unsigned i=0;i<100;++i){
        auto owner=std::make_unique<Cache>();auto& c=*owner;
        assert(c.start("whole.bin",false));
        for(unsigned j=0;j<8;++j)c.request(32*j);
    }
    auto owner=std::make_unique<Cache>();auto& c=*owner;assert(c.start("missing.bin",false));
    c.request(0);assert(!fetch(c,0,0,2352));
    owner.reset();
    fs::current_path(cwd);
    for(auto name:{"whole.bin","split.bin.000","split.bin.001"})fs::remove(work/name);
    fs::remove(work);
}

