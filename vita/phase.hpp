#pragma once
#include <atomic>
namespace nfs4vita {
enum class Phase:unsigned {Game,Packets,Material,Submit,Present,Sound,Disc,Wait,Road,Geometry,MaterialLookup,Vertices,Opacity,Target,GuestImage,Invalidate,Count};
#ifdef NFS4_PROFILE_FUNCTIONS
extern std::atomic<unsigned> current_phase;
class ScopedPhase {
    unsigned previous;
public:
    explicit ScopedPhase(Phase p):previous(current_phase.load(std::memory_order_relaxed)){
        current_phase.store(unsigned(p),std::memory_order_relaxed);
    }
    ~ScopedPhase(){current_phase.store(previous,std::memory_order_relaxed);}
};
#if defined(NFS4_PROFILE_FUNCTIONS)
extern std::atomic<unsigned> current_function;
class GameScope {
    unsigned previous;
public:
    explicit GameScope(unsigned id):previous(current_function.load(std::memory_order_relaxed)){
        current_function.store(id,std::memory_order_relaxed);
    }
    ~GameScope(){current_function.store(previous,std::memory_order_relaxed);}
};
#endif
void start_race_profile();
void report_race_profile();
#else
struct ScopedPhase { explicit ScopedPhase(Phase){} };
inline void start_race_profile(){}
inline void report_race_profile(){}
#endif
}
