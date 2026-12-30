// Standalone regression test. Build with the same desktop defines as the renderer.
// clang++ -std=c++17 -DNFS4_DESKTOP_MESH -Ivita tools/check_texture_scroll.cpp -o check-scroll
#include <cassert>
#include <cstdio>

#include "../shared/graphics/scene_scroll.hpp"
#include "scene_geometry.hpp"
using namespace nfs4vita;
using scene_geometry::SceneMemory;

int main() {
    constexpr u32 material = 0x1000, record = 0x2000, pixmap = 0x3000;
    std::vector<u8> ram(0x200000);
    SceneMemory memory(ram.data(), ram.size());
    using namespace nfs4::graphics;
    ram[record] = 0x80;
    std::memcpy(ram.data()+record+12, &material, sizeof(material));
    std::memcpy(ram.data()+record+16,ram.data()+record,16);
    const auto records = AnimationTable{record,2}.index(memory);
    assert(records.size()==1 && records.at(material)==record);
    assert((AnimationTable{record,65536}.index(memory).empty()));
    assert((AnimationTable{0x1ffffc,1}.index(memory).empty()));
    std::vector<SceneScroll> scroll_windows;
    ram[record + 2] = 32;

    // The first corner can be at either end of the texture. The mesh can
    // become resident at any point in the animation, including the last row.
    for (unsigned first : {0u, 31u}) {
        for (int tick = 0; tick < 32; ++tick) {
            std::array<u16, 4> uv{};
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned base = j % 2 ? 31 - first : first;
                ram[record + 4 + j] = u8(base);
                uv[j] = u16(((base + tick) << 8) | (63 - j));
            }
            int top = tick, bottom = tick + 31;
            const auto id = bind_scroll(
                memory, records, material, pixmap, uv, top, bottom, scroll_windows);
            assert(id == scroll_windows.size() && id != 0);
            assert(top == 0 && bottom == 31);
            const auto& window = scroll_windows[id - 1];
            assert(window.address == pixmap + 1 && window.period == 32 && window.initial == first);
            ram[window.address] = u8(first-1);
            assert(window.sample(memory)==0);
            ram[window.address] = u8(first+32);
            assert(window.sample(memory)==0);
            for (int frame = 0; frame <= 32; ++frame) {
                ram[window.address] = u8(first + frame % 32);
                const int shift = window.sample(memory);
                assert(shift >= 0 && shift < window.period && bottom + shift <= bottom + window.period - 1);
                for (unsigned j = 0; j < 4; ++j) {
                    assert((uv[j] & 255) == 63 - int(j));
                    assert((uv[j] >> 8) + shift == ram[record + 4 + j] + frame % 32);
                }
            }
        }
    }

    // Invalid records must leave the material and the atlas bounds untouched.
    auto rejected = [&](u32 link, std::array<u16, 4> uv, int bottom) {
        const auto original = uv;
        const auto count = scroll_windows.size();
        int top = 1, end = bottom;
        const auto id = bind_scroll(
            memory, records, link, pixmap, uv, top, end, scroll_windows);
        assert(!id && scroll_windows.size() == count && uv == original);
        assert(top == 1 && end == bottom);
    };
    const std::array<u16, 4> valid = {0x2001, 0x0102, 0x2003, 0x0104};
    rejected(material + 1, valid, 32);
    rejected(material, {0x2001, 0x0202, 0x2003, 0x0104}, 32);
    rejected(material, valid, 226);
    ram[record + 2] = 1;
    rejected(material, valid, 32);
    std::puts("PASS: 64 initial states, 33 samples per cycle, 4 rejected records");
}
