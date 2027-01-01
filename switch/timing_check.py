"""Replay menu VSync with a simulated Switch presentation clock."""
import argparse
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
runtime = (root / 'vita/boot_runtime.cpp').read_text(encoding='utf-8')
start = runtime.index('void LibEtc_VSync(')
vsync = runtime[start:runtime.index('\n}', start) + 2]
launch = (root/'switch/launch.cpp').read_text(encoding='utf-8')
start = launch.index('void switch_wait_until(')
wait = launch[start:launch.index('\n}', start) + 2]
start = launch.index('void switch_idle_until(')
idle = launch[start:launch.index('\n}', start) + 2]
program = r'''
#include <cassert>
#include <algorithm>
#include <chrono>
#include <cstdint>
#define __SWITCH__
using u32 = uint32_t;
struct Cpu { u32 A0=0, V0=0, RA=0; };
struct Memory {};
enum class Phase { Wait };
struct ScopedPhase { explicit ScopedPhase(Phase) {} };
bool Display_RaceActive=false,Display_MenuModelFrame=false;
u32 field=0, last_vblank=0, presents=0, waits=0, polls=0, swap_cost=1;
unsigned poll_countdown=2048;
u32 vblank_count(){return field;}
u32 presented_at=0;
void present_boot_image(){++presents;presented_at=field;field+=swap_cost;}
constexpr uint64_t ticks_per_field=320000,origin=17;
bool poll_advances=false;
void switch_poll(){if(poll_advances)++field;}
uint64_t offset=100,nap=0;
bool idle_test=false;
uint64_t armGetSystemTick(){return origin+uint64_t(field)*ticks_per_field+offset;}
uint64_t armTicksToNs(uint64_t t){return t;}
void svcSleepThread(uint64_t ticks){
    if(idle_test){offset+=ticks;nap+=ticks;return;}
    assert(ticks==ticks_per_field-100);
    ++field;++waits;
}
''' + wait + '\n' + idle + r'''
void refresh_pad(Memory&){}
void switch_add_wait(double ms){assert(ms>=0);}
void Interrupts_Poll(Cpu&,Memory&){
    if(--poll_countdown)return;
    poll_countdown=2048;
    ++polls;
    last_vblank=field;
}
unsigned ui_draws=0,ui_batches=0,dest_copies=0,logs=0,flushes=0;
void log_line(const char*,...){++logs;}
void switch_checkpoint(const char*,...){++flushes;}
''' + vsync + '\n' + (root/'switch/frame_stats.inc').read_text(encoding='utf-8') + r'''
int main(){
    FrameStats stats;
    auto swap=[&](FrameStats::Mode mode,unsigned epoch,int t){
        using namespace std::chrono;
        const auto now=FrameStats::Time{}+milliseconds(t);
        stats.present(mode,epoch,now-milliseconds(3),now);
    };
    swap(FrameStats::Movie,0,0);
    for(int i=1;i<=12;++i)swap(FrameStats::Movie,0,i*67);
    assert(stats.late==0&&stats.over_budget==0&&stats.intervals==12&&stats.max_swap==3);
    swap(FrameStats::Menu,0,990);
    assert(logs==1&&!stats.intervals&&!stats.max_gap);
    swap(FrameStats::Menu,0,1007);
    swap(FrameStats::Menu,1,6200);
    assert(!stats.intervals&&!stats.max_gap);
    for(int i=1;i<=180;++i)swap(FrameStats::Menu,1,6200+(i*1000)/60);
    assert(flushes==1&&!stats.intervals);
    swap(FrameStats::Race,1,9800);
    stats.present(FrameStats::Race,1,FrameStats::Time{}+std::chrono::milliseconds(9842),
                  FrameStats::Time{}+std::chrono::milliseconds(9845),7.5,17);
    assert(stats.late==1&&stats.max_gap==45&&stats.max_before==42);
    assert(stats.gap_scene==17&&stats.gap_wait==7.5&&stats.gap_swap==3);
    assert(stats.total_sleep>=7.5&&stats.longest_submission>25&&stats.long_submissions);
    swap(FrameStats::Race,1,9863);
    assert(stats.over_budget==2&&stats.late==1);
    assert(stats.gap_scene==17&&stats.gap_wait==7.5);
    swap(FrameStats::Race,2,13000);
    assert(!stats.over_budget&&!stats.late);
    assert(!stats.gap_scene&&!stats.gap_wait&&!stats.gap_swap);
    assert(!stats.longest_submission&&!stats.total_sleep&&!stats.long_submissions);
    const auto reports=logs;
    swap(FrameStats::Race,2,13150);
    stats.finish();
    assert(logs==reports+1&&!stats.intervals);
    stats.finish();
    assert(logs==reports+1);
    {
        using namespace std::chrono;
        FrameStats race;
        auto base=FrameStats::Time{}+seconds(1);
        auto step=[&](int start,int before,int after,double sleep){
            race.present(FrameStats::Race,0,base+milliseconds(before),base+milliseconds(after),
                         sleep,0,base+milliseconds(start));
        };
        step(1,3,4,0);
        step(17,20,21,2);
        step(39,40,42,0);
        assert(race.work_sum==29&&race.work_count==2&&race.work_peak==18&&race.work_over==1);
        assert(race.max_gap==21&&race.max_swap==2&&race.longest_submission==20);
        race.present(FrameStats::Menu,1,base+milliseconds(50),base+milliseconds(51));
        assert(!race.work_count&&!race.work_sum&&!race.work_peak&&!race.work_over);
    }
    Cpu c;Memory m;
    for(int i=0;i<120;i++)LibEtc_VSync(c,m);
    assert(presents==120&&polls==120&&!waits);
    swap_cost=0;
    LibEtc_VSync(c,m);
    assert(polls==121&&waits==1);
    ++field;
    last_vblank=field; // already serviced during model preparation
    LibEtc_VSync(c,m);
    assert(polls==121&&waits==1);
    swap_cost=3;
    LibEtc_VSync(c,m);
    assert(polls==122&&waits==1&&c.V0==3*15734/60);
    ++field;
    c.A0=1;LibEtc_VSync(c,m);
    c.A0=~0u;LibEtc_VSync(c,m);
    assert(polls==122&&presents==123&&c.V0==field);
    Display_RaceActive=true;
    c.A0=0;LibEtc_VSync(c,m);
    assert(polls==122&&presents==124);
    swap_cost=0;
    poll_advances=true;
    auto previous=field;
    LibEtc_VSync(c,m);
    assert(field==previous+1&&polls==123&&waits==1);
    poll_advances=false;
    // A video wall frame must wait before the swap. A late decode
    // consumes the same deadline and must not sleep a second time.
    Display_RaceActive=false;
    c.RA=0x800BF140u;
    previous=field;
    LibEtc_VSync(c,m);
    assert(presented_at==previous+1&&field==presented_at&&waits==2);
    ++field;
    LibEtc_VSync(c,m);
    assert(presented_at==previous+2&&field==presented_at&&waits==2);
    Display_MenuModelFrame=true;
    LibEtc_VSync(c,m);
    assert(presented_at==previous+3&&field==presented_at&&waits==3);
    // Returning to the 2D front end must not wait two fields.
    Display_MenuModelFrame=false;
    LibEtc_VSync(c,m);
    assert(presented_at==previous+4&&field==presented_at&&waits==4);
    Display_RaceActive=true;
    LibEtc_VSync(c,m);
    assert(presented_at+1==field&&waits==5);
    field=~0u;
    switch_wait_until(0);
    assert(field==0&&waits==6);
    switch_wait_until(~0u);
    assert(field==0&&waits==6);
    idle_test=true;
    switch_idle_until(0);
    assert(nap==0);
    switch_idle_until(1);
    assert(nap==ticks_per_field-250000-100);
    const auto previous_nap=nap;
    switch_idle_until(1);
    assert(nap==previous_nap);
    field=~0u;
    offset=0;
    switch_idle_until(0);
    assert(nap==previous_nap+ticks_per_field-250000);
}
'''

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cxx', default='c++')
args = parser.parse_args()
with tempfile.TemporaryDirectory() as work:
    binary = Path(work) / 'timing.exe'
    subprocess.run([args.cxx, '-std=c++17', '-x', 'c++', '-', '-o', binary],
                   input=program, text=True, check=True)
    subprocess.run([binary], check=True, timeout=10)
