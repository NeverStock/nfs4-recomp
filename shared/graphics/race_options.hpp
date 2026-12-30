#pragma once
#include <cstdint>
#include <limits>

namespace nfs4::graphics {
struct RaceOptions {
    // A zero draw distance means no distance cutoff in the native renderer.
    static constexpr unsigned unlimited=0;
    unsigned draw=100, fog=100;
    bool max_rivals=false;

    unsigned distance_squared(unsigned original) const {
        if(draw==unlimited)return std::numeric_limits<unsigned>::max();
        const auto scaled=(std::uint64_t(original)*draw*draw+5000)/10000;
        constexpr auto limit=std::numeric_limits<unsigned>::max();
        return scaled<limit?unsigned(scaled):limit;
    }
};
inline RaceOptions race_options;
}
